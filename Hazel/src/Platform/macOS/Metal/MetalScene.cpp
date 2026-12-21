#include "MetalScene.h"
#include "MetalComputePipeline.h"
#include "Hazel/Core/Resources.h"
#include "MetalDevice.h"
#include "MetalRenderer2DFrame.h"
#include "MetalEdgeProbe.h"
#include "MetalShader.h"
#include "Hazel/Renderer/Scene/RenderRevision.h"
#include "Hazel/Renderer/Drawing/Renderer3DUniforms.h"
#include "Hazel/Renderer/Drawing/MeshGeometry.h"
#include <algorithm>
#include <chrono>
#include <cstring>

namespace Hazel {
using namespace Renderer3DUniforms;
using Clock = std::chrono::steady_clock;
struct MetalScenePage
{
    GPU::Handle<GPU::Kind::Buffer, NS::SharedPtr<MTL::Buffer>> Storage;
    std::vector<std::weak_ptr<const MetalSceneSlice>> Slots;
    size_t Next = 0;
};

MetalScene::MetalScene(MetalDevice& device, MetalGraphMetrics& stats)
    : m_Device(device), m_Stats(stats), m_Trace(std::getenv("HAZEL_GRAPH_TRACE") != nullptr) {}

std::weak_ptr<const MetalSceneSlice> MetalScene::VerticesForTesting(const void* owner) const
{
    return m_Cache.at({Pool::Vertices,reinterpret_cast<uintptr_t>(owner),0}).Value;
}

void MetalScene::AccountSkins(std::set<const MTL::Allocation*>& allocations) const
{
    // A suspended view or still can pin an older physical version even when
    // it is absent from this submission. Charge each backing exactly once.
    if (!m_Skin) return;
    for (auto i=m_Cache.begin();i!=m_Cache.end() && std::get<0>(i->first)<=Pool::Vertices;++i) {
        const auto& slice=i->second.Value;
        if (slice->Skin) {
            allocations.insert(slice->Skin->Palette->Storage->Native.get());
            allocations.insert(slice->Skin->Bind->Storage->Native.get());
            allocations.insert(slice->Storage->Native.get());
        } else if (std::get<0>(i->first)==Pool::Bind)
            allocations.insert(slice->Storage->Native.get());
    }
}

// Keep the accepted cascade slice untouched for a late budget refusal.
// The forward consumer uses an explicit mode, including on square targets.
SceneSlice MetalScene::VisibilityLighting(const MetalRenderer2DFrame& frame)
{
    SceneSlice atlas;
    for (const auto& draw : frame.Draws) if (draw.LocalLights && draw.Scene.Remap) {
        const auto& slice=draw.Scene.Lighting[5];
        if (!slice || slice->Bytes!=sizeof(DirectionalShadowData) || (atlas && slice!=atlas))
            throw std::invalid_argument("Directional lighting binding");
        atlas=slice;
    }
    if (!atlas) throw std::invalid_argument("Missing directional consumer");
    DirectionalShadowData data;
    std::memcpy(&data,atlas->Data(),sizeof(data));
    if (data.Range.z!=1) throw std::invalid_argument("Missing cascade fallback");
    data.Range.z=2;
    return Allocate(Pool::Lighting,sizeof(data),&data);
}

void MetalScene::Collect()
{
    for (auto i = m_Cache.begin(); i != m_Cache.end();)
        if (i->second.Source.expired()) i = m_Cache.erase(i);
        else ++i;
    m_Stats.ScenePages = m_Stats.SceneBytes = 0;
    for (auto i = m_Pages.begin(); i != m_Pages.end();) {
        auto& pages = i->second;
        pages.erase(std::remove_if(pages.begin(), pages.end(), [&](auto& weak) {
            auto page = weak.lock();
            if (!page) return true;
            ++m_Stats.ScenePages;
            m_Stats.SceneBytes += page->Storage->Bytes;
            return false;
        }),pages.end());
        if (pages.empty()) i = m_Pages.erase(i);
        else ++i;
    }
}

SceneSlice MetalScene::Allocate(Pool pool, size_t bytes, const void* data,
                               const std::shared_ptr<const void>& owner, uint64_t variant)
{
    const bool stream = pool == Pool::Bind || pool == Pool::Vertices || pool == Pool::Indices;
    const Key key{pool, reinterpret_cast<uintptr_t>(owner.get()), variant};
    if (owner) {
        auto found = m_Cache.find(key);
        if (found != m_Cache.end() && found->second.Source.lock() == owner) {
            auto& slice = found->second.Value;
            if (slice->Bytes == bytes && (stream || !std::memcmp(slice->Data(), data, bytes))) {
                ++(stream ? m_Stats.GeometryHits : m_Stats.RecordHits);
                return slice;
            }
        }
    }
    auto* device = m_Device.NativeDevice();
    if (!bytes || bytes > device->maxBufferLength() || !data)
        throw std::invalid_argument("Scene buffer outside device range");
    // Geometry uses segregated sizes. Large accepted streams get a dedicated
    // page. Record slots are tightly packed to the reflected array stride.
    size_t stride = bytes;
    if (stream && bytes < 65536) {
        stride = 256;
        while (stride < bytes) stride *= 2;
    }
    // Transient motion constants can use free slots alongside persistent draw
    // selections. Keep logical cache keys and per-reader slice leases distinct.
    static_assert(sizeof(MotionData) == sizeof(DrawRow));
    const auto backing = pool == Pool::History ? Pool::Selection : pool;
    auto& pages = m_Pages[{backing,stride}];
    std::shared_ptr<MetalScenePage> page;
    size_t slot = 0;
    for (auto it = pages.rbegin(); it != pages.rend() && !page; ++it) {
        auto candidate = it->lock();
        if (!candidate) continue;
        for (size_t n=0; n<candidate->Slots.size(); ++n) {
            slot = (candidate->Next + n) % candidate->Slots.size();
            if (candidate->Slots[slot].expired()) { page = candidate; break; }
        }
    }
    if (!page) {
        const size_t length = std::max<size_t>(stream ? 65536 : 16384, (stride+16383) & ~size_t(16383));
        page = std::make_shared<MetalScenePage>();
        using Buffer = NS::SharedPtr<MTL::Buffer>;
        page->Storage = m_Device.Registry().Acquire<Buffer>(
            GPU::Identity<GPU::Kind::Buffer>{1,++m_Next,1}, 1, uint64_t(backing), page,
            [&]{ return std::make_pair(length, m_Device.AvailableMemory()); }, [&] {
                auto buffer = NS::TransferPtr(device->newBuffer(length, MTL::ResourceStorageModeShared));
                if (!buffer) throw std::runtime_error("Scene page allocation failed");
                return GPU::Candidate<Buffer>{buffer,buffer->allocatedSize(),0,buffer.get()};
            });
        page->Slots.resize(length/stride);
        pages.push_back(page);
        slot = 0;
        ++m_Stats.ScenePages;
        m_Stats.SceneBytes += page->Storage->Bytes;
        m_Stats.ScenePeak = std::max(m_Stats.ScenePeak, m_Stats.SceneBytes);
    }
    auto slice = std::make_shared<MetalSceneSlice>(MetalSceneSlice{page,page->Storage,slot*stride,bytes,++m_Next});
    page->Slots[slot] = slice;
    page->Next = slot+1;
    auto* out = static_cast<char*>(page->Storage->Native->contents()) + slice->Offset;
    if (pool == Pool::Vertices) {
        static_assert(offsetof(MeshVertex, Joints) == MeshGeometry::VertexStride &&
                      offsetof(MeshVertex, UV1) == 64 && offsetof(MeshVertex, Tangent) == 24);
        const auto* input = static_cast<const MeshVertex*>(data);
        for (size_t i=0; i<bytes/MeshGeometry::VertexStride; ++i)
            std::memcpy(out+i*MeshGeometry::VertexStride, input+i, MeshGeometry::VertexStride);
    } else std::memcpy(out,data,bytes);
    if (owner) m_Cache[key] = {owner,slice};
    if (stream) { ++m_Stats.Streams; m_Stats.GeometryBytes += bytes; }
    else if (pool == Pool::Descriptors) m_Stats.DescriptorBytes += bytes;
    else { ++m_Stats.Records; m_Stats.RecordBytes += bytes; }
    return slice;
}

namespace {
template<class T> void ReadBlock(T& value, std::vector<uint8_t>& bytes)
{
    if (bytes.size() != sizeof(T)) throw std::invalid_argument("Invalid scene uniform binding");
    std::memcpy(&value, bytes.data(), sizeof(T));
    bytes.clear();
}
}

std::pair<SceneSlice,SceneSlice> MetalScene::StaticGeometry(const std::shared_ptr<const MeshAsset>& asset)
{
    const auto& geometry = asset->Geometry;
    auto cached = m_Cache.find({Pool::Indices,reinterpret_cast<uintptr_t>(asset.get()),0});
    if (cached == m_Cache.end() || cached->second.Source.expired()) geometry.Validate();
    auto indices = Allocate(Pool::Indices,geometry.Indices.size()*4,geometry.Indices.data(),asset);
    return {Allocate(Pool::Vertices,geometry.Vertices.size()*MeshGeometry::VertexStride,geometry.Vertices.data(),asset),indices};
}

std::pair<SceneSlice,SceneSlice> MetalScene::Geometry(const std::shared_ptr<const MeshAsset>& asset,
                                                      const std::shared_ptr<const SkinPose>& pose)
{
    if (!pose) return StaticGeometry(asset);
    const auto& g=asset->Geometry;
    if (pose->Envelope->Source!=&g || !g.Skeleton || pose->Envelope->Rig!=g.Skeleton ||
        pose->Palette.size()!=g.Skeleton->Info().Joints.size())
        throw std::invalid_argument("Skin palette does not belong to the accepted topology");
    const auto indices=Allocate(Pool::Indices,g.Indices.size()*4,g.Indices.data(),asset);
    const Key key{Pool::Vertices,reinterpret_cast<uintptr_t>(pose.get()),0};
    auto cached=m_Cache.find(key);
    if (cached!=m_Cache.end() && cached->second.Source.lock()==pose) {
        ++m_Stats.GeometryHits;
        return {cached->second.Value,indices};
    }
    auto* device=m_Device.NativeDevice();
    if (!m_Skin) m_Skin=std::make_shared<MetalComputePipeline>(device,
        Resources::Resolve("shaders/metal/Skin.metallib"),"skinVertices");
    static_assert(sizeof(MeshVertex)==104 && offsetof(MeshVertex,Joints)==72 && offsetof(MeshVertex,Weights)==88);
    auto skin=std::make_shared<MetalSkin>();
    skin->Pipeline=m_Skin;
    skin->Bind=Allocate(Pool::Bind,g.Vertices.size()*sizeof(MeshVertex),g.Vertices.data(),asset);
    // One allocation per produced stream. Append dimensions after the palette
    // in a host page aligned for both float4 and uint2 reads.
    const auto paletteBytes=pose->Palette.size()*sizeof(glm::mat4);
    std::vector<glm::vec4> data(1+4*pose->Palette.size());
    std::memcpy(data.data(),pose->Palette.data(),paletteBytes);
    glm::uvec2 size(g.Vertices.size(),pose->Palette.size());
    std::memcpy(&data.back(),&size,sizeof(size));
    skin->Palette=Allocate(Pool::Bind,data.size()*16,data.data());
    const size_t bytes=g.Vertices.size()*MeshGeometry::VertexStride;
    using Buffer=NS::SharedPtr<MTL::Buffer>;
    auto storage=m_Device.Registry().Allocate<GPU::Kind::Buffer,Buffer>((bytes+16383)&~size_t(16383),
        m_Device.AvailableMemory(),[&] {
            auto b=NS::TransferPtr(device->newBuffer(bytes,MTL::ResourceStorageModeShared));
            if (!b) throw std::runtime_error("Skin vertex allocation failed");
            return GPU::Candidate<Buffer>{b,b->allocatedSize(),0,b.get()};
        });
    auto desc=NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
    desc->setMaxBufferBindCount(4);
    desc->setInitializeBindings(true);
    NS::Error* error=nullptr;
    skin->Table=NS::TransferPtr(device->newArgumentTable(desc.get(),&error));
    if (!skin->Table) throw std::runtime_error("Skin argument allocation failed");
    skin->Table->setAddress(skin->Bind->Address(),0);
    skin->Table->setAddress(skin->Palette->Address(),1);
    skin->Table->setAddress(storage->Native->gpuAddress(),2);
    skin->Table->setAddress(skin->Palette->Address()+paletteBytes,3);
    auto output=std::make_shared<MetalSceneSlice>(MetalSceneSlice{{},storage,0,bytes,++m_Next,skin});
    m_Cache[key]={pose,output};
    m_Stats.PaletteBytes+=paletteBytes;
    return {output,indices};
}

void MetalSkinPass::Declare(GPU::Graph& graph,GPU::Index id,const SceneSlice& slice)
{
    using namespace GPU;
    if (!slice->Skin) return;
    Reads=true;
    auto& skin=*slice->Skin;
    auto& result=graph.Resources.at(id);
    if (result.Ready!=Origin::Host) return;
    result.Producer=skin.Ready;
    result.Ready=skin.Ready ? Origin::Queue : Origin::Produced;
    if (skin.Ready) return;
    Pass pass{"skeletal deformation",Operation::Compute,{}};
    for (const auto& input:{skin.Bind,skin.Palette}) {
        Index i=0;
        while (i<graph.Resources.size() && graph.Resources[i].Storage!=input->Storage) ++i;
        if (i==graph.Resources.size())
            graph.Resources.push_back({input->Storage,Origin::Host,input->Storage->Native->length()});
        pass.Uses.push_back({i,{input->Offset,input->Bytes},Access::Read,Stage::Compute,Usage::Storage});
    }
    pass.Uses.push_back({id,{0,slice->Bytes},Access::Write,Stage::Compute,Usage::Storage});
    graph.Passes.push_back(std::move(pass));
    Writes.push_back(slice);
}

void MetalSkinPass::Encode(MTL4::CommandBuffer* commands,uint64_t recording,MetalGraphMetrics& metrics)
{
    MTL4::ComputeCommandEncoder* encoder=nullptr;
    for (const auto& slice:Writes) {
        auto& skin=*slice->Skin;
        if (skin.Ready || skin.Recording==recording) continue;
        if (!encoder) encoder=commands->computeCommandEncoder();
        encoder->setComputePipelineState(skin.Pipeline->Native());
        encoder->setArgumentTable(skin.Table.get());
        encoder->dispatchThreads({slice->Bytes/MeshGeometry::VertexStride,1,1},{64,1,1});
        if (auto* probe=C1::active; probe && probe->atlas &&
            probe->atlas->Draws.front().Scene.Vertices==slice) {
            probe->dispatched=recording;
            probe->Log("dispatch","recording=%llu vertices=%zu",C1::Probe::U(recording),slice->Bytes/MeshGeometry::VertexStride);
        }
        skin.Recording=recording;
        ++metrics.SkinDispatches;
        metrics.SkinBytes+=slice->Bytes;
    }
    if (encoder) encoder->endEncoding();
}

void MetalSkinPass::Submitted(const std::shared_ptr<const GPU::Receipt>& receipt) const
{
    for (const auto& slice:Writes)
        if (!slice->Skin->Ready) slice->Skin->Ready = slice->Storage->LastWriter = receipt;
}

SceneSlice MetalScene::Material(const RenderMesh& mesh, size_t primitive, const RenderRevision* root,
                               const MaterialData& forward)
{
    const auto& material = mesh.Materials.at(primitive);
    const auto& part = mesh.Geometry->Geometry.Primitives.at(primitive);
    const auto binding = mesh.Bindings.empty() ? AcceptedRecord{} : mesh.Bindings.at(primitive);
    const Key key{Pool::Material,reinterpret_cast<uintptr_t>(material.get()),part.Attributes};
    ++m_Stats.MaterialLookups;
    const auto cachedMaterial = m_Cache.find(key);
    if (root && cachedMaterial != m_Cache.end() && cachedMaterial->second.Source.lock() == material &&
        cachedMaterial->second.Epoch == root->SceneIdentity && cachedMaterial->second.Content == binding.Content) {
        ++m_Stats.MaterialHits;
        ++m_Stats.RecordHits;
        return cachedMaterial->second.Value;
    }
    const auto record = PackMaterial(forward,mesh,primitive,root);
    auto value = Allocate(Pool::Material,sizeof(record),&record,material,part.Attributes);
    auto& entry = m_Cache.at(key);
    entry.Epoch = root ? root->SceneIdentity : 0;
    entry.Content = binding.Content;
    return value;
}

void MetalScene::Capture(MetalRenderer2DDraw& draw, const SubmittedMesh& mesh, size_t primitive,
                         const RenderRevision* root)
{
    const auto start = m_Trace ? Clock::now() : Clock::time_point{};
    auto& scene = draw.Scene;
    const auto& geometry = mesh.Geometry->Geometry;
    const auto& part = geometry.Primitives.at(primitive);
    const auto& material = mesh.Materials.at(primitive);
    const bool motion = draw.Shader->Artifact().Name == "MotionPBR";
    const auto& topology = mesh.Topology;
    const auto binding = mesh.Bindings.empty() ? AcceptedRecord{} : mesh.Bindings.at(primitive);
    std::shared_ptr<const void> instance;
    if (!root && (mesh.Instance.Epoch || mesh.Instance.Slot || mesh.Instance.Generation ||
                  mesh.InstanceContent || mesh.Topology.Slot || !mesh.Bindings.empty()))
        throw std::invalid_argument("Published mesh submitted without its render revision");
    if (root) {
        const auto* accepted = root->Resolve(mesh.Instance);
        auto matches = [&](const AcceptedRecord& a, const AcceptedRecord& b) {
            return a.Slot && a.Generation && a.Generation <= a.Content && a.Content <= root->Serial &&
                   a.Slot == b.Slot && a.Generation == b.Generation && a.Content == b.Content;
        };
        if (!accepted || accepted->Content != mesh.InstanceContent || root->SceneIdentity != mesh.Instance.Epoch || accepted->Draw.Identity != mesh.Identity ||
            accepted->Draw.World != mesh.World || accepted->Draw.Normal != mesh.Normal ||
            accepted->Draw.Handedness != mesh.Handedness || accepted->Draw.Picking != mesh.Picking ||
            accepted->Draw.Geometry != mesh.Geometry || accepted->Draw.Posed != mesh.Posed ||
            accepted->Draw.Materials.at(primitive) != material || !matches(accepted->Draw.Topology,topology) ||
            !matches(accepted->Draw.Bindings.at(primitive),binding))
            throw std::invalid_argument("Stale scene instance, topology or material binding");
        instance = root->Instances.at(root->Slots.at(mesh.Instance.Slot));
    }
    if (!material || !part.IndexCount || part.IndexCount%3 || part.FirstIndex != draw.FirstIndex ||
        part.IndexCount != draw.Count || uint64_t(part.FirstIndex)+part.IndexCount > geometry.Indices.size())
        throw std::invalid_argument("Invalid scene primitive range");
    std::tie(scene.Vertices,scene.Indices)=Geometry(mesh.Geometry,mesh.Posed);
    if (motion) {
        scene.Previous=mesh.PreviousPose ? Geometry(mesh.Geometry,mesh.PreviousPose).first : scene.Vertices;
        const auto vertexBytes=scene.Vertices->Bytes;
        if (scene.Previous != scene.Vertices) m_Stats.PreviousBytes += vertexBytes;
        auto& history = draw.Uniforms[5];
        scene.History = Allocate(Pool::History,history.size(),history.data());
        history.clear();
    }
    draw.MeshVertices = scene.Vertices->Storage->Native;
    draw.MeshIndices = scene.Indices->Storage->Native;
    InstanceRow row{};
    ReadBlock(row.Transform,draw.Uniforms[3]);
    row.Epoch = mesh.Instance.Epoch;
    row.Entity = mesh.Identity;
    row.Instance = mesh.Instance.Slot;
    row.Generation = mesh.Instance.Generation;
    row.Geometry = topology.Slot;
    row.GeometryGeneration = topology.Generation;
    row.Topology = topology.Content;
    row.Format = 1; // interleaved 72-byte MeshGeometry, canonical uint32 indices
    row.Vertices = scene.Vertices->Version;
    row.Indices = scene.Indices->Version;
    row.VertexOffset = scene.Vertices->Offset;
    row.IndexOffset = scene.Indices->Offset;
    row.VertexCount = geometry.Vertices.size();
    row.IndexCount = geometry.Indices.size();
    scene.Object = Allocate(Pool::Object,sizeof(row),&row,instance);
    MaterialData forward;
    ReadBlock(forward,draw.Uniforms[4]);
    scene.Material = Material(mesh,primitive,root,forward);
    auto& selection = scene.Binding;
    selection.Indices = {int(scene.Material->Offset/sizeof(SceneMaterial)),0,0,int(primitive)};
    selection.Slot = part.Slot;
    selection.Material = binding.Slot;
    selection.Generation = binding.Generation;
    selection.InstanceVersion = scene.Object->Version;
    selection.MaterialVersion = scene.Material->Version;
    selection.Previous = scene.Previous ? scene.Previous->Version : 0;
    selection.First = part.FirstIndex;
    selection.Count = part.IndexCount;
    selection.Attributes = part.Attributes;
    selection.Stride = MeshGeometry::VertexStride;
    scene.Instance = instance;
    if (m_Trace) m_Stats.SceneUS += std::chrono::duration<double,std::micro>(Clock::now()-start).count();
}

void MetalCoverageTable::Validate(glm::ivec4 i, size_t offset, size_t images, size_t samplers,
                                  MTL::ResourceID texture, MTL::ResourceID sampler) const
{
    if (i.x < 0 || size_t(i.x)*sizeof(SceneMaterial) != offset || i.w < 0 ||
        images > CoveragePageSize || samplers > CoveragePageSize ||
        unsigned(i.y) >= images || unsigned(i.z) >= samplers)
        throw std::invalid_argument("Scene selection outside admitted page");
    if (std::memcmp(&Images[i.y],&texture,sizeof(texture)) ||
        std::memcmp(&Samplers[i.z],&sampler,sizeof(sampler)))
        throw std::invalid_argument("Stale indexed image or sampler binding");
}

void MetalScene::Admit(MetalRenderer2DFrame& frame)
{
    SceneSlice view;
    std::array<SceneSlice, 8> lighting;
    static_assert(MaterialTextureCount == 19 && ForwardMaterialTextureCount == 17);
    const auto limit = m_Device.NativeDevice()->maxArgumentBufferSamplerCount();
    if (m_Device.NativeDevice()->argumentBuffersSupport() != MTL::ArgumentBuffersTier2 ||
        limit < CoveragePageSize || m_Device.NativeDevice()->maxBufferLength() < 16 * CoveragePageSize)
        throw std::runtime_error("Coverage requires Tier 2 and 32 argument samplers, available " + std::to_string(limit));
    static_assert(sizeof(MetalCoverageTable) == 512 && offsetof(MetalCoverageTable, Samplers) == 256);
    MetalCoverageTable table{};
    size_t images = 0, samplers = 0;
    std::vector<MetalRenderer2DDraw*> pending;
    auto publish = [&] {
        if (pending.empty()) return;
        // Complete unused tails with an admitted binding. No missing role
        // or out-of-range selector can resolve through the unused tail.
        std::fill(table.Images+images,std::end(table.Images),table.Images[0]);
        std::fill(table.Samplers+samplers,std::end(table.Samplers),table.Samplers[0]);
        auto descriptors = Allocate(Pool::Descriptors,sizeof(table),&table);
        for (auto* packet : pending) {
            auto* draw = &packet->Scene;
            auto& row = draw->Binding;
            const auto i = row.Indices;
            for (unsigned role = 0; role < MaterialTextureCount; ++role) {
                if (!(draw->Roles & (1u << role))) continue;
                const auto& binding = packet->Textures[role];
                const auto pair = draw->Slots[role];
                table.Validate({i.x,pair & 255,pair >> 8,i.w},draw->Material->Offset,images,samplers,
                               binding->Texture->gpuResourceID(),binding->Sampler->gpuResourceID());
            }
            if (row.InstanceVersion != draw->Object->Version || row.MaterialVersion != draw->Material->Version)
                throw std::invalid_argument("Stale scene row version");
            // A view can compact the same logical bindings into a different
            // page order. Immutable byte comparison protects earlier readers.
            const bool optical = packet->Shader->Artifact().Name == "TransmissionResolve";
            const uint64_t variant = uint32_t(i.w) | (draw->History ? 2ull : packet->LocalLights ? 3ull :
                                                      optical ? 4ull : 1ull)<<32;
            if (optical || packet->LocalLights)
                draw->Remap = Allocate(Pool::Remap,sizeof(draw->Slots),draw->Slots.data(),draw->Instance.lock(),variant);
            draw->Selection = Allocate(Pool::Selection,sizeof(row),&row,draw->Instance.lock(),variant);
            draw->Descriptors = descriptors;
        }
        ++m_Stats.DescriptorPages;
        m_Stats.Images += images;
        m_Stats.Samplers += samplers;
        images = samplers = 0;
        pending.clear();
    };
    auto lookup = [](const MTL::ResourceID* rows, size_t count, MTL::ResourceID id) {
        for (size_t i=0; i<count; ++i)
            if (!std::memcmp(rows+i,&id,sizeof(id))) return i;
        return count;
    };
    for (auto& draw : frame.Draws) {
        if (!draw.IndexedMesh || !draw.Shader->Artifact().Direct()) continue;
        auto& scene = draw.Scene;
        const auto& version = draw.Textures[0];
        if (!version || !version->Texture || !version->Sampler || !scene.Material || !scene.Object)
            throw std::invalid_argument("Incomplete coverage binding");
        auto& camera = draw.Uniforms[2];
        if (camera.size() != sizeof(ViewData)) throw std::invalid_argument("Invalid coverage camera block");
        if (!view || std::memcmp(view->Data(),camera.data(),camera.size()))
            view = Allocate(Pool::View,camera.size(),camera.data());
        scene.View = view;
        camera.clear();
        for (unsigned slot : {0u,1u,5u,6u}) {
            auto& bytes = draw.Uniforms[slot];
            if (bytes.empty()) continue;
            auto& previous = lighting[slot];
            if (!previous || previous->Bytes != bytes.size() || std::memcmp(previous->Data(),bytes.data(),bytes.size()))
                previous = Allocate(Pool::Lighting,bytes.size(),bytes.data());
            scene.Lighting[slot] = previous;
            bytes.clear();
        }
        // A primitive cannot straddle two pages. Roll back the tentative
        // tail before publishing a full page, then retry the whole closure.
        auto admit = [&] {
            for (unsigned role = 0; role < MaterialTextureCount; ++role) {
                if (!(scene.Roles & (1u << role))) continue;
                const auto& binding = draw.Textures[role];
                if (!binding || !binding->Texture || !binding->Sampler)
                    throw std::invalid_argument("Missing scene material role");
                const auto image = binding->Texture->gpuResourceID();
                const auto sampler = binding->Sampler->gpuResourceID();
                size_t x = lookup(table.Images,images,image);
                size_t y = lookup(table.Samplers,samplers,sampler);
                if (x == CoveragePageSize || y == CoveragePageSize) return false;
                if (x == images) table.Images[images++] = image;
                if (y == samplers) table.Samplers[samplers++] = sampler;
                scene.Slots[role] = int(x | (y << 8));
            }
            return true;
        };
        const auto oldImages = images, oldSamplers = samplers;
        if (!admit()) {
            images = oldImages;
            samplers = oldSamplers;
            publish();
            if (!admit()) throw std::invalid_argument("Material exceeds raster page capacity");
        }
        scene.Binding.Indices.y = scene.Slots[0] & 255;
        scene.Binding.Indices.z = scene.Slots[0] >> 8;
        pending.push_back(&draw);
    }
    publish();
}
}
