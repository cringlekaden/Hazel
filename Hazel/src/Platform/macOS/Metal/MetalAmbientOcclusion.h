#pragma once
#include "Hazel/Renderer/Scene/SceneSubmission.h"
#include <Metal/Metal.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include <optional>
namespace Hazel {
class MetalDevice;
struct MetalAOPass;
struct MetalRenderer2DFrame;
struct MetalFramebufferAttachments;
struct AmbientOcclusionTiming;
struct MetalAOConstants {
    glm::mat4 InverseVP{1}, WorldToView{1};
    glm::vec4 ExtentRadius{};
    glm::vec4 PositionScaleBias{}; // UV to view XY; perspective multiplies by positive view Z.
    glm::uvec4 Quality{};
};
static_assert(sizeof(MetalAOConstants)==176 && offsetof(MetalAOConstants,WorldToView)==64 &&
    offsetof(MetalAOConstants,ExtentRadius)==128 && offsetof(MetalAOConstants,PositionScaleBias)==144 &&
    offsetof(MetalAOConstants,Quality)==160, "XeGTAO constant ABI");
struct MetalAOPipelines {
    NS::SharedPtr<MTL::Library> Library;
    std::array<NS::SharedPtr<MTL::ComputePipelineState>,9> States;
    explicit MetalAOPipelines(MetalDevice& device, bool upsample);
};
// Queue-ordered private scratch. Submitted packets retain their extent generation.
struct MetalAOResources {
    uint32_t Width=0, Height=0;
    std::shared_ptr<MetalAOPipelines> Pipelines;
    NS::SharedPtr<MTL::Texture> Depth, Raw, Edges, Scratch, Visibility, Upsampled;
    std::array<MTL::Texture*, 6> Textures() const
    {
        return {Depth.get(), Raw.get(), Edges.get(), Scratch.get(), Visibility.get(), Upsampled.get()};
    }
    std::vector<NS::SharedPtr<MTL::Texture>> DepthMips;
    // Recording-local, never a submission receipt or a reason to recycle storage.
    std::weak_ptr<const MetalAOPass> EncodedBy;
    MetalAOResources(MetalDevice& device, std::shared_ptr<MetalAOPipelines> pipelines, uint32_t width, uint32_t height, bool upsample);
};
struct MetalAOCounters {
    NS::SharedPtr<MTL4::CounterHeap> Counters;
    uint64_t TimestampFrequency=0;
    explicit MetalAOCounters(MetalDevice& device);
};
struct MetalAOPass {
    // A fresh packet is the local version even when scratch is reused.
    std::weak_ptr<const MetalRenderer2DFrame> View;
    std::shared_ptr<const MetalRenderer2DFrame> Source;
    std::shared_ptr<const MetalFramebufferAttachments> Planes;
    size_t SourceDraws=0;
    uint64_t Recording=0;
    MTL::Texture* Output=nullptr; // borrowed from Resources
    unsigned DebugView=0;
    MTL::Texture* Selected() const;
    void Validate(const MetalRenderer2DFrame& frame) const;
    std::shared_ptr<MetalAOResources> Resources;
    std::shared_ptr<MetalAOCounters> CounterOwner;
    MetalAOConstants Constants;
    std::shared_ptr<AmbientOcclusionTiming> Timing;
    NS::SharedPtr<MTL4::CounterHeap> Counters;
    uint64_t TimestampFrequency=0;
    bool TimingsResolved=false, Trace=false;
    uint64_t Serial=0, NormalBytes=0;
    void ResolveTimings();
private:
    friend class MetalDevice;
    // Five depth levels, horizon, up to three filters and dense reconstruction.
    static constexpr size_t Capacity=10;
    struct Binding {
        MTL::Texture* View=nullptr;
        MTL::Texture* Backing=nullptr;
        uint32_t First=0, Levels=1;
    };
    struct Dispatch {
        const char* Name=nullptr;
        unsigned Index=0, Pipeline=0, Width=0, Height=0, Timestamp=0, Phase=0;
        std::array<Binding,4> Slots{};
        bool Writes(unsigned slot) const {
            return Pipeline==8 ? slot==3 : slot==1 || (slot==2 && Pipeline>=2 && Pipeline<=5);
        }
    };
    struct Program {
        Program(const MetalAOPass& pass, uint64_t recording);
        bool Matches(const MetalRenderer2DFrame& frame, uint64_t recording) const;
        const Dispatch* begin() const { return Steps.data(); }
        const Dispatch* end() const { return begin()+Count; }

        const MetalAOPass* Owner;
        const MetalRenderer2DFrame* Source;
        const MetalFramebufferAttachments* Planes;
        const MetalAOResources* Scratch;
        const MetalAOPipelines* Pipelines;
        MTL::Texture *Output, *Depth, *Normal;
        unsigned DebugView;
        uint64_t Recording;
        MetalAOConstants Constants;
        std::array<MTL::Texture*,6> Textures;
        std::array<MTL::Texture*,5> Mips{};
        size_t Levels, Count=0, Producer=0;
        std::array<Dispatch,Capacity> Steps{};
    };
    // Re-admission can recompile the same packet. Only the successfully
    // checked instance can supply tables and it is consumed once at encode.
    std::optional<const Program> Frozen;
    const Program* Admitted=nullptr;
    const Program* Bound=nullptr;
    std::array<NS::SharedPtr<MTL4::ArgumentTable>,Capacity> Arguments{};
};
MetalAOConstants AmbientOcclusionConstants(const SceneCameraView& camera, const AmbientOcclusionSettings& settings, uint32_t width, uint32_t height, unsigned temporalPhase = 0);
}
