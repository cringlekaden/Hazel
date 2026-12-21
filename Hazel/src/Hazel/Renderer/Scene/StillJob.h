#pragma once
#include "Hazel/Core/Memory.h"
#include "Hazel/Renderer/Cameras/PhysicalCamera.h"
#include <glm/glm.hpp>
#include <filesystem>
#include <string>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>

namespace Hazel {
class RendererAPI;
class Scene;
struct RenderRevision;

struct StillCamera {
    glm::mat4 View{1}, Projection{1};
    float ExposureStops=0;
    uint64_t Identity=0, LensID=0, Tick=0;
    float PresentationAlpha=1;
    std::optional<PhysicalCamera> Physical{};
    bool TrackedFocus=false, ExposureOverride=false, AmbiguousPrimary=false;
    float CompensationStops=0;
    float PupilRadius() const { return Physical->FocalLengthMM/(2000.f*Physical->Aperture); }
    // Copy the primary lens. A named camera supplies its own lens, a marker only its pose.
    static StillCamera Capture(Scene&,glm::uvec2 extent,uint64_t entity=0);
};
enum class StillRoute { API, Studio, CLI };
struct StillSettings {
    static constexpr std::array<uint32_t,3> Presets{64,256,1024};
    glm::uvec2 Extent{1920,1080};
    uint32_t Samples=256, Depth=8, Seed=1;
    StillCamera Camera;
    std::filesystem::path Project;
    bool ThinLens=false;
    StillRoute Route=StillRoute::API; // Export provenance only.
};
enum class StillPhase { Preparing, Rendering, Completed, Exporting, Published, Cancelled, Failed };
enum class StillFormat { PFM, PNG, Both };
struct StillProgress {
    StillPhase Phase=StillPhase::Preparing;
    uint64_t Tiles=0, TotalTiles=0, PixelSamples=0, TotalSamples=0;
    uint64_t HostBytes=0, RequiredBytes=0, AvailableBytes=0;
    double Elapsed=0, Preparation=0, Rendering=0, Export=0, Remaining=-1;
    double Transport=0, MaxSubmission=0, MaxPoll=0, MaxRenderPoll=0, CPUEncode=0;
    uint64_t SumBytes=0, MeanBytes=0, ResidentBytes=0, ScratchBytes=0;
    uint64_t Sections=0, Images=0, Builds=0, Uploads=0, ImageBytes=0, GeometryBytes=0, StructureBytes=0;
    glm::uvec2 UpdatedOrigin{}, UpdatedExtent{}; // Last complete rectangle. Tiles is its generation.
    std::string Error;
    bool Busy() const { return Phase==StillPhase::Preparing || Phase==StillPhase::Rendering || Phase==StillPhase::Exporting; }
};

class StillJob final {
public:
    // Consumer calls stay on the initiating thread. Keep the renderer alive through retirement.
    // Background uses a private submission context and publishes a completed tile prefix.
    enum class Execution { Caller, Background };
    StillJob(RendererAPI&,Ref<const RenderRevision>,StillSettings,Execution=Execution::Caller);
    ~StillJob();
    StillJob(const StillJob&)=delete;
    StillJob& operator=(const StillJob&)=delete;
    const StillSettings& Settings() const;
    uint64_t SceneIdentity() const;
    const StillProgress& Status() const;
    void Poll();
    // Only for a caller-driven run loop, never the UI. A wake does not validate a receipt.
    void WaitForWork();
    void CompletedTile(uint64_t index,glm::uvec2& origin,glm::uvec2& extent) const;
    void Cancel();
    // Top-left linear RGB. Completed rectangles are immutable. Valid until cancellation or destruction.
    const glm::vec3* Preview() const;
    bool HasImage() const;
    // Non-mutating preflight for editors. Submission rechecks the same limits.
    static uint64_t Validate(RendererAPI&,const StillSettings&);
    void Export(const std::filesystem::path& newDirectory,StillFormat,
                std::optional<float> displayStops=std::nullopt);
private:
    friend struct StillJobChecks;
    StillJob(RendererAPI&,Ref<const RenderRevision>,StillSettings,glm::uvec2 tile,bool reverse,Execution=Execution::Caller);
    struct State;
    std::unique_ptr<State> m;
};
}
