#pragma once
#include <Metal/Metal.hpp>
#include <memory>
#include <string>
#include <vector>

namespace Hazel {
struct MetalFramebufferAttachments;
struct MetalSpatialScaler {
    std::shared_ptr<const MetalFramebufferAttachments> Attachment;
    virtual ~MetalSpatialScaler() = default;
    virtual MTL::Texture* Output() const = 0;
    virtual void Encode(MTL4::CommandBuffer*, MTL::Texture*) = 0;
};
using MetalSpatialPool = std::vector<std::shared_ptr<MetalSpatialScaler>>;
std::shared_ptr<MetalSpatialScaler> AcquireSpatialScaler(MetalSpatialPool&, MTL::Texture*, unsigned, unsigned, std::string&);
}
