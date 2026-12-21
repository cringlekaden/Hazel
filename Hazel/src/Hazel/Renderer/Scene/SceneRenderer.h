#pragma once
#include "SceneSubmission.h"
#include "Bloom.h"
#include "ViewResolution.h"
#include "CameraMotion.h"
#include "DepthOfField.h"
#include "ExposureMeter.h"
#include "ColorGrade.h"
#include "LensEffects.h"
#include "Hazel/Renderer/Resources/Framebuffer.h"
#include <functional>
#include <array>
#include <cstdint>
#include <memory>
#include <atomic>
namespace Hazel
{
class Scene;
struct MetalFXTemporal;
struct AmbientOcclusionTiming {
    // GPU completion intervals: depth prep, prefilter, main, denoise, forward/world.
    std::array<double,5> Milliseconds{};
    uint64_t WorkingBytes=0;
    bool Valid=false;
};
struct TemporalTiming {
    double ResolveMilliseconds=0, ShadingMilliseconds=0, MotionMilliseconds=0;
    uint64_t HistoryBytes=0, Allocations=0, Reuses=0;
    bool Valid=false;
};
struct TemporalViewState {
    SceneSubmission Previous;
    std::shared_ptr<std::atomic<bool>> Submitted;
    uint32_t Width=0, Height=0, Phase=0;
    unsigned CoverageEighths = 0;
    bool LayeredCoverage = false;
    bool Spatial=false;
    bool ResetHistory=true;
    bool MetalFX=false;
    glm::vec2 Jitter{0};
    glm::mat4 JitteredViewProjection{1};
};
struct ExposureViewState {
    Ref<Framebuffer> Histogram;
    std::array<Ref<Framebuffer>, 2> Gain;
    SceneCameraView Camera;
    uint64_t Scene = 0;
    glm::uvec2 Extent{0};
    unsigned Latest = 0;
    std::shared_ptr<ExposureSubmission> Submitted;
};
struct FocusViewState {
    DepthOfFieldPass Pass;
    SceneCameraView Camera;
    uint64_t Scene = 0;
    glm::uvec2 Extent{0};
    double InverseDistance = 0;
    double TrackedGoal = 0;
};
struct ShutterViewState {
    SceneSubmission Previous;
    CameraMotionPass Pass;
    glm::uvec2 Extent{0};
    Ref<Framebuffer> SpatialVectors;
};
struct LensViewState {
    LensEffectsPass Pass;
    std::filesystem::path DirtPath;
    std::weak_ptr<ProjectAssets> DirtAssets;
    uint64_t DirtEpoch = 0, Camera = 0, Scene = 0;
    glm::uvec2 Extent{0};
    unsigned Noise = 0;
};
struct ColorGradeViewState {
    ColorGradeLUT LUT;
    std::filesystem::path Path;
    std::weak_ptr<ProjectAssets> Assets;
    uint64_t Epoch = 0;
};
struct PlanarReflectionDiagnostic
{
    uint64_t Receiver = 0;
    float Height = 0;
    glm::vec4 Bounds{0}; // Minimum XZ, maximum XZ in world units.
    bool Reference = false;
};

// CPU allocation of a successfully encoded raster view. A map assignment
// does not imply a visible shadow or successful GPU presentation.
struct ShadowMapOwners
{
    uint64_t Scene = 0, Point = 0, Sun = 0;
    bool Cascades = false;
    glm::vec3 Travel{}, Incident{};
    std::array<uint64_t, MaxSpotShadows> Spots{}, Panels{};
    std::vector<std::pair<uint64_t, std::string>> RejectedPanels;
};

class SceneRenderView
{
  public:
    Ref<class PathView> Paths; // Explicit host opt-in, never serialized.
    SceneRenderView() = default;
    SceneRenderView(const SceneRenderView&) = delete;
    SceneRenderView& operator=(const SceneRenderView&) = delete;
    SceneRenderView(SceneRenderView&&) noexcept = default;
    SceneRenderView& operator=(SceneRenderView&&) noexcept = default;
    std::shared_ptr<AmbientOcclusionTiming> AmbientTiming=std::make_shared<AmbientOcclusionTiming>();
    bool WarnedUnsupportedAO=false, WarnedUnsupportedTAA=false;
    // Host-local fit. Override only the projected frame and never the seal shared with other views.
    Ref<ViewportRayFrame> Rays;
    void ResetViewportRays();
    bool CompatiblePreview = false;
    void ApplyPreviewSampling(ScenePresentation& settings) const
    {
        if (!CompatiblePreview) return;
        settings.RenderScalePercent = 100;
        settings.OpaqueSamples = 1;
        settings.TemporalAA = false;
        settings.Reconstruction = ReconstructionMode::Basic;
    }
    bool SpatialReconstruction = false; // Private Metal qualification setting.
    bool HalfResolutionSpatialAO = false;
    bool ProfileOpaqueVisibility = false;
    bool ProfileHalfRateAO = false;
    bool FuseSpatialReflections = false;
    bool TileResolveSpatialReflections = false;
    unsigned TemporalCoverageEighths = 0; // Private study. Zero selects ordinary TAA.
    bool TemporalLayeredCoverage = false;
    bool TemporalGeometryCoverage = false; // Private visibility reconstruction experiment.
    unsigned TemporalDebug=0; // 0 resolved, 1 motion, 2 jitter, 3 rejection, 4 contribution, 5 raw HDR.
    TemporalViewState Temporal;
    std::weak_ptr<void> NativeDevice; // Detect native backend recreation without retaining it.
    std::shared_ptr<TemporalTiming> TemporalMetrics=std::make_shared<TemporalTiming>();
    Ref<Framebuffer> Jittered, Motion, StableMotion, ReconstructedOutput, CoverageRaster;
    Ref<Framebuffer> ReflectionSurface;
    Ref<Framebuffer> TransmissionSnapshot, TransmissionLighting;
    ReflectionResolveView ReflectionDebug = ReflectionResolveView::Shaded;
    std::optional<PlanarReflectionDiagnostic> PlanarDiagnostic;
    Ref<Framebuffer> PlanarTarget;
    std::unique_ptr<SceneRenderView> PlanarView;
    unsigned AmbientOcclusionView = 0; // Transient, never authored.
    ShadowMapOwners ShadowMaps;
    unsigned ShadowView = 0;
    unsigned LocalLightingView = 0;
    std::shared_ptr<LocalLightingMetrics> LocalMetrics=std::make_shared<LocalLightingMetrics>();
    SurfaceView Debug = SurfaceView::Shaded; // Private view inspection; never scene/history.
    ViewReflectionProbes ReflectionProbes;
    Ref<Framebuffer> ShadowDepth, SpotShadowDepth, PointShadowDepth;
    Ref<Framebuffer> AmbientDepth; // Per-view masked base normals and matching depth.
    uint64_t CameraCutSerial = 0;
    BloomPyramid Bloom;
    ExposureViewState Exposure;
    FocusViewState Focus;
    ShutterViewState Shutter;
    LensViewState Lens;
    ColorGradeViewState ColorGrade;
    std::shared_ptr<LensEffectsTiming> LensTiming; // Explicit qualification instrumentation.
    std::shared_ptr<CameraMotionTiming> ShutterTiming; // Explicit qualification instrumentation.
    std::shared_ptr<DepthOfFieldTiming> DefocusTiming; // Explicit qualification instrumentation.
    std::shared_ptr<ExposureMeterTiming> ExposureTiming; // Explicit qualification instrumentation.
    std::shared_ptr<BloomTiming> BloomMetrics;
    // Gate replacement before any raster or hybrid encoder sees the new sun.
    Ref<const RenderRevision> DaylightRevision;
    Ref<class EnvironmentResources> DaylightResources;
    Ref<Framebuffer> Radiance; // Optional per-view world target, never authored/history.
    // Published geometry of the last active frame. An empty value forces a new generation.
    const std::optional<ViewResolution>& Resolution() const { return m_Resolution; }
    void Suspend()
    {
        ShadowMaps = {};
        DaylightRevision.reset();
        DaylightResources.reset();
        if (!m_Resolution) return;
        ResetViewHistory();
        m_Resolution.reset();
    }
    void Reset()
    {
        ShadowMaps = {};
        LocalMetrics=std::make_shared<LocalLightingMetrics>();
        ResetViewHistory();
        m_Resolution.reset();
        DaylightRevision.reset();
        DaylightResources.reset();
        Bloom = {};
        ColorGrade = {};
        ReflectionSurface.reset();
        TransmissionSnapshot.reset();
        TransmissionLighting.reset();
        PlanarTarget.reset();
        PlanarView.reset();
        ReflectionProbes = {};
        WarnedUnsupportedTAA=false;
        AmbientDepth.reset();
        ShadowDepth.reset();SpotShadowDepth.reset();PointShadowDepth.reset();
        AmbientTiming=std::make_shared<AmbientOcclusionTiming>();
        WarnedUnsupportedAO=false;
    }
  private:
    void ResetViewHistory()
    {
        // The Metal radiance target owns the native resolve history. Outstanding
        // submissions pin their generation through completion.
        Radiance.reset();
        m_TemporalScaler.reset();
        m_ScalerExtent = {};
        Jittered.reset();
        Motion.reset();
        StableMotion.reset();
        CoverageRaster.reset();
        ReconstructedOutput.reset();
        Temporal = {};
        TemporalMetrics = std::make_shared<TemporalTiming>();
        Exposure = {};
        Focus = {};
        Shutter = {};
        Lens = {};
    }
    friend class SceneRenderer;
    std::shared_ptr<MetalFXTemporal> m_TemporalScaler;
    glm::uvec4 m_ScalerExtent{0};
    std::optional<ViewResolution> m_Resolution;
};
class SceneRenderer
{
  public:
    static void ValidateMaterial(const MaterialDefinition &material,
                                 const ScenePresentation &presentation);
    static SceneSubmission ProjectView(const Ref<const RenderRevision>& revision,
                                       const SceneCameraView& camera, glm::uvec2 extent = {}, bool capture = false);
    static SceneSubmission Collect(Scene &scene, const SceneCameraView &camera, glm::uvec2 physicalExtent = glm::uvec2(0),
                                   bool captureRadiance = false, std::string *bindingErrors = nullptr);
    static void Render(const SceneSubmission &frame, SceneRenderView &view,
                       const Ref<Framebuffer> &display, const std::function<void()> &world2D,
                       const std::function<void()> &screenUI, const ViewResolution* resolution = nullptr);
};
} // namespace Hazel
