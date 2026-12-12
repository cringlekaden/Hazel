#pragma once
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <cstddef>
#include "MetalTexture.h"
#include "Hazel/Renderer/RendererAPI.h"
#include "Hazel/Renderer/Resources/Framebuffer.h"
#include "Hazel/Renderer/Scene/DepthOfField.h"
#include "Hazel/Renderer/Scene/CameraMotion.h"
#include "Hazel/Renderer/Scene/WorldPresentation.h"
#include <Metal/Metal.hpp>
#include <memory>
#include <optional>
#include <atomic>
#include <vector>
#include <set>
#include <string>

namespace Hazel {
struct MetalSpatialScaler;
struct MetalFXTemporal;
class MetalShader;
class MetalComputePipeline;
struct MetalAOPass;
struct MetalExposureMeter;
struct MetalTemporalPass;
struct MetalFramebufferAttachments;
struct LocalLightingMetrics;
struct BloomTiming;
struct MetalShutter
{
    std::shared_ptr<const MetalFramebufferAttachments> TileMax, NeighborMax, Filtered;
    std::shared_ptr<MetalShader> Shader;
    ShutterParameters Parameters;
    std::array<NS::SharedPtr<MTL4::ArgumentTable>, 3> Arguments;
    std::shared_ptr<CameraMotionTiming> Timing;
    NS::SharedPtr<MTL4::CounterHeap> Counters;
    uint64_t TimestampFrequency = 0;
};
struct MetalLensEffects
{
    std::shared_ptr<const MetalFramebufferAttachments> HighlightSource, Flare;
    std::shared_ptr<MetalShader> Shader;
    std::shared_ptr<const MetalTextureVersion> Dirt;
    NS::SharedPtr<MTL4::ArgumentTable> Arguments;
    LensPresentation Presentation;
    FlareParameters Parameters;
    std::shared_ptr<LensEffectsTiming> Timing;
    NS::SharedPtr<MTL4::CounterHeap> Counters;
    uint64_t TimestampFrequency = 0;
};
struct MetalDefocus
{
    std::shared_ptr<const MetalFramebufferAttachments> Tiles, DilatedTiles, Prefiltered, Layers;
    std::shared_ptr<MetalShader> TileShader, PrefilterShader, GatherShader;
    DefocusParameters Parameters;
    std::array<NS::SharedPtr<MTL4::ArgumentTable>, 4> Arguments;
    std::shared_ptr<DepthOfFieldTiming> Timing;
    NS::SharedPtr<MTL4::CounterHeap> Counters;
    uint64_t TimestampFrequency = 0;
};
struct MetalBloomPass
{
    std::shared_ptr<const MetalFramebufferAttachments> Source, Fine, Output;
    glm::vec4 Parameters;
    NS::SharedPtr<MTL4::ArgumentTable> Arguments;
};
struct MetalLocalLightPass
{
    std::shared_ptr<const std::vector<uint8_t>> Lights;
    std::vector<uint8_t> Camera;
    std::shared_ptr<MetalComputePipeline> Pipeline;
    NS::SharedPtr<MTL::Buffer> Buffer;
    NS::SharedPtr<MTL::Texture> Tiles;
    NS::SharedPtr<MTL4::ArgumentTable> Arguments;
    unsigned Count = 0, TileSize=16;
    glm::ivec4 Viewport{0};
    NS::SharedPtr<MTL::Buffer> TileStorage;
    NS::SharedPtr<MTL4::CounterHeap> Counters;
    std::shared_ptr<LocalLightingMetrics> Timing;
    uint64_t Frequency=0;
    size_t RowBytes=0;
    bool Resolved=false, Tiled=false, Shadowed=false, SpotShadowed=false, PointShadowed=false;
    void Resolve();
};
struct MetalRenderer2DDraw
{
    std::vector<uint8_t> Vertices;
    std::shared_ptr<MetalLocalLightPass> LocalLights;
    // Indexed production draws retain native geometry and immutable UBO values.
    NS::SharedPtr<MTL::Buffer> MeshVertices, MeshIndices;
    std::array<std::vector<uint8_t>, 8> Uniforms;
    uint32_t FirstIndex = 0;
    bool IndexedMesh = false;
    std::shared_ptr<MetalShader> Shader;
    std::shared_ptr<MetalShader> MultisampleShader;
    RasterState Raster;
    NS::SharedPtr<MTL::DepthStencilState> DepthState;
    uint32_t Count = 0;
    glm::mat4 Camera;
    std::array<std::shared_ptr<const MetalTextureVersion>, 32> Textures;
};
struct MetalRenderer2DFrame
{
    unsigned OpaqueSamples = 1;
    size_t OpaqueDrawCount = 0;
    bool RecordingMultisample = false;
    std::array<NS::SharedPtr<MTL::Texture>,2> OpaqueAttachments;
    ViewSurface Presentation;
    uint32_t Width = 0, Height = 0;
    glm::vec4 Clear{0};
    int32_t ClearEntity = -1;
    std::shared_ptr<MetalShader> OutputShader;
    NS::SharedPtr<MTL::SamplerState> OutputSampler;
    NS::SharedPtr<MTL4::ArgumentTable> OutputArguments;
    bool Readback = true, EditorPicking = false, QueueOrderedProducer = false;
    uint64_t PacketBytes = 0;
    std::shared_ptr<MetalRenderer2DFrame> World, OpticalGuide;
    const MetalFramebufferAttachments& OpticalInputs() const {
        return *(OpticalGuide ? OpticalGuide : World)->Attachments;
    }
    std::shared_ptr<MetalShader> PresentationShader;
    NS::SharedPtr<MTL4::ArgumentTable> PresentationArguments;
    float Exposure = 0, BloomIntensity = 0;
    std::shared_ptr<MetalExposureMeter> ExposureMeter;
    std::optional<MetalDefocus> Defocus;
    std::optional<MetalShutter> Shutter;
    std::optional<MetalLensEffects> Lens;
    ColorPresentation ColorGrade;
    std::shared_ptr<const MetalTextureVersion> ColorLUT;
    std::shared_ptr<std::atomic<bool>> ShutterSubmitted;
    std::shared_ptr<MetalShader> BloomShader;
    std::vector<MetalBloomPass> BloomPasses;
    NS::SharedPtr<MTL::SamplerState> LinearClampSampler;
    NS::SharedPtr<MTL::SamplerState> DefocusFallbackSampler;
    std::shared_ptr<BloomTiming> BloomMetrics;
    NS::SharedPtr<MTL4::CounterHeap> BloomCounters;
    uint64_t BloomTimestampFrequency = 0;
    std::optional<ScreenReflectionResolve> Reflections;
    std::shared_ptr<std::atomic<bool>> SpatialReflectionSubmitted;
    std::array<NS::SharedPtr<MTL::Texture>, 2> ReflectionSamples;
    std::shared_ptr<MetalRenderer2DFrame> PlanarSource;
    std::shared_ptr<MetalRenderer2DFrame> AOSource;
    std::shared_ptr<MetalRenderer2DFrame> ShadowSource, SpotShadowSource, PointShadowSource;
    // Shadow producers are encoded by the opaque packet, before this lighting pass.
    std::array<std::shared_ptr<const MetalFramebufferAttachments>, 3> BorrowedShadows;
    std::shared_ptr<MetalRenderer2DFrame> OpaqueBeforeTransmission, TransmissionLighting;
    std::shared_ptr<const MetalFramebufferAttachments> TransmissionSnapshot;
    std::shared_ptr<MetalAOPass> AO;
    bool OpaqueCoverageSpecialization = false;
    NS::SharedPtr<MTL::Buffer> VisibilityCounts;
    NS::SharedPtr<MTL4::CounterHeap> ReflectionTimestamps;
    uint64_t ReflectionTimestampFrequency = 0, ProfileSerial = 0;
    std::shared_ptr<MetalTemporalPass> Temporal;
    std::shared_ptr<MetalRenderer2DFrame> TemporalSource, MotionSource, CoverageSource;
    std::shared_ptr<MetalRenderer2DFrame> ComputeSource;
    std::shared_ptr<MetalComputePipeline> Compute;
    std::vector<uint8_t> ComputeParameters;
    NS::SharedPtr<MTL4::ArgumentTable> ComputeArguments;
    std::shared_ptr<MetalSpatialScaler> SpatialScaler;
    std::shared_ptr<MetalFXTemporal> FXTemporal;
    std::shared_ptr<std::atomic<bool>> FXSubmitted, FXPredecessor;
    glm::vec2 FXSampleOffset{};
    bool FXReset = true;
    std::shared_ptr<MetalRenderer2DFrame> DisplaySource, SpatialSource;
    std::shared_ptr<MetalShader> SpatialShader;
    NS::SharedPtr<MTL4::ArgumentTable> SpatialArguments;
    NS::SharedPtr<MTL::SamplerState> SpatialSampler;
    std::shared_ptr<MetalShader> OutlineShader;
    int OutlineEntity = -1, OutlineRadius = 0;
    glm::vec4 OutlineColor{0};
    NS::SharedPtr<MTL4::ArgumentTable> OutlineArguments;
    std::vector<MetalRenderer2DDraw> Draws;
    std::vector<std::shared_ptr<MetalLocalLightPass>> LocalLights;
    std::vector<std::shared_ptr<void>> ResourceOwners;
    std::shared_ptr<FramebufferReadback> Result;
    std::vector<glm::vec4> CompletedColor;
    std::vector<int32_t> CompletedEntity;
    std::vector<float> CompletedDepth;
    std::shared_ptr<std::string> FeedbackError = std::make_shared<std::string>();
    std::shared_ptr<std::atomic<bool>> Feedback = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<const MetalFramebufferAttachments> Attachments;
    std::vector<NS::SharedPtr<MTL::Buffer>> Buffers;
    std::vector<NS::SharedPtr<MTL4::ArgumentTable>> Arguments;
    NS::SharedPtr<MTL::ResidencySet> Residency;
    void Complete();
    void ResolveAmbientOcclusionTimings();
    void MarkMipmapsSubmitted() const;
    void CollectAllocations(std::set<const MTL::Allocation*>& allocations) const;
};
}
