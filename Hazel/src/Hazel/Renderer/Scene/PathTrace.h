#pragma once
#include "RayQuery.h"
#include "PathOptions.h"
#include <array>
#include <string>
#include "Hazel/Renderer/RendererAPI.h"

namespace Hazel
{
inline float TemporalHalton(unsigned index,unsigned base) {
    float value=0,fraction=1;
    while(index){fraction/=float(base);value+=fraction*float(index%base);index/=base;}return value;
}
enum class LightSampler : uint32_t { Uniform, Power, Hierarchical, Spatial };
inline constexpr bool ConditionLocals(LightSampler mode,size_t count)
{
    return mode==LightSampler::Spatial && count>=2 && count<=32;
}
inline constexpr uint32_t PathSequenceRevision=2;
// Both shipping hosts select this explicitly. Numerical fixtures default to
// the original law so existing sample streams remain independent controls.
inline constexpr LightSampler ProductionLightSampler=LightSampler::Spatial;

// Reference uses one sample per submission. View controls (target, pause, display exposure)
// are deliberately absent from the integrand.
struct PathSettings
{
    glm::mat4 View{1}, Projection{1};
    glm::uvec2 Extent{320,180};
    glm::uvec2 FullExtent{}, TileOrigin{}; // Raw only. Zero full extent means a single full-frame dispatch.
    uint32_t Depth=4, Seed=1, RouletteStart=3;
    glm::uvec2 Output{}; // Nonzero only for fresh reconstructed frames
    uint64_t CameraID=0;
    uint32_t SamplesPerFrame=1;
    bool SeparateGuides=false, SpecularDistance=false; // isolated comparison controls
    void Reconstruct(const PathOptions& options,glm::uvec2 output) {
        Output=output;
        Extent=options.Input(output);
        SamplesPerFrame=1u<<options.Samples;
        Depth=unsigned(options.Depth);
    }
    bool Denoised() const { return Output.x!=0; }
    bool ParallelSheets=false; // Explicit lossless paired-interface experiment. Imported thin walls default to glTF.
    // Diagnostic radiance attribution only. Leave all proposals, MIS and paths intact.
    enum Contribution : unsigned { Sun=1, Point=2, Spot=4, Area=8, Sky=16, All=31 };
    uint32_t Contributions=All;
    LightSampler Sampler=LightSampler::Uniform;
    uint32_t SequenceRevision=PathSequenceRevision;
    bool InspectLightDraw=false; // Single raw primary. Return leaf ID, sampled and evaluated masses.
    bool BSDFOnly=false; // continuous-light estimator control

    float PupilRadius=0, FocusDistance=0; // metres, raw stills only. Both zero for pinhole.

    bool operator==(const PathSettings& b) const {
        return PupilRadius==b.PupilRadius && FocusDistance==b.FocusDistance &&
            InspectLightDraw==b.InspectLightDraw && SequenceRevision==b.SequenceRevision &&
            FullExtent==b.FullExtent && TileOrigin==b.TileOrigin && Sampler==b.Sampler && Contributions==b.Contributions && View==b.View && Projection==b.Projection && Extent==b.Extent &&
            Output==b.Output && CameraID==b.CameraID && SamplesPerFrame==b.SamplesPerFrame &&
            SeparateGuides==b.SeparateGuides && SpecularDistance==b.SpecularDistance &&
            Depth==b.Depth && Seed==b.Seed && RouletteStart==b.RouletteStart && ParallelSheets==b.ParallelSheets && BSDFOnly==b.BSDFOnly;
    }
};
template<class Inputs>
inline bool SameAnalyticLights(const Inputs& a,const RenderRevision& b)
{
    if (bool(a.Light)!=bool(b.Light) || a.LocalLights.size()!=b.LocalLights.size()) return false;
    if (a.Light && (!(a.Light->Handle==b.Light->Handle) || a.Light->Incident!=b.Light->Incident || a.Light->ToLight!=b.Light->ToLight)) return false;
    for (size_t i=0;i<a.LocalLights.size();++i) {
        auto& x=a.LocalLights[i]; auto& y=b.LocalLights[i];
        if (!(x.Handle==y.Handle) || x.Identity!=y.Identity || x.Position!=y.Position || x.Incident!=y.Incident || x.Direction!=y.Direction ||
            x.Range!=y.Range || x.InnerCos!=y.InnerCos || x.OuterCos!=y.OuterCos) return false;
    }
    return true;
}
inline bool SamePathScene(const RenderRevision& a,const RenderRevision& b)
{
    if (a.SceneIdentity!=b.SceneIdentity || a.Assets!=b.Assets || a.Diagnostic || b.Diagnostic ||
        a.CaptureOnly || b.CaptureOnly || a.Environment!=b.Environment ||
        a.Presentation.Daylight.Aerial!=b.Presentation.Daylight.Aerial ||
        !(a.EnvironmentInstance()==b.EnvironmentInstance()) || a.Presentation.Background!=b.Presentation.Background) return false;
    if (&a!=&b) {
        if (a.Images.size()!=b.Images.size()) return false;
        for (const auto& [path,image]:a.Images) {
            auto it=b.Images.find(path);
            if (it==b.Images.end() || image.Value!=it->second.Value) return false;
        }
    }
    return true;
}
inline bool SameTransport(const RenderRevision& a,const RenderRevision& b)
{
    return SamePathScene(a,b) && a.Instances==b.Instances && SameAnalyticLights(a,b);
}
// Placement, compatible poses and analytic illumination may vary within a scaler sequence.
// Ordered rows are a lookup optimization. Identity comes from the accepted handle.
inline bool SamePathTopology(const RenderRevision& a,const RenderRevision& b)
{
    if (!SamePathScene(a,b) || a.Instances.size()!=b.Instances.size()) return false;
    for (size_t i=0;i<a.Instances.size();++i) {
        if (a.Instances[i]==b.Instances[i]) continue;
        const auto& x=a.Instances[i]->Draw;
        const auto& y=b.Instances[i]->Draw;
        if (!x.Identity || x.Identity!=y.Identity || !(x.Instance==y.Instance) ||
            x.Geometry!=y.Geometry || x.Topology.Content!=y.Topology.Content ||
            x.Appearance!=y.Appearance || x.Materials!=y.Materials || x.Handedness!=y.Handedness ||
            bool(x.Posed)!=bool(y.Posed) || x.PoseDiscontinuity!=y.PoseDiscontinuity) return false;
    }
    return true;
}
class Texture2D;
enum class PathPlane { Radiance, Depth, Motion, Normal, Diffuse, Specular, Roughness, Auxiliary, Output, Count };
struct PathInspection
{
    // Explicit diagnostics only. Compact float rows in top-left order.
    std::array<std::vector<float>,size_t(PathPlane::Count)> Planes;
};
struct PathSequence
{
    struct State { virtual ~State() = default; };
    Ref<State> Backend;
};
struct PathImage
{
    // Identity only. A published image must not retain the chain of earlier samples.
    std::weak_ptr<const PathRequest> Producer;
    Ref<Texture2D> Mean; // Linear reference mean or reconstructed display input.
    Ref<const PathInspection> Inspection;
    glm::vec2 Jitter{};
    virtual ~PathImage() = default;
    virtual const glm::vec4* Sums() const = 0; // RGB sums, packed diagnostic counts in W
    Ref<const RenderRevision> Revision;
    PathSettings Settings;
    glm::dvec3 Origin{};
    bool ResetHistory=false; // Reconstruction discontinuity, independent of sample sequence.
    uint32_t Samples=0; // Reference samples or completed reconstruction frames.
    bool Matches(const RenderRevision& r,const PathSettings& s) const {
        return Settings==s && SameTransport(*Revision,r);
    }
};
// Private to one view or still. Interactive callers retain proofs across yields.
// A fixed still can also retain committed versions across tile boundaries.
struct PathPreparation
{
    struct State {
        virtual ~State() = default;
        virtual bool Busy() const { return false; }
    };
    Ref<State> Backend;
};
struct PathRequest
{
    PathSettings Settings;
    Ref<const PathImage> Previous;
    bool Interactive=false;
    Ref<PathSequence> Sequence{};
    bool Inspect=false;
    Ref<PathPreparation> Preparation{};
};

// One accepted request per tick or still tile sample. Preparation may yield
// without submission. Equal camera settings in two views do not share a ticket.
struct PathSubmission
{
    Ref<const RayBatch> Batch;
    Ref<const PathRequest> Input;
    Ref<const RenderRevision> Revision;

    void Submit(RendererAPI& api,const RayRequest& request) {
        if (Batch || !request.Path || !request.Revision || request.Domain!=RayDomain::Surface ||
            request.RegionOrigin!=glm::dvec3(0))
            throw std::logic_error("Invalid path submission");
        if (auto accepted=api.InspectRays(request))
            *this={std::move(accepted),request.Path,request.Revision};
    }
    Ref<const PathImage> Result() const {
        if (!Batch || !Batch->Complete || Batch->Cancelled || !Batch->Error.empty() ||
            !Input || !Revision || Batch->Revision!=Revision || Batch->Domain!=RayDomain::Surface ||
            Batch->RegionOrigin!=glm::dvec3(0))
            throw std::runtime_error("Unavailable path submission");
        const auto& image=Batch->Image;
        if (!image || image->Producer.lock()!=Input || image->Revision!=Revision ||
            image->Origin!=Batch->RegionOrigin || !(image->Settings==Input->Settings) ||
            !image->Mean || !image->Samples || image->Samples!=(Input->Previous ? Input->Previous->Samples+1 : 1))
            throw std::runtime_error("Path image does not match the submitted sample");
        return image;
    }
};

class Framebuffer;
class PathView
{
    PathSubmission m_Submission;
    Ref<const PathImage> m_Completed, m_Selected;
public:
    PathView()=default;
    PathView(const PathView&)=delete;
    PathView& operator=(const PathView&)=delete;
    ~PathView() { Reset(); }
    PathOptions Options;
    unsigned ReferenceEdge=320, ReferenceTarget=0;
    bool Paused=false;
    // Nonmovable view. Hosts may observe progress, never splice another view's output.
    const Ref<const PathImage>& Completed=m_Completed;
    const Ref<const RayBatch>& Pending=m_Submission.Batch;
    const Ref<const PathImage>& Selected=m_Selected; // Possibly an earlier pose, never used as history.
    void ClearSelection() { m_Selected.reset(); }
    uint32_t Displayed() const { return m_Presented ? m_Presented->load() : 0; }
    // A display ticket advances only after both successful retirement and a
    // positive presentation for this view. Warm-up clears cannot advance it.
    std::string StartupWait() const {
        if (Displayed() || (m_SolarDisplay && m_SolarDisplay->load())) return {};
        if (Completed) return "Waiting for the first path image to reach the display";
        if (!Options.Denoised && Selected)
            return "Reference preview only. Hold the camera and scene still to accumulate";
        if (Pending) return "Rendering the first path image";
        return Options.Denoised ? "Preparing the path tracer and MetalFX" : "Preparing the path tracer";
    }
    uint32_t Submitted() const { return (Completed ? Completed->Samples : 0u)+unsigned(bool(Pending)); }
    void Advance(const Ref<const RenderRevision>&,const PathSettings&,bool paused,uint32_t target);
    // Leaves the display bound for UI and ordinary output encoding.
    void Composite(const Ref<Framebuffer>& display,float stops);
    void Suspend() { Reset(); m_World.reset(); }
    void Reset() {
        if (m_Cancel) m_Cancel->store(true);
        m_Preparation.reset();
        m_Sequence.reset();
        ClearSelection();
        m_Presented.reset();
        m_SolarDisplay.reset();
        m_SolarBatch.reset();
        m_Submission={};
        m_Completed.reset();
    }
    void Update(RendererAPI& api,const Ref<const RenderRevision>& root,const PathSettings& settings,
                bool paused,uint32_t target,bool measure=false,bool interactive=false,bool inspect=false,bool finishBatch=false,
                Ref<const PathImage>* preview=nullptr) {
        api.PollRays();
        if (!root) { Reset(); return; }
        // A moving preview can survive the reset below. Check it against the
        // actual old submission, never against the newest requested camera.
        Ref<const PathImage> retired;
        if (Pending && Pending->Complete && !Pending->Cancelled && Pending->Error.empty()) {
            try { retired=m_Submission.Result(); }
            catch (...) { Reset(); throw; }
            if (preview) *preview=retired;
        }
        if (Pending || Completed || m_Sequence) {
            auto prior=Pending ? Pending->Revision : Completed ? Completed->Revision : nullptr;
            // Finish a submitted tick before advancing to the newest pose.
            // A changing simulation must not starve a slower GPU by cancellation.
            const bool compatibleScene=prior && SamePathTopology(*prior,*root);
            if (!Compatible(*root,m_Settings,settings) || (prior && !compatibleScene)) Reset();
            else if (Pending && !Pending->Complete) return;
        }
        if (Pending && Pending->Complete) {
            auto batch=std::move(m_Submission.Batch);
            m_Submission={};
            if (!batch->Error.empty() || batch->Cancelled) {
                if (m_Sequence) Reset(); // Encoded scaler history cannot be rolled back.
                if (!batch->Error.empty()) throw std::runtime_error(batch->Error);
            } else m_Completed=std::move(retired);
        }
        if (!settings.Denoised() && Completed && !Completed->Matches(*root,settings)) Reset();
        if (Pending || paused || (finishBatch && Completed) || (target && Completed && Completed->Samples>=target)) return;
        RayRequest request;
        request.Revision=root;
        request.Domain=RayDomain::Surface;
        if (settings.Denoised() && !m_Sequence) m_Sequence=CreateRef<PathSequence>();
        if (interactive && !Completed && !m_Preparation) m_Preparation=CreateRef<PathPreparation>();
        request.Path=CreateRef<PathRequest>(PathRequest{settings,Completed,interactive,m_Sequence,inspect,m_Preparation});
        request.Cancel=m_Cancel=CreateRef<std::atomic<bool>>(false);
        request.Measure=measure;
        // While preparing a new sequence, remember its configuration. A busy
        // queue or rejected request must never become the prior camera pose.
        if (!Completed) m_Settings=settings;
        try { m_Submission.Submit(api,request); }
        catch (...) { m_Preparation.reset(); throw; }
        if (Pending) {
            m_Settings=settings;
            m_Preparation.reset();
        }
    }
private:
    static bool Compatible(const RenderRevision&,PathSettings,const PathSettings&);
    Ref<PathPreparation> m_Preparation;
    Ref<PathSequence> m_Sequence;
    Ref<Framebuffer> m_World;
    Ref<std::atomic<uint32_t>> m_Presented;
    Ref<std::atomic<uint32_t>> m_SolarDisplay;
    Ref<const RenderRevision> m_SolarBatch;
    PathSettings m_SolarCamera;
    PathSettings m_Settings;
    Ref<std::atomic<bool>> m_Cancel;
};
}
