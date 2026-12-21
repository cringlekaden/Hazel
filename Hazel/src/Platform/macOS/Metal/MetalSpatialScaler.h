#pragma once
#include <Metal/Metal.hpp>
#include <memory>
#include <string>
#include <vector>

namespace Hazel {
struct MetalFramebufferAttachments;
struct MetalRenderer2DFrame;
struct MetalSpatialScaler {
    // Pool reuse starts only after the previous packet releases the scaler.
    std::weak_ptr<const MetalRenderer2DFrame> Producer;
    const MetalFramebufferAttachments* Source = nullptr;
    MTL::Texture* Color = nullptr;
    bool Matches(const MetalRenderer2DFrame&, unsigned width, unsigned height) const;
    virtual bool Compatible(MTL::Texture*) const = 0;
    std::shared_ptr<const MetalFramebufferAttachments> Attachment;
    virtual ~MetalSpatialScaler() = default;
    virtual MTL::Texture* Output() const = 0;
    virtual void Encode(MTL4::CommandBuffer*, MTL::Texture*) = 0;
};
using MetalSpatialPool = std::vector<std::shared_ptr<MetalSpatialScaler>>;
std::shared_ptr<MetalSpatialScaler> AcquireSpatialScaler(MetalSpatialPool&, MTL::Texture*, unsigned, unsigned, std::string&);
}
