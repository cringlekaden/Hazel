#pragma once
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <cstddef>
#include "MetalTexture.h"
#include "MetalScene.h"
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
enum class MetalTemporalRole;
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
    MTL::Texture *Input, *Detail, *Target;
};

struct MetalRenderer2DFrame;
// One immutable per-view sequence. Scratch can have the same backing in the
// next recording. The packet and step position identify the required write.
struct MetalBloomProgram
{
    const MetalRenderer2DFrame *View, *Guide;
    std::vector<MetalBloomPass> Steps;
    size_t Required, Highlight;
    MTL::Texture *Terminal, *Flare = nullptr;
    NS::UInteger Instances = 0; // zero selects the full-screen flare triangle
    float Intensity;
    static MTL::ResourceID Binding(MTL::Texture* actual, MTL::Texture* expected);
};
struct MetalLocalLightPass
{
    std::shared_ptr<const std::vector<uint8_t>> Lights;
    std::vector<uint8_t> Camera;
    std::shared_ptr<MetalComputePipeline> Pipeline;
    NS::SharedPtr<MTL::Buffer> Buffer;
    NS::SharedPtr<MTL::Texture> Tiles;
    NS::SharedPtr<MTL::Buffer> CullCamera, CullExtent;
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
    MetalSceneDraw Scene;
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
struct MetalRenderer2DFrame;
struct MetalRayWork;
struct RenderRevision;
struct MetalDirectionalStorage;
struct MetalDirectionalTrial {
    std::shared_ptr<MetalDirectionalTrial> ShadowFallback;
    std::shared_ptr<MetalDirectionalStorage> Storage;
    std::array<std::shared_ptr<MetalRenderer2DFrame>,2> Receivers;
    std::shared_ptr<const RenderRevision> Revision;
    glm::vec3 Direction, Error;
    float Limit;
    bool Count;
    bool Shadow=true;
    bool Mirror=false;
    int Panel=-1;
    glm::vec3 Eye{};
    glm::mat4 VP{1};
    float Spread=0;
    std::weak_ptr<MetalRenderer2DFrame> Resolve;
    NS::SharedPtr<MTL::Buffer> ResolveUniform;
    NS::SharedPtr<MTL::Texture> Output;
    std::shared_ptr<MetalRayWork> Work;
};
// Immutable, packet-local execution order. The frame retains the world, all
// attachment generations and pipelines through event and feedback.
struct MetalCameraProgram
{
    using Frame = MetalRenderer2DFrame;
    using Generation = MetalFramebufferAttachments;
    enum class Effect { Meter, Shutter, Focus };
    struct Step {
        const char* Name;
        Effect Owner;
        unsigned Index, Groups;
        const Generation* Output;
        std::shared_ptr<MetalShader> Shader;
        std::array<MTL::Texture*,9> Inputs;
        unsigned Reads; // Exclude bound fallbacks and disabled reads.
        MTL::ResourceID Binding(unsigned slot, MTL::Texture* actual) const;
    };
    explicit MetalCameraProgram(const Frame& frame);
    bool Matches(const Frame& frame) const;
    MTL::ResourceID Export(unsigned slot, MTL::Texture* actual, bool layers) const;
    std::vector<Step> Steps;
    size_t ShutterStart = 0, FocusStart = 0;
    std::array<MTL::Texture*,9> Exports{};
private:
    using Planes = std::array<std::shared_ptr<const Generation>,13>;
    static Planes Capture(const Frame& frame);
    const Frame *Target, *World, *Guide, *Vectors;
    Planes Owners;
    std::shared_ptr<std::atomic<bool>> Prior, Next;
};

struct MetalRenderer2DFrame
{
    // Independent recording provenance. A later change to a ray packet
    // must never select another valid generation for this view.
    std::shared_ptr<const RenderRevision> RecordedMirrorRoot;
    std::shared_ptr<MetalDirectionalTrial> Trial;
    uint64_t StoredReceiver = 0;
    // Lowered graph work. Draw tables retain all sampled versions.
    std::vector<MetalImageLease> Generate;
    // Drawable callbacks may arrive before or after GPU retirement. A
    // ticket owns no GPU resource and cannot advance a replacement view.
    struct PathTicket {
        std::weak_ptr<std::atomic<uint32_t>> Progress;
        uint32_t Samples=0;
        std::atomic<unsigned> Seen{0};
        enum : unsigned { Retired=1, Visible=2 };
        void Signal(unsigned event) {
            if ((Seen.fetch_or(event)|event)!=(Retired|Visible)) return;
            if (auto progress=Progress.lock()) {
                auto old=progress->load();
                while (old<Samples && !progress->compare_exchange_weak(old,Samples)) {}
            }
        }
    };
    std::shared_ptr<PathTicket> Path;
    MetalSkinPass Skin;
    bool WaitForDispatch = false, WaitForMips = false, WaitForSurfaceInputs = false;
    // Borrowed for planning and encoding only. This frame retains all owners.
    using SurfaceInputs = std::array<std::pair<unsigned, MTL::Texture*>, 7>;
    SurfaceInputs InputsFor(const MetalRenderer2DDraw&) const;
    unsigned OpaqueSamples = 1;
    size_t OpaqueDrawCount = 0;
    bool RecordingMultisample = false;
    std::array<NS::SharedPtr<MTL::Texture>,2> OpaqueAttachments;
    struct WorldInputs {
        const MetalRenderer2DFrame *Sharp, *Guide;
        const MetalFramebufferAttachments *Source, *Target;
        const MetalTextureVersion *Dirt, *Grade;
        bool Warp;
        bool Matches(const MetalRenderer2DFrame&) const;
        MTL::ResourceID Binding(unsigned, MTL::Texture*) const;
    };
    struct PlayerInputs {
        ViewSurface Fit;
        const MetalFramebufferAttachments* Source;
        const MetalSpatialScaler* Scaler;
        MTL::Texture* Color;
        bool Matches(const MetalRenderer2DFrame&) const;
        MTL::ResourceID Binding(unsigned, MTL::Texture*) const;
    };
    std::unique_ptr<const WorldInputs> Composition;
    std::unique_ptr<const PlayerInputs> Player;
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
    std::unique_ptr<const MetalCameraProgram> CameraProgram;
    const MetalCameraProgram* CameraAdmitted = nullptr;
    std::optional<MetalDefocus> Defocus;
    std::optional<MetalShutter> Shutter;
    std::optional<MetalLensEffects> Lens;
    ColorPresentation ColorGrade;
    std::shared_ptr<const MetalTextureVersion> ColorLUT;
    std::shared_ptr<std::atomic<bool>> ShutterSubmitted;
    std::shared_ptr<MetalShader> BloomShader;
    std::unique_ptr<const MetalBloomProgram> Glare;
    const std::vector<MetalBloomPass>& BloomPasses() const {
        static const std::vector<MetalBloomPass> empty;
        return Glare ? Glare->Steps : empty;
    }
    std::vector<NS::SharedPtr<MTL4::ArgumentTable>> BloomTables;
    uint64_t GlareRecording = 0;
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
    // An input names the captured packet even when another pass (opaque)
    // owns its encoding. A generation alone does not identify a shadow view.
    struct DepthInput {
        std::shared_ptr<const MetalRenderer2DFrame> Writer;
        std::shared_ptr<const MetalFramebufferAttachments> Generation;
        size_t DrawCount = 0;
        bool Borrowed = false;
    };
    std::array<DepthInput,3> ShadowInputs;
    // The owning view freezes the atlas draw ranges before preparation.
    // Equal consecutive ends describe valid clear-only cascades.
    std::weak_ptr<const MetalRenderer2DFrame> ShadowView;
    std::array<size_t,4> CascadeEnds{};
    MTL::ResourceID DirectionalBinding(MTL::Texture* actual) const;
    struct LocalAtlas {
        // Positive slots select local lights, negative slots select rectangle centers.
        struct Region { int Light; glm::ivec4 Tile; size_t End; };
        std::array<Region,6> Regions{};
        size_t Count = 0;
        ShadowMapKind Kind = ShadowMapKind::Directional;
    };
    std::unique_ptr<LocalAtlas> LocalShadow;
    MTL::ResourceID LocalBinding(size_t index, MTL::Texture* actual) const;
    bool ShadowAtlas = false;
    bool ShadowsReady(uint64_t recording) const;
    std::shared_ptr<MetalRenderer2DFrame> OpaqueBeforeTransmission, TransmissionLighting;
    std::shared_ptr<const MetalFramebufferAttachments> TransmissionSnapshot;
    // Only an optical resolve owns this handoff. Child packets own native storage.
    struct Transmission {
        std::weak_ptr<const MetalRenderer2DFrame> Opaque, Surface;
        std::shared_ptr<const MetalFramebufferAttachments> Target, Lighting, Snapshot;
        SurfaceInputs Inputs;
        std::array<DepthInput,3> Borrowed;
        static constexpr std::array<unsigned,2> Copies{0,2};
        bool Matches(const MetalRenderer2DFrame& resolve) const;
        MTL::ResourceID Binding(unsigned slot, MTL::Texture* actual) const;
    };
    std::unique_ptr<const Transmission> Optical;
    bool TransmissionProducer = false;
    std::shared_ptr<MetalAOPass> AO;
    bool OpaqueCoverageSpecialization = false;
    NS::SharedPtr<MTL::Buffer> VisibilityCounts;
    NS::SharedPtr<MTL4::CounterHeap> ReflectionTimestamps;
    uint64_t ReflectionTimestampFrequency = 0, ProfileSerial = 0;
    NS::SharedPtr<MTL::Buffer> SkyMotion;
    MetalTemporalRole TemporalRole{};
    std::shared_ptr<std::atomic<bool>> TemporalOwner;
    std::shared_ptr<const MetalFramebufferAttachments> TemporalPlanes;
    bool TemporalInput(MetalTemporalRole role, const std::shared_ptr<std::atomic<bool>>& owner) const;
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
    // Owned by the V10 consumer. The packet tree owns all referenced
    // storage and the scaler until event and feedback have both arrived.
    struct Scale {
        explicit Scale(const MetalRenderer2DFrame&);
        bool Matches(const MetalRenderer2DFrame&) const;
        MTL::ResourceID Binding(unsigned, MTL::Texture*) const;
        const MetalRenderer2DFrame *Source, *Center, *Vectors;
        const MetalFramebufferAttachments *Input, *Target;
        const MetalFXTemporal* Temporal;
        const MetalSpatialScaler* Spatial;
        std::array<MTL::Texture*,4> Slots;
        MTL::Texture *Depth, *Motion;
        glm::vec2 Jitter;
        std::shared_ptr<std::atomic<bool>> Submitted, Prior;
        bool Reset;
    };
    std::unique_ptr<const Scale> Scaling;
    uint64_t ScaledRecording = 0;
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
    std::shared_ptr<const MetalFramebufferAttachments> Attachments;
    std::vector<NS::SharedPtr<MTL::Buffer>> Buffers;
    std::vector<NS::SharedPtr<MTL4::ArgumentTable>> Arguments;
    NS::SharedPtr<MTL::ResidencySet> Residency;
    void Complete();
    void ResolveAmbientOcclusionTimings();
    void MarkMipmapsSubmitted(const std::shared_ptr<GPU::Receipt>& submission) const;
    void CollectAllocations(std::set<const MTL::Allocation*>& allocations) const;
};
}
