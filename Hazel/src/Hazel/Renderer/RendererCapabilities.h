#pragma once
#include <cstdint>
#include <string>

namespace Hazel {
    // Local extension of public Hazel's renderer/specification architecture.
    // API versions and entry points stay in the backend, outside scene formats.
    struct RendererCapabilities
    {
        std::string Vendor, Device, Driver;
        uint32_t MaxTextureSlots = 0, MaxTextureBindings = 0, MaxTextureSize = 0, MaxCubeSize = 0;
        uint32_t MaxColorAttachments = 0, MaxDrawBuffers = 0;
        uint32_t MaxUniformBindings = 0, MaxUniformBlockBytes = 0, MaxVertexAttributes = 0;
        uint32_t MaxSamples = 0, MaxColorSamples = 0, MaxIntegerSamples = 0, MaxDepthSamples = 0;
        float MinLineWidth = 1.0f, MaxLineWidth = 1.0f;
        bool EditorRayQueries = false;
        bool Metal = false, Compute = false, TemporalAA = false;
        std::string LimitsSource = "Device capabilities";
        std::string ShaderLoading = "Unavailable";
        std::string TargetFormats = "RGBA32F radiance / RGBA16F display-linear (FP32 also supported) / R32Sint ID / Depth24Stencil8; one sample in scene targets";
        std::string Features = "Renderer2D, Renderer3D PBR/IBL, Neutral tone mapping, picking, editor UI";
    };
    struct RendererSettings
    {
        // Includes white; clamped to the device and upstream's 32-slot batch.
        uint32_t TextureSlots = 32;
        bool LimitPresentationTo30FPS = false;
    };
}
