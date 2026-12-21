#include "MetalSpatialScaler.h"
#import <MetalFX/MetalFX.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace Hazel {
namespace {
struct Spatial final : MetalSpatialScaler {
    id<MTL4FXSpatialScaler> scaler;
    id<MTLTexture> output;
    MTL::Texture* Output() const override { return (__bridge MTL::Texture*)output; }
    bool Compatible(MTL::Texture* input) const override {
        id<MTLTexture> color = (__bridge id<MTLTexture>)input;
        return color && color.device==output.device && color!=output &&
            color.textureType==MTLTextureType2D && color.sampleCount==1 && color.mipmapLevelCount==1 &&
            color.width==scaler.inputWidth && color.height==scaler.inputHeight &&
            color.width==scaler.inputContentWidth && color.height==scaler.inputContentHeight &&
            color.pixelFormat==scaler.colorTextureFormat && color.pixelFormat==MTLPixelFormatRGBA32Float &&
            (color.usage & scaler.colorTextureUsage)==scaler.colorTextureUsage &&
            scaler.colorProcessingMode==MTLFXSpatialScalerColorProcessingModeLinear &&
            output.width==scaler.outputWidth && output.height==scaler.outputHeight &&
            output.pixelFormat==scaler.outputTextureFormat && output.pixelFormat==MTLPixelFormatRGBA16Float &&
            (output.usage & scaler.outputTextureUsage)==scaler.outputTextureUsage;
    }
    void Encode(MTL4::CommandBuffer* commands, MTL::Texture* input) override {
        scaler.colorTexture = (__bridge id<MTLTexture>)input;
        scaler.outputTexture = output;
        [scaler encodeToCommandBuffer:(__bridge id<MTL4CommandBuffer>)commands];
        scaler.colorTexture = nil;
        scaler.outputTexture = nil;
    }
};
}
std::shared_ptr<MetalSpatialScaler> AcquireSpatialScaler(MetalSpatialPool& pool, MTL::Texture* input,
    unsigned width, unsigned height, std::string& reason)
{
    id<MTLTexture> texture = (__bridge id<MTLTexture>)input;
    if (@available(macOS 26.0, *)) {
        if (![MTLFXSpatialScalerDescriptor supportsMetal4FX:texture.device]) { reason = "device lacks Metal 4 spatial support"; return {}; }
        pool.erase(std::remove_if(pool.begin(), pool.end(), [&](const auto& entry) {
            const auto scaler = static_cast<Spatial&>(*entry).scaler;
            return scaler.inputWidth != texture.width || scaler.inputHeight != texture.height ||
                scaler.outputWidth != width || scaler.outputHeight != height || scaler.colorTextureFormat != texture.pixelFormat;
        }), pool.end());
        for (auto& entry : pool) if (entry.use_count() == 1) return entry;
        const auto start = std::chrono::steady_clock::now();
        const auto bytesBefore = texture.device.currentAllocatedSize;
        auto desc = [MTLFXSpatialScalerDescriptor new];
        desc.inputWidth = texture.width;
        desc.inputHeight = texture.height;
        desc.outputWidth = width;
        desc.outputHeight = height;
        desc.colorTextureFormat = texture.pixelFormat;
        desc.outputTextureFormat = MTLPixelFormatRGBA16Float;
        desc.colorProcessingMode = MTLFXSpatialScalerColorProcessingModeLinear;
        NSError* error = nil;
        auto compiler = [texture.device newCompilerWithDescriptor:[MTL4CompilerDescriptor new] error:&error];
        if (!compiler) { reason = error.localizedDescription.UTF8String ?: "compiler unavailable"; return {}; }
        auto scaler = [desc newSpatialScalerWithDevice:texture.device compiler:compiler];
        if (!scaler) { reason = "unsupported format or extent"; return {}; }
        if ((texture.usage & scaler.colorTextureUsage) != scaler.colorTextureUsage) { reason = "input texture usage"; return {}; }
        auto allocation = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:desc.outputTextureFormat width:width height:height mipmapped:NO];
        allocation.storageMode = MTLStorageModePrivate;
        allocation.usage = scaler.outputTextureUsage | MTLTextureUsageShaderRead;
        auto output = [texture.device newTextureWithDescriptor:allocation];
        if (!output) { reason = "output allocation failed"; return {}; }
        output.label = @"Hazel MetalFX spatial color";
        scaler.inputContentWidth = texture.width;
        scaler.inputContentHeight = texture.height;
        auto entry = std::make_shared<Spatial>();
        entry->scaler = scaler;
        entry->output = output;
        pool.push_back(entry);
        if (std::getenv("HAZEL_METAL_TRACE"))
            std::printf("F31_CREATE input=%lux%lu output=%ux%u pool=%zu init_ms=%.4f output_bytes=%lu native_delta=%lld\n",
                (unsigned long)texture.width, (unsigned long)texture.height, width, height, pool.size(),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-start).count(),
                (unsigned long)output.allocatedSize, (long long)texture.device.currentAllocatedSize-(long long)bytesBefore);
        return entry;
    }
    reason = "requires macOS 26";
    return {};
}
}
