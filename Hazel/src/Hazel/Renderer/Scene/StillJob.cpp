#include "hzpch.h"
#include "StillJob.h"
#include "StillExport.h"
#include "PathTrace.h"
#include "Hazel/Scene/Scene.h"
#include <future>
#include <chrono>
#include <cmath>

namespace Hazel {
namespace {
using Clock=std::chrono::steady_clock;
double Seconds(Clock::time_point start) { return std::chrono::duration<double>(Clock::now()-start).count(); }
static_assert(sizeof(glm::vec3)==12);
}

StillCamera StillCamera::Capture(Scene& scene,glm::uvec2 extent,uint64_t entity)
{
    const auto shot = scene.EvaluateShot(entity,ViewSurface::Full(extent),Scene::Framing::FitStill);
    if (shot.Orthographic || shot.Exposure.Mode == ExposureMode::Automatic)
        throw std::invalid_argument("Use a perspective camera with manual exposure");
    const auto stops = shot.Physical.value_or(PhysicalCamera{}).Log2ExposureGain(shot.Exposure.CompensationStops);
    // Pinhole retains legacy first-primary selection. A sampled marker or
    // implicit primary must never depend on registry iteration order.
    unsigned primaries=0;
    if (!entity || shot.PoseID!=shot.LensID) {
        auto cameras=scene.GetAllEntitiesWith<CameraComponent,IDComponent>();
        for (auto id:cameras)
            if (cameras.get<CameraComponent>(id).Primary && scene.IsEntityValid(cameras.get<IDComponent>(id).ID))
                ++primaries;
    }
    return {shot.View,shot.Projection,stops,shot.PoseID,shot.LensID,shot.Tick,shot.PresentationAlpha,
            shot.Physical,shot.DepthOfField.TrackedSubject!=0,shot.ExposureOverride.has_value(),
            primaries>1,shot.Exposure.CompensationStops};
}

namespace {
constexpr glm::uvec2 ProductionTile{320,144};
void Admit(RendererAPI& API,StillProgress& P) {
    P.AvailableBytes=API.StillHeadroom();
    if (P.RequiredBytes>P.AvailableBytes)
        throw std::runtime_error("Still needs "+std::to_string(P.RequiredBytes)+" bytes of headroom, "+
            std::to_string(P.AvailableBytes)+" available. Close other views or choose a smaller output.");
}
void ValidateImage(RendererAPI& API,const StillSettings& Config,glm::uvec2 Tile,StillProgress& P) {
    const auto size=Config.Extent;
    const auto& camera=Config.Camera;
    const auto& projection=camera.Projection;
    const uint64_t count=uint64_t(size.x)*size.y;
    if (!count || count>UINT32_MAX || !Tile.x || !Tile.y || uint64_t(Tile.x)*Tile.y>1048576 ||
        !Config.Samples || Config.Samples>(1u<<24) || Config.Depth>16)
        throw std::invalid_argument("Use positive dimensions, 1..16777216 spp and depth 0..16");
    if (projection[2][3]!=-1 || projection[3][3]!=0 || !(projection[0][0]>0 && projection[1][1]>0) ||
        !(std::abs(projection[1][1]/projection[0][0]*float(size.y)/float(size.x)-1)<1.e-4f) ||
        !(std::abs(camera.ExposureStops)<=16))
        throw std::invalid_argument("Capture a perspective camera at the requested output aspect with manual exposure");
    for (float d:{glm::determinant(camera.View),glm::determinant(projection)})
        if (!std::isfinite(d) || !d) throw std::invalid_argument("Invalid still camera matrix");
    if (Config.ThinLens) {
        if (camera.AmbiguousPrimary)
            throw std::invalid_argument("Choose a camera by ID or mark exactly one camera Primary for Thin lens.");
        if (!camera.Identity || !camera.LensID || !camera.Physical || !camera.Physical->LensProjection)
            throw std::invalid_argument("Choose a perspective scene camera and enable Frame using lens.");
        if (camera.TrackedFocus)
            throw std::invalid_argument("Clear the tracked subject and set manual focus for Thin lens.");
        const auto& lens=*camera.Physical;
        lens.Validate();
        const double height=lens.ActiveSensorHeightMM(double(size.x)/size.y);
        if (std::abs(projection[1][1]*height/(2*lens.FocalLengthMM)-1)>1.e-4 ||
            camera.ExposureStops!=lens.Log2ExposureGain(camera.CompensationStops))
            throw std::invalid_argument("Capture the physical gate and exposure together.");
        const glm::mat3 axes(camera.View);
        const auto gram=glm::transpose(axes)*axes;
        for (int i=0;i<3;++i)
            if (glm::determinant(axes)<=0 || !(glm::length(gram[i]-glm::mat3(1)[i])<1.e-4f))
                throw std::invalid_argument("Thin lens requires unit scale and a rigid camera hierarchy.");
    }
    P.TotalSamples=count*Config.Samples;
    P.TotalTiles=((size.x-1)/Tile.x+1ull)*((size.y-1)/Tile.y+1ull);
    P.HostBytes=count*sizeof(glm::vec3);
    // RGB32F plus display pixels, filter, deflate and encoded copies. Native allocations
    // additionally pass the registry and actual precommit budgets on every submission.
    P.RequiredBytes=P.HostBytes+count*32+uint64_t(Tile.x)*Tile.y*64+(16ull<<20);
    Admit(API,P);
}
}

uint64_t StillJob::Validate(RendererAPI& api,const StillSettings& config) {
    StillProgress progress;
    ValidateImage(api,config,ProductionTile,progress);
    return progress.RequiredBytes;
}

struct StillJob::State {
    RendererAPI& API;
    Ref<const RenderRevision> Root;
    StillOutput::RevisionIdentity Identity{};
    const StillSettings Config;
    const glm::uvec2 Tile;
    const bool Reverse;
    StillProgress P;
    Ref<void> Lease;
    Ref<std::atomic<bool>> Stop=CreateRef<std::atomic<bool>>(false);
    Ref<PathPreparation> Preparation;
    Ref<const RayBatch> Pending;
    Ref<const PathImage> History;
    std::unique_ptr<glm::vec3[]> Pixels;
    std::future<std::unique_ptr<glm::vec3[]>> Assembly;
    Clock::time_point Start=Clock::now(), RenderStart{}, ExportStart{};
    std::future<void> Writer;
    Ref<StillOutput::Staging> Files;
    double EstimateAt=0, SecondsPerSample=0;
    uint64_t EstimatedSamples=0;
    bool Ready=false;
    State(RendererAPI& api,Ref<const RenderRevision> root,StillSettings c,glm::uvec2 tile,bool reverse)
        : API(api),Root(std::move(root)),Config(std::move(c)),Tile(tile),Reverse(reverse) {}

    void Prepare() {
        if (!Root || !Root->Presentation.SceneReferred || Root->Diagnostic || Root->CaptureOnly || Root->Instances.empty())
            throw std::invalid_argument("A complete scene-referred static revision is required");
        Identity={Root->SceneIdentity,Root->Serial,Root->AcceptedEpoch,
                  ConditionLocals(ProductionLightSampler,Root->LocalLights.size())};
        if (Root->Environment && Root->Environment->GeneratedSky) {
            Identity.DaylightGeneration=Root->Environment->Generation;
            Identity.Sun=Root->Presentation.Daylight.Sun;
            Identity.Hour=Root->SolarTime;
            Identity.Haze=Root->SolarHaze;
            Identity.Aerial=Root->Presentation.Daylight.Aerial;
            Identity.ToSun=Root->SolarAxis;
            if (Root->Light) Identity.Incident=Root->Light->Incident;
        }
        ValidateImage(API,Config,Tile,P);
        const auto count=P.HostBytes/sizeof(glm::vec3);
        Assembly=std::async(std::launch::async,[count] {
            return std::make_unique<glm::vec3[]>(size_t(count));
        });
    }
    void End(StillPhase phase,std::string error={}) {
        P.Phase=phase;
        P.Error=std::move(error);
        P.Remaining=-1;
        Preparation.reset();
        History.reset();
        Pending.reset();
        Files.reset();
        if (!Ready) Pixels.reset();
        // Transport is retired. Export only reads copied metadata and host pixels.
        Root.reset();
        Lease.reset();
    }
    void Collect() {
        auto batch=std::move(Pending);
        if (!batch->Error.empty()) throw std::runtime_error(batch->Error);
        if (batch->Cancelled || *Stop) return End(StillPhase::Cancelled);
        const auto& b=batch->Metrics;
        P.Transport+=b.QueryUS*1e-6;
        P.CPUEncode+=(b.PrepareUS+b.RegisterUS+b.CompileUS+b.EncodeUS)*1e-6;
        P.MaxSubmission=std::max(P.MaxSubmission,b.QueryUS*1e-6);
        P.SumBytes=std::max(P.SumBytes,b.SumBytes);
        P.MeanBytes=std::max(P.MeanBytes,b.MeanBytes);
        P.ScratchBytes=std::max(P.ScratchBytes,b.ScratchBytes);
        P.ResidentBytes=b.ResidentBytes;
        P.Sections=b.Sections;
        P.Images=b.Images;
        P.ImageBytes=b.ImageBytes;
        P.GeometryBytes=b.GeometryBytes;
        P.StructureBytes=b.PrimitiveBytes+b.InstanceBytes;
        P.Builds+=b.BuiltPrimitives+b.BuiltInstances;
        P.Uploads+=b.ImageUploads;
        if (!batch->Image || batch->Image->Samples!=(History ? History->Samples+1 : 1))
            throw std::runtime_error("Reference sample history discontinuity");
        History=batch->Image;
        const auto size=History->Settings.Extent;
        P.PixelSamples+=uint64_t(size.x)*size.y;
        if (History->Samples!=Config.Samples) return;
        const auto origin=History->Settings.TileOrigin;
        const auto* sums=History->Sums();
        if (!sums) throw std::runtime_error("Completed Reference image missing sums");
        for (uint32_t y=0;y<size.y;++y) {
            auto* row=Pixels.get()+size_t(origin.y+y)*Config.Extent.x+origin.x;
            for (uint32_t x=0;x<size.x;++x) row[x]=glm::vec3(sums[y*size.x+x])/float(Config.Samples);
        }
        History.reset();
        P.UpdatedOrigin=origin;
        P.UpdatedExtent=size;
        if (++P.Tiles==P.TotalTiles) {
            if (P.PixelSamples!=P.TotalSamples) throw std::runtime_error("Incomplete still coverage");
            Ready=true;
            End(StillPhase::Completed);
        }
    }
    void Advance() {
        if (P.Phase==StillPhase::Exporting) {
            if (Writer.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
            Writer.get();
            if (*Stop) return End(StillPhase::Cancelled);
            Files->Publish();
            return End(StillPhase::Published);
        }
        API.PollRays();
        if (Assembly.valid()) {
            if (Assembly.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
            Pixels=Assembly.get();
        }
        if (Pending) {
            if (!Pending->Complete) return;
            Collect();
            if (!P.Busy()) return;
        }
        if (*Stop) {
            if (Preparation && Preparation->Backend && Preparation->Backend->Busy()) return;
            return End(StillPhase::Cancelled);
        }
        if (!API.PreparePathTracing()) return;
        const auto size=Config.Extent;
        const uint64_t index=Reverse ? P.TotalTiles-1-P.Tiles : P.Tiles;
        const uint32_t columns=1+(size.x-1)/Tile.x;
        PathSettings cfg;
        cfg.FullExtent=size;
        cfg.TileOrigin=glm::uvec2(uint32_t(index%columns),uint32_t(index/columns))*Tile;
        cfg.Extent=glm::min(Tile,size-cfg.TileOrigin);
        cfg.View=Config.Camera.View;
        cfg.Projection=Config.Camera.Projection;
        cfg.CameraID=Config.Camera.Identity;
        if (Config.ThinLens) {
            cfg.PupilRadius=Config.Camera.PupilRadius();
            cfg.FocusDistance=Config.Camera.Physical->FocusDistance;
        }
        cfg.Depth=Config.Depth;
        cfg.Seed=Config.Seed;
        cfg.Sampler=ProductionLightSampler;
        if (!History) {
            Admit(API,P);
            if (!Preparation) Preparation=CreateRef<PathPreparation>();
        }
        RayRequest request;
        request.Revision=Root;
        request.Domain=RayDomain::Surface;
        request.Cancel=Stop;
        request.Measure=true;
        request.Path=CreateRef<PathRequest>(PathRequest{cfg,History,true,{},false,Preparation});
        Pending=API.InspectRays(request);
        if (Pending && P.Phase==StillPhase::Preparing) {
            P.Preparation=Seconds(Start);
            RenderStart=Clock::now();
            P.Phase=StillPhase::Rendering;
        }
    }
};

StillJob::StillJob(RendererAPI& api,Ref<const RenderRevision> root,StillSettings config)
    : StillJob(api,std::move(root),std::move(config),ProductionTile,false) {}
StillJob::StillJob(RendererAPI& api,Ref<const RenderRevision> root,StillSettings config,glm::uvec2 tile,bool reverse)
    : m(std::make_unique<State>(api,std::move(root),std::move(config),tile,reverse))
{
    try {
        if (api.ViewportSuspended()) throw std::logic_error("Another still is active");
        api.m_Still=m->Lease=CreateRef<int>(0);
        m->Prepare();
    } catch (const std::exception& e) { m->End(StillPhase::Failed,e.what()); }
}
StillJob::~StillJob() {
    Cancel();
    if (m->Writer.valid()) m->Writer.wait();
    // On early destruction the device slot retains all submitted resources through feedback.
}
const StillProgress& StillJob::Status() const { return m->P; }
const glm::vec3* StillJob::Preview() const { return m->Pixels.get(); }
bool StillJob::HasImage() const { return m->Ready; }
void StillJob::Cancel() { if (m->P.Busy()) m->Stop->store(true); }
void StillJob::Poll() {
    auto& p=m->P;
    if (!p.Busy()) return;
    const auto start=Clock::now();
    const bool exporting=p.Phase==StillPhase::Exporting;
    const bool rendering=p.Phase==StillPhase::Rendering;
    const auto previous=p.PixelSamples;
    try { m->Advance(); }
    catch (const std::exception& e) { m->End(StillPhase::Failed,e.what()); }
    p.Elapsed=Seconds(m->Start);
    if (exporting) p.Export=Seconds(m->ExportStart);
    else if (m->RenderStart==Clock::time_point{}) p.Preparation=p.Elapsed;
    else p.Rendering=Seconds(m->RenderStart);
    if (p.Phase==StillPhase::Rendering && p.PixelSamples>previous) {
        // The first submission can include acceleration builds. Start timing at
        // its completion. Weight later windows by actual work, including edges.
        const double interval=p.Rendering-m->EstimateAt;
        if (!previous || interval>=.5) {
            if (previous) {
                const double rate=interval/double(p.PixelSamples-m->EstimatedSamples);
                m->SecondsPerSample=m->SecondsPerSample>0 ? .75*m->SecondsPerSample+.25*rate : rate;
            }
            m->EstimateAt=p.Rendering;
            m->EstimatedSamples=p.PixelSamples;
        }
        // One large tile cannot predict a partial tile's dispatch overhead.
        // Leave very short or two-tile jobs on completed work alone.
        if (m->SecondsPerSample>0 && m->EstimateAt>=1 && p.Tiles>=2)
            p.Remaining=m->SecondsPerSample*double(p.TotalSamples-p.PixelSamples);
    }
    const double poll=Seconds(start);
    p.MaxPoll=std::max(p.MaxPoll,poll);
    if (rendering) p.MaxRenderPoll=std::max(p.MaxRenderPoll,poll);
}
void StillJob::Export(const std::filesystem::path& destination,StillFormat format,std::optional<float> displayStops) {
    if (!m->Ready || m->P.Busy()) throw std::logic_error("Export requires a complete still");
    try {
        Admit(m->API,m->P);
        if (destination.empty()) throw std::invalid_argument("Choose a new output directory");
        m->Files=CreateRef<StillOutput::Staging>();
        m->Files->Destination=std::filesystem::absolute(destination);
        m->Stop->store(false);
        m->P.Error.clear();
        m->P.Export=0;
        m->ExportStart=Clock::now();
        m->P.Phase=StillPhase::Exporting;
        m->Writer=std::async(std::launch::async,[s=m.get(),format,displayStops] {
            StillOutput::Encode(*s->Files,format,s->Config,s->Identity,s->Pixels.get(),*s->Stop,displayStops);
        });
    } catch (const std::exception& e) { m->End(StillPhase::Failed,e.what()); }
}
}
