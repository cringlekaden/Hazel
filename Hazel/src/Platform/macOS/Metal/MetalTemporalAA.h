#pragma once
#include "MetalFramebuffer.h"
#include "Hazel/Renderer/Graph/RenderGraph.h"
#include <optional>
#include <atomic>
namespace Hazel {
struct TemporalTiming;
struct MetalTemporalConstants {
    glm::vec4 ExtentJitter{};
    glm::uvec4 Options{};
    glm::mat4 SkyMotion{1}; // Current stable ray to previous clip, with translation removed.
};
static_assert(sizeof(MetalTemporalConstants)==96,"Temporal constant ABI");
enum class MetalOpaqueResolve { Temporal, Spatial, Coverage, Layered, GeometryComposite };
struct MetalTemporalPipeline {
    NS::SharedPtr<MTL::Library> Library;
    NS::SharedPtr<MTL::ComputePipelineState> State;
    explicit MetalTemporalPipeline(MetalDevice& device, MetalOpaqueResolve mode);
};
struct MetalTemporalHistory {
    std::shared_ptr<const MetalFramebufferAttachments> Color; // RGB radiance / alpha depth, separate exact R32Sint IDs.
    std::shared_ptr<std::atomic<bool>> Submitted;
    std::shared_ptr<const GPU::Receipt> Writer;
};
struct MetalTemporalCounters {
    NS::SharedPtr<MTL4::CounterHeap> Heap;
    uint64_t Frequency=0;
    explicit MetalTemporalCounters(MetalDevice& device);
};
struct MetalTemporalPass {
    std::shared_ptr<MetalTemporalPipeline> Pipeline, GeometryComposite;
    std::shared_ptr<MetalTemporalHistory> Current, Previous;
    std::shared_ptr<std::atomic<bool>> Submitted;
    bool Spatial = false;
    bool Layered = false;
    MetalTemporalConstants Constants;
    NS::SharedPtr<MTL4::ArgumentTable> Arguments, GeometryArguments;
    NS::SharedPtr<MTL4::CounterHeap> Counters;
    std::shared_ptr<MetalTemporalCounters> CounterOwner;
    uint64_t Frequency=0, Serial=0;
    bool Trace=false, TimingsResolved=false;
    std::shared_ptr<TemporalTiming> Timing;
    void ResolveTimings();
private:
    friend class MetalDevice;
    friend class MetalFramebuffer;
    enum class Source { Sample, Motion, Coverage, Previous, Current, Resolved };
    enum class Op { Resolve, Composite, Copy };
    struct Binding {
        Source From{};
        unsigned Plane=0;
        GPU::Access Mode=GPU::Access::Read;
        MTL::Texture* Texture=nullptr;
        MTL::Texture* Actual(const MetalRenderer2DFrame& frame) const;
    };
    struct Step {
        Op Kind{};
        const char* Name=nullptr;
        unsigned Count=0;
        std::array<Binding,18> Slots{};
    };
    struct Program {
        explicit Program(const MetalRenderer2DFrame& frame);
        void Validate(const MetalRenderer2DFrame& frame) const;
        const Step* begin() const { return Steps.data(); }
        const Step* end() const { return begin()+Count; }
        const MetalTemporalHistory* Previous;
        const MetalTemporalHistory* Current;
        const MetalTemporalPipeline* Resolve;
        const MetalTemporalPipeline* Composite;
        unsigned Debug, Count=0;
        std::array<Step,3> Steps{};
    };
    std::optional<const Program> Frozen;
    const Program *Admitted=nullptr, *Bound=nullptr;
    uint64_t Recording=0;
};
}
