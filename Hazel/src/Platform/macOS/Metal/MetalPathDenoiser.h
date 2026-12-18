#pragma once
#include "MetalTexture.h"
#include "Hazel/Renderer/Scene/PathTrace.h"

namespace Hazel
{
enum class MetalDenoiserFailure { None, Unsupported, Initialization };
struct MetalPathDenoiser
{
    static constexpr size_t Output=size_t(PathPlane::Output);
    using Images=std::array<MetalImageLease,Output+1>;
    std::array<MTL::TextureUsage,Output+1> Usage{};
    static constexpr MTL::PixelFormat Formats[]={
        MTL::PixelFormatRGBA32Float,MTL::PixelFormatR32Float,MTL::PixelFormatRG16Float,
        MTL::PixelFormatRGBA16Float,MTL::PixelFormatRGBA16Float,MTL::PixelFormatRGBA16Float,
        MTL::PixelFormatR16Float,MTL::PixelFormatR32Float,MTL::PixelFormatRGBA16Float};
    static std::shared_ptr<MetalPathDenoiser> Create(MTL::Device*,const PathSettings&,bool strength,MetalDenoiserFailure);
    virtual ~MetalPathDenoiser()=default;
    virtual void Encode(MTL4::CommandBuffer*,MTL::Fence*,const Images&,const PathImage&)=0;
    bool StrengthMask=false;
    uint32_t Completed=0;
    bool InFlight=false, Invalid=false;
};
}
