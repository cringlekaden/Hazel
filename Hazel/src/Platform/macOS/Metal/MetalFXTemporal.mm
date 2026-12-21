#include "MetalFXTemporal.h"
#import <MetalFX/MetalFX.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace Hazel {
namespace {
struct Temporal final : MetalFXTemporal {
    using MetalFXTemporal::MetalFXTemporal;
    id<MTL4FXTemporalScaler> scaler;
    id<MTLTexture> outputTexture;
    MTL::Texture* Output() const override { return (__bridge MTL::Texture*)outputTexture; }
    void Encode(MTL4::CommandBuffer* commands, MTL::Texture* color, MTL::Texture* depth,
        MTL::Texture* motion, MTL::Texture* output, float jitterX, float jitterY, bool reset) override
    {
        scaler.colorTexture = (__bridge id<MTLTexture>)color;
        scaler.depthTexture = (__bridge id<MTLTexture>)depth;
        scaler.motionTexture = (__bridge id<MTLTexture>)motion;
        scaler.outputTexture = (__bridge id<MTLTexture>)output;
        scaler.jitterOffsetX = jitterX;
        scaler.jitterOffsetY = jitterY;
        scaler.reset = reset;
        [scaler encodeToCommandBuffer:(__bridge id<MTL4CommandBuffer>)commands];
        scaler.colorTexture = nil;
        scaler.depthTexture = nil;
        scaler.motionTexture = nil;
        scaler.outputTexture = nil;
    }
};
}

std::shared_ptr<MetalFXTemporal> MetalFXTemporal::Create(MTL::Device* native, unsigned width, unsigned height,
    unsigned outputWidth, unsigned outputHeight, std::string& reason)
{
    id<MTLDevice> device = (__bridge id<MTLDevice>)native;
    if (![MTLFXTemporalScalerDescriptor supportsMetal4FX:device]) {
        reason = "device lacks Metal 4 temporal support";
        return {};
    }
    const float low = [MTLFXTemporalScalerDescriptor supportedInputContentMinScaleForDevice:device];
    const float high = [MTLFXTemporalScalerDescriptor supportedInputContentMaxScaleForDevice:device];
    const double sx = double(outputWidth) / width, sy = double(outputHeight) / height;
    if (sx < low || sy < low || sx > high || sy > high) {
        reason = "unsupported temporal scale ratio";
        return {};
    }
    const auto start = std::chrono::steady_clock::now();
    const auto allocated = device.currentAllocatedSize;
    auto descriptor = [MTLFXTemporalScalerDescriptor new];
    descriptor.inputWidth = width;
    descriptor.inputHeight = height;
    descriptor.outputWidth = outputWidth;
    descriptor.outputHeight = outputHeight;
    descriptor.colorTextureFormat = MTLPixelFormatRGBA32Float;
    descriptor.outputTextureFormat = MTLPixelFormatRGBA16Float;
    descriptor.motionTextureFormat = MTLPixelFormatRGBA32Float;
    descriptor.depthTextureFormat = MTLPixelFormatDepth32Float;
    descriptor.jitteredMotionVectorsEnabled = NO;
    descriptor.autoExposureEnabled = YES;
    NSError* error = nil;
    auto compiler = [device newCompilerWithDescriptor:[MTL4CompilerDescriptor new] error:&error];
    if (!compiler) { reason = error.localizedDescription.UTF8String ?: "compiler unavailable"; return {}; }
    auto scaler = [descriptor newTemporalScalerWithDevice:device compiler:compiler];
    if (!scaler) { reason = "unsupported temporal descriptor"; return {}; }
    const auto inputUsage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    const auto outputUsage = inputUsage | MTLTextureUsageShaderWrite;
    if (((scaler.colorTextureUsage | scaler.depthTextureUsage | scaler.motionTextureUsage) & ~inputUsage) ||
        (scaler.outputTextureUsage & ~outputUsage)) {
        reason = "incompatible temporal texture usage";
        return {};
    }
    scaler.inputContentWidth = width;
    scaler.inputContentHeight = height;
    scaler.motionVectorScaleX = width;
    scaler.motionVectorScaleY = height;
    scaler.depthReversed = NO;
    scaler.preExposure = 1;
    auto result = std::make_shared<Temporal>(width, height);
    auto texture = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:descriptor.outputTextureFormat
        width:outputWidth height:outputHeight mipmapped:NO];
    texture.usage = scaler.outputTextureUsage | MTLTextureUsageShaderRead;
    texture.storageMode = MTLStorageModePrivate;
    result->outputTexture = [device newTextureWithDescriptor:texture];
    if (!result->outputTexture) { reason = "temporal output allocation failed"; return {}; }
    result->outputTexture.label = @"Hazel MetalFX temporal HDR";
    if (std::getenv("HAZEL_METAL_TRACE"))
        std::printf("F32_CREATE input=%ux%u output=%ux%u init_ms=%.4f output_bytes=%lu native_delta=%lld\n",
            width,height,outputWidth,outputHeight,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),
            (unsigned long)result->outputTexture.allocatedSize,(long long)device.currentAllocatedSize-(long long)allocated);
    result->scaler = scaler;
    return result;
}
}
