#include "MetalPathDenoiser.h"
#import <MetalFX/MetalFX.h>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace Hazel
{
namespace
{
simd_float4x4 NativeMatrix(const glm::mat4& value)
{
    simd_float4x4 native;
    static_assert(sizeof(native)==sizeof(value));
    std::memcpy(&native,&value,sizeof(value));
    return native;
}
struct Denoiser final : MetalPathDenoiser
{
    id<MTL4FXTemporalDenoisedScaler> Scaler;
    void Encode(MTL4::CommandBuffer* commands,MTL::Fence* fence,const Images& images,const PathImage& image) override
    {
        auto texture=[&](PathPlane plane) {
            const auto& lease=images[size_t(plane)];
            return lease ? (__bridge id<MTLTexture>)lease->Native.Texture.get() : nil;
        };
        Scaler.colorTexture=texture(PathPlane::Radiance);
        Scaler.depthTexture=texture(PathPlane::Depth);
        Scaler.motionTexture=texture(PathPlane::Motion);
        Scaler.normalTexture=texture(PathPlane::Normal);
        Scaler.diffuseAlbedoTexture=texture(PathPlane::Diffuse);
        Scaler.specularAlbedoTexture=texture(PathPlane::Specular);
        Scaler.roughnessTexture=texture(PathPlane::Roughness);
        if (image.Settings.SpecularDistance) Scaler.specularHitDistanceTexture=texture(PathPlane::Auxiliary);
        if (StrengthMask) Scaler.denoiseStrengthMaskTexture=texture(PathPlane::Auxiliary);
        Scaler.outputTexture=texture(PathPlane::Output);
        Scaler.fence=(__bridge id<MTLFence>)fence;
        Scaler.shouldResetHistory=image.ResetHistory;
        // A ray through center+j moves the projected image by -j in top-left pixels.
        Scaler.jitterOffsetX=-image.Jitter.x;
        Scaler.jitterOffsetY=-image.Jitter.y;
        Scaler.worldToViewMatrix=NativeMatrix(image.Settings.View);
        glm::mat4 metal(1);
        metal[2][2]=metal[3][2]=.5f;
        Scaler.viewToClipMatrix=NativeMatrix(metal*image.Settings.Projection);
        InFlight=true;
        [Scaler encodeToCommandBuffer:(__bridge id<MTL4CommandBuffer>)commands];
        Scaler.fence=nil;
        Scaler.colorTexture=nil;
        Scaler.depthTexture=nil;
        Scaler.motionTexture=nil;
        Scaler.normalTexture=nil;
        Scaler.diffuseAlbedoTexture=nil;
        Scaler.specularAlbedoTexture=nil;
        Scaler.roughnessTexture=nil;
        Scaler.specularHitDistanceTexture=nil;
        Scaler.denoiseStrengthMaskTexture=nil;
        Scaler.outputTexture=nil;
    }
};
}

std::shared_ptr<MetalPathDenoiser> MetalPathDenoiser::Create(MTL::Device* native,const PathSettings& cfg,bool strength,MetalDenoiserFailure failure)
{
    @autoreleasepool {
        using Descriptor=MTLFXTemporalDenoisedScalerDescriptor;
        id<MTLDevice> device=(__bridge id<MTLDevice>)native;
        if (failure==MetalDenoiserFailure::Unsupported || ![Descriptor supportsMetal4FX:device])
            throw PathDenoiserUnavailable("MetalFX denoising unavailable on this device. Use path-traced reference.");
        const auto lo=[Descriptor supportedInputContentMinScaleForDevice:device];
        const auto hi=[Descriptor supportedInputContentMaxScaleForDevice:device];
        auto scale=glm::vec2(cfg.Output)/glm::vec2(cfg.Extent);
        if (scale.x<lo || scale.y<lo || scale.x>hi || scale.y>hi)
            throw std::invalid_argument("Unsupported MetalFX denoising scale");
        const auto start=std::chrono::steady_clock::now();
        const auto bytes=device.currentAllocatedSize;
        auto d=[Descriptor new];
        d.inputWidth=cfg.Extent.x;
        d.inputHeight=cfg.Extent.y;
        d.outputWidth=cfg.Output.x;
        d.outputHeight=cfg.Output.y;
        auto format=[](PathPlane plane){return MTLPixelFormat(Formats[size_t(plane)]);};
        d.colorTextureFormat=format(PathPlane::Radiance);
        d.depthTextureFormat=format(PathPlane::Depth);
        d.motionTextureFormat=format(PathPlane::Motion);
        d.normalTextureFormat=format(PathPlane::Normal);
        d.diffuseAlbedoTextureFormat=format(PathPlane::Diffuse);
        d.specularAlbedoTextureFormat=format(PathPlane::Specular);
        d.roughnessTextureFormat=format(PathPlane::Roughness);
        d.specularHitDistanceTextureEnabled=cfg.SpecularDistance;
        if (cfg.SpecularDistance) d.specularHitDistanceTextureFormat=format(PathPlane::Auxiliary);
        d.denoiseStrengthMaskTextureEnabled=strength;
        if (strength) d.denoiseStrengthMaskTextureFormat=format(PathPlane::Auxiliary);
        d.outputTextureFormat=format(PathPlane::Output);
        d.autoExposureEnabled=NO;
        NSError* error=nil;
        auto compiler=[device newCompilerWithDescriptor:[MTL4CompilerDescriptor new] error:&error];
        if (!compiler) throw PathDenoiserUnavailable(error.localizedDescription.UTF8String ?: "MetalFX compiler unavailable");
        id<MTL4FXTemporalDenoisedScaler> scaler=failure==MetalDenoiserFailure::Initialization ?
            nil : [d newTemporalDenoisedScalerWithDevice:device compiler:compiler];
        if (!scaler && strength && failure==MetalDenoiserFailure::None) {
            // Optional input support must not prevent ordinary reconstruction.
            strength=false;
            d.denoiseStrengthMaskTextureEnabled=NO;
            d.denoiseStrengthMaskTextureFormat=MTLPixelFormatInvalid;
            scaler=[d newTemporalDenoisedScalerWithDevice:device compiler:compiler];
        }
        if (!scaler) throw PathDenoiserUnavailable("MetalFX denoiser creation failed. Use path-traced reference.");
        scaler.depthReversed=NO;
        scaler.preExposure=1;
        scaler.motionVectorScaleX=1;
        scaler.motionVectorScaleY=1;
        auto result=std::make_shared<Denoiser>();
        result->Scaler=scaler;
        result->StrengthMask=strength;
        result->Usage={scaler.colorTextureUsage,scaler.depthTextureUsage,scaler.motionTextureUsage,
            scaler.normalTextureUsage,scaler.diffuseAlbedoTextureUsage,scaler.specularAlbedoTextureUsage,
            scaler.roughnessTextureUsage,
            strength ? scaler.denoiseStrengthMaskTextureUsage : cfg.SpecularDistance ? scaler.specularHitDistanceTextureUsage : 0,
            scaler.outputTextureUsage};
        if (std::getenv("HAZEL_PATH_TRACE"))
            std::printf("PATH MetalFX %ux%u -> %ux%u scaler_ms=%.3f native_delta=%lld\n",
                cfg.Extent.x,cfg.Extent.y,cfg.Output.x,cfg.Output.y,
                std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),
                (long long)device.currentAllocatedSize-(long long)bytes);
        return result;
    }
}
}
