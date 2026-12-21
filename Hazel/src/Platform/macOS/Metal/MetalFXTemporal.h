#pragma once
#include <Metal/Metal.hpp>
#include <memory>
#include <atomic>
#include <string>

namespace Hazel {
// The view owns one ordered history. A packet retains the scaler until retirement.
struct MetalFramebufferAttachments;
struct MetalFXTemporal {
    MetalFXTemporal(unsigned width, unsigned height) : InputWidth(width), InputHeight(height) {}
    // The native descriptor fixes both the content extent and motion scale.
    const unsigned InputWidth, InputHeight;
    std::shared_ptr<const MetalFramebufferAttachments> Attachment;
    std::weak_ptr<std::atomic<bool>> LastSubmitted;
    virtual ~MetalFXTemporal() = default;
    virtual MTL::Texture* Output() const = 0;
    virtual void Encode(MTL4::CommandBuffer*, MTL::Texture* color, MTL::Texture* depth,
        MTL::Texture* motion, MTL::Texture* output, float jitterX, float jitterY, bool reset) = 0;
    static std::shared_ptr<MetalFXTemporal> Create(MTL::Device*, unsigned width, unsigned height,
        unsigned outputWidth, unsigned outputHeight, std::string& reason);
};
}
