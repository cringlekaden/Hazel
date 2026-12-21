#pragma once
#include "Hazel/Renderer/Graph/RenderGraph.h"
#include <Metal/Metal.hpp>
#include <glm/glm.hpp>
#include "Hazel/Renderer/Drawing/Renderer3DUniforms.h"
#include <vector>
#include <set>

namespace Hazel {
class MetalDevice;
struct MetalGraphMetrics;
struct MetalRenderer2DFrame;
struct MetalRenderer2DDraw;
struct MeshAsset;
struct RenderMesh;
struct SubmittedMesh;
struct RenderRevision;

// One registry lease per backing. A slot becomes writable only after the last
// cache, frame, capture and history reader drops its immutable slice.
struct MetalScenePage;
struct MetalSkin;
struct SkinPose;
class MetalComputePipeline;
struct MetalSceneSlice
{
    std::shared_ptr<MetalScenePage> Page;
    GPU::Handle<GPU::Kind::Buffer, NS::SharedPtr<MTL::Buffer>> Storage;
    size_t Offset, Bytes;
    uint64_t Version;
    std::shared_ptr<MetalSkin> Skin{};
    auto Address() const { return Storage->Native->gpuAddress() + Offset; }
    const void* Data() const { return static_cast<char*>(Storage->Native->contents()) + Offset; }
};
using SceneSlice = std::shared_ptr<const MetalSceneSlice>;
// Output owns its inputs until the final reader retires. Only a committed
// producer installs Ready. Recording deduplicates nested raster packets.
struct MetalSkin
{
    SceneSlice Bind, Palette;
    std::shared_ptr<MetalComputePipeline> Pipeline;
    NS::SharedPtr<MTL4::ArgumentTable> Table;
    std::shared_ptr<const GPU::Receipt> Ready;
    uint64_t Recording=0;
};
struct MetalSkinPass
{
    std::vector<SceneSlice> Writes;
    bool Reads=false;
    void Declare(GPU::Graph&,GPU::Index,const SceneSlice&);
    void Encode(MTL4::CommandBuffer*,uint64_t recording,MetalGraphMetrics&);
    void Submitted(const std::shared_ptr<const GPU::Receipt>&) const;
};
struct MetalCoverageTable
{
    MTL::ResourceID Images[Renderer3DUniforms::CoveragePageSize];
    MTL::ResourceID Samplers[Renderer3DUniforms::CoveragePageSize];
    void Validate(glm::ivec4 indices, size_t offset, size_t images, size_t samplers,
                  MTL::ResourceID texture, MTL::ResourceID sampler) const;
};
struct MetalSceneDraw
{
    SceneSlice Vertices, Indices, Previous, Object, Material, Descriptors, Selection, History, View, Remap;
    std::array<SceneSlice, 8> Lighting;
    unsigned Roles = 0;
    std::array<int32_t, 20> Slots{};
    Renderer3DUniforms::DrawRow Binding{};
    std::weak_ptr<const void> Instance;
};

class MetalScene
{
public:
    MetalScene(MetalDevice&, MetalGraphMetrics&);
    std::pair<SceneSlice,SceneSlice> StaticGeometry(const std::shared_ptr<const MeshAsset>&);
    std::pair<SceneSlice,SceneSlice> Geometry(const std::shared_ptr<const MeshAsset>&,
                                             const std::shared_ptr<const SkinPose>&);
    SceneSlice Material(const RenderMesh&, size_t, const RenderRevision*, const Renderer3DUniforms::MaterialData&);
    void Capture(MetalRenderer2DDraw&, const SubmittedMesh&, size_t, const RenderRevision*);
    void Admit(MetalRenderer2DFrame&);
    SceneSlice VisibilityLighting(const MetalRenderer2DFrame&);
    void Collect();
    void AccountSkins(std::set<const MTL::Allocation*>&) const;
    std::weak_ptr<const MetalSceneSlice> VerticesForTesting(const void*) const;
private:
    struct Entry {
        std::weak_ptr<const void> Source;
        SceneSlice Value;
        uint64_t Epoch = 0, Content = 0;
    };
    enum class Pool { Bind, Vertices, Indices, Object, Material, Descriptors, Selection, History, View, Remap, Lighting };
    using Key = std::tuple<Pool, uintptr_t, uint64_t>;
    std::map<Key,Entry> m_Cache;
    std::map<std::pair<Pool,size_t>,std::vector<std::weak_ptr<MetalScenePage>>> m_Pages;
    std::shared_ptr<MetalComputePipeline> m_Skin;
    MetalDevice& m_Device;
    MetalGraphMetrics& m_Stats;
    uint64_t m_Next = 0;
    bool m_Trace;
    SceneSlice Allocate(Pool, size_t, const void*, const std::shared_ptr<const void>& = {}, uint64_t variant = 0);
};
}
