#pragma once
#include "Hazel/Assets/ImportedAsset.h"
#include "Hazel/Assets/Environment.h"
#include "Hazel/Renderer/Cameras/CameraDefocus.h"
#include "Hazel/Renderer/Cameras/CameraColorGrade.h"
#include "Hazel/Renderer/Cameras/CameraLensEffects.h"
#include "Hazel/Renderer/Cameras/CameraShutter.h"
#include "Hazel/Scene/SceneDefaults.h"
#include "SpotShadows.h"
#include "PointShadows.h"
#include "ReflectionProbe.h"
#include <array>
#include <optional>
#include <cstdint>
#include <memory>
namespace Hazel
{
class ProjectAssets;
class PosedMeshBuffers;
struct ReflectionProbeResources;
using ViewReflectionProbes = std::array<Ref<ReflectionProbeResources>, MaxReflectionProbes>;
enum class SurfaceView
{
    Shaded,
    BaseColor,
    Normal,
    Tangent,
    MetalRoughAO,
    Radiance,
    Direct,
    DiffuseIBL,
    SpecularIBL,
    // Transient FP32 probes for numeric surface inspection. These are not
    // artistic settings or persisted editor inspection choices.
    PrefilteredIBL,
    BRDFLUT,
    SurfaceParameters,
    WorldPosition,
    GeometricNormal,
    BaseNormal,
    NormalHorizon, // Raw shading N.V, geometric N.V, effective shading N.V.
    DirectGGX = 64 // Transient direct single-scatter diagnostic.
};
struct SceneCameraView
{
    glm::mat4 ViewProjection{1};
    glm::vec3 Position{}, ToCamera{0, 0, 1};
    bool Orthographic = false;
    glm::mat4 View{1}, Projection{1}; // Unjittered source matrices; VP is authoritative for direct submissions.
    uint64_t Identity = 0; // Navigation and direct submissions default to a view-local camera.
    std::optional<PhysicalCamera> Physical{};
    std::optional<CameraExposure> ExposureOverride{};
    DepthOfFieldSettings DepthOfField{};
    std::optional<float> FocusSubjectDepth{};
    MotionBlurSettings MotionBlur{};
    LensEffectsSettings LensEffects{};
    ColorGradeSettings ColorGrade{};
    std::optional<bool> BloomOverride{};
};
struct SubmittedMesh
{
    Ref<const MeshAsset> Geometry;
    Ref<const GeometryData> Posed, PreviousPose;
    Ref<PosedMeshBuffers> PosedBuffers;
    uint64_t PoseDiscontinuity = 0;
    const GeometryData &GeometryForDraw() const { return Posed ? *Posed : Geometry->Geometry; }
    std::vector<Ref<const MaterialDefinition>> Materials;
    glm::mat4 World{1}, Normal{1};
    int Handedness = 1;
    void SetWorld(const glm::mat4 &world);
    int Picking = -1;
    uint64_t Identity = 0; // Stable entity UUID; zero rejects object history.
    glm::mat4 PreviousWorld{1};
    bool PreviousValid = false;
};
struct SubmittedDirectional
{
    glm::vec3 ToLight{}, Incident{};
};
struct LocalLightingMetrics
{
    double CollectionMilliseconds=0, UploadMilliseconds=0, CullMilliseconds=0, ForwardMilliseconds=0, ShadowMilliseconds=0;
    uint64_t LightBytes=0, TileBytes=0, Candidates=0, DenseTiles=0;
    unsigned Count=0, Tiles=0;
    double SpotShadowMilliseconds=0;
    uint64_t SpotShadowBytes=0;
    unsigned SpotShadows=0, RequestedSpotShadows=0;
    double PointShadowMilliseconds=0;
    uint64_t PointShadowBytes=0;
    unsigned PointShadows=0, RequestedPointShadows=0;
    bool Valid=false;
};
struct SubmittedLocalLight
{
    uint64_t Identity = 0;
    glm::vec3 Position{}, Incident{}, Direction{0,0,-1};
    float Range = 10, InnerCos = 1, OuterCos = -1; // OuterCos=-1 denotes a point.
    bool CastShadows = false;
    unsigned ShadowResolution = 512;
    glm::vec3 ShadowUp{0}; // Authored local +Y keeps the filter aligned as the light rotates.
};
struct SubmittedReflectionProbe
{
    uint64_t Identity = 0;
    glm::vec3 Position{0}, InfluenceHalfSize{0}, ProjectionOffset{0}, ProjectionHalfSize{0};
    float BlendDistance = 0;
    Ref<const PreparedEnvironment> Environment;
    bool operator==(const SubmittedReflectionProbe &other) const
    {
        return Identity == other.Identity && Position == other.Position &&
            InfluenceHalfSize == other.InfluenceHalfSize && ProjectionOffset == other.ProjectionOffset &&
            ProjectionHalfSize == other.ProjectionHalfSize && BlendDistance == other.BlendDistance &&
            Environment == other.Environment;
    }
};
// Accepted semantic CPU inputs, independent of the forward backend and importers.
struct SceneSubmission
{
    SceneCameraView Camera;
    uint64_t SceneIdentity = 0;
    float FrameSeconds = 0;
    bool CameraDiscontinuity = false;
    glm::mat4 PreviousViewProjection{1};
    // MetalFX uses current-to-previous displacement in top-left normalized coordinates.
    // The raster projection includes this translation (in bottom-left UV units).
    std::optional<glm::vec2> ReconstructionMotionJitterUV;
    unsigned TemporalPhase = 0; // Zero preserves fixed AO noise; 1..64 temporal sequence.
    ScenePresentation Presentation;
    unsigned AmbientOcclusionView = 0; // 0 shaded, 1 visibility, 2 raw, 3 edges, 4 view depth.
    unsigned LocalLightTileSize = 16; // Qualification compares 16/32-pixel tiles.
    bool ForceLocalLightCulling = false; // Qualification of the small-light crossover.
    bool LocalLightCulling = true; // Transient full-loop comparison/profiling control.
    unsigned ShadowView = 0; // Transient CSM inspection; never authored.
    unsigned LocalLightingView = 0; // 1 local radiance, 2 tile occupancy, 3 more than 64 candidates.
    SurfaceView Debug = SurfaceView::Shaded;
    bool CaptureRadiance = false; // Private FP32 mesh/sky view before display processing.
    std::optional<float> PlanarClipHeight; // Clip only reflected-view shading, independently of shadow fitting.
    bool MirroredWinding = false;
    bool LinearLightingInspection = false; // Scoped FP32 diagnostic readback, not authored.
    Ref<ProjectAssets> Assets;
    std::vector<SubmittedMesh> Meshes;
    std::vector<SubmittedMesh> ShadowCasters; // Same collection; never camera-frustum culled.
    DirectionalShadowData Shadows;
    SpotShadowData SpotShadows;
    PointShadowData PointShadows;
    std::array<glm::uvec2, 3> ShadowAtlasOrigins{}; // OpenGL directional, spot and point regions.
    std::optional<SubmittedDirectional> Light;
    std::vector<SubmittedLocalLight> LocalLights;
    double LightCollectionMilliseconds=0;
    std::shared_ptr<LocalLightingMetrics> LocalMetrics;
    Ref<const PreparedEnvironment> Environment;
    std::vector<SubmittedReflectionProbe> ReflectionProbes;
};
} // namespace Hazel
