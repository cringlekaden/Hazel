#include "MetalAcceleration.h"
#include "MetalFramebuffer.h"
#include "Hazel/Renderer/Scene/OpticalBoundary.h"
#include "Hazel/Renderer/Scene/OpticalGeometry.h"
#include "MetalPathLighting.h"
#include "MetalPathDenoiser.h"
#include "MetalComputePipeline.h"
#include "MetalDevice.h"
#include "MetalRendererAPI.h"
#include "MetalRenderer2DFrame.h"
#include "MetalScene.h"
#include "MetalTexture.h"
#include "Hazel/Assets/ProjectAssets.h"
#include <algorithm>
#include "Hazel/Core/Resources.h"
#include "Hazel/Renderer/Drawing/MeshGeometry.h"
#include <Metal/MTL4AccelerationStructure.hpp>
#include <array>
#include <cstdio>
#include <chrono>
#include <cmath>
#include <cstring>

namespace Hazel
{
namespace
{
using namespace GPU;
using Clock = std::chrono::steady_clock;
using NativeBuffer = NS::SharedPtr<MTL::Buffer>;
using Storage = Handle<Kind::Buffer,NativeBuffer>;
using NativeAS = NS::SharedPtr<MTL::AccelerationStructure>;
using Instance = MTL::IndirectAccelerationStructureInstanceDescriptor;
using GeometryKey = std::tuple<uint32_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t>;
struct Input { glm::vec4 Origin, Direction; glm::uvec4 Control; };
static_assert(sizeof(Input)==48 && offsetof(Input,Control)==32 && offsetof(Input,Direction)==16);
struct Section
{
    glm::mat4 Model, Normal;
    glm::uvec4 Source, Identity;
    std::array<uint32_t,20> Slots;
};
static_assert(sizeof(Section)==240 && offsetof(Section,Source)==128 && offsetof(Section,Slots)==160);
static_assert(sizeof(MTL::ResourceID)==8 && MeshGeometry::VertexStride==72 &&
              offsetof(MeshVertex,Color)==48 && offsetof(MeshVertex,UV)==40);
using Binding = std::shared_ptr<const MetalTextureVersion>;
constexpr size_t MaxReach = 256, SamplerCount = 16;
// Check once per scaler. Representative fractional visibility cannot
// establish noise-free pixels. Avoid a full plane for sky alone.
bool UseStrengthMask(const RenderRevision& scene)
{
    bool emitter=false;
    for (const auto& item:scene.Instances) {
        if (!item || !item->Draw.Geometry || !item->Draw.Geometry->Definition.StampGroups.empty()) return false;
        for (const auto& m:item->Draw.Materials) {
            if (!m || m->Alpha==MaterialAlpha::Blend) return false;
            emitter |= m->EmissiveStrength>0 && m->Emissive!=glm::vec3(0) &&
                glm::vec3(m->BaseColor)==glm::vec3(0) && !m->SpecularFactor && !m->Metallic &&
                !m->ClearcoatFactor && !m->TransmissionFactor && !m->HasSheen() && !m->IridescenceFactor;
        }
    }
    return emitter;
}
struct MetalSequence final : PathSequence::State
{
    std::shared_future<Ref<MetalPathDenoiser>> Prepared;
    std::weak_ptr<Epoch> Device;
    PathSettings Config;
};
struct MetalLightTable
{
    Storage Buffer;
    PathLighting::AreaPowers Powers;
    // Keep value snapshots for the editable lights. Never pin a CPU revision
    // to the device, or key light reuse on a camera or revision address.
    std::optional<SubmittedDirectional> Light;
    std::vector<SubmittedLocalLight> LocalLights;
    SceneEnvironment Environment;
    std::weak_ptr<const PreparedEnvironment> Cube;
    std::vector<std::weak_ptr<const RenderInstance>> Instances;
    std::vector<std::pair<std::filesystem::path,std::weak_ptr<const AcceptedImage>>> Images;
    explicit MetalLightTable(const RenderRevision& r)
        : Light(r.Light),LocalLights(r.LocalLights),Environment(r.EnvironmentInstance()),
          Cube(r.Environment),Instances(r.Instances.begin(),r.Instances.end()) {
        for (auto& [path,image]:r.Images) Images.emplace_back(path,image.Value);
    }
    bool Matches(const RenderRevision& r) const {
        if (!(Environment==r.EnvironmentInstance()) || Cube.owner_before(r.Environment) ||
            r.Environment.owner_before(Cube) || Instances.size()!=r.Instances.size() ||
            Images.size()!=r.Images.size() || !SameAnalyticLights(*this,r)) return false;
        for (size_t i=0;i<Instances.size();++i)
            if (Instances[i].lock()!=r.Instances[i]) return false;
        for (auto& [path,weak]:Images) {
            auto it=r.Images.find(path);
            if (it==r.Images.end() || weak.lock()!=it->second.Value) return false;
        }
        return true;
    }
    LightSampler Mode;
    uint32_t Count, RootSize;
    std::vector<uint32_t> First;
};
struct MetalPathImage final : PathImage
{
    Storage Sum, Sky;
    double SkyIntegral=0;
    Ref<const MetalLightTable> Lights;
    std::weak_ptr<MetalPathDenoiser> History;
    uint32_t LightCount=0, CameraMedium=0;
    std::shared_ptr<const Receipt> Ready;
    const glm::vec4* Sums() const override { return Sum ? static_cast<const glm::vec4*>(Sum->Native->contents()) : nullptr; }
};
struct Structure
{
    Handle<Kind::AccelerationStructure,NativeAS> Storage;
    std::shared_ptr<const Receipt> Ready;
    SceneSlice Vertices, Indices;
    unsigned Refits=0;
};
struct Build
{
    std::shared_ptr<Structure> Target;
    NS::SharedPtr<MTL4::AccelerationStructureDescriptor> Descriptor;
    uint64_t Scratch;
    std::shared_ptr<Structure> Source{};
};
template<class T> auto New() { return NS::TransferPtr(T::alloc()->init()); }
double US(Clock::time_point t) { return std::chrono::duration<double,std::micro>(Clock::now()-t).count(); }
MTL4::BufferRange RangeOf(const Storage& b) { return {b->Native->gpuAddress(),b->Native->length()}; }

uint64_t Reservation(uint64_t bytes)
{
    if (!bytes || bytes > UINT64_MAX-16383) throw std::invalid_argument("Invalid Metal allocation size");
    return (bytes+16383)&~uint64_t(16383);
}

auto Triangles(const GeometryData& geometry, const SceneSlice& vertices, const SceneSlice& indices)
{
    auto descriptor = New<MTL4::PrimitiveAccelerationStructureDescriptor>();
    std::vector<NS::SharedPtr<MTL4::AccelerationStructureTriangleGeometryDescriptor>> owners;
    std::vector<const NS::Object*> sections;
    for (const auto& part : geometry.Primitives) {
        auto tri = New<MTL4::AccelerationStructureTriangleGeometryDescriptor>();
        tri->setVertexBuffer({vertices->Address(),vertices->Bytes});
        tri->setVertexFormat(MTL::AttributeFormatFloat3);
        tri->setVertexStride(MeshGeometry::VertexStride);
        tri->setIndexBuffer({indices->Address()+4ull*part.FirstIndex,4ull*part.IndexCount});
        tri->setIndexType(MTL::IndexTypeUInt32);
        tri->setTriangleCount(part.IndexCount/3);
        tri->setOpaque(false);
        sections.push_back(tri.get());
        owners.push_back(std::move(tri));
    }
    descriptor->setGeometryDescriptors(NS::Array::array(sections.data(),sections.size()));
    return descriptor;
}
}

// CPU-only. A yielded view can resume without retaining provisional Metal
// resources, a render root, or another view's progressive history.
struct MetalPlacementProof
{
    uint64_t Scene=0;
    std::weak_ptr<ProjectAssets> Assets;
    glm::dvec3 Origin{};
    bool Paired=false, Fractional=false, Optical=false;
    std::vector<std::weak_ptr<const RenderInstance>> Instances;
    StampTables Stamps;
    std::vector<OpticalShell> Shells;
    PathLighting::DielectricMaps ProvenMaps;

    // Immutable placed boundary trees. Ordinary geometry only needs to be
    // checked against these, never against another ordinary opaque surface.
    CoverageGeometry::Index Layers, Interfaces;
    std::vector<size_t> Sections;
    static bool Boundary(const RenderMesh& draw) {
        return !draw.Geometry->Definition.StampGroups.empty() ||
            std::any_of(draw.Materials.begin(),draw.Materials.end(),[](const auto& m) {
                return m->Alpha==MaterialAlpha::Blend || OpticalIntentFor(*m)!=OpticalIntent::Surface;
            });
    }
    bool Matches(const RenderRevision& root,glm::dvec3 origin,bool paired,
                 const std::vector<std::weak_ptr<const RenderInstance>>* checked) const {
        if (Scene!=root.SceneIdentity || Assets.lock()!=root.Assets || Origin!=origin ||
            Paired!=paired || Instances.size()!=root.Instances.size()) return false;
        for (size_t i=0;i<Instances.size();++i) {
            auto& item=root.Instances[i];
            if (Instances[i].lock()==item || (checked && checked->at(i).lock()==item)) continue;
            if (!Sections[i] || Sections[i]!=item->Draw.Materials.size() || Boundary(item->Draw)) return false;
            if (item->Draw.Posed && !Layers.MayMeet(item->Draw,origin) &&
                !Interfaces.MayMeet(item->Draw,origin)) continue;
            CoverageGeometry::Triangles(root,origin,false,[&](const auto& t) {
                for (auto tree:{&Layers,&Interfaces}) if (!tree->Faces.empty())
                    tree->Query(0,t,0,[](const auto& a,const auto& b) {
                        if (CoverageGeometry::Ambiguous(a,b))
                            throw std::invalid_argument("Surface coincides with a fractional or optical boundary");
                    });
            },i);
        }
        return true;
    }
};

// The image cursor is a readiness hint only. A different seal starts the
// scan again, even when the immutable placement proof remains valid.
struct MetalPreparation final : PathPreparation::State
{
    Ref<MetalPlacementProof> Proof;
    // A still has a fixed seal. Pin its last committed AS set even if the editor
    // drops its own cache during a project switch. Workers publish only via get().
    Ref<MetalRayState> Resident;
    std::future<Ref<MetalPlacementProof>> Placement;
    std::future<void> SkyWorker;
    Ref<MetalPathSky> Sky;
    bool Busy() const override {
        auto busy=[](const auto& task) {
            return task.valid() && task.wait_for(std::chrono::seconds(0))!=std::future_status::ready;
        };
        return busy(Placement) || busy(SkyWorker);
    }
    std::weak_ptr<const RenderRevision> Seal;
    size_t Cursor=0, GeometryCursor=0;
};

// Shared by consecutive submitted plans only. A pooled storage is writable
// again only when no plan (including a later reader) still leases it.
struct SolarPool {
    glm::uvec2 Extent;
    std::vector<Storage> History, Samples;
};
struct SolarFrame {
    Ref<SolarPool> Pool;
    Storage Filter;
    glm::mat4 VP;
    glm::vec3 Eye, Direction;
    uint64_t Light, View, Ticket, Camera, Cut;
    float DiameterDegrees;
    unsigned Phase;
    bool Mirror;
    struct Object {
        std::weak_ptr<const RenderInstance> Instance;
        glm::vec3 Min, Max;
        uint32_t Section;
    };
    std::map<uint32_t,Object> Objects;
};

// One hot placement set per device. Immutable child storage survives independent
// replacement through pending plans. No accepted asset or CPU root pinned by cache.
struct MetalRayState
{
    uint64_t Scene = 0;
    Ref<SolarFrame> Sun;
    uint64_t DirectionalSerial = 0;
    std::weak_ptr<ProjectAssets> Assets;
    std::map<GeometryKey,std::shared_ptr<Structure>> Children;
    struct Deformation {
        RenderHandle<RenderMesh> Actor;
        uint64_t Cut, Content;
        std::shared_ptr<Structure> Child;
        MeshBounds Bounds;
    };
    std::map<uint32_t,Deformation> Animated;
    std::vector<Instance> Descriptors;
    std::vector<RenderHandle<RenderMesh>> Handles;
    glm::dvec3 Origin{};
    std::shared_ptr<Structure> Top;
    unsigned Refits=0;
    std::vector<std::weak_ptr<const RenderInstance>> Checked;
    std::weak_ptr<const PreparedEnvironment> Background;
    Storage Distribution;
    double Integral=0;
    Ref<const MetalLightTable> Lights;
    bool Fractional=false, Optical=false, Paired=false;
    Ref<MetalPlacementProof> Proof;
};

struct MetalPathSky
{
    PathLighting::SkyReceipt Receipt;
    Storage Cells;
};

struct MetalRayWork::Payload
{
    std::shared_ptr<MetalRayState> State = std::make_shared<MetalRayState>();
    std::shared_ptr<Structure> Refit;
    std::vector<Build> Builds;
    Ref<const std::atomic<bool>> Cancel;
    Storage Scratch, Instances, Rays, Sides, Hits, Sizes;
    Storage Sections, Descriptors, Surfaces, Failure;
    MetalImageLease Mean;
    Ref<MetalPathDenoiser> Denoiser;
    MetalPathDenoiser::Images Planes{};
    NS::SharedPtr<MTL::Fence> Fence;
    Storage GuideCamera;
    NS::SharedPtr<MTL4::ArgumentTable> GuideTable;
    Index GuidePass=Invalid;
    struct Capture {
        Storage Buffer;
        size_t Row=0, Channels=0;
        bool Half=false;
    };
    std::array<Capture,MetalPathDenoiser::Output+1> Captures{};
    bool Inspect=false;
    Ref<MetalPathSky> PreparedSky;
    Ref<MetalPathImage> CandidateImage;
    Ref<const MetalPathImage> Previous;
    size_t Lanes=0;
    MetalSkinPass Skin;
    std::vector<SceneSlice> PriorVertices;
    std::vector<SceneSlice> Records;
    std::vector<Binding> Images, Samplers;
    std::vector<MetalImageLease> Generate;
    bool WaitForMips = false, BooleanOnly = false;
    Plan Work;
    NS::SharedPtr<MTL::ResidencySet> Resident;
    NS::SharedPtr<MTL4::ArgumentTable> Table;
    NS::SharedPtr<MTL::ComputePipelineState> Pipeline;
    NS::SharedPtr<MTL4::CounterHeap> Counters;
    uint64_t Frequency = 0;
    std::vector<MTL::Stages> Barriers;
    bool WaitForProducer = false;
    // The raster packet graph owns these edges, including the stored clears.
    std::array<NS::SharedPtr<MTL::Texture>,3> Directional{};
    uint64_t DirectionalRecording=0;
    Ref<ViewportRayFrame> Editor;
    bool CountDirectional=false;
    bool Shadow=true;
    int Mirror=0;
    Storage PriorSun, SolarConfig;
    uint32_t SolarCode=0;
    Index Temporal=Invalid, Resolve=Invalid;
    NS::SharedPtr<MTL::ComputePipelineState> Filter[2];
    NS::SharedPtr<MTL4::ArgumentTable> FilterArguments;
    Input MirrorView{}, MirrorProjection{};

    using Pool = MetalRayBuffers;
    std::shared_ptr<Pool> Buffers;
    uint64_t AuditRevision=0;
    Storage Upload(MetalDevice& owner, size_t bytes, const void* data, bool scratch = false,
                   Pool::Role role = Pool::Transient)
    {
        auto* device = owner.NativeDevice();
        if (!bytes || bytes > device->maxBufferLength()) throw std::invalid_argument("Invalid ray buffer size");
        auto* cached = Buffers && role < Pool::Count ? &Buffers->Backing[role] : nullptr;
        if (cached && (*cached) && (cached->use_count()!=1 ||
            (*cached)->Device!=owner.Registry().Device() || (*cached)->LastWriter))
            throw std::logic_error("Ray buffer still visible to another plan");
        const bool reuse=cached && *cached && (*cached)->Native->length()>=bytes;
        Storage storage;
        if (reuse) storage=*cached;
        else {
            size_t capacity=bytes;
            if (cached && bytes<=Pool::Limit) {
                capacity=256;
                while (capacity<bytes) capacity*=2;
                if (capacity>device->maxBufferLength()) capacity=bytes;
            }
            storage=owner.Registry().Allocate<Kind::Buffer,NativeBuffer>(Reservation(capacity),owner.AvailableMemory(),[&] {
                auto b=NS::TransferPtr(device->newBuffer(capacity,
                    scratch ? MTL::ResourceStorageModePrivate : MTL::ResourceStorageModeShared));
                if (!b) throw std::runtime_error("Ray buffer allocation failed");
                return Candidate<NativeBuffer>{b,b->allocatedSize(),data ? bytes : 0,b.get()};
            });
            if (cached) {
                uint64_t total=storage->Bytes;
                for (auto& other:Buffers->Backing) if (&other!=cached && other) total+=other->Bytes;
                // Oversized work retains its ordinary submission lease only.
                if (total<=Pool::Limit) *cached=storage;
            }
        }
        auto* b=storage->Native.get();
        if (data) {
            // Compile imports the full host buffer. No uninitialized padding,
            // stale tokens or counters after scene shrink or a cancelled prepare.
            std::memcpy(b->contents(),data,bytes);
            if (bytes<b->length()) std::memset(static_cast<char*>(b->contents())+bytes,0,b->length()-bytes);
        }
        if (AuditRevision) std::fprintf(stderr,
            "R1_BUFFER revision=%llu role=%u request=%zu cap=%lu bytes=%llu id=%llu new=%u held=%u host=%lu\n",
            (unsigned long long)AuditRevision,unsigned(role),bytes,b->length(),(unsigned long long)storage->Bytes,
            (unsigned long long)storage->Physical,unsigned(!reuse),unsigned(cached && *cached==storage),
            data ? b->length() : 0ul);
        if (Mirror && CountDirectional && std::getenv("HAZEL_A2H_COUNT") && role==Pool::Sidedness) {
            const auto* fault=std::getenv("HAZEL_A2R_FAULT");
            if (fault && !std::strcmp(fault,"buffers")) throw std::runtime_error("partial ray buffers");
        }
        return storage;
    }

    auto Reserve(MetalDevice& owner, MTL4::AccelerationStructureDescriptor* descriptor)
    {
        auto* device = owner.NativeDevice();
        const auto sizes = device->accelerationStructureSizes(descriptor);
        const auto bytes = sizes.accelerationStructureSize;
        auto target = std::make_shared<Structure>();
        target->Storage = owner.Registry().Allocate<Kind::AccelerationStructure,NativeAS>(
            Reservation(bytes),owner.AvailableMemory(),[&] {
                auto resource = NS::TransferPtr(device->newAccelerationStructure(bytes));
                if (!resource) throw std::runtime_error("Acceleration allocation failed");
                if (AuditRevision) std::fprintf(stderr,"R1_AS_ALLOC revision=%llu bytes=%lu\n",
                    (unsigned long long)AuditRevision,resource->allocatedSize());
                return Candidate<NativeAS>{resource,resource->allocatedSize(),0,resource.get()};
            });
        Builds.push_back({target,NS::RetainPtr(descriptor),sizes.buildScratchBufferSize});
        return target;
    }

    void PreparePaths(MetalDevice& owner,const RayRequest& request,RayMetrics& metrics);
    bool Prepare(MetalRendererAPI& api, MetalDevice& owner, MetalScene& scene, const MetalRayState* previous,
                 const RayRequest& request, RayMetrics& metrics);
    bool Admit(MetalRendererAPI& api, MetalScene& scene, const RayRequest& request, RayMetrics& metrics);
    void Compile(MetalDevice& owner, uint64_t submitted, RayMetrics& metrics);
};

void MetalRayWork::Payload::PreparePaths(MetalDevice& owner,const RayRequest& request,RayMetrics& metrics)
{
    const auto& root=*request.Revision;
    const auto& cfg=request.Path->Settings;
    if ((cfg.PupilRadius!=0 || cfg.FocusDistance!=0) &&
        (Denoiser || !cfg.FullExtent.x || !(cfg.PupilRadius>0 && cfg.FocusDistance>0) ||
         !std::isfinite(cfg.PupilRadius) || !std::isfinite(cfg.FocusDistance)))
        throw std::invalid_argument("Invalid raw still pupil or focus");
    if (cfg.InspectLightDraw && (Denoiser || request.Path->Previous || !cfg.Depth))
        throw std::invalid_argument("Light inspection requires a fresh raw scattering sample");
    if (cfg.SequenceRevision!=PathSequenceRevision)
        throw std::invalid_argument("Incompatible path random sequence");
    const auto size=cfg.Extent;
    const auto full=cfg.FullExtent==glm::uvec2(0) ? size : cfg.FullExtent;
    if ((Denoiser && cfg.FullExtent!=glm::uvec2(0)) || uint64_t(full.x)*full.y>UINT32_MAX ||
        size.x>full.x || size.y>full.y || cfg.TileOrigin.x>full.x-size.x || cfg.TileOrigin.y>full.y-size.y)
        throw std::invalid_argument("Invalid Reference image window");
    const auto& projection=cfg.Projection;
    if (request.Domain!=RayDomain::Surface || !request.Rays.empty() || !request.InstanceMasks.empty() ||
        request.MeasureCompaction || !size.x || !size.y || uint64_t(size.x)*size.y>(Denoiser ? 2560*1440 : 1048576) ||
        cfg.Depth>16 || !cfg.RouletteStart || projection[2][3]!=-1 || projection[3][3]!=0 ||
        !(projection[0][0]>0 && projection[1][1]>0))
        throw std::invalid_argument("Use a perspective camera, up to 1 M pixels and 0 to 16 scattering events");
    Lanes=size.x*size.y;
    CandidateImage=CreateRef<MetalPathImage>();
    auto& image=*CandidateImage;
    image.Producer=request.Path;
    image.Settings=cfg;
    image.Revision=request.Revision;
    image.Origin=request.RegionOrigin;
    const auto& env=root.EnvironmentInstance();
    const bool useCube=root.Environment && (env.Lighting || env.Background);
    const bool lit=useCube && env.Lighting && env.Gain>0;
    bool relight=false;
    if (request.Path->Previous) {
        Previous=std::dynamic_pointer_cast<const MetalPathImage>(request.Path->Previous);
        if (!Previous || !Previous->Ready || Previous->Ready->Device!=owner.Registry().Device() ||
            Previous->Origin!=image.Origin || Previous->Samples==UINT32_MAX ||
            Previous->Settings.SequenceRevision!=cfg.SequenceRevision || Previous->Settings.Sampler!=cfg.Sampler ||
            (Denoiser ? (Previous->History.lock()!=Denoiser || !SamePathTopology(*Previous->Revision,root)) :
                         !Previous->Matches(root,cfg)))
            throw std::invalid_argument("Incompatible progressive history");
        image.Sky=Previous->Sky;
        State->Integral=Previous->SkyIntegral;
        const auto& prior=*Previous->Revision;
        const bool analytic=!SameAnalyticLights(prior,root);
        relight=analytic;
        bool moved=false, reweight=analytic && !PathLighting::SameAnalyticPower(prior,root);
        for (size_t i=0;i<root.Instances.size() && !reweight;++i) {
            const auto& draw=root.Instances[i]->Draw;
            const auto& before=prior.Instances[i]->Draw;
            if (draw.World==before.World && draw.Posed==before.Posed) continue;
            moved=true;
            for (const auto& m:draw.Materials) {
                if (!m->EmissiveStrength || m->Emissive==glm::vec3(0)) continue;
                relight=true;
                reweight |= glm::mat3(draw.World)!=glm::mat3(before.World);
            }
        }
        // Area positions come from the current section. Only the linear part
        // affects area. Sun and sky depend on the whole scene's projected disk.
        if (!reweight && moved && cfg.Sampler!=LightSampler::Uniform && (lit || root.Light))
            reweight=PathLighting::ProjectedDisk(prior)!=PathLighting::ProjectedDisk(root);
        if (!reweight && !analytic) State->Lights=Previous->Lights;
        else if (!reweight) {
            const auto start=Clock::now();
            const auto& old=*Previous->Lights;
            auto lights=CreateRef<MetalLightTable>(root);
            lights->Powers=old.Powers;
            lights->First=old.First;
            lights->Mode=old.Mode;
            lights->Count=old.Count;
            lights->RootSize=old.RootSize;
            // Shared, CPU-produced and immutable. Never patch a reader's buffer.
            auto bytes=old.Buffer->Native->length();
            lights->Buffer=Upload(owner,bytes,old.Buffer->Native->contents());
            auto end=static_cast<PathLighting::Word*>(lights->Buffer->Native->contents())+bytes/sizeof(PathLighting::Word);
            auto count=root.LocalLights.size()+unsigned(bool(root.Light));
            PathLighting::WriteAnalyticPoses(end-3*count,root,image.Origin);
            State->Lights=std::move(lights);
            metrics.LightPreparationUS=US(start);
        }
        Surfaces=Previous->Sum;
        image.Samples=Previous->Samples;
    } else {
        if (useCube && State->Distribution) image.Sky=State->Distribution;
        else if (useCube && PreparedSky) {
            image.Sky=PreparedSky->Cells;
            State->Integral=PreparedSky->Receipt.Integral;
        } else {
            auto sky=useCube ? PathLighting::Distribution(root.Environment->Background,&State->Integral) :
                               std::vector<PathLighting::SkyCell>(1);
            image.Sky=Upload(owner,sky.size()*sizeof(sky[0]),sky.data());
        }
    }
    if (!State->Lights) {
        auto start=Clock::now();
        auto lights=CreateRef<MetalLightTable>(root);
        if (Previous) lights->Powers=Previous->Lights->Powers;
        auto table=PathLighting::Build(root,image.Origin,lit,cfg.Sampler,State->Integral,
                                       Denoiser ? &lights->Powers : nullptr);
        size_t bytes=table.Words.size()*sizeof(PathLighting::Word);
        lights->Buffer=Upload(owner,bytes,table.Words.data());
        lights->Count=table.Count;
        lights->RootSize=table.RootSize;
        lights->Mode=cfg.Sampler;
        lights->First=std::move(table.First);
        State->Lights=std::move(lights);
        metrics.LightPreparationUS=US(start);
        if (std::getenv("HAZEL_PATH_TRACE")) {
            double elapsed=US(start),mass[4]{};
            for (uint32_t i=0;i<table.Count;++i) {
                const auto& word=table.Words[i];
                mass[word.x]+=table.RootSize ? double(glm::uintBitsToFloat(word.w)) : 1./table.Count;
            }
            std::printf("PATH distribution mode=%u count=%u bytes=%zu us=%.1f pmf=%.9g,%.9g,%.9g,%.9g\n",
                unsigned(cfg.Sampler),table.Count,bytes,elapsed,mass[0],mass[1],mass[2],mass[3]);
        }
    }
    image.Lights=State->Lights;
    image.LightCount=image.Lights->Count;
    if (!Previous && !Denoiser) {
        glm::vec4 zero(0);
        Surfaces=Upload(owner,sizeof(zero),&zero);
    }
    image.SkyIntegral=State->Integral;
    if (useCube) {
        State->Background=root.Environment;
        State->Distribution=image.Sky;
    }
    const auto world=glm::inverse(cfg.View);
    float dx=1/projection[0][0],dy=1/projection[1][1];
    PathLighting::Camera camera{
        {glm::vec3(glm::dvec3(world[3])-image.Origin),0},
        {glm::mat3(world)*glm::vec3(projection[2][0]*dx,projection[2][1]*dy,-1),2*dy/full.y},
        {glm::vec3(world[0])*dx,0},{glm::vec3(world[1])*dy,0},
        {size,image.Samples++,cfg.Seed},{cfg.Depth,image.LightCount,useCube?root.Environment->Background.Side:0,
            (useCube && root.Environment->GeneratedSky ? 1u<<17 : 0u) |
            (useCube && env.Background && root.Environment->GeneratedSky && root.Light ? 1u<<16 : 0u) |
            (unsigned(cfg.Sampler)<<4) | (unsigned(cfg.InspectLightDraw)<<7) | (cfg.Contributions<<8) | unsigned(lit) | (useCube && env.Background ? 2u:0u) | (cfg.BSDFOnly ? 4u:0u) | (State->Fractional ? 8u:0u)},
        {std::cos(env.Yaw),std::sin(env.Yaw),env.Gain,float(cfg.RouletteStart)},root.Presentation.Background};
    if (useCube && root.Environment->GeneratedSky)
        root.SolarView(camera.SolarDisk,camera.SolarBeam,camera.AirSource);
    camera.Clear.w=float(image.Lights->RootSize);
    for (auto v : {camera.Origin,camera.Forward,camera.Right,camera.Up})
        for (int i=0;i<4;++i)
            if (!std::isfinite(v[i])) throw std::invalid_argument("Nonfinite path camera");
    if (State->Proof) {
        for (const auto& shell:State->Proof->Shells) {
            const glm::dvec3 center(camera.Origin);
            // One initial medium token serves the entire pupil. Reject ambiguous starts.
            if (cfg.PupilRadius && shell.Box.Meets({center-double(cfg.PupilRadius),center+double(cfg.PupilRadius)},shell.Margin))
                throw std::invalid_argument("Move the pupil outside closed dielectric bounds.");
            if (shell.Contains(center)) image.CameraMedium=shell.Token;
        }
        camera.Origin.w=float(image.CameraMedium);
    }
    if (!Denoiser) {
        struct ReferenceCamera { PathLighting::Camera Base; glm::uvec4 Window; glm::vec4 Lens; };
        static_assert(sizeof(ReferenceCamera)==208 && offsetof(ReferenceCamera,Window)==176 &&
                      offsetof(ReferenceCamera,Lens)==192);
        const ReferenceCamera raw{camera,{full,cfg.TileOrigin},{cfg.PupilRadius,cfg.FocusDistance,0,0}};
        Rays=Upload(owner,sizeof(raw),&raw);
        Hits=image.Sum=Upload(owner,Lanes*sizeof(glm::vec4),nullptr);
        return;
    }
    if (!std::isfinite(glm::determinant(projection)) || !std::isfinite(glm::determinant(cfg.View)) ||
        glm::determinant(projection)==0 || glm::determinant(cfg.View)==0)
        throw std::invalid_argument("Invalid reconstruction camera");
    if (Denoiser->Invalid || Denoiser->InFlight || Denoiser->Completed!=camera.Frame.z ||
        image.Samples>UINT32_MAX/cfg.SamplesPerFrame)
        throw std::invalid_argument("Stale MetalFX path sequence");
    image.ResetHistory=!Previous || relight || Previous->CameraMedium!=image.CameraMedium;
    image.History=Denoiser;
    auto phase=(image.Samples-1)%32+1;
    image.Jitter={TemporalHalton(phase,2)-.5f,TemporalHalton(phase,3)-.5f};
    camera.Frame.z*=cfg.SamplesPerFrame;
    Rays=Upload(owner,sizeof(camera),&camera);
    auto project=[&](const PathSettings& s) {
        auto view=s.View;
        view[3]=glm::dmat4(view)*glm::dvec4(image.Origin,1);
        return s.Projection*view;
    };
    struct Reprojection { glm::mat4 Current, Previous; glm::vec4 Sampling, Flags; };
    static_assert(sizeof(Reprojection)==160 && offsetof(Reprojection,Sampling)==128);
    Reprojection params{project(cfg),project(Previous ? Previous->Settings : cfg),
        {image.Jitter,float(cfg.SamplesPerFrame),cfg.SeparateGuides ? 1.f : 0.f},
        {float(cfg.SpecularDistance),float(Denoiser->StrengthMask),float(image.ResetHistory),0}};
    // Append prior model columns only on moving frames. Both fused and split
    // guides use the same graph-declared range and canonical section order.
    std::vector<glm::vec4> columns(10);
    std::memcpy(columns.data(),&params,sizeof(params));
    if (Previous && root.Instances!=Previous->Revision->Instances) {
        for (const auto& item:Previous->Revision->Instances) {
            auto model=item->Draw.World;
            model[3]=glm::vec4(glm::dvec3(model[3])-image.Origin,1);
            for (size_t i=0;i<item->Draw.Materials.size();++i)
                for (int j=0;j<4;++j) columns.push_back(model[j]);
        }
    }
    metrics.PriorTransformBytes=(columns.size()-10)*sizeof(glm::vec4);
    const size_t bytes=columns.size()*sizeof(glm::vec4);
    Surfaces=Upload(owner,bytes,columns.data());
    if (cfg.SeparateGuides) {
        columns[8].w=2;
        GuideCamera=Upload(owner,bytes,columns.data());
    }
    Inspect=request.Path->Inspect;
}

static void ValidateImage(const RenderRevision& root,const RenderAsset<AcceptedImage>& image,
                          const AcceptedRecord& binding,MaterialTexture role,const std::filesystem::path& path)
{
    if (!image.Value || !image.Handle.Slot || image.Handle.Epoch!=root.SceneIdentity ||
        !image.Handle.Generation || image.Handle.Generation>image.Content || image.Content>binding.Content)
        throw std::invalid_argument("Stale ray image "+path.generic_u8string());
    if (image.Value->Cooked) ValidateCookedMaterialTexture(role,path,*image.Value->Cooked);
}

bool MetalRayWork::Payload::Prepare(MetalRendererAPI& api, MetalDevice& owner, MetalScene& scene, const MetalRayState* previous,
                                    const RayRequest& request, RayMetrics& metrics)
{
    const auto& root = *request.Revision;
    if (request.Domain!=RayDomain::Surface && request.Domain!=RayDomain::InspectGeometry &&
        request.Domain!=RayDomain::GeometryOnly && request.Domain!=RayDomain::Opaque)
        throw std::invalid_argument("Invalid ray visibility domain");
    auto& next = *State;
    next.Scene = root.SceneIdentity;
    next.Assets = root.Assets;
    next.Origin = request.RegionOrigin;
    if (request.Path && root.Environment && previous && previous->Background.lock()==root.Environment) {
        next.Background=root.Environment;
        next.Distribution=previous->Distribution;
        next.Integral=previous->Integral;
    }
    if (previous && (previous->Scene != next.Scene || previous->Assets.lock() != root.Assets)) previous = nullptr;
    if (request.Path && !request.Path->Previous && previous && previous->Lights && previous->Origin==next.Origin &&
        previous->Lights->Mode==request.Path->Settings.Sampler) {
        if (previous->Lights->Matches(root))
            next.Lights=previous->Lights;
    }
    BooleanOnly = std::all_of(request.Rays.begin(),request.Rays.end(),
                              [](const SceneRay& ray){ return ray.Mode==RayMode::Visibility; });
    std::vector<Input> inputs;
    inputs.reserve(request.Rays.size());
    for (const auto& ray : request.Rays) {
        const glm::vec3 origin(ray.Origin-next.Origin);
        const float length = glm::length(ray.Direction);
        if ((ray.Mode!=RayMode::Closest && ray.Mode!=RayMode::Visibility) ||
            !std::isfinite(length) || std::abs(length-1) > 1e-5f || !(ray.Min >= 0 && ray.Min < ray.Max) ||
            !std::isfinite(ray.Max) || !std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z))
            throw std::invalid_argument("Invalid region ray or interval");
        Input input{{origin,ray.Min},{ray.Direction,ray.Max},{ray.Mask,ray.Mode==RayMode::Visibility,0,0}};
        if (request.Domain==RayDomain::Surface || request.Domain==RayDomain::InspectGeometry) {
            if (request.Domain==RayDomain::InspectGeometry && ray.Mode!=RayMode::Closest)
                throw std::invalid_argument("Geometric surface diagnostics cannot answer visibility");
            const auto& f = ray.Footprint;
            if (!std::isfinite(f.FixedLOD) || (f.FixedLOD<0 && (f.FixedLOD!=-1 || !(f.Width>=0 && f.Spread>=0) ||
                !std::isfinite(f.Advanced(ray.Max).Width) || !(f.Width>0 || f.Spread>0))))
                throw std::invalid_argument("Surface query requires a finite cone or explicit LOD");
            if (BooleanOnly) input.Control.y = 2; // No surface export.
            input.Control.x |= ray.CoverageKey<<8;
            input.Control.y |= ray.CoverageKey & 0xff000000u;
            input.Control.z = glm::floatBitsToUint(f.FixedLOD<0 ? f.Width : -1.f);
            input.Control.w = glm::floatBitsToUint(f.FixedLOD<0 ? f.Spread : f.FixedLOD);
        }
        if (Directional[0]) input.Origin.w=CountDirectional ? 1.f : 0.f;
        inputs.push_back(input);
    }
    std::map<uint32_t,const RenderAsset<MeshAsset>*> geometries;
    std::map<uint32_t,const RenderAsset<MaterialDefinition>*> materials;
    for (const auto& entry : root.Geometry) geometries.emplace(entry.second.Handle.Slot,&entry.second);
    for (const auto& entry : root.Materials) materials.emplace(entry.second.Handle.Slot,&entry.second);
    auto accepted = [&](const auto& table, const AcceptedRecord& id, const auto& value) {
        auto record = table.find(id.Slot);
        return record!=table.end() && id.Slot && id.Generation && id.Generation<=id.Content && id.Content<=root.Serial &&
            record->second->Handle.Epoch==root.SceneIdentity && record->second->Handle.Generation==id.Generation &&
            record->second->Content==id.Content && record->second->Value==value;
    };
    next.Paired=request.Path && request.Path->Settings.ParallelSheets;
    Ref<MetalPreparation> transaction;
    if (request.Path && request.Path->Preparation && request.Path->Interactive && !request.Path->Previous) {
        auto& backend=request.Path->Preparation->Backend;
        transaction=std::dynamic_pointer_cast<MetalPreparation>(backend);
        if (!transaction) backend=transaction=CreateRef<MetalPreparation>();
        if (transaction->Seal.lock()!=request.Revision) {
            transaction->Seal=request.Revision;
            transaction->Cursor=transaction->GeometryCursor=0;
        }
    }
    if (transaction && transaction->Placement.valid()) {
        if (transaction->Busy()) return false;
        transaction->Proof=transaction->Placement.get();
    }
    auto proof=transaction ? transaction->Proof : nullptr;
    if (!proof && previous) proof=previous->Proof;
    PathLighting::DielectricMaps proven;
    std::vector<uint32_t> sides;
    const auto before = owner.GraphStats().GeometryBytes;
    for (const auto& item : root.Instances) {
        if (!item) throw std::invalid_argument("Missing ray instance");
        const auto& draw = item->Draw;
        const auto& topology = draw.Topology;
        if (!draw.Geometry || bool(draw.Posed)!=bool(draw.Geometry->Geometry.Skeleton) ||
            (draw.Posed && (draw.Posed->Envelope->Source!=&draw.Geometry->Geometry ||
                            draw.Posed->Envelope->Rig!=draw.Geometry->Geometry.Skeleton)) ||
            draw.Instance.Epoch != next.Scene || root.Resolve(draw.Instance) != item.get() ||
            draw.InstanceContent != item->Content || !accepted(geometries,topology,draw.Geometry))
            throw std::invalid_argument("Expected accepted geometry and a matching skeletal pose");
        const auto& geometry = draw.Geometry->Geometry;
        if (geometry.Primitives.size() != draw.Materials.size() || draw.Bindings.size() != draw.Materials.size() ||
            sides.size()+draw.Materials.size() > UINT32_MAX)
            throw std::invalid_argument("Invalid ray section correspondence");
        const bool placed=request.Domain==RayDomain::Surface && !draw.Geometry->Definition.StampGroups.empty();
        next.Fractional |= placed;
        for (size_t section=0; section<draw.Materials.size(); ++section) {
            const auto& mat = draw.Materials[section];
            if (!mat || !accepted(materials,draw.Bindings[section],mat))
                throw std::invalid_argument("Stale ray material binding");
            if (draw.Posed && (request.Path || request.Domain==RayDomain::Surface)) {
                const char* reason=placed ? "ordered stamps" :
                    OpticalIntentFor(*mat)!=OpticalIntent::Surface ? "optical boundaries" :
                    mat->EmissiveStrength>0 && mat->Emissive!=glm::vec3(0) ? "emission" : nullptr;
                if (reason) throw std::invalid_argument("Entity "+std::to_string(draw.Identity)+
                    ", section "+std::to_string(section)+", material "+mat->Name+
                    ": deforming meshes do not support "+reason+". Use a rigid mesh or disable this material feature.");
            }
            if (request.Path) {
                next.Optical |= mat->TransmissionFactor>0;
                // A new texture snapshot can invalidate a proof even with
                // identical geometry. ProvenDielectric checks image identity.
                const bool dielectric=PathLighting::ProvenDielectric(*mat,root,proven,
                    proof ? &proof->ProvenMaps : nullptr);
                if (auto reason=PathLighting::Unsupported(*mat,next.Paired,dielectric))
                    throw std::invalid_argument("Entity "+std::to_string(draw.Identity)+", section "+
                        std::to_string(section)+", material "+mat->Name+" (slot "+
                        std::to_string(draw.Bindings[section].Slot)+"): disable "+reason+" for path tracing");
            }
            const bool diagnostic = request.Domain==RayDomain::GeometryOnly || request.Domain==RayDomain::InspectGeometry;
            if (!diagnostic && !request.Path && UnsupportedVisibility(*mat))
                throw std::invalid_argument("Unsupported transmissive, dispersive or volumetric visibility at material slot " +
                                            std::to_string(draw.Bindings[section].Slot));
            if (request.Domain==RayDomain::Opaque && mat->Alpha!=MaterialAlpha::Opaque)
                throw std::invalid_argument("Alpha coverage requires surface visibility");
            next.Fractional |= request.Domain==RayDomain::Surface && mat->Alpha==MaterialAlpha::Blend;
            sides.push_back(diagnostic || mat->DoubleSided || (request.Path && mat->ThicknessFactor>0));
        }
    }
    if (next.Fractional || next.Optical) {
        auto checked=previous && previous->Proof==proof ? &previous->Checked : nullptr;
        if (proof && !proof->Matches(root,next.Origin,next.Paired,checked)) proof.reset();
        if (sides.size()>16777216) throw std::invalid_argument("Too many section tokens");
        if (!proof || proof->Fractional!=next.Fractional || proof->Optical!=next.Optical) {
            auto start=Clock::now();
            proof=CreateRef<MetalPlacementProof>();
            proof->Scene=next.Scene;
            proof->Assets=root.Assets;
            proof->Origin=next.Origin;
            proof->Paired=next.Paired;
            proof->Fractional=next.Fractional;
            proof->Optical=next.Optical;
            proof->Instances.assign(root.Instances.begin(),root.Instances.end());
            for (const auto& item:root.Instances)
                proof->Sections.push_back(MetalPlacementProof::Boundary(item->Draw) ? 0 : item->Draw.Materials.size());
            proof->ProvenMaps=std::move(proven);
            auto validate=[proof,seal=request.Revision,start,stop=request.Cancel]() mutable {
                if (proof->Fractional) proof->Stamps=ValidateCoverageGeometry(*seal,proof->Origin,&proof->Layers);
                auto coverage=US(start);
                start=Clock::now();
                if (proof->Optical && !(stop && *stop))
                    proof->Shells=ValidateOptics(*seal,proof->Origin,proof->Paired,&proof->Interfaces);
                if (std::getenv("HAZEL_PATH_TRACE"))
                    std::printf("PATH proof coverage_us=%.1f optics_us=%.1f stamps=%zu shells=%zu\n",
                                coverage,US(start),proof->Stamps.size(),proof->Shells.size());
                return proof;
            };
            if (transaction && request.Path->Settings.FullExtent.x) {
                transaction->Placement=std::async(std::launch::async,std::move(validate));
                return false;
            }
            validate();
        }
        next.Proof=proof;
        next.Checked.assign(root.Instances.begin(),root.Instances.end());
    }
    // Incremental image realization before native AS reservation. This is
    // only a readiness pass. Admit still validates every final descriptor,
    // retained image version, mip requirement and binding on submission.
    if (transaction) {
        transaction->Proof=next.Proof;
        // Geometry prepares each cold stream and its palette. Yield after a
        // cache miss, before reserving any AS. The final pass still verifies keys.
        if (request.Path->Settings.FullExtent.x) {
            while (transaction->GeometryCursor<root.Instances.size()) {
                const auto& draw=root.Instances[transaction->GeometryCursor++]->Draw;
                scene.Geometry(draw.Geometry,draw.Posed);
                if (owner.GraphStats().GeometryBytes!=before) return false;
            }
        }
        size_t cursor=0;
        for (const auto& item:root.Instances) {
            const auto& draw=item->Draw;
            for (size_t i=0;i<draw.Materials.size();++i) {
                for (unsigned role=0;role<MaterialTextureCount;++role) {
                    const auto& map=draw.Materials[i]->Textures[role];
                    if (map.Image.empty() || cursor++<transaction->Cursor) continue;
                    const auto found=root.Images.find(map.Image);
                    if (found==root.Images.end()) throw std::invalid_argument("Missing ray image "+map.Image.generic_u8string());
                    const auto& image=found->second;
                    ValidateImage(root,image,draw.Bindings[i],MaterialTexture(role),map.Image);
                    const auto created=owner.Registry().Stats().Images;
                    api.ResolveImage(image.Value,MaterialTextureSpecification(MaterialTexture(role),map));
                    transaction->Cursor=cursor;
                    if (owner.Registry().Stats().Images!=created) return false;
                }
            }
        }
    }
    uint32_t row=0;
    for (const auto& item:root.Instances) {
        const auto& draw=item->Draw;
        const auto& topology=draw.Topology;
        const auto& geometry=draw.Geometry->Geometry;
        Instance instance{};
        instance.userID=row;
        row+=uint32_t(draw.Materials.size());
        const auto [vertices,indices] = scene.Geometry(draw.Geometry,draw.Posed);
        GeometryKey key{topology.Slot,topology.Generation,topology.Content,draw.Geometry->Generation,
                        vertices->Version,indices->Version};
        auto& child = next.Children[key];
        if (!child) {
            if (previous) {
                auto found = previous->Children.find(key);
                if (found != previous->Children.end()) child = found->second;
            }
            if (!child) {
                auto triangles=Triangles(geometry,vertices,indices);
                if (draw.Posed) triangles->setUsage(MTL::AccelerationStructureUsageRefit);
                child = Reserve(owner,triangles.get());
                if (draw.Posed && previous) {
                    auto match=previous->Animated.find(draw.Instance.Slot);
                    if (match!=previous->Animated.end()) {
                        const auto& prior=match->second;
                        const auto& box=draw.Posed->Bounds;
                        const float radius=glm::length(prior.Bounds.Max-prior.Bounds.Min)*.5f;
                        const auto change=std::max(glm::distance(box.Min,prior.Bounds.Min),
                                                   glm::distance(box.Max,prior.Bounds.Max));
                        if (prior.Actor==draw.Instance && prior.Cut==draw.PoseDiscontinuity &&
                            prior.Content==topology.Content && prior.Child->Indices==indices &&
                            // Guard against accumulated hierarchy degradation
                            // even if the whole-mesh envelope barely moves.
                            prior.Child->Refits<32 && change<radius) {
                            auto& build=Builds.back();
                            build.Source=prior.Child;
                            build.Scratch=std::max<uint64_t>(256,owner.NativeDevice()->
                                accelerationStructureSizes(triangles.get()).refitScratchBufferSize);
                            child->Refits=prior.Child->Refits+1;
                            ++metrics.RefitPrimitives;
                        }
                    }
                }
                child->Vertices = vertices;
                child->Indices = indices;
                ++metrics.BuiltPrimitives;
            }
            metrics.PrimitiveBytes += child->Storage->Bytes;
            metrics.GeometryBytes += vertices->Bytes+indices->Bytes;
        }
        if (draw.Posed)
            next.Animated.emplace(draw.Instance.Slot,MetalRayState::Deformation{draw.Instance,draw.PoseDiscontinuity,
                                  topology.Content,child,draw.Posed->Bounds});
        metrics.Triangles += geometry.Indices.size()/3;
        instance.accelerationStructureID = child->Storage->Native->gpuResourceID();
        instance.mask = request.InstanceMasks.empty() ? 255 : request.InstanceMasks.at(next.Handles.size());
        // Metal tests the inverse-transformed ray in object space. Keep the
        // authored front under reflection, as raster does by flipping winding.
        instance.options = MTL::AccelerationStructureInstanceOptionNone;
        for (int c=0; c<4; ++c) {
            auto v = glm::vec3(draw.World[c]);
            if (c==3) v = glm::vec3(glm::dvec3(v)-next.Origin);
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
                throw std::invalid_argument("Instance outside region precision range");
            instance.transformationMatrix[c] = {v.x,v.y,v.z};
        }
        next.Descriptors.push_back(instance);
        next.Handles.push_back(draw.Instance);
    }
    metrics.UploadedBytes = owner.GraphStats().GeometryBytes-before;
    metrics.Instances = next.Handles.size();
    metrics.Primitives = next.Children.size();
    const size_t bytes = next.Descriptors.size()*sizeof(Instance);
    if (previous && !metrics.BuiltPrimitives && next.Origin == previous->Origin && next.Handles == previous->Handles &&
        !std::memcmp(previous->Descriptors.data(),next.Descriptors.data(),bytes)) {
        next.Top=previous->Top;
        next.Refits=previous->Refits;
    }
    else {
        Instances = Upload(owner,bytes,next.Descriptors.data(),false,Pool::InstanceRows);
        auto descriptor = New<MTL4::InstanceAccelerationStructureDescriptor>();
        descriptor->setInstanceCount(next.Handles.size());
        descriptor->setInstanceDescriptorType(MTL::AccelerationStructureInstanceDescriptorTypeIndirect);
        descriptor->setInstanceDescriptorStride(sizeof(Instance));
        descriptor->setInstanceDescriptorBuffer(RangeOf(Instances));
        metrics.DescriptorUpload=bytes;
        descriptor->setUsage(MTL::AccelerationStructureUsageRefit);
        // Bound tree degradation. Only the transform may change. The immutable
        // source can still be in use by another view or a pending reader.
        if (previous && previous->Refits<32 && !metrics.BuiltPrimitives && next.Origin==previous->Origin &&
            next.Handles==previous->Handles && std::equal(next.Descriptors.begin(),next.Descriptors.end(),
                previous->Descriptors.begin(),[](const Instance& a,const Instance& b) {
                    return a.accelerationStructureID._impl==b.accelerationStructureID._impl &&
                        a.mask==b.mask && a.userID==b.userID && a.options==b.options;
                })) {
            Refit=previous->Top;
            next.Refits=previous->Refits+1;
            metrics.RefitInstances=1;
        }
        next.Top = Reserve(owner,descriptor.get());
        // Some devices report zero scratch for refit. Keep a valid graph range.
        if (Refit) Builds.back().Scratch=std::max<uint64_t>(256,owner.NativeDevice()->accelerationStructureSizes(descriptor.get()).refitScratchBufferSize);
        metrics.BuiltInstances = 1;
    }
    metrics.InstanceBytes = next.Top->Storage->Bytes;
    if (!Builds.empty()) {
        uint64_t size = 0;
        for (const auto& b : Builds) size = std::max(size,b.Scratch);
        Scratch = Upload(owner,size,nullptr,true,Pool::BuildScratch);
        metrics.ScratchBytes = Scratch->Bytes;
    }
    if (request.Path) PreparePaths(owner,request,metrics);
    else {
        Lanes=Directional[0] ? Directional[0]->width()*Directional[0]->height() : inputs.size();
        if (Mirror) {
            if (next.Fractional || sides.size()>16777215 || root.RectLights.size()>1 ||
                !root.LocalLights.empty()) throw std::invalid_argument("Unsupported mirror population");
            // Preserve the direction, range, scene error and diagnostics flag
            // of the original visibility request. Extend its read-only data.
            inputs[0].Control={uint32_t(Shadow),uint32_t(root.RectLights.size()),0,uint32_t(sides.size())};
            inputs.push_back(MirrorView);
            inputs.push_back(MirrorProjection);
            for (const auto& light:root.RectLights)
                inputs.push_back({glm::vec4(light.Position,light.Area),
                                  glm::vec4(light.Normal,light.CastShadows ? 1.f : 0.f),
                                  glm::floatBitsToUint(glm::vec4(light.Radiance,0))});
        }
        if (State->Sun) {
            // Soft variants always cast. The nonzero flag also carries the full angle.
            inputs[0].Control.x=glm::floatBitsToUint(State->Sun->DiameterDegrees);
            inputs[0].Control.z=SolarCode;
        }
        Rays = Upload(owner,inputs.size()*sizeof(Input),inputs.data(),false,Pool::Query);
        const std::array<uint32_t,8> zero{};
        Hits = Upload(owner,request.Rays.size()*sizeof(RayHit),Directional[0] ? zero.data() : nullptr,false,Pool::Results);
    }
    if (next.Proof && !next.Proof->Stamps.empty()) {
        if (sides.size()==1) sides.push_back(0); // 0/1 are ordinary side flags
        for (const auto& [index,groups]:next.Proof->Stamps) {
            if (groups.size()>UINT32_MAX-sides.size()) throw std::invalid_argument("Stamp table overflow");
            sides[next.Descriptors.at(index).userID]=uint32_t(sides.size());
            sides.insert(sides.end(),groups.begin(),groups.end());
        }
    }
    Sides = Upload(owner,sides.size()*sizeof(uint32_t),sides.data(),false,Pool::Sidedness);
    if (request.MeasureCompaction) Sizes = Upload(owner,next.Children.size()*8,nullptr);
    metrics.LiveStructures = owner.Registry().Device()->StructureBytes;
    return true;
}

bool MetalRayWork::Payload::Admit(MetalRendererAPI& api, MetalScene& scene, const RayRequest& request,
                                  RayMetrics& metrics)
{
    using namespace Renderer3DUniforms;
    auto& owner = *api.Device();
    auto* device = owner.NativeDevice();
    if (device->argumentBuffersSupport()!=MTL::ArgumentBuffersTier2 ||
        device->maxArgumentBufferSamplerCount()<SamplerCount)
        throw std::runtime_error("Ray surface tables require Tier 2 and 16 argument samplers, available " +
                                 std::to_string(device->maxArgumentBufferSamplerCount()));
    const auto& root = *request.Revision;
    std::vector<Section> rows;
    std::vector<uint64_t> streams;
    std::map<uint64_t,uint32_t> geometry;
    auto check = [](size_t count, size_t available, const std::string& kind) {
        if (count>available) throw std::invalid_argument("Ray table overflow: "+kind+" requires "+
            std::to_string(count)+", available "+std::to_string(available));
    };
    check(State->Children.size(),MaxReach,"geometry pairs");
    for (const auto& entry : State->Children) {
        const auto& child = entry.second;
        check(child->Vertices->Bytes,UINT32_MAX,"vertex byte offsets");
        check(child->Indices->Bytes,UINT32_MAX,"index byte offsets");
        geometry.emplace(child->Storage->Native->gpuResourceID()._impl,uint32_t(streams.size()/2));
        streams.push_back(child->Vertices->Address());
        streams.push_back(child->Indices->Address());
    }
    const auto uploaded = owner.Registry().Stats().Uploaded;
    const auto records = owner.GraphStats().RecordBytes;
    std::map<uint64_t,uint32_t> materials, images, priorStreams;
    std::map<uint32_t,uint32_t> samplers;
    for (size_t instance=0; instance<root.Instances.size(); ++instance) {
        const auto& draw = root.Instances[instance]->Draw;
        const auto& placement = State->Descriptors.at(instance);
        const auto stream = geometry.at(placement.accelerationStructureID._impl);
        if (placement.userID!=rows.size()) throw std::logic_error("Inconsistent native ray correspondence");
        for (size_t i=0; i<draw.Materials.size(); ++i) {
            const auto& material = *draw.Materials[i];
            const auto& part = draw.Geometry->Geometry.Primitives.at(i);
            const auto& binding = draw.Bindings.at(i);
            ValidateMaterialCoordinates(material,part);
            const bool blend = material.Alpha==MaterialAlpha::Blend;
            const bool unsupported = UnsupportedVisibility(material);
            metrics.Unsupported += unsupported;
            const auto slice = scene.Material(draw,i,&root,MaterialFactors(material,part.Attributes,blend));
            const auto& packed = *static_cast<const SceneMaterial*>(slice->Data());
            auto [record,added] = materials.emplace(slice->Version,uint32_t(Records.size()));
            if (added) Records.push_back(slice);
            check(Records.size(),MaxReach,"material records");
            Section row{};
            row.Model = draw.World;
            row.Model[3] = glm::vec4(glm::dvec3(draw.World[3])-State->Origin,1);
            row.Normal = draw.Normal;
            const bool masked = request.Domain==RayDomain::Surface && material.Alpha==MaterialAlpha::Mask;
            const bool fractional = request.Domain==RayDomain::Surface && blend;
            row.Source = {stream,record->second,part.FirstIndex,(draw.Handedness<0 ? 1u : 0u) |
                          (masked ? 2u : 0u) | (fractional ? 4u : 0u) |
                          (material.TransmissionFactor ? (material.ThicknessFactor ? 16u : State->Paired ? 32u : 8u) : 0u)};
            if (metrics.PriorTransformBytes) {
                const auto& prior=Previous->Revision->Instances[instance]->Draw;
                if (prior.World!=draw.World || prior.Posed!=draw.Posed) row.Source.w|=128u;
                if (prior.Posed!=draw.Posed) {
                    auto slice=scene.Geometry(prior.Geometry,prior.Posed).first;
                    if (!slice->Skin || !slice->Skin->Ready)
                        throw std::logic_error("Prior view has no committed deformation");
                    auto [slot,inserted]=priorStreams.emplace(slice->Version,uint32_t(PriorVertices.size()));
                    if (inserted) {
                        PriorVertices.push_back(slice);
                        metrics.PriorVertexBytes+=slice->Bytes;
                        check(PriorVertices.size(),MaxReach,"previous pose streams");
                    }
                    row.Source.w|=(slot->second+1)<<8;
                }
            }
            row.Identity = {uint32_t(part.Slot),uint32_t(part.Slot>>32),binding.Slot,uint32_t(unsupported)};
            if (Mirror) {
                if (part.IndexCount/3>16777215) throw std::invalid_argument("Mirror primitive token overflow");
                row.Identity.w=uint32_t(part.IndexCount/3);
                if (draw.RectPanel) row.Source.w|=256u;
            }
            if (request.Path && material.ThicknessFactor>0) {
                row.Identity.w=part.IndexCount/3;
                if (State->Proof) for (const auto& shell:State->Proof->Shells)
                    if (shell.Token==rows.size()+1 && !shell.Convex()) row.Source.w|=64u;
            }
            row.Slots.fill(UINT32_MAX);
            static_assert(MaterialTextureCount==19);
            if (CandidateImage) row.Slots[19]=CandidateImage->Lights->First.at(rows.size());
            for (unsigned role=0; role<MaterialTextureCount; ++role) {
                const auto& map = material.Textures[role];
                if (map.Image.empty()) continue;
                const auto label = map.Image.generic_u8string()+" ("+MaterialTextureName(MaterialTexture(role))+")";
                const auto found = root.Images.find(map.Image);
                if (found==root.Images.end()) throw std::invalid_argument("Missing ray image "+label);
                const auto& image = found->second;
                ValidateImage(root,image,binding,MaterialTexture(role),map.Image);
                if (image.Handle.Slot!=uint32_t(packed.Roles[role].x))
                    throw std::invalid_argument("Stale ray image "+label);
                const auto spec = MaterialTextureSpecification(MaterialTexture(role),map);
                const auto created=owner.Registry().Stats().Images;
                const auto version = api.ResolveImage(image.Value,spec);
                // A cache miss may decode a whole image. Yield after one
                // immutable publication, before any GPU submission. Retrying
                // the sealed revision reuses it and still declares its mips.
                if (request.Path && request.Path->Interactive && owner.Registry().Stats().Images!=created)
                    return false;
                if (!version || !version->Sampler || !version->Texture || !version->Image ||
                    version->Image->Native.Texture.get()!=version->Texture.get())
                    throw std::invalid_argument("Incomplete ray binding "+label);
                owner.Registry().Validate(version->Image,Identity<Kind::Image>{image.Value->Scope,image.Value->Slot,1},
                                          image.Value->Version);
                const auto* texture = version->Texture.get();
                size_t required = 1;
                if (spec.GenerateMips)
                    for (size_t n=std::max(texture->width(),texture->height()); n>1; n/=2) ++required;
                if (texture->mipmapLevelCount()<required)
                    throw std::invalid_argument("Incomplete ray mip chain "+label);
                auto [x,newImage] = images.emplace(version->Image->Physical,uint32_t(Images.size()));
                if (newImage) {
                    Images.push_back(version);
                    metrics.ImageBytes += version->Image->Bytes;
                }
                auto [y,newSampler] = samplers.emplace(packed.Roles[role].y,uint32_t(Samplers.size()));
                if (newSampler) Samplers.push_back(version);
                check(Images.size(),MaxReach,"images at "+label);
                check(Samplers.size(),SamplerCount,"samplers at "+label);
                row.Slots[role] = x->second | (y->second<<16);
            }
            rows.push_back(row);
        }
    }
    metrics.ImageUploads = owner.Registry().Stats().Uploaded-uploaded;
    if (CandidateImage) {
        const auto& cfg=CandidateImage->Settings;
        if (Denoiser) {
            Fence=NS::TransferPtr(owner.NativeDevice()->newFence());
            if (!Fence) throw std::runtime_error("Cannot allocate MetalFX path fence");
            for (size_t i=0;i<Planes.size();++i) {
                if (i==size_t(PathPlane::Auxiliary) && !cfg.SpecularDistance && !Denoiser->StrengthMask) continue;
                bool output=i==MetalPathDenoiser::Output;
                auto extent=output ? cfg.Output : cfg.Extent;
                auto format=MetalPathDenoiser::Formats[i];
                if (output) {
                    auto texture=MetalTexture2D::PathMean(api.Device(),extent,format,Denoiser->Usage[i]);
                    Planes[i]=texture->Snapshot()->Image;
                    CandidateImage->Mean=std::move(texture);
                } else Planes[i]=MetalTexture2D::PathStorage(owner,extent,format,Denoiser->Usage[i]);
                if (!Inspect) continue;
                auto& copy=Captures[i];
                copy.Channels=format==MTL::PixelFormatRG16Float ? 2 :
                    format==MTL::PixelFormatR32Float || format==MTL::PixelFormatR16Float ? 1 : 4;
                copy.Half=format!=MTL::PixelFormatR32Float && format!=MTL::PixelFormatRGBA32Float;
                copy.Row=(extent.x*copy.Channels*(copy.Half ? 2 : 4)+255)&~size_t(255);
                copy.Buffer=Upload(owner,copy.Row*extent.y,nullptr);
            }
            Mean=Planes.back();
        } else {
            auto mean=MetalTexture2D::PathMean(api.Device(),cfg.Extent);
            Mean=mean->Snapshot()->Image;
            metrics.SumBytes=CandidateImage->Sum->Bytes;
            metrics.MeanBytes=Mean->Bytes;
            CandidateImage->Mean=std::move(mean);
        }
        uint32_t zero=0;
        Failure=Upload(owner,sizeof(zero),&zero);
    }
    metrics.MaterialUploads = owner.GraphStats().RecordBytes-records;
    metrics.MaterialBytes = Records.size()*sizeof(SceneMaterial);
    metrics.Materials = Records.size();
    metrics.Sections = rows.size();
    metrics.Images = Images.size();
    metrics.Samplers = Samplers.size();
    const size_t capacity = !Directional[0] && !request.Path && std::max({geometry.size(),Records.size(),Images.size()})<=32 ? 32 : MaxReach;
    metrics.Capacity = capacity;
    // Matches the reflected parameter block. Replicate valid descriptors in
    // tails. A completely map-free revision has no reachable texture reads.
    const auto recordOffset=(Denoiser ? 4 : 3)*capacity+SamplerCount;
    std::vector<uint64_t> table(recordOffset+capacity,0);
    for (size_t i=0; i<capacity; ++i) {
        if (!Images.empty()) table[i] = Images[i%Images.size()]->Texture->gpuResourceID()._impl;
        table[capacity+SamplerCount+2*i] = streams[2*(i%geometry.size())];
        table[capacity+SamplerCount+2*i+1] = streams[2*(i%geometry.size())+1];
        if (Denoiser) table[3*capacity+SamplerCount+i]=PriorVertices.empty() ? streams[0] :
            PriorVertices[i%PriorVertices.size()]->Address();
        table[recordOffset+i] = Records[i%Records.size()]->Address();
    }
    for (size_t i=0; i<SamplerCount && !Samplers.empty(); ++i)
        table[capacity+i] = Samplers[i%Samplers.size()]->Sampler->gpuResourceID()._impl;
    metrics.TableBytes = table.size()*8;
    metrics.SectionBytes = rows.size()*sizeof(Section);
    Descriptors = Upload(owner,metrics.TableBytes,table.data(),false,Pool::MaterialTable);
    Sections = Upload(owner,metrics.SectionBytes,rows.data(),false,Pool::SurfaceRows);
    if (Directional[0]) {
        const std::array<uint32_t,8> zero{};
        if (!State->Sun) Surfaces=Upload(owner,sizeof(zero),zero.data(),false,Pool::Counters);
    } else if (!CandidateImage) Surfaces = Upload(owner,(BooleanOnly ? 1 : request.Rays.size())*sizeof(RaySurface),nullptr);
    return true;
}

void MetalRayWork::Payload::Compile(MetalDevice& owner, uint64_t submitted, RayMetrics& metrics)
{
    const auto start = Clock::now();
    Graph graph;
    std::map<uint64_t,Index> ids;
    auto buffer = [&](const Storage& storage, Origin ready = Origin::Host) {
        auto [it,added] = ids.emplace(storage->Physical,Index(graph.Resources.size()));
        if (added) graph.Resources.push_back({storage,ready,storage->Native->length()});
        return it->second;
    };
    auto structure = [&](const Structure& item, Aspect plane, std::vector<Index> refs) {
        const auto id = Index(graph.Resources.size());
        graph.Resources.push_back({item.Storage,item.Ready ? Origin::Queue : Origin::Produced,1,0,1,1,plane,item.Ready,0,std::move(refs)});
        if (plane == Aspect::PrimitiveAS)
            graph.Resources.back().GeometryRanges = {{item.Vertices->Offset,item.Vertices->Bytes},
                                                     {item.Indices->Offset,item.Indices->Bytes}};
        ids.emplace(item.Storage->Physical,id);
        return id;
    };
    std::vector<Index> children;
    std::vector<Use> closure;
    for (const auto& entry : State->Children) {
        const auto& child = *entry.second;
        auto v = buffer(child.Vertices->Storage), i = buffer(child.Indices->Storage);
        Skin.Declare(graph,v,child.Vertices);
        auto id = structure(child,Aspect::PrimitiveAS,{v,i});
        children.push_back(id);
        closure.push_back({id,{0,1,0,1,Aspect::PrimitiveAS},Access::Read,Stage::Acceleration,Usage::Acceleration});
        for (const auto& slice : {child.Vertices,child.Indices})
            closure.push_back({ids.at(slice->Storage->Physical),{slice->Offset,slice->Bytes},Access::Read,
                               Stage::Acceleration,Usage::BuildInput});
    }
    for (const auto& output:Skin.Writes) metrics.DeformedBytes+=output->Bytes;
    const auto top = structure(*State->Top,Aspect::InstanceAS,std::move(children));
    for (const auto& build : Builds) {
        const bool instance = build.Target == State->Top;
        Pass pass{instance ? "instance AS" : "primitive AS",Operation::Build,{}};
        if (instance) {
            pass.Uses = closure;
            if (Refit) {
                pass.Op=Operation::Refit;
                auto src=structure(*Refit,Aspect::InstanceAS,graph.Resources[top].References);
                pass.Uses.push_back({src,{0,1,0,1,Aspect::InstanceAS},Access::Read,Stage::Acceleration,Usage::Acceleration});
            }
            pass.Uses.push_back({buffer(Instances),{0,Instances->Native->length()},Access::Read,Stage::Acceleration,Usage::InstanceDescriptors});
        } else {
            if (build.Source) {
                pass.Op=Operation::Refit;
                const auto& prior=*build.Source;
                auto vertex=buffer(prior.Vertices->Storage);
                Skin.Declare(graph,vertex,prior.Vertices);
                if (!prior.Ready || !prior.Vertices->Skin->Ready || prior.Indices!=build.Target->Indices)
                    throw std::logic_error("Invalid prior BLAS or topology");
                auto found=ids.find(prior.Storage->Physical);
                auto src=found!=ids.end() ? found->second :
                    structure(prior,Aspect::PrimitiveAS,{vertex,buffer(prior.Indices->Storage)});
                pass.Uses.push_back({src,{0,1,0,1,Aspect::PrimitiveAS},Access::Read,Stage::Acceleration,Usage::Acceleration});
                pass.Uses.push_back({vertex,{prior.Vertices->Offset,prior.Vertices->Bytes},Access::Read,
                                      Stage::Acceleration,Usage::BuildInput});
            }
            for (const auto& slice : {build.Target->Vertices,build.Target->Indices})
                pass.Uses.push_back({ids.at(slice->Storage->Physical),{slice->Offset,slice->Bytes},Access::Read,
                                     Stage::Acceleration,Usage::BuildInput});
        }
        pass.Uses.push_back({buffer(Scratch,Origin::Produced),{0,Scratch->Native->length()},Access::Write,Stage::Acceleration,Usage::Scratch});
        pass.Uses.push_back({ids.at(build.Target->Storage->Physical),{0,1,0,1,instance ? Aspect::InstanceAS : Aspect::PrimitiveAS},
                             Access::Write,Stage::Acceleration,Usage::Acceleration});
        graph.Passes.push_back(std::move(pass));
    }
    if (Sizes) {
        Pass properties{"static compacted sizes",Operation::ASProperties,closure};
        const auto id = buffer(Sizes,Origin::Produced);
        const Range range{0,Sizes->Native->length()};
        properties.Uses.push_back({id,range,Access::Write,Stage::Acceleration,Usage::CompactedSize});
        graph.Passes.push_back(std::move(properties));
        graph.Outputs.push_back({id,range});
    }
    Pass trace{CandidateImage ? "progressive transport" : "inline scene query",Operation::Trace,std::move(closure)};
    for (auto& use : trace.Uses) {
        use.Pipeline = Stage::Compute;
        if (use.Intent == Usage::BuildInput) use.Intent = Usage::Storage;
    }
    trace.Uses.push_back({top,{0,1,0,1,Aspect::InstanceAS},Access::Read,Stage::Compute,Usage::Acceleration});
    for (const auto& prior:PriorVertices) {
        auto vertex=buffer(prior->Storage);
        Skin.Declare(graph,vertex,prior);
        trace.Uses.push_back({vertex,{prior->Offset,prior->Bytes},Access::Read,Stage::Compute,Usage::Storage});
    }
    for (const auto& read : {Rays,Sides})
        trace.Uses.push_back({buffer(read),{0,read->Native->length()},Access::Read,Stage::Compute,Usage::Storage});
    if (Sections) {
        std::vector<Index> references;
        for (const auto& use : trace.Uses)
            if (use.Intent==Usage::Storage) references.push_back(use.ResourceIndex);
        for (const auto& record : Records) {
            const auto id = buffer(record->Storage);
            trace.Uses.push_back({id,{record->Offset,record->Bytes},Access::Read,Stage::Compute,Usage::Storage});
            references.push_back(id);
        }
        Pass generate{"ray material mips",Operation::Transfer,{}};
        for (const auto& binding : Images) {
            references.push_back(Index(graph.Resources.size()));
            if (binding->DeclareImage(graph,generate,trace,Stage::Compute)) Generate.push_back(binding->Image);
        }
        metrics.MipWrites = Generate.size();
        if (!Generate.empty()) graph.Passes.push_back(std::move(generate));
        std::set<const void*> seen;
        for (const auto& binding : Samplers) {
            auto* state = binding->Sampler.get();
            if (!seen.insert(state).second) continue;
            references.push_back(Index(graph.Resources.size()));
            MetalTextureVersion::DeclareSampler(graph,trace,Stage::Compute,state,owner);
        }
        const auto table = buffer(Descriptors);
        graph.Resources.at(table).References = std::move(references);
        for (const auto& read : {Sections,Descriptors})
            trace.Uses.push_back({buffer(read),{0,read->Native->length()},Access::Read,Stage::Compute,Usage::Storage});
        if (CandidateImage) {
            for (const auto& read : {Surfaces,CandidateImage->Lights->Buffer,CandidateImage->Sky}) {
                const bool prior=!Denoiser && read==Surfaces && Previous;
                auto id=buffer(read,prior ? Origin::Queue : Origin::Host);
                if (prior) graph.Resources[id].Producer=Previous->Ready;
                trace.Uses.push_back({id,{0,read->Native->length()},Access::Read,Stage::Compute,Usage::Storage});
            }
        } else {
            const auto id = buffer(Surfaces,Directional[0] ? Origin::Host : Origin::Produced);
            const Range range{0,State->Sun ? 32u : Surfaces->Native->length()};
            if (State->Sun) {
                graph.Resources[id].Initialized=32;
                trace.Uses.push_back({id,{32,Lanes*4},Access::Write,Stage::Compute,Usage::Storage});
            }
            trace.Uses.push_back({id,range,Directional[0] ? Access::ReadWrite : Access::Write,Stage::Compute,Usage::Storage});
            if (CountDirectional) graph.Outputs.push_back({id,range});
            if (!BooleanOnly) graph.Outputs.push_back({id,range});
        }
    }
    Pass guides;
    if (GuideCamera) {
        guides=trace;
        guides.Name="separate path guides";
        for (auto& use : guides.Uses)
            if (use.ResourceIndex==buffer(Surfaces)) use.ResourceIndex=buffer(GuideCamera);
    }
    if (CandidateImage) {
        const auto status=buffer(Failure);
        trace.Uses.push_back({status,{0,4},Access::ReadWrite,Stage::Compute,Usage::Storage});
        // Both dispatches may atomically report a primary medium failure.
        // Only transport writes radiance, including on the error path.
        if (GuideCamera) guides.Uses.push_back(trace.Uses.back());
        graph.Outputs.push_back({status,{0,4}});
    }
    const Range region{0,1,0,1,Aspect::Color};
    auto image=[&](const MetalImageLease& lease) {
        const auto id=Index(graph.Resources.size());
        const auto format=Index(lease->Native.Texture->pixelFormat());
        graph.Resources.push_back({lease,Origin::Produced,1,format,1,1,Aspect::Color});
        return Use{id,region,Access::Write,Stage::Compute,Usage::Storage,format};
    };
    if (Denoiser) {
        trace.Name=GuideCamera ? "fresh transport" : "fresh transport and guides";
        Pass reconstruct{"MetalFX denoised scaler",Operation::External,{}};
        Pass capture{"path plane inspection",Operation::Readback,{}};
        for (size_t i=0;i<Planes.size();++i) {
            if (!Planes[i]) continue;
            auto use=image(Planes[i]);
            if (i!=MetalPathDenoiser::Output) {
                (i && GuideCamera ? guides : trace).Uses.push_back(use);
                use.Mode=Access::Read;
            } else graph.Outputs.push_back({use.ResourceIndex,region});
            use.Pipeline=Stage::External;
            use.Intent=Usage::External;
            reconstruct.Uses.push_back(use);
            if (Inspect) {
                capture.Uses.push_back({use.ResourceIndex,region,Access::Read,Stage::Transfer,Usage::Copy,use.Format});
                const auto& dest=Captures[i].Buffer;
                auto id=buffer(dest,Origin::Produced);
                Range bytes{0,dest->Native->length()};
                capture.Uses.push_back({id,bytes,Access::Write,Stage::Transfer,Usage::Copy});
                graph.Outputs.push_back({id,bytes});
            }
        }
        graph.Passes.push_back(std::move(trace));
        if (GuideCamera) {
            GuidePass=Index(graph.Passes.size());
            graph.Passes.push_back(std::move(guides));
        }
        graph.Passes.push_back(std::move(reconstruct));
        if (Inspect) graph.Passes.push_back(std::move(capture));
    } else {
        if (Mean) {
            auto use=image(Mean);
            trace.Uses.push_back(use);
            graph.Outputs.push_back({use.ResourceIndex,region});
        }
        const auto hits=buffer(Hits,Directional[0] ? Origin::Host : Origin::Produced);
        const Range output{0,Hits->Native->length()};
        trace.Uses.push_back({hits,output,Directional[0] ? Access::ReadWrite : Access::Write,Stage::Compute,Usage::Storage});
        graph.Passes.push_back(std::move(trace));
        if (State->Sun) {
            const auto raw=buffer(Surfaces), config=buffer(SolarConfig);
            const auto dst=buffer(State->Sun->Filter,Origin::Produced);
            const Range values{32,4*Lanes}, history{0,16*Lanes};
            const Use params{config,{0,SolarConfig->Native->length()},Access::Read,Stage::Compute,Usage::Storage};
            Pass accumulate{"Solar visibility history",Operation::Compute,
                {params,{raw,values,Access::Read,Stage::Compute,Usage::Storage},
                 {dst,history,Access::Write,Stage::Compute,Usage::Storage}}};
            if(PriorSun) {
                const auto src=buffer(PriorSun,Origin::Queue);
                graph.Resources[src].Producer=PriorSun->LastWriter;
                accumulate.Uses.push_back({src,history,Access::Read,Stage::Compute,Usage::Storage});
            }
            Temporal=Index(graph.Passes.size());
            graph.Passes.push_back(std::move(accumulate));
            Resolve=Index(graph.Passes.size());
            // Final output stays in the enclosing raster graph's visibility lease.
            Pass filter{"Solar visibility resolve",Operation::Compute,
                {params,{dst,history,Access::Read,Stage::Compute,Usage::Storage}}};
            filter.Observable=true;
            graph.Passes.push_back(std::move(filter));
            graph.Outputs.push_back({dst,history});
        }
        if (!Directional[0] || CountDirectional) graph.Outputs.push_back({hits,output});
    }
    metrics.RegisterUS = US(start);
    const auto compile = Clock::now();
    Work = std::move(graph).Compile(owner.Registry().Device(),submitted);
    metrics.CompileUS = US(compile);
    metrics.Edges = Work.Edges.size();
    Barriers.resize(Work.Passes.size());
    for (const auto& edge : Work.Edges) {
        if (Denoiser && ((edge.Source==Stage::Compute && edge.Destination==Stage::External) ||
            (Inspect && edge.Destination==Stage::Transfer &&
             (edge.Source==Stage::Compute || edge.Source==Stage::External)))) continue; // scaler fence
        if ((edge.To==Temporal || edge.To==Resolve) && edge.Source==Stage::Compute && edge.Destination==Stage::Compute)
            continue; // Both dispatches have explicit encoder visibility.
        if (edge.To==GuidePass && edge.From+1==GuidePass && edge.ResourceIndex!=Invalid &&
            Work.Resources[edge.ResourceIndex].Storage==Failure && edge.Region.First==0 && edge.Region.Count==4 &&
            edge.Source==Stage::Compute && edge.Destination==Stage::Compute)
            continue; // The guide dispatch waits on the transport status below.
        if (edge.Source==Stage::Transfer && edge.Destination==Stage::Compute) {
            WaitForMips = true;
            continue;
        }
        if (edge.Source==Stage::Compute && Skin.Reads &&
            (edge.Destination==Stage::Acceleration || edge.Destination==Stage::Compute))
            continue; // Explicit dispatch visibility at each AS and traversal encoder.
        if (edge.Source != Stage::Acceleration ||
            (edge.Destination != Stage::Acceleration && edge.Destination != Stage::Compute))
            throw std::logic_error("Unsupported acceleration dependency");
        Barriers[edge.To] |= MTL::StageAccelerationStructure;
    }
    auto* device = owner.NativeDevice();
    NS::Error* error = nullptr;
    Resident = NS::TransferPtr(device->newResidencySet(New<MTL::ResidencySetDescriptor>().get(),&error));
    if (!Resident) throw std::runtime_error("Ray residency unavailable");
    for (const auto& resource : Work.Resources) {
        if (resource.Plane==Aspect::Sampler) continue;
        if (resource.Plane==Aspect::Color) WaitForMips |= resource.Ready==Origin::Queue;
        else WaitForProducer |= resource.Ready==Origin::Queue;
        metrics.ResidentBytes += resource.Storage->Bytes;
        Resident->addAllocation(static_cast<const MTL::Allocation*>(resource.Storage->Backing));
    }
    for (const auto& t : Directional) if (t) Resident->addAllocation(t.get());
    Resident->commit();
    auto spec = New<MTL4::ArgumentTableDescriptor>();
    if (Directional[0]) spec->setMaxTextureBindCount(3);
    if (CandidateImage) spec->setMaxTextureBindCount(Denoiser ? 8 : 1);
    spec->setMaxBufferBindCount(CandidateImage ? 10 : Sections ? 7 : 4);
    spec->setInitializeBindings(true);
    auto arguments=[&](bool guide) {
        auto table = NS::TransferPtr(device->newArgumentTable(spec.get(),&error));
        if (!table) throw std::runtime_error("Ray argument table unavailable");
        if (Directional[0])
            for (size_t i=0;i<Directional.size();++i) table->setTexture(Directional[i]->gpuResourceID(),i);
        table->setAddress(Rays->Native->gpuAddress(),0);
        table->setAddress(Sides->Native->gpuAddress(),1);
        table->setAddress((Denoiser ? Failure : Hits)->Native->gpuAddress(),2);
        table->setResource(State->Top->Storage->Native->gpuResourceID(),3);
        if (Sections) {
            table->setAddress(Sections->Native->gpuAddress(),4);
            table->setAddress((guide ? GuideCamera : Surfaces)->Native->gpuAddress(),5);
            table->setAddress(Descriptors->Native->gpuAddress(),6);
            if (CandidateImage) {
                if (Denoiser) {
                    for (size_t i=0;i<MetalPathDenoiser::Output;++i) {
                        // Disabled optional scalar is never accessed.
                        auto& input=Planes[i] ? Planes[i] : Planes[size_t(PathPlane::Depth)];
                        table->setTexture(input->Native.Texture->gpuResourceID(),i);
                    }
                } else {
                    table->setAddress(Failure->Native->gpuAddress(),9);
                    table->setTexture(Mean->Native.Texture->gpuResourceID(),0);
                }
                table->setAddress(CandidateImage->Lights->Buffer->Native->gpuAddress(),7);
                table->setAddress(CandidateImage->Sky->Native->gpuAddress(),8);
            }
        }
        return table;
    };
    Table=arguments(false);
    if (State->Sun) {
        FilterArguments=NS::TransferPtr(device->newArgumentTable(spec.get(),&error));
        if(!FilterArguments) throw std::runtime_error("Solar argument allocation failed");
        FilterArguments->setAddress(Surfaces->Native->gpuAddress(),0);
        FilterArguments->setAddress(SolarConfig->Native->gpuAddress(),1);
        FilterArguments->setAddress((PriorSun ? PriorSun : SolarConfig)->Native->gpuAddress(),2);
        FilterArguments->setAddress(State->Sun->Filter->Native->gpuAddress(),3);
        for(size_t k=0;k<Directional.size();++k) FilterArguments->setTexture(Directional[k]->gpuResourceID(),k);
    }
    if (GuideCamera) GuideTable=arguments(true);
}

void MetalRayWork::CollectAllocations(std::set<const MTL::Allocation*>& out) const
{
    for (const auto& t : Data->Directional) if (t) out.insert(t.get());
    for (const auto& r : Data->Work.Resources)
        if (r.Plane!=Aspect::Sampler) out.insert(static_cast<const MTL::Allocation*>(r.Storage->Backing));
}

void MetalRayWork::Encode(MTL4::CommandBuffer* commands,uint64_t recording,MetalGraphMetrics& graphStats)
{
    const auto start = Clock::now();
    auto& d = *Data;
    auto& stats = Result->Metrics;
    commands->useResidencySet(d.Resident.get());
    // Encoder timestamps can collapse several AS commands to the same
    // instant. Only the measurement path splits at command-buffer boundaries.
    if (d.Counters) commands->writeTimestampIntoHeap(d.Counters.get(),0);
    d.Skin.Encode(commands,recording,graphStats);
    if (d.Counters && !d.Skin.Writes.empty()) commands->writeTimestampIntoHeap(d.Counters.get(),6);
    MTL4::ComputeCommandEncoder* encoder = nullptr;
    if (d.WaitForProducer && !d.Counters && (d.Generate.empty() || !d.Builds.empty() || d.Sizes)) {
        encoder = commands->computeCommandEncoder();
        encoder->barrierAfterQueueStages(MTL::StageAccelerationStructure,MTL::StageAccelerationStructure|MTL::StageDispatch,
                                         MTL4::VisibilityOptionDevice);
        ++stats.Barriers;
    }
    for (size_t i=d.Skin.Writes.size(); i<d.Work.Passes.size(); ++i) {
        const auto buildIndex=i-d.Skin.Writes.size();
        if (d.Work.Passes[i].Op == Operation::Transfer) {
            if (!encoder) encoder = commands->computeCommandEncoder();
            for (const auto& image : d.Generate) {
                if (d.Directional[0]) {
                    if (image->Native.Recording==recording) continue;
                    image->Native.Recording=recording;
                    ++graphStats.MipWrites;
                }
                encoder->generateMipmaps(image->Native.Texture.get());
            }
            encoder->endEncoding();
            encoder = nullptr;
            continue;
        }
        if (d.Work.Passes[i].Op==Operation::External) {
            encoder->updateFence(d.Fence.get(),MTL::StageDispatch);
            encoder->endEncoding();
            encoder=nullptr;
            if (d.Counters) commands->writeTimestampIntoHeap(d.Counters.get(),d.GuideCamera ? 4 : 3);
            d.Denoiser->Encode(commands,d.Fence.get(),d.Planes,*d.CandidateImage);
            if (d.Counters) commands->writeTimestampIntoHeap(d.Counters.get(),d.GuideCamera ? 5 : 4);
            ++stats.Barriers;
            continue;
        }
        if (d.Work.Passes[i].Op==Operation::Readback) {
            auto* copy=commands->computeCommandEncoder();
            copy->waitForFence(d.Fence.get(),MTL::StageBlit);
            for (size_t k=0;k<d.Planes.size();++k) {
                if (!d.Planes[k]) continue;
                auto* t=d.Planes[k]->Native.Texture.get();
                auto& dest=d.Captures[k];
                copy->copyFromTexture(t,0,0,{0,0,0},{t->width(),t->height(),1},
                    dest.Buffer->Native.get(),0,dest.Row,dest.Row*t->height());
            }
            copy->endEncoding();
            continue;
        }
        if(i==d.Temporal || i==d.Resolve) {
            encoder->barrierAfterEncoderStages(MTL::StageDispatch,MTL::StageDispatch,MTL4::VisibilityOptionDevice);
            ++stats.Barriers;
            encoder->setComputePipelineState(d.Filter[i==d.Resolve].get());
            encoder->setArgumentTable(d.FilterArguments.get());
            encoder->dispatchThreads({d.Directional[0]->width(),d.Directional[0]->height(),1},{8,8,1});
            continue;
        }
        const bool build = d.Work.Passes[i].Op == Operation::Build || d.Work.Passes[i].Op == Operation::Refit;
        const bool properties = d.Work.Passes[i].Op == Operation::ASProperties;
        const bool split = d.Counters && !properties && (!build || d.Builds[buildIndex].Target == d.State->Top);
        if (split) {
            if (encoder && i==d.GuidePass) encoder->updateFence(d.Fence.get(),MTL::StageDispatch);
            if (encoder) encoder->endEncoding();
            // Measure both dispatches with the same command-buffer clock.
            // A precise encoder timestamp after the guide wait can precede
            // the transport start marker under concurrent MetalFX load.
            if (i==d.GuidePass) commands->writeTimestampIntoHeap(d.Counters.get(),3);
            else {
                if (d.Builds.empty()) commands->writeTimestampIntoHeap(d.Counters.get(),1);
                commands->writeTimestampIntoHeap(d.Counters.get(),build ? 1 : 2);
            }
            encoder = nullptr;
        }
        if (!encoder) encoder = commands->computeCommandEncoder();
        if (d.Skin.Reads && !properties && (!build || buildIndex==0)) {
            encoder->barrierAfterQueueStages(MTL::StageDispatch,
                build ? MTL::StageAccelerationStructure : MTL::StageDispatch,MTL4::VisibilityOptionDevice);
            ++stats.Barriers;
        }
        // A local mip producer also ends the encoder. Reestablish imported
        // and locally built AS dependencies on the actual dispatch encoder.
        const bool acrossEncoders = split || (!build && !properties && !d.Generate.empty());
        if (d.Barriers[i] || (acrossEncoders && d.WaitForProducer)) {
            const auto destination = (build || properties) ? MTL::StageAccelerationStructure : MTL::StageDispatch;
            if (acrossEncoders)
                encoder->barrierAfterQueueStages(MTL::StageAccelerationStructure,destination,MTL4::VisibilityOptionDevice);
            else encoder->barrierAfterEncoderStages(d.Barriers[i],destination,MTL4::VisibilityOptionDevice);
            ++stats.Barriers;
        }
        if (properties) {
            auto address = d.Sizes->Native->gpuAddress();
            for (const auto& child : d.State->Children) {
                encoder->writeCompactedAccelerationStructureSize(child.second->Storage->Native.get(),{address,8});
                address += 8;
            }
        } else if (build) {
            const auto& b = d.Builds[buildIndex];
            if (b.Source)
                encoder->refitAccelerationStructure(b.Source->Storage->Native.get(),b.Descriptor.get(),b.Target->Storage->Native.get(),RangeOf(d.Scratch));
            else if (d.Refit && b.Target==d.State->Top)
                encoder->refitAccelerationStructure(d.Refit->Storage->Native.get(),b.Descriptor.get(),b.Target->Storage->Native.get(),RangeOf(d.Scratch));
            else encoder->buildAccelerationStructure(b.Target->Storage->Native.get(),b.Descriptor.get(),RangeOf(d.Scratch));
        } else {
            if (d.WaitForMips) {
                encoder->barrierAfterQueueStages(MTL::StageBlit,MTL::StageDispatch,MTL4::VisibilityOptionDevice);
                ++stats.Barriers;
            }
            if (d.Previous && !d.Denoiser) {
                encoder->barrierAfterQueueStages(MTL::StageDispatch,MTL::StageDispatch,MTL4::VisibilityOptionDevice);
                ++stats.Barriers;
            }
            if (i==d.GuidePass) {
                if (d.Counters) encoder->waitForFence(d.Fence.get(),MTL::StageDispatch);
                else encoder->barrierAfterEncoderStages(MTL::StageDispatch,MTL::StageDispatch,MTL4::VisibilityOptionDevice);
                ++stats.Barriers;
            }
            if (d.Directional[0]) {
                encoder->barrierAfterQueueStages(MTL::StageAll,MTL::StageDispatch,MTL4::VisibilityOptionDevice);
                ++stats.Barriers;
            }
            encoder->setComputePipelineState(d.Pipeline.get());
            encoder->setArgumentTable(i==d.GuidePass ? d.GuideTable.get() : d.Table.get());
            encoder->dispatchThreads({d.Lanes,1,1},{32,1,1});
        }
    }
    if (encoder) encoder->endEncoding();
    if (d.Counters && !d.Denoiser) commands->writeTimestampIntoHeap(d.Counters.get(),3);
    stats.EncodeUS = US(start);
}

void MetalRayWork::Submitted(const std::shared_ptr<Receipt>& receipt)
{
    Data->Skin.Submitted(receipt);
    if (Data->State->Sun) Data->State->Sun->Filter->LastWriter=receipt;
    if (Data->Directional[0]) Data->State->DirectionalSerial=receipt->Serial;
    if (Data->CandidateImage) {
        Data->CandidateImage->Ready=receipt;
        Data->Mean->LastWriter=receipt;
        if (Data->CandidateImage->Sum) Data->CandidateImage->Sum->LastWriter=receipt;
    }
    for (const auto& image : Data->Generate) image->LastWriter = receipt;
    for (auto& build : Data->Builds) build.Target->Ready = build.Target->Storage->LastWriter = receipt;
}

bool MetalRayWork::MatchesDirectional(const MetalDirectionalTrial& trial,uint64_t recording) const
{
    if (!Data || Data->Work.Passes.empty() || Data->Work.Passes.back().Op!=(Data->State->Sun ? GPU::Operation::Compute : GPU::Operation::Trace) ||
        Data->Lanes!=uint64_t(trial.Extent.x)*trial.Extent.y || !Data->Table || !Data->Pipeline ||
        !Result || Result->Revision!=trial.Revision || Data->DirectionalRecording!=recording ||
        Data->Mirror!=trial.Mirror || Data->Shadow!=trial.Shadow || !ReceiverStorage ||
        trial.Storage!=ReceiverStorage || !trial.Output || Data->Directional[2].get()!=trial.Output.get() ||
        trial.Output.get()!=ReceiverStorage->Visibility.get()) return false;
    for (size_t i=0;i<trial.Receivers.size();++i) {
        const auto* plane=&ReceiverStorage->Planes[i];
        if (!trial.Receivers[i] || trial.Receivers[i]->Attachments.get()!=plane ||
            Data->Directional[i].get()!=plane->Targets[0].get()) return false;
    }
    return true;
}

std::shared_ptr<MetalRayState> MetalRayWork::DirectionalState() const
{
    return Data->Directional[0] ? Data->State : nullptr;
}

void MetalRayWork::Complete(bool valid)
{
    auto& d = *Data;
    Result->Cancelled = d.Cancel && d.Cancel->load();
    if (!valid) Result->Error = "Ray submission failed";
    else if (d.Directional[0]) {
        if (d.Editor && !Result->Cancelled) {
            d.Editor->Sun.Active=d.Shadow;
            d.Editor->Mirror.Active=d.Mirror;
        }
        if (!Result->Cancelled && d.CountDirectional) {
            const auto& m=Result->Metrics;
            std::array<uint32_t,8> counters{};
            uint32_t covered=0;
            std::memcpy(counters.data(),d.Hits->Native->contents(),sizeof(counters));
            std::memcpy(&covered,d.Surfaces->Native->contents(),sizeof(covered));
            if (d.Editor) {
                d.Editor->Counted=true;
                auto& sun=d.Editor->Sun;
                sun.Eligible=counters[0]; sun.Queries=counters[1]; sun.Hits=counters[2];
            }
            if (d.Mirror && d.Editor) {
                auto& mirror=d.Editor->Mirror;
                mirror.Eligible=counters[3]; mirror.Queries=counters[4]; mirror.Hits=counters[5];
                d.Editor->Offscreen=counters[6];
                const auto* data=static_cast<const uint32_t*>(d.Surfaces->Native->contents());
                d.Editor->Misses=data[1]; d.Editor->Panels=data[3]; d.Editor->Black=data[4];
                if (data[7]) d.Editor->Counted=false;
            }
            if (d.Mirror && (!d.Editor || std::getenv("HAZEL_A2H_COUNT"))) {
                const auto& root=*Result->Revision;
                const auto* data=static_cast<const uint32_t*>(d.Surfaces->Native->contents());
                const auto serial=static_cast<unsigned long long>(root.Serial);
                std::fprintf(stderr,"A2R_MIRROR revision=%llu mode=%d shadow=%u covered=%u eligible=%u traced=%u hits=%u offscreen=%u visibility=%u misses=%u unsupported=%u panel=%u black=%u invalid=%u overflow=%u blas=%llu tlas=%llu refit=%llu tlas_refit=%llu deformed=%llu prepare_us=%.2f graph_us=%.2f encode_us=%.2f resident=%llu\n",
                    serial,d.Mirror,unsigned(d.Shadow),covered,counters[3],counters[4],counters[5],
                    counters[6],counters[7],data[1],data[2],data[3],data[4],data[5],data[7],
                    (unsigned long long)m.BuiltPrimitives,(unsigned long long)m.BuiltInstances,
                    (unsigned long long)m.RefitPrimitives,(unsigned long long)m.RefitInstances,
                    (unsigned long long)m.DeformedBytes,m.PrepareUS,m.RegisterUS+m.CompileUS,m.EncodeUS,
                    (unsigned long long)m.ResidentBytes);
            }
            if (d.Shadow && (!d.Editor || std::getenv("HAZEL_A2H_COUNT")))
                std::fprintf(stderr,"A2H_DIRECTIONAL revision=%llu covered=%u eligible=%u traced=%u hits=%u blas=%llu tlas=%llu refit=%llu tlas_refit=%llu deformed=%llu prepare_us=%.2f graph_us=%.2f encode_us=%.2f resident=%llu\n",
                    (unsigned long long)Result->Revision->Serial,covered,counters[0],counters[1],counters[2],
                    (unsigned long long)m.BuiltPrimitives,(unsigned long long)m.BuiltInstances,
                    (unsigned long long)m.RefitPrimitives,(unsigned long long)m.RefitInstances,
                    (unsigned long long)m.DeformedBytes,m.PrepareUS,m.RegisterUS+m.CompileUS,m.EncodeUS,
                    (unsigned long long)m.ResidentBytes);
        }
    }
    else if (!Result->Cancelled) {
        if (!d.CandidateImage) std::memcpy(Result->Results.data(),d.Hits->Native->contents(),Result->Results.size()*sizeof(RayHit));
        if (d.Surfaces && !d.BooleanOnly)
            std::memcpy(Result->Surfaces.data(),d.Surfaces->Native->contents(),Result->Surfaces.size()*sizeof(RaySurface));
        if (d.Sizes) {
            auto* values = static_cast<const uint64_t*>(d.Sizes->Native->contents());
            for (size_t i=0; i<d.State->Children.size(); ++i) {
                if (!values[i]) Result->Error = "Empty compacted size";
                Result->Metrics.CompactPrimitiveBytes += values[i];
            }
        }
        if (d.Counters) {
            MTL4::TimestampHeapEntry values[7];
            const size_t count=!d.Skin.Writes.empty() ? 7 : d.Denoiser ? (d.GuideCamera ? 6 : 5) : 4;
            auto data = NS::RetainPtr(d.Counters->resolveCounterRange({0,count}));
            if (!data || data->length() != count*sizeof(values[0])) Result->Error = "Ray timestamps unavailable";
            else {
                std::memcpy(values,data->bytes(),data->length());
                auto elapsed = [&](int i) {
                    const auto begin=values[i].timestamp, end=values[i+1].timestamp;
                    if (end<begin || !begin) {
                        if (Result->Error.empty())
                            Result->Error="Invalid ray timestamps at slot "+std::to_string(i)+
                                " ("+std::to_string(begin)+" -> "+std::to_string(end)+
                                (d.GuideCamera ? ", split guides)" : d.Denoiser ? ", fused guides)" : ", raw)");
                        return 0.0;
                    }
                    return 1e6*(end-begin)/d.Frequency;
                };
                auto& stats = Result->Metrics;
                if (!d.Skin.Writes.empty() && values[6].timestamp>=values[0].timestamp &&
                    values[6].timestamp<=values[1].timestamp)
                    stats.DeformUS=1e6*(values[6].timestamp-values[0].timestamp)/d.Frequency;
                if (stats.BuiltPrimitives) stats.PrimitiveUS = elapsed(0)-stats.DeformUS;
                if (stats.BuiltInstances) stats.InstanceUS = elapsed(1);
                stats.QueryUS = elapsed(2);
                if (d.GuideCamera) stats.GuideUS=elapsed(3);
                if (d.Denoiser) stats.ReconstructionUS=elapsed(d.GuideCamera ? 4 : 3);
            }
        }
    }
    if (d.CandidateImage && !Result->Cancelled && Result->Error.empty()) {
        const auto failure=*static_cast<const uint32_t*>(d.Failure->Native->contents());
        if (failure&0x40000000u) Result->Error="Miss inside dielectric at pixel "+
            std::to_string((failure&0x3fffffffu)-1);
        else if (failure&0x80000000u) Result->Error="Inconsistent dielectric crossing at pixel "+
            std::to_string((failure&0x7fffffffu)-1);
        else if (failure) Result->Error="Nonfinite path sum at pixel "+std::to_string(failure-1);
        else {
            const auto& image=*d.CandidateImage;
            const auto size=image.Settings.Denoised() ? image.Settings.Output : image.Settings.Extent;
            const auto mean=std::dynamic_pointer_cast<MetalTexture2D>(image.Mean);
            // The slot already checked its event and feedback. Publish only the
            // exact display and accumulation backings written in this submission.
            if (!image.Ready || !d.Mean || d.Mean->LastWriter!=image.Ready || !mean ||
                mean->Snapshot()->Image!=d.Mean || mean->GetWidth()!=size.x || mean->GetHeight()!=size.y ||
                image.Revision!=Result->Revision || image.Settings.Denoised()!=bool(d.Denoiser) ||
                (!d.Denoiser && (!image.Sum || image.Sum!=d.Hits || image.Sum->LastWriter!=image.Ready ||
                    image.Sum->Native->length()<uint64_t(d.Lanes)*sizeof(glm::vec4))))
                Result->Error="Path output lost its submitted writer";
            else Result->Image=d.CandidateImage;
        }
    }
    if (d.Denoiser) {
        d.Denoiser->InFlight=false;
        d.Denoiser->Invalid=!Result->Image;
        if (Result->Image) ++d.Denoiser->Completed;
        if (Result->Image && d.Inspect) {
            auto inspection=CreateRef<PathInspection>();
            for (size_t i=0;i<d.Planes.size();++i) {
                if (!d.Planes[i]) continue;
                auto& copy=d.Captures[i];
                auto& values=inspection->Planes[i];
                auto* t=d.Planes[i]->Native.Texture.get();
                const size_t stride=t->width()*copy.Channels;
                values.resize(stride*t->height());
                for (size_t y=0;y<t->height();++y) {
                    auto row=static_cast<const uint8_t*>(copy.Buffer->Native->contents())+y*copy.Row;
                    if (copy.Half) std::copy_n(reinterpret_cast<const __fp16*>(row),stride,values.data()+stride*y);
                    else std::memcpy(values.data()+stride*y,row,stride*sizeof(float));
                }
            }
            d.CandidateImage->Inspection=inspection;
        }
        if (std::getenv("HAZEL_PATH_TRACE")) {
            const auto& m=Result->Metrics;
            if (m.DeformedBytes)
                std::printf("PATH_SKIN frame=%u bytes=%llu prior=%llu uploads=%llu refit=%llu built=%llu skin_us=%.2f blas_us=%.2f tlas_us=%.2f structures=%llu scratch=%llu\n",
                    d.CandidateImage->Samples,(unsigned long long)m.DeformedBytes,(unsigned long long)m.PriorVertexBytes,
                    (unsigned long long)m.UploadedBytes,(unsigned long long)m.RefitPrimitives,
                    (unsigned long long)m.BuiltPrimitives,m.DeformUS,m.PrimitiveUS,m.InstanceUS,
                    (unsigned long long)m.LiveStructures,(unsigned long long)m.ScratchBytes);
            std::printf("PATH_FX frame=%u valid=%u transport_us=%.2f guide_us=%.2f fx_us=%.2f prepare_us=%.2f graph_us=%.2f encode_us=%.2f resident=%llu retired=%.9f\n",
                d.CandidateImage->Samples,unsigned(bool(Result->Image)),m.QueryUS,m.GuideUS,m.ReconstructionUS,
                m.PrepareUS,m.RegisterUS+m.CompileUS,m.EncodeUS,(unsigned long long)m.ResidentBytes,
                std::chrono::duration<double>(Clock::now().time_since_epoch()).count());
        }
    }
    Result->Complete = true;
}

bool MetalDevice::TrimDirectionalAcceleration(bool urgent)
{
    // Only committed hybrid queries age with the receiver pool. Pending
    // commands retain their own payload until both event and feedback retire.
    if (m_RayState.use_count()!=1 || !m_RayState->DirectionalSerial) return false;
    if (!urgent && m_Serial<m_RayState->DirectionalSerial+32) return false;
    m_RayState.reset();
    return true;
}

void MetalDevice::AccountAcceleration(std::set<const MTL::Allocation*>& out) const
{
    const auto& state = *m_RayState;
    if (state.Sun) {
        for(auto& item:state.Sun->Pool->Samples) out.insert(item->Native.get());
        for(auto& item:state.Sun->Pool->History) out.insert(item->Native.get());
    }
    out.insert(state.Top->Storage->Native.get());
    if (state.Distribution) out.insert(state.Distribution->Native.get());
    for (const auto& entry : state.Children) {
        const auto& child = *entry.second;
        out.insert(child.Storage->Native.get());
        out.insert(child.Vertices->Storage->Native.get());
        out.insert(child.Indices->Storage->Native.get());
    }
}

uint64_t MetalRendererAPI::StillHeadroom() const
{
    const auto device=Device();
    // Host image and codec scratch share physical memory with the native heap.
    // Reserve against the smaller device guidance even before cold realization.
    return std::min(device->AvailableMemory(),device->m_PhysicalMemory/6);
}

bool MetalRendererAPI::PreparePathTracing()
{
    if (m_Path) return true;
    if (!m_PathPreparation.valid()) {
        auto file=Resources::Resolve("shaders/metal/PathTrace256.metallib");
        m_PathPreparation=std::async(std::launch::async,[device=m_Device,file] {
            auto start=Clock::now();
            auto pipeline=std::make_shared<MetalComputePipeline>(device,file,"integratePaths");
            if (std::getenv("HAZEL_PATH_TRACE")) std::printf("PATH pipeline_us=%.1f\n",US(start));
            return pipeline;
        });
    }
    if (m_PathPreparation.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return false;
    m_Path=m_PathPreparation.get();
    return true;
}

void MetalRendererAPI::PollRays() {
    // Offline workers and the CLI have no per-frame Cocoa pool. Counter
    // readbacks must not retain autoreleased objects for an entire shot.
    auto pool=NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    Device()->Poll();
}

bool MetalRendererAPI::WaitForQueueProgress(std::chrono::steady_clock::time_point deadline) {
    return Device()->WaitForProgress(deadline);
}

void MetalRendererAPI::ReleaseAcceleration()
{
    m_Sky.reset(); // Worker owns only immutable inputs and its unpublished output.
    Device()->m_RayState.reset();
    m_Query.reset();
    m_Surface32.reset();
    m_Surface256.reset();
    m_Solar.reset(); m_SolarMirror.reset(); m_SunTemporal.reset(); m_SunResolve.reset(); m_SunJoint.reset();
    m_Directional.reset();
    m_Mirror.reset();
    PollRays();
}

// Recording belongs to the raster packet. Never publish an AS candidate until
// that submission owns a receipt. The caller keeps the full shadow maps on rejection.
std::shared_ptr<MetalRayWork> MetalRendererAPI::PrepareDirectional(const MetalDirectionalTrial& trial)
{
    auto& owner=*Device();
    auto* device=owner.NativeDevice();
    const auto& root=trial.Revision;
    if (!device->supportsRaytracing() || !root || !root->Assets || root->Diagnostic || root->CaptureOnly ||
        root->Instances.empty() || root->Instances.size()>UINT32_MAX ||
        root->Instances.size()>device->maxBufferLength()/sizeof(Instance) || !trial.Storage ||
        glm::any(glm::lessThan(trial.Error,glm::vec3(0)))) return {};
    // Build both the native argument table and the scene query from the
    // retained trial. The surface graph checks this same ordered triple.
    RayRequest request;
    request.Revision=root;
    request.Domain=RayDomain::Surface;
    request.Rays.push_back({glm::dvec3(trial.Error),trial.Direction,0,trial.Limit,255,RayMode::Visibility,{0,0,0}});
    auto* point=trial.Storage->Planes[0].Targets[0].get();
    auto* normal=trial.Storage->Planes[1].Targets[0].get();
    auto* visibility=trial.Storage->Visibility.get();
    const bool count=trial.Count;
    const auto image=[&](MTL::Texture* t, MTL::PixelFormat format, MTL::TextureUsage usage) {
        return t && t->device()==device && t->textureType()==MTL::TextureType2D && t->sampleCount()==1 &&
            t->width()==trial.Extent.x && t->height()==trial.Extent.y && t->mipmapLevelCount()==1 &&
            t->pixelFormat()==format && (t->usage()&usage)==usage;
    };
    const bool mirror=trial.Mirror;
    if (mirror && !(trial.Spread>0 && std::isfinite(trial.Spread))) return {};
    if (point==normal || !image(point,MTL::PixelFormatRGBA32Float,MTL::TextureUsageShaderRead) ||
        !image(normal,MTL::PixelFormatRGBA32Float,MTL::TextureUsageShaderRead) ||
        !image(visibility,mirror ? MTL::PixelFormatRGBA16Float : MTL::PixelFormatR8Unorm,
               mirror ? MTL::TextureUsageShaderWrite|MTL::TextureUsageShaderRead : MTL::TextureUsageShaderWrite)) return {};
    owner.CheckMemoryGrowth("Directional visibility");
    if (!owner.m_Scene) owner.m_Scene=std::make_shared<MetalScene>(owner,owner.m_GraphStats);
    auto work=std::make_shared<MetalRayWork>();
    work->Data=std::make_shared<MetalRayWork::Payload>();
    auto& d=*work->Data;
    d.Directional={NS::RetainPtr(point),NS::RetainPtr(normal),NS::RetainPtr(visibility)};
    d.Editor=trial.Editor;
    d.CountDirectional=count;
    const bool audit=std::getenv("HAZEL_A2R_MEMORY") && count;
    if (audit) d.AuditRevision=root->Serial;
    auto& pool=trial.Storage->Buffers;
    if (!pool) pool=std::make_shared<MetalRayBuffers>();
    if (pool.use_count()!=1) throw std::logic_error("Overlapping directional slot");
    d.Buffers=pool;
    work->ReceiverStorage=trial.Storage;
    d.DirectionalRecording=owner.m_Recording+1;
    d.Shadow=trial.Shadow;
    if (trial.Shadow && trial.Editor && trial.Editor->Request.Soft) {
        const auto old=owner.m_RayState;
        const auto prev=old ? old->Sun : nullptr;
        auto sun=d.State->Sun=CreateRef<SolarFrame>();
        sun->View=trial.Editor->SolarView;
        sun->Ticket=trial.Editor->SolarTicket;
        sun->DiameterDegrees=trial.Editor->Request.DiameterDegrees;
        if (!(sun->DiameterDegrees>=.05f && sun->DiameterDegrees<=2.f))
            throw std::invalid_argument("Unsupported shadow diameter");
        sun->Mirror=mirror;
        sun->Camera=trial.SolarCamera; sun->Cut=trial.SolarCut;
        sun->Direction=trial.Direction;
        sun->Light=root->DirectionalID;
        sun->VP=trial.VP;
        sun->Eye=trial.Eye;
        auto memory=sun->Pool=prev && prev->Pool->Extent==trial.Extent ? prev->Pool : CreateRef<SolarPool>();
        memory->Extent=trial.Extent;
        bool valid=prev && prev->Pool==memory && prev->DiameterDegrees==sun->DiameterDegrees &&
            prev->View==sun->View && prev->Ticket+1==sun->Ticket &&
            old->Scene==root->SceneIdentity && old->Assets.lock()==root->Assets &&
            old->DirectionalSerial==owner.m_Serial && prev->Mirror==mirror && prev->Light==sun->Light &&
            prev->Camera==sun->Camera && prev->Cut==sun->Cut &&
            prev->Direction==sun->Direction && glm::length(prev->Eye-trial.Eye)<1.f &&
            glm::length(glm::vec3(glm::transpose(prev->VP)[3]-glm::transpose(trial.VP)[3]))<.25f &&
            std::abs(glm::length(glm::vec3(glm::transpose(prev->VP)[1]))-
                     glm::length(glm::vec3(glm::transpose(trial.VP)[1])))<.001f;
        const size_t pixels=size_t(trial.Extent.x)*trial.Extent.y;
        auto acquire=[&](auto& pool,size_t bytes,size_t limit) {
            for(auto& item:pool) if(item.use_count()==1 &&
                (!item->LastWriter || item->LastWriter->Valid(owner.m_Completed->signaledValue()))) {
                item->LastWriter.reset();
                return item;
            }
            if(pool.size()>=limit) throw std::runtime_error("Solar readers still pending");
            pool.push_back(d.Upload(owner,bytes,nullptr));
            return pool.back();
        };
        sun->Filter=acquire(memory->History,16*pixels,owner.m_Frames.size()+1);
        d.Surfaces=acquire(memory->Samples,32+4*pixels,owner.m_Frames.size());
        std::memset(d.Surfaces->Native->contents(),0,32);
        auto columns=glm::transpose(prev ? prev->VP : trial.VP);
        const auto axis=trial.Direction;
        const auto u=glm::normalize(glm::cross(std::abs(axis.z)<.99f ? glm::vec3(0,0,1) : glm::vec3(0,1,0),axis));
        const auto v=glm::cross(axis,u);
        const auto toLight=glm::transpose(glm::mat3(u,v,axis));
        // Keep the reviewed reconstruction and conservative caster margin at 1x.
        const float ratio=sun->DiameterDegrees/ViewportRayRequest::DefaultDiameter;
        float scale=.004675f*ratio*trial.Extent.y*.5f*glm::length(glm::vec3(glm::transpose(trial.VP)[1]));
        std::vector<glm::vec4> view{columns[0],columns[1],columns[2],columns[3],glm::transpose(trial.VP)[3],
            glm::vec4(trial.Extent,0,0),glm::vec4(u,scale),glm::vec4(v,ratio),glm::vec4(axis,0)};
        auto invalidate=[&](const SolarFrame::Object& obj) {
            if(view.size()>=9+128) { valid=false; return; }
            view.emplace_back(obj.Min,0);
            view.emplace_back(obj.Max,0);
        };
        uint32_t section=1;
        for(auto& actor:root->Instances) {
            auto& mesh=actor->Draw;
            const auto slot=mesh.Instance.Slot;
            auto& obj=sun->Objects[slot];
            auto index=mirror ? section : slot;
            section+=uint32_t(mesh.Materials.size());
            if(valid) {
                auto found=prev->Objects.find(slot);
                if(found!=prev->Objects.end()) {
                    if(found->second.Instance.lock()==actor && found->second.Section==index) {
                        obj=found->second;
                        continue;
                    }
                    invalidate(found->second);
                }
            }
            const auto& bounds=mesh.BoundsForDraw();
            auto transform=toLight*glm::mat3(mesh.World);
            auto c=transform*(.5f*(bounds.Max+bounds.Min))+toLight*glm::vec3(mesh.World[3]);
            auto e=.5f*(bounds.Max-bounds.Min);
            auto r=glm::abs(transform[0])*e.x+glm::abs(transform[1])*e.y+glm::abs(transform[2])*e.z;
            obj={actor,c-r,c+r,index};
            if(valid) invalidate(obj);
        }
        if(valid) for(auto& [slot,obj]:prev->Objects) if(!sun->Objects.count(slot)) invalidate(obj);
        sun->Phase=valid ? prev->Phase+1 : 0;
        d.SolarCode=sun->Phase&1048575u;
        view[5].z=valid;
        view[5].w=float((view.size()-9)/2);
        d.SolarConfig=d.Upload(owner,view.size()*16,view.data());
        if(valid) d.PriorSun=prev->Filter;
        const auto& query=mirror ? m_SolarMirror : m_Solar;
        const auto& resolve=mirror ? m_SunJoint : m_SunResolve;
        if (!query || !m_SunTemporal || !resolve) return {};
        d.Filter[0]=NS::RetainPtr(m_SunTemporal->Native());
        d.Filter[1]=NS::RetainPtr(resolve->Native());
        d.Pipeline=NS::RetainPtr(query->Native());
    }

    d.Mirror=trial.Mirror;
    if (mirror) {
        glm::vec3 sky(0);
        const auto& env=root->EnvironmentInstance();
        if (root->Environment && env.Lighting) {
            const auto& levels=root->Environment->Irradiance.Mips;
            if (levels.empty() || levels.front().empty() || levels.front().size()%3) return {};
            const auto& rgb=levels.front();
            glm::dvec3 sum(0);
            for (size_t i=0;i<rgb.size();i+=3) sum+=glm::dvec3(rgb[i],rgb[i+1],rgb[i+2]);
            // Constant secondary environment, mean irradiance times gain / pi.
            sky=glm::vec3(sum*(double(env.Gain)/(3.141592653589793*double(rgb.size()/3))));
        }
        d.MirrorView={glm::vec4(trial.Eye,.11f),
                      glm::vec4(root->Light ? root->Light->Incident : glm::vec3(0),trial.Spread),
                      glm::floatBitsToUint(glm::vec4(sky,0))};
        const auto rows=glm::transpose(trial.VP);
        d.MirrorProjection={rows[0],rows[1],glm::floatBitsToUint(rows[3])};
    }
    d.Cancel=request.Cancel;
    auto result=work->Result=std::make_shared<RayBatch>();
    result->Revision=root;
    result->Domain=request.Domain;
    result->RegionOrigin=request.RegionOrigin;
    auto& metrics=result->Metrics;
    const auto start=Clock::now();
    if (!d.Prepare(*this,owner,*owner.m_Scene,owner.m_RayState.get(),request,metrics) ||
        !d.Admit(*this,*owner.m_Scene,request,metrics) || metrics.Unsupported || metrics.Capacity!=256)
        return {};
    metrics.PrepareUS=US(start);
    auto& pipeline=mirror ? m_Mirror : m_Directional;
    if (!d.Pipeline && !pipeline) {
        const auto before=Clock::now();
        pipeline=std::make_shared<MetalComputePipeline>(m_Device,
            Resources::Resolve(mirror ? "shaders/metal/Mirror256.metallib" :
                                        "shaders/metal/Directional256.metallib"),"inspectRays");
        metrics.PipelineUS=US(before);
    }
    if (!d.Pipeline) d.Pipeline=NS::RetainPtr(pipeline->Native());
    d.Compile(owner,owner.m_Serial,metrics);
    if (owner.m_Inspection) work->InspectionPacket=owner.m_Inspection->Capture(
        d.Work,"ray",owner.m_Serial+1,owner.m_Recording+1);
    if (d.Cancel && d.Cancel->load()) return {};
    return work;
}

std::shared_ptr<const RayBatch> MetalRendererAPI::InspectRays(const RayRequest& request)
{
    auto& owner = *Device();
    auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    owner.Poll();
    const auto& root = request.Revision;
    if (!root || !root->Assets || root->Diagnostic || root->CaptureOnly || root->Instances.empty() ||
        root->Instances.size() > UINT32_MAX || (!request.Path && request.Rays.empty()) || request.Rays.size() > UINT32_MAX ||
        (!request.InstanceMasks.empty() && request.InstanceMasks.size()!=root->Instances.size()))
        throw std::invalid_argument("Expected a complete ray workload");
    if (request.Measure && request.MeasureCompaction)
        throw std::invalid_argument("Measure build and compacted sizes in separate inspections");
    auto& slot = owner.m_Frames[owner.m_Next];
    if (slot.Pending) return {};
    auto* device = owner.NativeDevice();
    if (request.Rays.size() > device->maxBufferLength()/sizeof(Input) ||
        root->Instances.size() > device->maxBufferLength()/sizeof(Instance))
        throw std::invalid_argument("Ray or instance population exceeds native buffer capacity");
    if (!device->supportsRaytracing()) throw std::runtime_error("Metal ray queries unsupported");
    auto work = std::make_shared<MetalRayWork>();
    work->Data = std::make_shared<MetalRayWork::Payload>();
    auto& d = *work->Data;
    d.Cancel = request.Cancel;
    auto result = work->Result = std::make_shared<RayBatch>();
    result->Revision = root;
    result->Domain = request.Domain;
    result->RegionOrigin = request.RegionOrigin;
    auto cancelled = [&] {
        if (!d.Cancel || !d.Cancel->load()) return false;
        result->Cancelled = result->Complete = true;
        return true;
    };
    if (cancelled()) return result;
    if (request.Path && request.Path->Settings.Denoised()) {
        const auto& cfg=request.Path->Settings;
        const auto& sequence=request.Path->Sequence;
        if (cfg.Output.x>4096 || cfg.Output.y>4096 || uint64_t(cfg.Output.x)*cfg.Output.y>2560*1440)
            throw PathDenoiserUnavailable("MetalFX path output exceeds the 1440p pixel budget.");
        if (!sequence || !cfg.Extent.x || !cfg.Extent.y || !cfg.Output.y ||
            (cfg.SamplesPerFrame!=1 && cfg.SamplesPerFrame!=2 && cfg.SamplesPerFrame!=4))
            throw std::invalid_argument("MetalFX requires up to 1440p and 1, 2 or 4 samples per frame");
        owner.CheckMemoryGrowth("MetalFX path frame");
        if (!m_Guided && !m_GuidedPreparation.valid()) {
            auto file=Resources::Resolve("shaders/metal/PathTraceGuided256.metallib");
            m_GuidedPreparation=std::async(std::launch::async,[device=m_Device,file] {
                auto start=Clock::now();
                auto kernel=CreateRef<MetalComputePipeline>(device,file,"integratePaths");
                if (std::getenv("HAZEL_PATH_TRACE")) std::printf("PATH guided_pipeline_us=%.1f\n",US(start));
                return kernel;
            });
        }
        auto ready=[](auto& task) { return task.wait_for(std::chrono::seconds(0))==std::future_status::ready; };
        if (!sequence->Backend) {
            // Serialize preparations across views. Dropping a view never joins a compiler worker.
            if (m_DenoiserWorker.valid() && !ready(m_DenoiserWorker)) return {};
            auto state=CreateRef<MetalSequence>();
            state->Device=owner.Registry().Device();
            state->Config=cfg;
            auto failure=std::exchange(m_DenoiserFailure,MetalDenoiserFailure::None);
            const bool strength=!cfg.SpecularDistance && UseStrengthMask(*root);
            std::packaged_task<Ref<MetalPathDenoiser>()> prepare([device,cfg,strength,failure] {
                return MetalPathDenoiser::Create(device,cfg,strength,failure);
            });
            state->Prepared=prepare.get_future().share();
            m_DenoiserWorker=std::async(std::launch::async,std::move(prepare));
            sequence->Backend=state;
        }
        auto state=std::dynamic_pointer_cast<MetalSequence>(sequence->Backend);
        if (!state || state->Device.lock()!=owner.Registry().Device())
            throw std::invalid_argument("Incompatible MetalFX path device");
        auto expected=state->Config;
        expected.View=cfg.View;
        if (!(expected==cfg)) throw std::invalid_argument("Incompatible MetalFX path history");
        if (!ready(state->Prepared)) return {};
        d.Denoiser=state->Prepared.get();
        if (!m_Guided) {
            if (!ready(m_GuidedPreparation)) return {};
            m_Guided=m_GuidedPreparation.get();
        }
    }
    // Only interactive callers defer preparation. The numerical entry also
    // supports a synchronous first submission for isolated controls.
    const auto& env=root->EnvironmentInstance();
    Ref<MetalPreparation> still;
    if (request.Path && request.Path->Settings.FullExtent.x && request.Path->Preparation) {
        auto& state=request.Path->Preparation->Backend;
        if (!state) state=CreateRef<MetalPreparation>();
        still=std::dynamic_pointer_cast<MetalPreparation>(state);
        if (!still || (still->Resident && still->Seal.lock()!=root))
            throw std::invalid_argument("Still preparation belongs to another revision");
    }
    auto& skyTask=still ? still->SkyWorker : m_SkyWorker;
    auto& skyCache=still ? still->Sky : m_Sky;
    auto prior=still && still->Resident ? still->Resident : owner.m_RayState;
    if (request.Path && request.Path->Interactive && !request.Path->Previous &&
        root->Environment && (env.Lighting || env.Background) &&
        (!prior || prior->Background.lock()!=root->Environment)) {
        if (skyTask.valid()) {
            if (skyTask.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return {};
            auto finished=std::move(skyCache);
            try { skyTask.get(); }
            catch (...) { if (finished && finished->Receipt.Source.lock()==root->Environment) throw; }
            skyCache=std::move(finished);
        }
        if (!skyCache || skyCache->Receipt.Source.lock()!=root->Environment) {
            auto sky=CreateRef<MetalPathSky>();
            sky->Receipt.Source=root->Environment;
            const uint64_t n=root->Environment->Background.Side;
            if (!n || n>device->maxBufferLength()/(6*n*sizeof(PathLighting::SkyCell)))
                throw std::invalid_argument("Path sky exceeds device capacity");
            // Reserve on the device thread. Only the worker writes this
            // unpublished shared allocation, before future::get and commit.
            sky->Cells=d.Upload(owner,6*n*n*sizeof(PathLighting::SkyCell),nullptr);
            skyTask=std::async(std::launch::async,[sky,source=root->Environment] {
                auto start=Clock::now();
                const auto cells=PathLighting::Distribution(source->Background,&sky->Receipt.Integral);
                std::memcpy(sky->Cells->Native->contents(),cells.data(),cells.size()*sizeof(cells[0]));
                sky->Receipt.CompletedCells=cells.size();
                sky->Receipt.Generation=source->Generation;
                if (std::getenv("HAZEL_PATH_TRACE")) std::printf("PATH sky_worker_us=%.1f\n",US(start));
            });
            skyCache=std::move(sky);
            return {};
        }
        // Never admit a failed tail or keep rediscovering it on retry.
        if (!skyCache->Cells || !skyCache->Receipt.Ready(root->Environment,skyCache->Cells->Native->length())) {
            skyCache.reset();
            throw std::invalid_argument("Missing or stale path sky distribution");
        }
        d.PreparedSky=skyCache;
    }
    if (!owner.m_Scene) owner.m_Scene = std::make_shared<MetalScene>(owner,owner.m_GraphStats);
    const auto prepare = Clock::now();
    if (!d.Prepare(*this,owner,*owner.m_Scene,prior.get(),request,result->Metrics) ||
        ((request.Domain==RayDomain::Surface || request.Domain==RayDomain::InspectGeometry) &&
         !d.Admit(*this,*owner.m_Scene,request,result->Metrics))) {
        if (std::getenv("HAZEL_PATH_TRACE")) std::printf("PATH image_prepare_us=%.1f\n",US(prepare));
        return {};
    }
    result->Metrics.PrepareUS = US(prepare);
    const auto capacity = result->Metrics.Capacity;
    const auto pipelineStart=Clock::now();
    auto& kernel = d.Denoiser ? m_Guided : request.Path ? m_Path : !capacity ? m_Query : capacity==32 ? m_Surface32 : m_Surface256;
    if (!d.Denoiser && request.Path && m_PathPreparation.valid() && !PreparePathTracing()) return {};
    if (!kernel) {
        const auto name = request.Path ? "PathTrace256" : capacity ? "RaySurface"+std::to_string(capacity) : "RayQuery";
        kernel = std::make_shared<MetalComputePipeline>(m_Device,
            Resources::Resolve("shaders/metal/"+name+".metallib"),request.Path ? "integratePaths" : "inspectRays");
        result->Metrics.PipelineUS=US(pipelineStart);
    }
    d.Pipeline = NS::RetainPtr(kernel->Native());
    d.Compile(owner,owner.m_Serial,result->Metrics);
    if (owner.m_Inspection) work->InspectionPacket=owner.m_Inspection->Capture(
        d.Work,"ray",owner.m_Serial+1,owner.m_Recording+1);
    if (request.Measure) {
        auto counters = New<MTL4::CounterHeapDescriptor>();
        counters->setType(MTL4::CounterHeapTypeTimestamp);
        counters->setCount(!d.Skin.Writes.empty() ? 7 : d.Denoiser ? (d.GuideCamera ? 6 : 5) : 4);
        NS::Error* error = nullptr;
        d.Counters = NS::TransferPtr(device->newCounterHeap(counters.get(),&error));
        d.Frequency = device->queryTimestampFrequency();
        if (!d.Counters || !d.Frequency) throw std::runtime_error("Ray timing unavailable");
    }
    result->Results.resize(request.Rays.size());
    if (d.Surfaces && !d.BooleanOnly) result->Surfaces.resize(request.Rays.size());
    for (const auto& r : request.Rays) result->Modes.push_back(r.Mode);
    if (cancelled()) return result;
    owner.Account(nullptr,true,work.get());
    owner.SubmitOffscreen({},work);
    owner.m_RayState = d.State;
    if (still) still->Resident=d.State;
    if (request.Path && !request.Path->Previous && std::getenv("HAZEL_PATH_TRACE"))
        std::printf("PATH first_submit instances=%llu images=%llu prepare_us=%.1f\n",
            (unsigned long long)result->Metrics.Instances,(unsigned long long)result->Metrics.Images,result->Metrics.PrepareUS);
    if (d.PreparedSky) {
        d.PreparedSky.reset();
        skyCache.reset();
        if (std::getenv("HAZEL_PATH_TRACE")) std::printf("PATH sky_publish_prepare_us=%.1f\n",result->Metrics.PrepareUS);
    }
    return result;
}
}
