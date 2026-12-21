#pragma once
#include "Hazel/Renderer/Scene/RayQuery.h"
#include "Hazel/Renderer/Graph/RenderGraph.h"
#include <Metal/Metal.hpp>
#include <set>
#include <array>

namespace Hazel
{
class MetalDevice;
struct MetalGraphMetrics;
class MetalScene;
struct MetalRayState;
// Device-thread cache inside one already completion-gated directional set.
// A plan also leases each buffer directly. An outstanding alias forbids refill.
struct MetalRayBuffers {
    enum Role { InstanceRows, BuildScratch, Query, Results, Sidedness, MaterialTable,
                SurfaceRows, Counters, Count, Transient };
    std::array<GPU::Handle<GPU::Kind::Buffer,NS::SharedPtr<MTL::Buffer>>,Count> Backing;
    static constexpr uint64_t Limit = 4 * 1024 * 1024;
};
struct MetalRayWork
{
    struct Payload;
    uint64_t InspectionPacket=0;
    std::shared_ptr<const struct MetalDirectionalStorage> ReceiverStorage;
    std::shared_ptr<Payload> Data;
    Ref<RayBatch> Result;
    void Encode(MTL4::CommandBuffer*,uint64_t,MetalGraphMetrics&);
    void Submitted(const std::shared_ptr<GPU::Receipt>&);
    void Complete(bool valid);
    std::shared_ptr<MetalRayState> DirectionalState() const;
    bool MatchesDirectional(const struct MetalDirectionalTrial&,uint64_t recording) const;
    void CollectAllocations(std::set<const MTL::Allocation*>&) const;
};
}
