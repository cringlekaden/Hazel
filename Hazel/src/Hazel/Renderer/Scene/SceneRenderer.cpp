#include "hzpch.h"
#include "Hazel/Renderer/Scene/PathTrace.h"
#include "SceneRenderer.h"
#include "SceneVisibility.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Scene/Scene.h"
#include "Hazel/Renderer/Drawing/Renderer3D.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Renderer/Drawing/Renderer2D.h"
#include "Hazel/Renderer/RenderCommand.h"
#include <map>
#include <cmath>
#include <limits>
#include <glm/gtc/matrix_transform.hpp>
#ifdef HZ_PLATFORM_MACOS
#include "Platform/macOS/Metal/MetalFramebuffer.h"
#include "Platform/macOS/Metal/MetalRendererAPI.h"
#include "Platform/macOS/Metal/MetalRenderer2DFrame.h"
#include "Hazel/Renderer/Scene/OpticalBoundary.h"
#endif
#include "Hazel/Renderer/Scene/RenderRevision.h"
namespace Hazel
{
namespace {
bool ValidCamera(const glm::mat4& matrix) {
    for(unsigned c=0;c<4;++c)for(unsigned r=0;r<4;++r)if(!std::isfinite(matrix[c][r]))return false;
    return std::isfinite(glm::determinant(matrix))&&std::abs(glm::determinant(matrix))>1e-12f;
}
const RenderMesh& MeshForCut(const RenderMesh& mesh) { return mesh; }
const RenderMesh& MeshForCut(const Ref<const RenderInstance>& instance) { return instance->Draw; }
template<class Meshes>
bool CameraCut(const Meshes& meshes,const SceneCameraView& current,const SceneCameraView& previous,bool sealed=false) {
    if(current.Identity!=previous.Identity || current.Orthographic!=previous.Orthographic || current.Projection!=previous.Projection)return true;
    // Near-plane displacement exaggerates ordinary camera motion, especially
    // with a small near clip or a long orthographic depth range. Compare rays
    // at submitted mesh depth instead; disocclusion remains a per-pixel test.
    const auto forward=-glm::normalize(current.ToCamera);
    float referenceDepth = std::numeric_limits<float>::max();
    for (const auto& item : meshes) {
        const auto& draw=MeshForCut(item);
        if (!draw.Geometry) continue;
        const auto& bounds = draw.BoundsForDraw();
        const auto centre = glm::vec3(draw.World * glm::vec4(bounds.Min*.5f + bounds.Max*.5f, 1));
        const auto half = bounds.Max*.5f - bounds.Min*.5f;
        const float depth = glm::dot(centre - current.Position, forward);
        float radius = 0;
        for (unsigned axis = 0; axis < 3; ++axis)
            radius += std::abs(glm::dot(glm::vec3(draw.World[axis]), forward)) * half[axis];
        const float farDepth = depth + radius;
        if (!std::isfinite(farDepth) || farDepth <= 0) continue;
        // A batched room may surround the eye. Its bounds centre can cross the
        // eye plane while all visible surfaces remain at ordinary scene depth.
        // Use the midpoint of the positive part of the axial depth interval.
        const float representative = .5f * std::max(depth - radius, 0.f) + .5f * farDepth;
        // Raster callers already provide culled draws. A sealed path scene also
        // includes offscreen reflectors and shadow casters crossing the eye plane.
        if (sealed && representative<referenceDepth && !BoundsVisible(bounds,current.ViewProjection*draw.World,{}))
            continue;
        referenceDepth = std::min(referenceDepth, representative);
    }
    if (referenceDepth == std::numeric_limits<float>::max())
        referenceDepth = 1.f;
    const auto inverse=glm::inverse(current.ViewProjection);
    auto nearPoint=inverse*glm::vec4(0,0,-1,1);
    if(!std::isfinite(nearPoint.w)||nearPoint.w==0)return true;
    float nearDepth=glm::dot(glm::vec3(nearPoint)/nearPoint.w-current.Position,forward);
    if(std::isfinite(nearDepth))referenceDepth=std::max(referenceDepth,nearDepth);
    for(float x:{-.8f,.8f})for(float y:{-.8f,.8f}) {
        auto sample=inverse*glm::vec4(x,y,current.Orthographic?-1.f:0.f,1);
        if(!std::isfinite(sample.w)||sample.w==0)return true;
        auto ray=glm::vec3(sample)/sample.w-current.Position;
        float depth=glm::dot(ray,forward);
        if(!std::isfinite(depth)||(!current.Orthographic&&depth<=0))return true;
        auto point=current.Orthographic?current.Position+ray+forward*(referenceDepth-depth):current.Position+ray*(referenceDepth/depth);
        auto p=previous.ViewProjection*glm::vec4(point,1);
        if(!std::isfinite(p.w)||p.w<=0||glm::length(glm::vec2(p)/p.w-glm::vec2(x,y))>.5f)return true;
    }
    return false;
}
bool CameraCut(const SceneSubmission& frame,const SceneCameraView& previous) {
    return CameraCut(frame.Meshes,frame.Camera,previous);
}
// History references only projected draws. In particular it does not keep
// the publisher, culled instances, encoded image bytes or GPU packing alive.
SceneSubmission MotionHistory(const SceneSubmission &frame)
{
    auto history = frame;
    history.Revision.reset();
    std::vector<SubmittedMesh>().swap(history.ShadowCasters);
    for (auto &mesh : history.Meshes) mesh.PosedBuffers.reset();
    return history;
}
void MatchMotion(SceneSubmission& motion, const SceneSubmission& previousFrame, bool valid)
{
    motion.PreviousViewProjection = valid ? previousFrame.Camera.ViewProjection : motion.Camera.ViewProjection;
    // Only legacy direct fixture submissions lack a renderer generation.
    auto key = [](const SubmittedMesh &draw) {
        return std::make_pair(draw.Identity, draw.Instance.Slot ? 0 : draw.Picking);
    };
    std::map<std::pair<uint64_t, int>, const SubmittedMesh*> previous;
    if (valid)
        for (const auto& draw : previousFrame.Meshes)
            if (draw.Identity) previous.emplace(key(draw), &draw);
    for (auto& draw : motion.Meshes) {
        auto found = previous.find(key(draw));
        draw.PreviousValid = found != previous.end() && draw.Instance == found->second->Instance &&
            draw.Appearance == found->second->Appearance && draw.Geometry == found->second->Geometry &&
            draw.Materials == found->second->Materials && draw.PoseDiscontinuity == found->second->PoseDiscontinuity;
        if (draw.PreviousValid)
        {
            draw.PreviousWorld = found->second->World;
            draw.PreviousPose = found->second->Posed;
        }
    }
}
}

bool PathView::Compatible(const RenderRevision& root,PathSettings prior,const PathSettings& now)
{
    if (prior==now) return true;
    if (!now.Denoised()) return false;
    auto camera=[](const PathSettings& s) {
        SceneCameraView c;
        c.View=s.View;
        c.Projection=s.Projection;
        c.ViewProjection=s.Projection*s.View;
        auto world=glm::inverse(s.View);
        c.Position=world[3];
        c.ToCamera=world[2];
        return c;
    };
    auto previous=camera(prior);
    prior.View=now.View;
    return prior==now && !CameraCut(root.Instances,camera(now),previous,true);
}

void PathView::Advance(const Ref<const RenderRevision>& root,const PathSettings& settings,bool paused,uint32_t target)
{
    auto& api=RenderCommand::Backend();
    if (!root || root->Instances.empty()) throw std::invalid_argument("Path tracing requires at least one mesh.");
    api.PollRays();
    // An evolving sky must not cancel its own distribution on every poll.
    // Admit one immutable input through preparation and execution. Coalesce
    // at the NEXT batch boundary. The displayed preview is never a prior
    // sample for the replacement environment.
    if (root->Environment && root->Environment->GeneratedSky && !root->Diagnostic) {
        auto same=[&](const RenderRevision& r,PathSettings camera) {
            camera.View=settings.View;
            return camera==settings && r.SceneIdentity==root->SceneIdentity && r.Assets==root->Assets &&
                r.AcceptedEpoch==root->AcceptedEpoch && r.Environment && r.Environment->GeneratedSky &&
                r.Presentation.Daylight.Sun==root->Presentation.Daylight.Sun;
        };
        if ((m_SolarBatch && !same(*m_SolarBatch,m_SolarCamera)) ||
            (Selected && !same(*Selected->Revision,Selected->Settings))) Reset();
        const auto admitted=m_SolarBatch ? m_SolarBatch : root;
        const auto pose=m_SolarBatch ? m_SolarCamera : settings;
        // Guided batches have no spp target. Once this input completes,
        // do not immediately enqueue it again ahead of a newer request.
        const bool changing=!(pose==settings) || !SameTransport(*admitted,*root);
        auto preview=Selected;
        auto ready=m_SolarDisplay;
        if (preview && m_Presented && (!ready || !ready->load())) ready=m_Presented;
        Update(api,admitted,pose,paused,changing ? 1u : target,
               pose.Denoised() && std::getenv("HAZEL_PRESENTATION_TIMING"),true,false,changing);
        if (Pending || (!Completed && !paused)) {
            m_SolarBatch=admitted;
            m_SolarCamera=pose;
        } else m_SolarBatch.reset();
        m_Selected=Completed ? Completed : preview;
        m_SolarDisplay=std::move(ready);
        if (DaylightTraceEnabled())
            std::printf("DAYLIGHT_PATH requested=%llu batch=%llu selected=%llu samples=%u pending=%d\n",
                (unsigned long long)root->Environment->Generation,
                (unsigned long long)admitted->Environment->Generation,
                (unsigned long long)(Selected ? Selected->Revision->Environment->Generation : 0),
                Selected ? Selected->Samples : 0u,int(bool(Pending)));
        return;
    }
    if (m_SolarBatch || m_SolarDisplay || (Selected && Selected->Revision->Environment &&
        Selected->Revision->Environment->GeneratedSky)) Reset();
    auto preview=Selected;
    Update(api,root,settings,paused,target,settings.Denoised() && std::getenv("HAZEL_PRESENTATION_TIMING"),
           true,false,false,&preview);
    m_Selected=Completed;
    if (!settings.Denoised() && !Selected && !paused && preview) {
        auto prior=settings;
        prior.View=preview->Settings.View;
        if (preview->Settings==prior && SamePathTopology(*preview->Revision,*root)) m_Selected=std::move(preview);
    }
}

void PathView::Composite(const Ref<Framebuffer>& display,float stops)
{
    RenderCommand::StateScope scope;
    if (Selected) {
        const auto& spec=display->GetSpecification();
        if (!m_World) {
            m_World=Framebuffer::Create(spec);
#ifdef HZ_PLATFORM_MACOS
            if (RendererAPI::GetAPI()==RendererAPI::API::Metal)
                std::static_pointer_cast<MetalFramebuffer>(m_World)->SetWorldProducer();
#endif
        }
        if (m_World->GetSpecification().Width!=spec.Width || m_World->GetSpecification().Height!=spec.Height)
            m_World->Resize(spec.Width,spec.Height);
        try {
            m_World->Bind();
            m_World->Clear({0,0,0,1});
            m_World->ClearAttachment(1,-1);
            Renderer2D::BeginScene(glm::mat4(1));
            Renderer2D::DrawQuad(glm::vec2(0),glm::vec2(2),Selected->Mean);
            Renderer2D::EndScene();
            m_World->Unbind();
        } catch (...) {
            Renderer2D::CancelScene();
            m_World->Cancel();
            throw;
        }
    }
    try {
        display->Bind();
        display->Clear({0,0,0,1});
        display->ClearAttachment(1,-1);
        if (Selected) m_World->CompositeWorldTo(display,std::clamp(stops,-16.f,16.f));
#ifdef HZ_PLATFORM_MACOS
        if (Selected && RendererAPI::GetAPI()==RendererAPI::API::Metal) {
            const bool current=Selected==Completed;
            if (current && !m_Presented) m_Presented=CreateRef<std::atomic<uint32_t>>(0);
            std::static_pointer_cast<MetalFramebuffer>(display)->TrackPath(*Selected,current ? m_Presented : nullptr);
        }
#endif
    } catch (...) {
        if (m_World) m_World->Cancel();
        display->Cancel();
        throw;
    }
}

void SceneRenderView::ResetViewportRays()
{
#ifdef HZ_PLATFORM_MACOS
    if (Rays && Rays->Request.Mirrors && RenderCommand::IsConfigured() &&
        RendererAPI::GetAPI()==RendererAPI::API::Metal) {
        auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
        if (api.EditorHost() && api.MirrorResolvePending()) api.MirrorResolveReady(false);
    }
#endif
    Rays.reset();
}

void SceneRenderer::Render(const SceneSubmission &requested, SceneRenderView &view,
                           const Ref<Framebuffer> &display, const std::function<void()> &world2D,
                           const std::function<void()> &screenUI, const ViewResolution* resolution)
{
#ifdef HZ_PLATFORM_MACOS
    if(RendererAPI::GetAPI()==RendererAPI::API::Metal) {
        auto device=static_cast<MetalRendererAPI&>(RenderCommand::Backend()).Device();
        if(view.NativeDevice.lock()!=device){view.Reset();view.NativeDevice=device;}
    } else if(!view.NativeDevice.expired()){view.Reset();view.NativeDevice.reset();}
#endif
    view.ShadowMaps = {};
    // Validate the projection before publishing a ready set into the view.
    // Independent background and lighting may be selected separately. A
    // linked sky and its directional term always belong to one revision.
    if (const auto& root=requested.Revision) {
        if (root->Presentation.Daylight.Linked || requested.Presentation.Daylight.Linked ||
            (requested.Environment && requested.Environment->GeneratedSky)) {
            const auto& sun=requested.Light;
            if (requested.Assets!=root->Assets || requested.Environment!=root->Environment ||
                requested.Presentation.Daylight.Linked!=root->Presentation.Daylight.Linked ||
                requested.Presentation.Daylight.Sun!=root->Presentation.Daylight.Sun ||
                bool(sun)!=bool(root->Light) || (sun && (!(sun->Handle==root->Light->Handle) ||
                    sun->ToLight!=root->Light->ToLight || sun->Incident!=root->Light->Incident)))
                throw std::invalid_argument("Mixed daylight projection");
        }
        if (requested.RectLights.size()!=root->RectLights.size())
            throw std::invalid_argument("Missing rectangle light");
        for (size_t i=0;i<root->RectLights.size();++i) {
            const auto& panel=root->RectLights[i];
            const auto& light=requested.RectLights[i];
            const auto* instance=root->Resolve(panel.Handle);
            if (!instance || !instance->Draw.RectPanel || instance->Draw.Identity!=panel.Identity ||
                !(light.Handle==panel.Handle) || light.Identity!=panel.Identity || light.Position!=panel.Position ||
                light.X!=panel.X || light.Y!=panel.Y || light.Normal!=panel.Normal || light.Area!=panel.Area ||
                light.Radiance!=panel.Radiance || light.CastShadows!=panel.CastShadows)
                throw std::invalid_argument("Stale rectangle light");
        }
    }
    std::optional<SceneSubmission> previous;
    if (requested.Environment && requested.Environment->GeneratedSky) {
        if (!requested.Assets || !requested.Revision)
            throw std::logic_error("Daylight requires a sealed scene and project assets");
        try {
            auto ready=requested.Assets->RealizeEnvironment(requested.Environment);
            view.DaylightResources=std::move(ready);
            view.DaylightRevision=requested.Revision;
        } catch (const std::exception& error) {
            const auto& prior=view.DaylightRevision;
            if (!prior || !view.DaylightResources || requested.CaptureRadiance ||
                prior->SceneIdentity!=requested.SceneIdentity || prior->Assets!=requested.Assets ||
                prior->Presentation.Daylight.Sun!=requested.Presentation.Daylight.Sun)
                throw;
            HZ_CORE_WARN("Daylight upload deferred, holding previous complete revision: {}",error.what());
            previous=ProjectView(prior,requested.Camera,resolution ? resolution->Scene.Extent : glm::uvec2(0));
            view.ApplyPreviewSampling(previous->Presentation);
            previous->FrameSeconds=requested.FrameSeconds;
            previous->CameraDiscontinuity=true;
        }
    } else {
        view.DaylightResources.reset();
        view.DaylightRevision.reset();
    }
    const SceneSubmission& input=previous ? *previous : requested;
    static const bool timePresentation=std::getenv("HAZEL_PRESENTATION_TIMING")!=nullptr;
    if (timePresentation && !view.BloomMetrics) {
        view.BloomMetrics=std::make_shared<BloomTiming>();
        view.DefocusTiming=std::make_shared<DepthOfFieldTiming>();
        view.ShutterTiming=std::make_shared<CameraMotionTiming>();
        view.ExposureTiming=std::make_shared<ExposureMeterTiming>();
        view.LensTiming=std::make_shared<LensEffectsTiming>();
    }
    if (display)
    {
        if (display->m_UseSceneReconstruction) display->m_Reconstruction = input.Presentation.Reconstruction;
        const auto& spec = display->GetSpecification();
        const auto target = ViewSurface::Full({spec.Width, spec.Height});
        const auto geometry = resolution ? *resolution : display->PresentationResolution();
        // Raster and effect passes currently fill the scene allocation. Output
        // placement belongs to the downstream presenter.
        if (!geometry.Valid() || !(geometry.Scene == target))
            throw std::invalid_argument("Unsupported scene target or active aspect ratio");
        if (view.m_Resolution && !(*view.m_Resolution == geometry)) view.ResetViewHistory();
        view.m_Resolution = geometry;
    }
    else
    {
        if (resolution) throw std::invalid_argument("Explicit resolution requires a scene target");
        view.Suspend();
    }
    // The transient diagnostic is scoped to one receiver in an ordinary view.
    Ref<Framebuffer> planarSource;
    // Before handoff the reflected view is still an unsubmitted packet.
    // Unwind it even if lighting setup fails or the consumer is suppressed.
    struct PendingCapture {
        Ref<Framebuffer>& Source;
        ~PendingCapture() { if (Source) Source->Cancel(); }
    } pendingCapture{planarSource};
    glm::mat4 planarVP(1);
    int planarReceiver = -1;
    if (view.PlanarDiagnostic && input.Revision && display && !input.CaptureRadiance &&
        !input.ShadowView && !input.LocalLightingView && !input.AmbientOcclusionView &&
        input.Presentation.SceneReferred && input.Debug == SurfaceView::Shaded) {
        const auto& diagnostic = *view.PlanarDiagnostic;
        const auto receiver = std::find_if(input.Meshes.begin(), input.Meshes.end(),
            [&](const SubmittedMesh& mesh) { return mesh.Identity == diagnostic.Receiver; });
        if (!std::isfinite(diagnostic.Height) || !(diagnostic.Bounds.x < diagnostic.Bounds.z) ||
            !(diagnostic.Bounds.y < diagnostic.Bounds.w))
            throw std::runtime_error("Invalid planar receiver bounds");
        if (receiver != input.Meshes.end() && input.Camera.Position.y > diagnostic.Height + .001f) {
            auto camera = input.Camera;
            camera.Position.y = 2 * diagnostic.Height - camera.Position.y;
            camera.ToCamera.y = -camera.ToCamera.y;
            if (diagnostic.Reference) {
                // Independent right-handed camera basis. Projection retains its
                // own horizontal orientation when sampled by the receiver.
                const auto up = glm::dvec3(glm::inverse(glm::dmat4(input.Camera.View))[1]);
                camera.View = glm::mat4(glm::translate(glm::lookAt(glm::dvec3(0),
                    -glm::dvec3(camera.ToCamera), glm::dvec3(up.x, -up.y, up.z)),
                    -glm::dvec3(camera.Position)));
            } else {
                glm::mat4 mirror(1);
                mirror[1][1] = -1;
                mirror[3][1] = 2 * diagnostic.Height;
                camera.View = input.Camera.View * mirror;
            }
            camera.ViewProjection = camera.Projection * camera.View;
            planarVP = camera.ViewProjection;
            planarReceiver = receiver->Picking;

            auto size = display->GetSpecification();
            if (!diagnostic.Reference) {
                size.Width = (size.Width + 1) / 2;
                size.Height = (size.Height + 1) / 2;
            }
            size.Samples = 1;
            size.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
                FramebufferTextureFormat::DEPTH32F};
            if (!view.PlanarTarget) view.PlanarTarget = Framebuffer::Create(size);
            else if (view.PlanarTarget->GetSpecification().Width != size.Width ||
                     view.PlanarTarget->GetSpecification().Height != size.Height)
                view.PlanarTarget->Resize(size.Width, size.Height);
            if (!view.PlanarView) view.PlanarView = std::make_unique<SceneRenderView>();

            auto reflected = ProjectView(input.Revision, camera, {size.Width, size.Height});
            reflected.CaptureRadiance = true;
            reflected.PlanarClipHeight = diagnostic.Height + .001f;
            reflected.MirroredWinding = !diagnostic.Reference;
            reflected.Presentation.Background.a = 0;
            reflected.Presentation.AmbientOcclusion.Enabled = false;
            reflected.Presentation.TemporalAA = false;
            reflected.Presentation.ScreenReflections.Enabled = false;
            reflected.Presentation.Bloom.Enabled = false;

            RenderCommand::StateScope state;
            display->Unbind();
            planarSource = view.PlanarTarget;
            planarSource->Bind();
            try {
                planarSource->Clear(reflected.Presentation.Background);
                planarSource->ClearAttachment(1, -1);
                Render(reflected, *view.PlanarView, planarSource, [] {}, [] {});
                planarSource->Unbind();
            } catch (...) {
                planarSource->Cancel();
                throw;
            }
#ifdef HZ_PLATFORM_MACOS
            static_cast<MetalFramebuffer&>(*display).Resume();
#endif
        }
    } else {
        view.PlanarTarget.reset();
        view.PlanarView.reset();
    }
    if(input.ShadowView>10)throw std::runtime_error("Unsupported directional shadow inspection");
    const bool shadows = input.Presentation.Shadows.Enabled && input.Light.has_value();
    SpotShadowLayout spotLayout;
    PointShadowLayout pointLayout;
    SceneSubmission shadowed;
    try {
        if (input.CaptureRadiance &&
            (!display || !input.Presentation.SceneReferred || input.Presentation.TemporalAA ||
             input.Presentation.AmbientOcclusion.Enabled || input.Presentation.ScreenReflections.Enabled ||
             (!input.PlanarClipHeight && (!input.ReflectionProbes.empty() ||
              (input.Environment && input.Environment->SceneCapture))) || input.Debug != SurfaceView::Shaded ||
             display->GetSpecification().Samples != 1 || display->GetSpecification().Attachments.Attachments.empty() ||
             display->GetSpecification().Attachments.Attachments[0].TextureFormat != FramebufferTextureFormat::RGBA32F))
            throw std::runtime_error("Probe capture requires a private single-sample FP32 radiance view");
        if (input.ReflectionProbes.size() > MaxReflectionProbes ||
            (!input.ReflectionProbes.empty() && (!input.Assets || !input.Presentation.SceneReferred)))
            throw std::runtime_error("Reflection probes require project assets, scene-referred presentation and at most two probes");
        view.ReflectionProbes = {};
        ViewReflectionProbes probes;
        if (!input.Meshes.empty())
            for (size_t i = 0; i < input.ReflectionProbes.size(); ++i)
                probes[i] = input.Assets->RealizeReflectionProbe(input.ReflectionProbes[i].Environment);
        view.ReflectionProbes = std::move(probes);
        if (input.LocalLights.size() > MaxLocalLights)
            throw std::runtime_error("Submission exceeds 320 local lights; no lights were truncated");
        spotLayout = FitSpotShadows(input);
        pointLayout = FitPointShadows(input);
        if (shadows || spotLayout.Count || pointLayout.Side) {
            if (!display) throw std::runtime_error("Shadows require an explicit view target");
            shadowed = input;
            if (shadows) {
                shadowed.Shadows = FitDirectionalShadows(input);
                shadowed.Shadows.Range.w = float(input.ShadowView);
            }
            shadowed.SpotShadows = spotLayout.Data;
            shadowed.PointShadows = pointLayout.Data;
        }
    } catch (...) {
        view.Temporal = {};
        if (display && RendererAPI::GetAPI() == RendererAPI::API::Metal) display->Cancel();
        throw;
    }
    const bool spotShadows = spotLayout.Count != 0;
    const bool pointShadows = pointLayout.Side != 0;
    const bool anyShadows = shadows || spotShadows || pointShadows;
    const auto& frame = anyShadows ? shadowed : input;
    if (!shadows) view.ShadowDepth.reset();
    if (!spotShadows) view.SpotShadowDepth.reset();
    if (!pointShadows) view.PointShadowDepth.reset();
    if (frame.LocalMetrics) {
        frame.LocalMetrics->PointShadows = pointShadows ? 1 : 0;
        frame.LocalMetrics->RequestedPointShadows = pointLayout.Requested;
        frame.LocalMetrics->PointShadowBytes = uint64_t(PointShadowFaces) * pointLayout.Side * pointLayout.Side * sizeof(float);
        frame.LocalMetrics->SpotShadows = spotLayout.Count;
        frame.LocalMetrics->RequestedSpotShadows = spotLayout.Requested;
        frame.LocalMetrics->SpotShadowBytes = uint64_t(spotLayout.Extent.x) * spotLayout.Extent.y * sizeof(float);
    }
    const auto directionalExtent = glm::uvec2(shadows ? 2 * frame.Presentation.Shadows.Resolution : 0);
    const auto pointExtent = glm::uvec2(3, 2) * pointLayout.Side;
    auto renderShadowAtlas = [&](Ref<Framebuffer>& atlas, glm::uvec2 extent, auto drawTiles) {
        FramebufferSpecification size;
        size.Width = extent.x;
        size.Height = extent.y;
        size.Attachments = {FramebufferTextureFormat::DEPTH32F};
        if (!atlas || atlas->GetSpecification().Width != size.Width || atlas->GetSpecification().Height != size.Height)
            atlas = Framebuffer::Create(size);
        atlas->Bind();
        try {
            atlas->Clear(glm::vec4(0));
            drawTiles();
        } catch (...) {
            atlas->Unbind();
            throw;
        }
        atlas->Unbind();
    };
    auto drawShadowTiles = [&](glm::uvec2 offset, unsigned count, auto tile, ShadowMapKind kind) {
        const bool localAtlas = kind != ShadowMapKind::Directional;
        SceneSubmission depth;
        depth.Assets = frame.Assets;
        depth.Revision = frame.Revision;
        depth.SceneIdentity = frame.SceneIdentity;
        for (unsigned index = 0; index < count; ++index) {
            glm::vec3 origin(0);
            auto viewport = tile(index, depth.Camera.ViewProjection, origin);
            viewport.x += offset.x;
            viewport.y += offset.y;
            RenderCommand::SetViewport(viewport.x, viewport.y, viewport.z, viewport.w);
            if (localAtlas) {
                auto tileRaster = RenderCommand::GetRasterState();
                tileRaster.ClipEnabled = true;
                tileRaster.ClipRect = glm::ivec4(viewport);
                RenderCommand::SetRasterState(tileRaster);
            }
            depth.Meshes.clear();
            for (const auto& draw : frame.ShadowCasters) {
                const auto& bounds = draw.BoundsForDraw();
                auto model = draw.World;
                if (localAtlas) model[3] -= glm::vec4(origin, 0);
                if (ShadowCasterVisible(bounds.Min, bounds.Max, depth.Camera.ViewProjection * model)) {
                    depth.Meshes.push_back(draw);
                }
            }
            if (!depth.Meshes.empty())
                Renderer3D::Render(depth,false,true,false,nullptr,false,Renderer3D::MaterialPass::Opaque,origin);
#ifdef HZ_PLATFORM_MACOS
            if (localAtlas && RendererAPI::GetAPI()==RendererAPI::API::Metal) {
                const bool pointFace = kind == ShadowMapKind::Point;
                const int light = pointFace ? int(pointLayout.LightIndex + 1) : frame.SpotShadows.LightIndices[index];
                const auto& atlas = pointFace ? view.PointShadowDepth : view.SpotShadowDepth;
                static_cast<MetalFramebuffer&>(*atlas).EndLocalShadowRegion(light, viewport);
            }
#endif
        }
    };
    auto renderShadows = [&] {
        if (!anyShadows) return;
        RenderCommand::StateScope restoreRaster;
        const auto directional = [&](glm::uvec2 offset) {
            const unsigned side = directionalExtent.x / 2;
            drawShadowTiles(offset, 4, [&](unsigned index, glm::mat4& vp, glm::vec3&) {
                vp = frame.Shadows.VP[index];
                return glm::uvec4((index % 2) * side, (index / 2) * side, side, side);
            }, ShadowMapKind::Directional);
        };
        const auto spot = [&](glm::uvec2 offset) {
            drawShadowTiles(offset, spotLayout.Count, [&](unsigned index, glm::mat4& vp, glm::vec3& origin) {
                vp = frame.SpotShadows.VP[index];
                const int light = frame.SpotShadows.LightIndices[index];
                origin = light < 0 ? frame.RectLights[-light - 1].Position : frame.LocalLights[light - 1].Position;
                const auto& tile = frame.SpotShadows.Tiles[index];
                return glm::uvec4(unsigned(tile.x), 0, unsigned(tile.y), unsigned(tile.y));
            }, ShadowMapKind::Spot);
        };
        const auto point = [&](glm::uvec2 offset) {
            const unsigned side = pointLayout.Side;
            drawShadowTiles(offset, PointShadowFaces,
                [&](unsigned face, glm::mat4& vp, glm::vec3& origin) {
                    vp = pointLayout.VP[face];
                    origin = frame.LocalLights[pointLayout.LightIndex].Position;
                    return glm::uvec4((face % 3) * side, (face / 3) * side, side, side);
                }, ShadowMapKind::Point);
        };
        if (shadows) renderShadowAtlas(view.ShadowDepth, directionalExtent, [&] { directional(glm::uvec2(0)); });
        if (spotShadows) renderShadowAtlas(view.SpotShadowDepth, spotLayout.Extent, [&] { spot(glm::uvec2(0)); });
        if (pointShadows) renderShadowAtlas(view.PointShadowDepth, pointExtent, [&] { point(glm::uvec2(0)); });
    };
    auto prepareShadowDepth = [&](const Ref<Framebuffer>& target) {
        if (shadows) target->PrepareShadowDepth(view.ShadowDepth, ShadowMapKind::Directional);
        if (spotShadows) target->PrepareShadowDepth(view.SpotShadowDepth, ShadowMapKind::Spot);
        if (pointShadows) target->PrepareShadowDepth(view.PointShadowDepth, ShadowMapKind::Point);
    };
    const bool traceView = view.ReflectionDebug != ReflectionResolveView::Shaded;
    const bool temporalEligible=!view.CompatiblePreview && !traceView && !frame.CaptureRadiance && RendererAPI::GetAPI()==RendererAPI::API::Metal &&
        frame.Presentation.SceneReferred && frame.Debug==SurfaceView::Shaded && frame.AmbientOcclusionView==0 && frame.LocalLightingView==0 && frame.ShadowView==0;
    if (display && display->RequestedReconstruction() != ReconstructionMode::MetalFXTemporal)
        display->m_ReconstructedPresentation.reset();
    auto presentationTarget = display;
    bool useMetalFX = false;
#ifdef HZ_PLATFORM_MACOS
    std::shared_ptr<MetalFXTemporal> scaler;
    if (display && RendererAPI::GetAPI() == RendererAPI::API::Metal) {
        scaler = std::static_pointer_cast<MetalFramebuffer>(display)->SelectTemporal(*view.Resolution(),
            temporalEligible && !view.SpatialReconstruction && !frame.CaptureRadiance && view.TemporalDebug == 0, view.m_TemporalScaler, view.m_ScalerExtent);
        useMetalFX = bool(scaler);
        if (useMetalFX && view.Resolution()->Scene.Extent != view.Resolution()->Output.Extent) {
            const auto output = view.Resolution()->Output;
            auto spec = display->GetSpecification();
            spec.Width = output.Extent.x;
            spec.Height = output.Extent.y;
            auto& target = display->m_ReconstructedPresentation;
            if (!target) target = view.ReconstructedOutput;
            if (!target) target = Framebuffer::Create(spec);
            else target->Resize(spec.Width,spec.Height);
            target->SetOutputSize(output.Allocation);
            view.ReconstructedOutput = target;
            presentationTarget = target;
        } else {
            display->m_ReconstructedPresentation.reset();
            view.ReconstructedOutput.reset();
        }
    }
#endif
    if (!useMetalFX) view.StableMotion.reset();
    const bool spatial = temporalEligible && view.SpatialReconstruction;
    const bool temporal = temporalEligible && (frame.Presentation.TemporalAA || useMetalFX) && !spatial;
    const unsigned coverageEighths = temporal && !useMetalFX ? view.TemporalCoverageEighths : 0;
    const bool layeredCoverage = coverageEighths && view.TemporalLayeredCoverage;
    if (coverageEighths && coverageEighths != 7 && coverageEighths != 8)
        throw std::runtime_error("Temporal coverage study needs a 7/8 or full-rate input");
    const bool geometryCoverage = !useMetalFX && temporal && !coverageEighths && view.TemporalGeometryCoverage &&
        view.TemporalDebug == 0;
    if (!geometryCoverage) view.CoverageRaster.reset();
    const bool reconstruct = temporal || spatial;
    if (!reconstruct) {
        if (view.Temporal.Submitted) view.Radiance.reset();
        view.Temporal = {};
        view.Jittered.reset();
        view.Motion.reset();
        view.TemporalMetrics->Valid = false;
    }
    if(frame.Presentation.TemporalAA && RendererAPI::GetAPI()!=RendererAPI::API::Metal && !view.WarnedUnsupportedTAA) {
        HZ_CORE_WARN("TAA request inactive: full-resolution temporal resolve requires Metal 4");view.WarnedUnsupportedTAA=true;
    }
    SceneSubmission sample,motion;
    glm::vec2 jitter(0);
    bool historyValid=false;
    std::shared_ptr<std::atomic<bool>> submitted;
    if(reconstruct) {
        sample=frame;motion=frame;
        if(!display || !ValidCamera(frame.Camera.ViewProjection) ||
            !std::isfinite(glm::dot(frame.Camera.Position,frame.Camera.Position)) ||
            !std::isfinite(glm::dot(frame.Camera.ToCamera,frame.Camera.ToCamera)) || glm::length(frame.Camera.ToCamera)<.5f) {view.Temporal={};throw std::runtime_error("TAA requires a finite invertible camera and explicit view target");}
        const auto& extent=display->GetSpecification();auto& state=view.Temporal;
        historyValid=state.MetalFX == useMetalFX && state.Submitted && state.Submitted->load() && state.Width==extent.Width && state.Height==extent.Height &&
            state.Spatial==spatial && state.CoverageEighths==coverageEighths && state.LayeredCoverage==layeredCoverage &&
            state.Previous.SceneIdentity==frame.SceneIdentity && state.Previous.Assets==frame.Assets &&
            state.Previous.Presentation.SameTemporalInputs(frame.Presentation) &&
            state.Previous.ReflectionProbes==frame.ReflectionProbes && !frame.CameraDiscontinuity && !CameraCut(frame,state.Previous.Camera);
        if (historyValid) {
            const auto& prior = state.Previous.RectLights;
            historyValid = prior.size() == frame.RectLights.size();
            for (size_t i = 0; historyValid && i < prior.size(); ++i) {
                const auto& a = prior[i];
                const auto& b = frame.RectLights[i];
                historyValid = a.Handle == b.Handle && a.Position == b.Position && a.X == b.X && a.Y == b.Y &&
                    a.Normal == b.Normal && a.Radiance == b.Radiance && a.CastShadows == b.CastShadows;
            }
        }
        if (historyValid) {
            // A different admission or map resolution is an abrupt lighting edit.
            for (unsigned slot = 0; slot < MaxSpotShadows; ++slot) {
                int current = frame.SpotShadows.LightIndices[slot];
                int previous = state.Previous.SpotShadows.LightIndices[slot];
                // Rectangles were checked by ordered handle and pose above.
                if (current < 0 || previous < 0) {
                    if (current == previous) continue;
                    historyValid = false;
                    break;
                }
                if (bool(current) != bool(previous) || (current &&
                    (frame.LocalLights[current - 1].Identity != state.Previous.LocalLights[previous - 1].Identity ||
                     !(frame.LocalLights[current - 1].Handle == state.Previous.LocalLights[previous - 1].Handle) ||
                     frame.SpotShadows.Tiles[slot].y != state.Previous.SpotShadows.Tiles[slot].y))) {
                    historyValid = false;
                    break;
                }
            }
        }
        if (historyValid) {
            const auto current = frame.PointShadows.Parameters;
            const auto previous = state.Previous.PointShadows.Parameters;
            historyValid = current.y == previous.y && (!current.x ||
                (frame.LocalLights[unsigned(current.x) - 1].Handle == state.Previous.LocalLights[unsigned(previous.x) - 1].Handle &&
                frame.LocalLights[unsigned(current.x) - 1].Identity ==
                    state.Previous.LocalLights[unsigned(previous.x) - 1].Identity));
        }
        state.ResetHistory = !historyValid;
        if(!historyValid)state.Phase=0;
        if (temporal) {
            jitter={TemporalHalton(state.Phase%(useMetalFX ? 32u : 64u)+1,2)-.5f,TemporalHalton(state.Phase%(useMetalFX ? 32u : 64u)+1,3)-.5f};
            const auto rasterExtent = [coverageEighths](unsigned pixels) {
                return coverageEighths ? std::max(1u, (pixels * coverageEighths + 4) / 8) : pixels;
            };
            glm::mat4 offset(1);
            offset[3][0]=2*jitter.x/float(rasterExtent(extent.Width));
            offset[3][1]=2*jitter.y/float(rasterExtent(extent.Height));
            sample.Camera.ViewProjection=offset*frame.Camera.ViewProjection;
            sample.TemporalPhase=state.Phase%(useMetalFX ? 32u : 64u)+1;
        }
        MatchMotion(motion, state.Previous, historyValid);
        if (useMetalFX) {
            motion.Camera.ViewProjection = sample.Camera.ViewProjection;
            motion.ReconstructionMotionJitterUV = jitter / glm::vec2(extent.Width, extent.Height);
        }
        submitted=std::make_shared<std::atomic<bool>>(false);
    }
    if(frame.LocalLightingView>3)throw std::runtime_error("Unsupported local-light inspection");
    if(frame.LocalLightingView>1 && RendererAPI::GetAPI()!=RendererAPI::API::Metal)
        throw std::runtime_error("Tile inspection requires Metal 4");
    if(frame.AmbientOcclusionView>4)throw std::runtime_error("Unsupported ambient-occlusion inspection");
    if(!frame.Presentation.AmbientOcclusion.Enabled || frame.Meshes.empty())view.AmbientTiming->Valid=false;
    if (unsigned(frame.Debug) > unsigned(SurfaceView::NormalHorizon) && frame.Debug != SurfaceView::DirectGGX)
        throw std::runtime_error("Unsupported surface inspection");
    if (frame.LinearLightingInspection && frame.Debug != SurfaceView::DirectGGX &&
        (frame.Debug < SurfaceView::Direct || frame.Debug > SurfaceView::NormalHorizon))
        throw std::runtime_error("Linear lighting inspection requires a lighting-term view and a float target");
    if (frame.LinearLightingInspection && (!display || display->GetSpecification().Attachments.Attachments.empty() ||
        display->GetSpecification().Attachments.Attachments[0].TextureFormat != FramebufferTextureFormat::RGBA32F))
        throw std::runtime_error("Linear lighting inspection requires an explicit FP32 color target");
    const auto& bloom = frame.Presentation.Bloom;
    const auto& optics = frame.Camera.LensEffects;
    const auto& grade = frame.Camera.ColorGrade;
    const bool useBloom = frame.Camera.BloomOverride.value_or(bloom.Enabled) && bloom.Intensity > 0 && frame.Presentation.SceneReferred &&
        !frame.CaptureRadiance && frame.Debug == SurfaceView::Shaded && frame.AmbientOcclusionView == 0 &&
        frame.LocalLightingView == 0 && frame.ShadowView == 0 && view.TemporalDebug == 0;
    const auto& exposure = frame.Camera.ExposureOverride ? *frame.Camera.ExposureOverride : frame.Presentation.Exposure;
    const bool photographic = frame.Presentation.SceneReferred &&
        !frame.CaptureRadiance && frame.Debug == SurfaceView::Shaded && frame.AmbientOcclusionView == 0 &&
        frame.LocalLightingView == 0 && frame.ShadowView == 0 && view.TemporalDebug == 0;
    const bool flare = photographic && optics.FlareStrength > 0 && (optics.GhostCount ||
        optics.HaloStrength > 0 || optics.Starburst > 0 || optics.AnamorphicStreak > 0);
    const bool dirt = photographic && (useBloom || flare) && optics.DirtStrength > 0 && !optics.DirtTexture.empty();
    const bool lensEffects = photographic && (flare || dirt || optics.Vignette > 0 ||
        optics.ChromaticPixels > 0 || optics.Distortion != 0 || optics.Grain > 0);
    if (!useBloom && !flare) view.Bloom = {};
    if (!useBloom && view.BloomMetrics) *view.BloomMetrics = {};
    if (!lensEffects) view.Lens = {};
    const bool colorLUT = photographic && grade.LUTStrength > 0 && !grade.LUT.empty() && frame.Assets;
    const bool colorGrade = photographic && (grade.HasWhiteBalance() || grade.HasToneControls() || colorLUT);
    if (!colorLUT) view.ColorGrade = {};
    const bool automatic = exposure.Mode == ExposureMode::Automatic && photographic;
    const bool defocus = frame.Camera.DepthOfField.Enabled && photographic && !frame.Camera.Orthographic;
    const bool shutter = frame.Camera.MotionBlur.Enabled && photographic && display;
    if (!automatic) view.Exposure = {};
    if (!defocus) view.Focus = {};
    if (!shutter) view.Shutter = {};
    auto prepareShutter = [&] {
        if (!shutter) return;
        const auto& spec = view.Radiance->GetSpecification();
        const glm::uvec2 extent = useMetalFX ? view.Resolution()->Scene.Extent : glm::uvec2(spec.Width,spec.Height);
        const auto& settings = frame.Camera.MotionBlur;
        settings.Validate();
        auto& state = view.Shutter;
        auto& pass = state.Pass;
        const auto optics = frame.Camera.Physical.value_or(PhysicalCamera{});
        optics.Validate();
        const double fraction = settings.Fraction(optics, frame.FrameSeconds >= 1e-6f ? frame.FrameSeconds : 0.0);
        const bool continuous = reconstruct ? historyValid :
            pass.Submitted && pass.Submitted->load() && extent == state.Extent &&
            state.Previous.SceneIdentity == frame.SceneIdentity && state.Previous.Assets == frame.Assets &&
            !frame.CameraDiscontinuity && !CameraCut(frame, state.Previous.Camera);
        pass.Valid = continuous && fraction > 0 && ValidCamera(frame.Camera.ViewProjection);
        pass.Submitted = std::make_shared<std::atomic<bool>>(false);
        if (!pass.Valid) {
            pass.Vectors.reset();
            if (fraction == 0) {
                pass.TileMax.reset(); pass.NeighborMax.reset(); pass.Filtered.reset();
                state.SpatialVectors.reset();
            }
            return;
        }
        pass.Timing = view.ShutterTiming;
        auto& moving = pass.Parameters.MovingIDMask;
        moving = glm::uvec4(0);
        auto requiresVector = [&](const SubmittedMesh& draw) {
            const bool needed = !draw.PreviousValid || draw.PreviousWorld != draw.World || draw.Posed != draw.PreviousPose;
            if (needed && draw.Picking >= 0) {
                const auto bit = (uint32_t(draw.Picking) * 0x9e3779b9u) >> 26;
                moving[bit / 32] |= 1u << (bit % 32);
            }
            return needed;
        };
        if (reconstruct) {
            state.SpatialVectors.reset();
            pass.Vectors = useMetalFX ? view.StableMotion : view.Motion;
            for (const auto& draw : motion.Meshes) requiresVector(draw);
        } else {
            motion = frame;
            MatchMotion(motion, state.Previous, true);
            motion.Meshes.erase(std::remove_if(motion.Meshes.begin(), motion.Meshes.end(),
                [&](const auto& draw) { return !requiresVector(draw); }), motion.Meshes.end());
            auto size = display->GetSpecification();
            size.Width = motion.Meshes.empty() ? 1 : (extent.x + 1) / 2;
            size.Height = motion.Meshes.empty() ? 1 : (extent.y + 1) / 2;
            size.Samples = 1;
            size.Scratch = FramebufferSpecification::CameraScratch::MotionBlur;
            size.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
                FramebufferTextureFormat::DEPTH32F};
            if (!state.SpatialVectors)
                state.SpatialVectors = Framebuffer::Create(size);
            else if (state.SpatialVectors->GetSpecification().Width != size.Width ||
                     state.SpatialVectors->GetSpecification().Height != size.Height)
                state.SpatialVectors->Resize(size.Width, size.Height);
            pass.Vectors = state.SpatialVectors;
            RenderCommand::StateScope scope;
#ifdef HZ_PLATFORM_MACOS
            if (RendererAPI::GetAPI() == RendererAPI::API::Metal)
                std::static_pointer_cast<MetalFramebuffer>(pass.Vectors)->SetTemporalProducer(MetalTemporalRole::Shutter, pass.Submitted);
#endif
            pass.Vectors->Bind();
            pass.Vectors->Clear(glm::vec4(0));
            auto raster = RenderCommand::GetRasterState();
            raster.Viewport = {0, 0, size.Width, size.Height};
            RenderCommand::SetRasterState(raster);
            Renderer3D::Render(motion, false, false, true);
            pass.Vectors->Unbind();
        }
        pass.Prepare(extent);
        const glm::mat4 inverse = glm::inverse(frame.Camera.ViewProjection);
        glm::mat4 direction(1);
        direction[3] = glm::vec4(-frame.Camera.Position, 0);
        pass.Parameters.CurrentToPrevious = motion.PreviousViewProjection * inverse;
        pass.Parameters.SkyToPrevious = motion.PreviousViewProjection * direction * inverse;
        const bool cinematic = settings.Quality == MotionBlurQuality::Cinematic;
        const float radius = cinematic ? std::min(40.f, extent.y * .016f) : std::min(24.f, extent.y * .008f);
        pass.Parameters.Shutter = {float(.5 * fraction), radius, cinematic ? 17.f : 5.f, 0};
        const auto& p = frame.Camera.Projection;
        pass.Parameters.Projection = {p[2][2], p[3][2], frame.Camera.Orthographic ? 1.f : 0.f,
            frame.Camera.Orthographic ? 1.f / p[2][2] : 0.f};
    };
    auto presentWorld = [&] {
        auto lens = frame.Camera.Physical.value_or(PhysicalCamera{});
        lens.Validate();
        exposure.Validate();
        const float gain = automatic ? exposure.CompensationStops : lens.Log2ExposureGain(exposure.CompensationStops);
        const auto& spec = view.Radiance->GetSpecification();
        const glm::uvec2 extent(spec.Width, spec.Height);
        const auto opticalExtent = useMetalFX ? view.Resolution()->Scene.Extent : extent;
        const float seconds = std::isfinite(frame.FrameSeconds) ? std::max(frame.FrameSeconds, 0.f) : 0.f;
        if (useBloom || flare) {
            bloom.Validate();
            view.Bloom.Timing = useBloom ? view.BloomMetrics : nullptr;
            view.Bloom.Prepare(opticalExtent.x, opticalExtent.y, useBloom ? bloom.Intensity : 0.f, bloom.Radius, useBloom);
        }
        if (lensEffects) {
            optics.Validate();
            auto& state = view.Lens;
            auto& pass = state.Pass;
            const float aspect = float(extent.x) / extent.y;
            const auto chiefTangent = [&](int axis) {
                const auto value = frame.Camera.Projection[axis][axis];
                return !frame.Camera.Orthographic && std::isfinite(value) && std::abs(value) > 1e-6f ? 1.f / value : 0.f;
            };
            if (flare) {
                // Aperture draws finer rays. Only the target changes size, the
                // filtered highlight input remains the third downsample.
                const bool aperture = optics.Style == FlareStyle::Aperture;
                const auto& target = view.Bloom.Levels[std::min<size_t>(aperture ? 1 : 2, view.Bloom.Levels.size() - 1)].Down;
                pass.PrepareFlare(target->GetSpecification());
                pass.Timing = view.LensTiming;
                // The sign selects the footprint inside the existing 48-byte Metal packet.
                pass.Parameters = {{optics.Style == FlareStyle::Soft ? -optics.FlareStrength : optics.FlareStrength, float(optics.GhostCount), optics.GhostSpacing, optics.HaloStrength},
                                   {optics.HaloRadius, optics.Starburst, optics.AnamorphicStreak, aperture ? -aspect : aspect},
                                   {chiefTangent(0), chiefTangent(1), glm::smoothstep(2.f, 11.f, lens.Aperture),
                                    frame.Camera.DepthOfField.ApertureRotation}};
            } else pass.Flare.reset();
            if (dirt && frame.Assets) {
                if (state.DirtPath != optics.DirtTexture || state.DirtAssets.lock() != frame.Assets ||
                    state.DirtEpoch != frame.Assets->Epoch()) {
                    state.DirtPath = optics.DirtTexture;
                    state.DirtAssets = frame.Assets;
                    state.DirtEpoch = frame.Assets->Epoch();
                    pass.DirtTexture.reset();
                    auto sampling = TextureSpecification::FileDefaults();
                    sampling.GenerateMips = false;
                    sampling.MinFilter = sampling.MagFilter = TextureFilter::Linear;
                    sampling.WrapS = sampling.WrapT = TextureWrap::ClampToEdge;
                    try {
                        pass.DirtTexture = frame.Assets->Texture(optics.DirtTexture, sampling);
                        if (pass.DirtTexture && !pass.DirtTexture->IsLoaded())
                            pass.DirtTexture.reset();
                    } catch (const std::exception& error) {
                        HZ_CORE_WARN("Lens dirt '{}' unavailable: {}", optics.DirtTexture.generic_u8string(), error.what());
                    }
                }
            } else {
                pass.DirtTexture.reset();
                state.DirtPath.clear();
                state.DirtAssets.reset();
            }
            if (state.Camera != frame.Camera.Identity || state.Scene != frame.SceneIdentity ||
                state.Extent != extent || frame.CameraDiscontinuity)
                state.Noise = 0;
            state.Camera = frame.Camera.Identity;
            state.Scene = frame.SceneIdentity;
            state.Extent = extent;
            pass.Presentation = {{optics.Vignette, optics.ChromaticPixels * extent.y / 1080.f, optics.Distortion, optics.Grain},
                {chiefTangent(0), chiefTangent(1), float(state.Noise++ % 1024), flare ? 1.f : 0.f},
                {optics.DirtStrength, optics.DirtScale,
                 pass.DirtTexture ? float(pass.DirtTexture->GetWidth()) / pass.DirtTexture->GetHeight() : 1.f,
                 pass.DirtTexture ? 1.f : 0.f}};
        }
        if (defocus) {
            const auto& settings = frame.Camera.DepthOfField;
            settings.Validate();
            auto& focus = view.Focus;
            const float subjectDepth = frame.Camera.FocusSubjectDepth.value_or(0);
            const bool tracked = settings.TrackedSubject && std::isfinite(subjectDepth) &&
                subjectDepth > lens.FocalLengthMM / 1000.0;
            const float requestedDistance = tracked ? subjectDepth : lens.FocusDistance;
            double requested = 1.0 / requestedDistance;
            const bool continuous = focus.InverseDistance > 0 && focus.Scene == frame.SceneIdentity &&
                focus.Extent == extent && !frame.CameraDiscontinuity && !CameraCut(frame, focus.Camera);
            const bool sameSubject = continuous && focus.TrackedGoal > 0 &&
                settings.TrackedSubject == focus.Camera.DepthOfField.TrackedSubject;
            if (sameSubject && tracked &&
                std::abs(requested - focus.TrackedGoal) <= std::max(.002, .02 * focus.TrackedGoal))
                requested = focus.TrackedGoal;
            const float halfLife = settings.FocusHalfLife > 0 ? settings.FocusHalfLife :
                (settings.TrackedSubject ? .18f : 0.f);
            const double step = continuous && halfLife > 0
                ? -std::expm1(-std::log(2.0) * seconds / halfLife) : 1.0;
            double inverse = (1.0 - step) * focus.InverseDistance + step * requested;
            if (continuous && settings.TrackedSubject) {
                const double limit = 2.0 * seconds;
                inverse = std::clamp(inverse, focus.InverseDistance - limit, focus.InverseDistance + limit);
            }
            // A changed lens can put the previous focus behind the new pupil.
            lens.FocusDistance = float(1.0 / inverse);
            if (lens.FocusDistance <= lens.FocalLengthMM / 1000.0)
                lens.FocusDistance = requestedDistance;
            const auto circle = CameraDefocus::FromPerspective(lens, frame.Camera.Projection, opticalExtent.y);
            const bool cinematic = settings.Quality == DepthOfFieldQuality::Cinematic;
            const float radius = cinematic ? std::min(48.f, opticalExtent.y * .0175f) : std::min(32.f, opticalExtent.y * .01f);
            focus.Pass.Prepare(opticalExtent);
            focus.Pass.Timing = view.DefocusTiming;
            focus.Pass.Parameters.Lens = {float(circle.FocusWindowDepth), float(circle.RadiusPixelsPerDepth), radius, 1};
            focus.Pass.Parameters.SetPupil(settings.ApertureBlades, settings.ApertureRotation, cinematic ? 32u : 12u);
            focus.InverseDistance = 1.0 / lens.FocusDistance;
            focus.TrackedGoal = tracked ? requested : 0;
            focus.Camera = frame.Camera;
            focus.Scene = frame.SceneIdentity;
            focus.Extent = extent;
        }
        const auto* bloomPass = useBloom || flare ? &view.Bloom : nullptr;
        const auto* defocusPass = defocus ? &view.Focus.Pass : nullptr;
        const auto* shutterPass = shutter ? &view.Shutter.Pass : nullptr;
        ColorGradePass color;
        if (colorGrade) {
            grade.Validate();
            if (grade.HasWhiteBalance()) {
                const auto matrix = glm::transpose(grade.WhiteBalance());
                for (int row = 0; row < 3; ++row)
                    color.Parameters.White[row] = glm::vec4(glm::vec3(matrix[row]), row == 0 ? 1.f : 0.f);
            }
            color.Parameters.Tone = {grade.Saturation - 1, grade.Contrast, grade.Shadows, grade.Highlights};
            if (colorLUT) {
                auto& state = view.ColorGrade;
                if (state.Path != grade.LUT || state.Assets.lock() != frame.Assets || state.Epoch != frame.Assets->Epoch()) {
                    state = {};
                    state.Path = grade.LUT;
                    state.Assets = frame.Assets;
                    state.Epoch = frame.Assets->Epoch();
                    try {
                        state.LUT = LoadColorGradeLUT(Project::ResolveOwnedAsset(frame.Assets->Root(), grade.LUT));
                    } catch (const std::exception& error) {
                        HZ_CORE_WARN("Camera LUT '{}' unavailable: {}", grade.LUT.generic_u8string(), error.what());
                    }
                }
                color.LUT = state.LUT.Texture;
                if (color.LUT) {
                    color.Parameters.LUTScale = {state.LUT.Scale, float(state.LUT.Size)};
                    color.Parameters.LUTBias = {state.LUT.Bias, grade.LUTStrength};
                }
            }
        }
        const auto* colorPass = colorGrade ? &color : nullptr;
        const auto* lensPass = lensEffects ? &view.Lens.Pass : nullptr;
        if (shutter) {
            view.Shutter.Previous = MotionHistory(frame);
            view.Shutter.Extent = opticalExtent;
        }
        if (!automatic) {
            view.Radiance->CompositeWorldTo(presentationTarget, gain, bloomPass, nullptr, defocusPass, shutterPass, lensPass, colorPass);
            return;
        }

        auto& state = view.Exposure;
        const bool valid = state.Submitted && state.Submitted->load() && state.Extent == extent &&
            state.Scene == frame.SceneIdentity && !frame.CameraDiscontinuity && !CameraCut(frame, state.Camera);
        if (!state.Histogram) {
            FramebufferSpecification scratch;
            scratch.Scratch = FramebufferSpecification::CameraScratch::Exposure;
            scratch.Width = 128;
            scratch.Height = 72;
            scratch.Attachments = {FramebufferTextureFormat::RGBA32F};
            auto histogram = Framebuffer::Create(scratch);
            scratch.Width = scratch.Height = 1;
            std::array<Ref<Framebuffer>, 2> luminance{Framebuffer::Create(scratch), Framebuffer::Create(scratch)};
            state.Histogram = std::move(histogram);
            state.Gain = std::move(luminance);
        }
        const auto step = [&](float rate) { return exposure.Locked ? 0.f : -std::expm1(-rate * seconds); };
        ExposureMeterPass meter{state.Histogram, state.Gain[state.Latest], state.Gain[1 - state.Latest],
            {{exposure.LowPercentile, exposure.HighPercentile, exposure.MinGainStops, exposure.MaxGainStops},
             {exposure.SpotCenter, exposure.SpotRadius, float(exposure.Metering)},
             {step(exposure.BrighteningRate), step(exposure.DarkeningRate), valid ? 1.f : 0.f, exposure.IncludeSky ? 1.f : 0.f}},
            std::make_shared<ExposureSubmission>(), view.ExposureTiming, valid ? state.Submitted : nullptr};
        view.Radiance->CompositeWorldTo(presentationTarget, gain, bloomPass, &meter, defocusPass, shutterPass, lensPass, colorPass);
        state.Latest = 1 - state.Latest;
        state.Submitted = std::move(meter.Submitted);
        state.Camera = frame.Camera;
        state.Extent = extent;
        state.Scene = frame.SceneIdentity;
    };
    const char* reflectionMode=nullptr;
#ifdef HZ_PLATFORM_MACOS
    const bool editor=RendererAPI::GetAPI()==RendererAPI::API::Metal &&
        static_cast<MetalRendererAPI&>(RenderCommand::Backend()).EditorHost();
    const auto rays=editor ? view.Rays : nullptr;
    if (rays) {
        rays->Camera=frame.Camera.ViewProjection;
        rays->Scene=frame.SceneIdentity;
        rays->Revision=frame.Revision ? frame.Revision->Serial : 0;
        rays->Cascades=shadows;
        rays->Sun.Reason=!frame.Light ? (frame.Presentation.Daylight.Linked ? "Sun below horizon or unlinked" : "No active sun") :
            !shadows ? "Enable cascades" : "Use Lit, native 1×";
    }
    if (!editor) reflectionMode=std::getenv("HAZEL_A2R");
    else if (rays && rays->Request.Mirrors) {
        rays->Conventional=planarSource ? "Planar" :
            frame.Presentation.ScreenReflections.Enabled ? "Screen reflections" : "Probes / environment";
        rays->Mirror.Reason=planarSource ? "Planar surface" :
            !frame.LocalLights.empty() ? "Point or spot lights" :
            frame.RectLights.size()>1 ? "Multiple panels" :
            frame.Meshes.empty() ? "No visible surfaces" : "Use Lit, native 1×";
        if (!rays->RetryAt && frame.Presentation.RenderScalePercent==100) reflectionMode="ray";
    }
    if (rays && rays->RetryAt) {
        if (rays->Request.Shadows) rays->Sun.Reason="Memory budget · Retrying";
        if (rays->Request.Mirrors) rays->Mirror.Reason="Memory budget · Retrying";
    }
#endif
    const bool mirror=reflectionMode && !planarSource && !traceView && display &&
        !std::strcmp(reflectionMode,"ray") &&
        frame.Presentation.OpaqueSamples==1 && !spatial && !coverageEighths && !temporal &&
        !frame.Camera.Orthographic && frame.Revision && frame.Revision->RectLights.size()<=1 &&
        frame.Revision->LocalLights.empty();
    bool reflections = (mirror || frame.Presentation.ScreenReflections.Enabled || planarSource || traceView) &&
        frame.Presentation.SceneReferred &&
        !frame.CaptureRadiance && frame.Debug==SurfaceView::Shaded && frame.AmbientOcclusionView==0 &&
        frame.ShadowView==0 && frame.LocalLightingView==0 && !frame.Meshes.empty();
    if (!reflections)
        view.ReflectionSurface.reset();
    auto withSurfaceAttachments = [](FramebufferSpecification size) {
        size.Samples=1;
        size.Attachments.Attachments.insert(size.Attachments.Attachments.end(), {
            FramebufferTextureFormat::RGBA16F, FramebufferTextureFormat::RGBA16F, FramebufferTextureFormat::RGBA32F});
        return size;
    };
    auto ensureTarget=[](Ref<Framebuffer>& target, const FramebufferSpecification& size) {
        if(!target)target=Framebuffer::Create(size);
        else if(target->GetSpecification().Width!=size.Width || target->GetSpecification().Height!=size.Height)
            target->Resize(size.Width,size.Height);
    };
    auto prepareReflectionSurface = [&](const FramebufferSpecification& size) {
        ensureTarget(view.ReflectionSurface,withSurfaceAttachments(size));
    };
    const bool optical = !traceView && display && frame.Debug==SurfaceView::Shaded &&
        frame.AmbientOcclusionView==0 && frame.ShadowView==0 && frame.LocalLightingView==0 &&
        std::any_of(frame.Meshes.begin(),frame.Meshes.end(),[](const auto& mesh) {
            return std::any_of(mesh.Materials.begin(),mesh.Materials.end(),
                [](const auto& material) { return material->TransmissionFactor>0; });
        });
    const auto opaquePass = optical ? Renderer3D::MaterialPass::Opaque : Renderer3D::MaterialPass::All;
    const bool alphaBlend = !traceView && display && frame.AmbientOcclusionView==0 &&
        frame.ShadowView==0 && frame.LocalLightingView==0 &&
        std::any_of(frame.Meshes.begin(),frame.Meshes.end(),[](const auto& mesh) {
            return std::any_of(mesh.Materials.begin(),mesh.Materials.end(),
                [](const auto& material) { return material->Alpha==MaterialAlpha::Blend; });
        });
#ifdef HZ_PLATFORM_MACOS
    if (display && !frame.CaptureRadiance && !frame.MirroredWinding &&
        RendererAPI::GetAPI()==RendererAPI::API::Metal) {
        auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
        if (rays && mirror && (optical || alphaBlend))
            rays->Mirror.Reason=optical ? "Transmission" : "Blended material";
        if (rays && mirror && (optical || alphaBlend) && !frame.Presentation.ScreenReflections.Enabled) {
            reflections=false;
            view.ReflectionSurface.reset();
        }
        const bool needResolve=mirror && reflections && !optical && !alphaBlend &&
            !frame.Presentation.ScreenReflections.Enabled;
        if (needResolve || (api.MirrorResolvePending() && (!editor || rays))) {
            const bool ready=api.MirrorResolveReady(needResolve,rays.get());
            if (needResolve && !ready) {
                if (rays) rays->Mirror.Reason=api.MirrorResolveFailed() ? "Resolve shader unavailable" : "Preparing";
                // Keep the conventional view and its independently requested
                // directional visibility. SSR and authored planar use the
                // original resolver and never depend on the private task.
                reflections=false;
                view.ReflectionSurface.reset();
            }
        }
    }
#endif
    if (!optical) {
        view.TransmissionSnapshot.reset();
        view.TransmissionLighting.reset();
    }
    auto drawTransmission = [&](const Ref<Framebuffer>& target, const SceneSubmission& submission) {
        if (!optical) return;
        auto size=target->GetSpecification();
        ensureTarget(view.TransmissionSnapshot,size);
        ensureTarget(view.TransmissionLighting,withSurfaceAttachments(size));
        const auto& surface=view.TransmissionLighting;
        target->Unbind();
#ifdef HZ_PLATFORM_MACOS
        if (RendererAPI::GetAPI()==RendererAPI::API::Metal)
            std::static_pointer_cast<MetalFramebuffer>(surface)->SetWorldProducer();
#endif
        surface->Bind();
        try {
#ifdef HZ_PLATFORM_MACOS
            if (RendererAPI::GetAPI()==RendererAPI::API::Metal) {
                surface->Clear(glm::vec4(0));
                std::static_pointer_cast<MetalFramebuffer>(surface)->BorrowWorldShadows(target);
            }
#endif
            Renderer3D::Render(submission,false,false,false,&view.ReflectionProbes,false,
                               Renderer3D::MaterialPass::Transmission);
        } catch (...) {
            surface->Unbind();
            throw;
        }
        surface->Unbind();
        target->BeginTransmission(view.TransmissionSnapshot,surface);
        Renderer3D::Render(submission,false,false,false,nullptr,false,Renderer3D::MaterialPass::TransmissionResolve);
    };
    auto drawAlpha = [&](const Ref<Framebuffer>& target) {
        if (!alphaBlend) return;
        RenderCommand::StateScope state;
#ifdef HZ_PLATFORM_MACOS
        if (RendererAPI::GetAPI()==RendererAPI::API::Metal)
            std::static_pointer_cast<MetalFramebuffer>(target)->BorrowWorldShadows();
        else
#endif
            prepareShadowDepth(target);
        Renderer3D::Render(frame,false,false,false,&view.ReflectionProbes,false,Renderer3D::MaterialPass::AlphaBlend);
    };
    auto reflectionParameters = [&](const SceneCameraView& camera) {
        const auto& settings=frame.Presentation.ScreenReflections;
        settings.Validate();
        if (!ValidCamera(camera.View) || !ValidCamera(camera.ViewProjection))
            throw std::runtime_error("SSR requires finite invertible view and view-projection matrices");
        // Camera entity transforms can inherit scale. Use a Euclidean
        // frame for reflection directions and keep the exact raster VP.
        const glm::mat4 cameraWorld=glm::inverse(camera.View);
        const glm::vec3 back=glm::normalize(glm::vec3(cameraWorld[2]));
        const glm::vec3 right=glm::normalize(glm::cross(glm::vec3(cameraWorld[1]),back));
        const glm::vec3 up=glm::cross(back,right);
        const glm::mat4 rigidWorld(glm::vec4(right,0),glm::vec4(up,0),glm::vec4(back,0),cameraWorld[3]);
        const glm::mat4 projection=camera.ViewProjection*rigidWorld;
        const glm::mat4 inverse=glm::inverse(projection);
        const glm::vec4 nearPoint=inverse*glm::vec4(0,0,-1,1);
        const float nearPlane=-nearPoint.z/nearPoint.w;
        if (!std::isfinite(nearPlane) || (!camera.Orthographic && nearPlane<=0))
            throw std::runtime_error("SSR requires a finite camera near plane");
        const float stride[]{6,4,2};
        ScreenReflectionResolve parameters{projection,inverse,glm::inverse(rigidWorld),
            {settings.Distance,settings.Thickness,float(settings.Steps),stride[settings.Quality]},
            {nearPlane,camera.Orthographic?1.f:0.f,0,0}};
        parameters.Options = {int(view.ReflectionDebug), planarReceiver, settings.Enabled ? 1 : 0, 0};
        if (planarSource) {
            parameters.ViewToPlanar = planarVP * rigidWorld;
            parameters.FloorBounds = view.PlanarDiagnostic->Bounds;
            parameters.Floor = {view.PlanarDiagnostic->Height, 1, .003f, .995f};
            parameters.Camera.z = rigidWorld[3].y;
        }
        return parameters;
    };
    if (RendererAPI::GetAPI() == RendererAPI::API::Metal)
    {
        if (!display)
            throw std::runtime_error("Metal scene requires an explicit view target");
        RenderCommand::StateScope scope;
        auto raster = RenderCommand::GetRasterState();
        raster.DepthTest = raster.DepthWrite = raster.Blend = true;
        raster.Compare = DepthCompare::Less;
        raster.ColorMask = raster.PickingMask = glm::bvec4(true);
        raster.ClipEnabled = false; raster.Cull = CullFace::None; raster.Clockwise = false;
        RenderCommand::SetRasterState(raster);
        try
        {
            auto opaqueSize = display->GetSpecification();
            if (coverageEighths) {
                opaqueSize.Width = std::max(1u, (opaqueSize.Width * coverageEighths + 4) / 8);
                opaqueSize.Height = std::max(1u, (opaqueSize.Height * coverageEighths + 4) / 8);
            }
            if (spatial) {
                if (opaqueSize.Width > 2048 || opaqueSize.Height > 2048 ||
                    uint64_t(opaqueSize.Width) * opaqueSize.Height > 2097152 || opaqueSize.Samples != 1)
                    throw std::runtime_error("Spatial study requires a single-sample display up to 2048 per axis and 2M pixels");
                opaqueSize.Width *= 2;
                opaqueSize.Height *= 2;
            }
            const bool ao=frame.Presentation.AmbientOcclusion.Enabled && !frame.Meshes.empty();
            if(anyShadows || ao || (mirror && reflections))display->Unbind();
            renderShadows();
            if(ao) {
                auto size=opaqueSize;
                size.Attachments={FramebufferTextureFormat::RGB10A2Unorm,FramebufferTextureFormat::None,
                                  FramebufferTextureFormat::DEPTH32F};
                if(!view.AmbientDepth)view.AmbientDepth=Framebuffer::Create(size);
                else if(view.AmbientDepth->GetSpecification().Width!=size.Width || view.AmbientDepth->GetSpecification().Height!=size.Height)
                    view.AmbientDepth->Resize(size.Width,size.Height);
                view.AmbientDepth->Bind();view.AmbientDepth->Clear(glm::vec4(0));
                Renderer3D::Render(temporal?sample:frame,false,false,false,nullptr,false,Renderer3D::MaterialPass::AmbientDepth);
                view.AmbientDepth->Unbind();
            } else view.AmbientDepth.reset();
#ifdef HZ_PLATFORM_MACOS
            std::shared_ptr<MetalDirectionalTrial> trial;
            const char* hMode=editor ? (rays && !rays->RetryAt && rays->Request.Shadows ? "enabled" : nullptr) : std::getenv("HAZEL_A2H");
            const char* mode=hMode ? hMode : "";
            const bool useR=mirror && reflections && !optical && !alphaBlend;
            if (useR ||
                (!std::strcmp(mode,"enabled") || (std::getenv("HAZEL_A2H_COUNT") &&
                    (!std::strcmp(mode,"pressure") || !std::strcmp(mode,"overflow"))))) {
                auto prepare=[&](bool useR) -> const char* {
                    const auto& s=temporal ? sample : frame;
                    if (!useR && (!shadows || !s.Light)) return "no-sun";
                    if (s.Presentation.OpaqueSamples!=1 || opaqueSize.Samples!=1) return "samples";
                    if (!MetalDirectionalTrial::Supported(opaqueSize.Width,opaqueSize.Height)) return "extent";
                    if ((editor && (temporal || s.Camera.Orthographic || traceView || s.Presentation.RenderScalePercent!=100)) ||
                        spatial || coverageEighths ||
                        s.MirroredWinding || s.CaptureRadiance || s.Debug!=SurfaceView::Shaded ||
                        s.ShadowView || s.LocalLightingView || s.AmbientOcclusionView) return "view";
                    if (!s.Revision || s.Revision->Diagnostic || s.Meshes.empty() || (!useR && (!s.Revision->CollectCasters ||
                        s.ShadowCasters.size()!=s.Revision->Instances.size()))) return "incomplete";
                    const char* fault=useR && std::getenv("HAZEL_A2H_COUNT") ? std::getenv("HAZEL_A2R_FAULT") : nullptr;
                    if (std::strcmp(mode,"pressure")==0 || (fault && !std::strcmp(fault,"pressure"))) return "pressure";
                    const size_t budget=std::strcmp(mode,"overflow")==0 || (fault && !std::strcmp(fault,"capacity")) ? 0 : 4096;
                    const auto& all=s.Revision->Instances;
                    if (all.size()>budget) return "capacity";
                    glm::vec3 bound(0);
                    size_t sections=0;
                    int panel=-1;
                    for(size_t i=0;i<all.size();++i) {
                        const RenderMesh& x=useR ? all[i]->Draw : static_cast<const RenderMesh&>(s.ShadowCasters[i]);
                        if(useR) {
                            sections+=x.Materials.size();
                            if(sections>16777215) return "sections";
                            for(const auto& part:x.Geometry->Geometry.Primitives)
                                if(part.IndexCount/3>16777215) return "triangles";
                            if(x.RectPanel) panel=x.Picking;
                        }
                        auto* rec=s.Revision->Resolve(x.Instance);
                        if (editor && !useR && x.RectPanel) return "panel caster";
                        if (!rec || rec!=s.Revision->Instances[i].get() || rec->Draw.World!=x.World ||
                            rec->Draw.Posed!=x.Posed || rec->Draw.Geometry!=x.Geometry ||
                            rec->Draw.Materials!=x.Materials || (!useR && x.RectPanel)) return "revision";
                        if (!x.Geometry->Definition.StampGroups.empty()) return "stamps";
                        for(const auto& m:x.Materials) {
                            if (!m || m->Alpha==MaterialAlpha::Blend) return "coverage";
                            if (editor && m->DiffuseTransmissionFactor>0) return "translucency";
                            if (OpticalIntentFor(*m)!=OpticalIntent::Surface) return "optical";
                        }
                        const auto& b=x.BoundsForDraw();
                        const auto a=glm::max(glm::abs(b.Min),glm::abs(b.Max));
                        auto range=glm::abs(glm::vec3(x.World[3]));
                        for(int k=0;k<3;++k)range+=glm::abs(glm::vec3(x.World[k]))*a[k];
                        bound=glm::max(bound,range);
                    }
                    if(optical) return "optical";
                    const float limit=2*glm::length(bound)+1;
                    if(!std::isfinite(limit) || limit>100000 || (s.Light && glm::length(s.Light->ToLight)<.9f))return "range";
                    const auto& sun=s.Revision->Light;
                    if (bool(s.Light)!=bool(sun) || (sun && (s.Light->ToLight!=sun->ToLight ||
                        s.Light->Incident!=sun->Incident || !(s.Light->Handle==sun->Handle))) ||
                        (useR && (s.Assets!=s.Revision->Assets || s.Environment!=s.Revision->Environment ||
                            !s.LocalLights.empty() || (s.Environment && !(s.EnvironmentInstance()==s.Revision->EnvironmentInstance())))))
                        return "lighting";
                    const bool shadow=!useR || (shadows && s.Light && !std::strcmp(mode,"enabled"));
                    if (rays)
                        if (auto* wait=static_cast<MetalRendererAPI&>(RenderCommand::Backend()).PrepareViewportQuery(
                                useR, shadow && rays->Request.Soft))
                            return wait;
                    const auto error=glm::max(bound,glm::vec3(.001f))*(8*std::numeric_limits<float>::epsilon());
                    auto t=std::make_shared<MetalDirectionalTrial>(s,error,limit,shadow,useR,panel,
                        glm::uvec2(opaqueSize.Width,opaqueSize.Height),rays);
                    if (useR && (!std::isfinite(t->Spread) || t->Spread<=0)) return "projection";
                    SceneSubmission receiver=s;
                    receiver.Environment.reset();
                    for(int k=0;k<2;k++) {
                        receiver.ReconstructionMotionJitterUV=t->ReceiverCode(k);
                        auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
                        t->Receivers[k]=api.CaptureDirectionalReceiver(receiver,opaqueSize.Width,opaqueSize.Height);
                    }
                    if(fault && !std::strcmp(fault,"missing")) t->Receivers[0].reset();
                    if(fault && !std::strcmp(fault,"stale")) t->Receivers[1]->Width=opaqueSize.Width-1;
                    if(fault && !std::strcmp(fault,"clear")) t->Receivers[1]->Draws.clear();
                    trial=std::move(t);
                    return nullptr;
                };
                const auto capture=[&](bool mirrorRequest) {
                    try {
                        if (auto* reason=prepare(mirrorRequest)) {
                            if (rays) {
                                if (std::strcmp(reason,"no-sun"))
                                    (mirrorRequest ? rays->Mirror : rays->Sun).Reason=(!std::strcmp(reason,"Preparing") || std::strstr(reason,"unavailable")) ?
                                        reason : !std::strcmp(reason,"extent") ? "Outside viewport limits" :
                                        !std::strcmp(reason,"samples") || !std::strcmp(reason,"view") ?
                                        "Use Lit, native 1×" : !std::strcmp(reason,"incomplete") ?
                                        "No complete receiver set" : std::string("Unsupported ")+reason;
                            } else std::fprintf(stderr,"%s_FALLBACK %s\n",mirrorRequest ? "A2R":"A2H",reason);
                        }
                    } catch (const std::exception& e) {
                        if (rays) (mirrorRequest ? rays->Mirror : rays->Sun).Reason=e.what();
                        else std::fprintf(stderr,"%s_FALLBACK receiver %s\n",mirrorRequest ? "A2R":"A2H",e.what());
                    }
                };
                if (useR) capture(true);
                if (!useR || !std::strcmp(mode,"enabled")) {
                    // Keep the independent H record until the optional mirror
                    // has prepared successfully. No second AS, GPU pass or texture.
                    auto combined=std::move(trial);
                    if (!combined || (combined->Shadow && combined->Panel<0)) capture(false);
                    if (combined) {
                        combined->ShadowFallback=std::move(trial);
                        trial=std::move(combined);
                    }
                }
            }
            // A failed optional capture must not introduce a reflection MRT
            // or a synchronous resolver into a conventional view.
            if (rays && useR && (!trial || !trial->Mirror) && !frame.Presentation.ScreenReflections.Enabled) {
                reflections=false;
                view.ReflectionSurface.reset();
            }
#endif
            auto prepareLighting=[&](const Ref<Framebuffer>& target, const SceneSubmission& submission) {
#ifdef HZ_PLATFORM_MACOS
                prepareShadowDepth(target);
                if (trial) std::static_pointer_cast<MetalFramebuffer>(target)->AttachTrial(std::move(trial),submission);
                if(ao) std::static_pointer_cast<MetalFramebuffer>(target)->PrepareAmbientOcclusion(view.AmbientDepth,temporal?sample.Camera:frame.Camera,frame.Presentation.AmbientOcclusion,frame.AmbientOcclusionView,view.AmbientTiming,temporal ? sample.TemporalPhase : frame.TemporalPhase,(spatial && view.HalfResolutionSpatialAO) ||
                    (view.ProfileHalfRateAO && frame.AmbientOcclusionView <= 1 &&
                     target->GetSpecification().Width % 2 == 0 && target->GetSpecification().Height % 2 == 0));
#else
                (void)target;
                (void)submission;
#endif
            };
            if (!frame.CaptureRadiance && frame.Presentation.SceneReferred && frame.Debug == SurfaceView::Shaded && (!ao || frame.AmbientOcclusionView==0))
            {
                auto size = display->GetSpecification();
                const auto presentationSize = presentationTarget->GetSpecification();
                if (!view.Radiance) view.Radiance = Framebuffer::Create(presentationSize);
                else if (view.Radiance->GetSpecification().Width != presentationSize.Width || view.Radiance->GetSpecification().Height != presentationSize.Height)
                    view.Radiance->Resize(presentationSize.Width, presentationSize.Height);
#ifdef HZ_PLATFORM_MACOS
                std::static_pointer_cast<MetalFramebuffer>(view.Radiance)->SetWorldProducer();
                std::static_pointer_cast<MetalFramebuffer>(view.Radiance)->SetOpticalGuideExtent(useMetalFX ? view.Resolution()->Scene.Extent : glm::uvec2(0));
#endif
                display->Cancel();
                auto drawOpaque = [&](const Ref<Framebuffer>& target, const SceneSubmission& submission, bool fused = false) {
                    auto surface=target;
                    if (reflections) {
                        prepareReflectionSurface(fused ? opaqueSize : target->GetSpecification());
                        surface=view.ReflectionSurface;
#ifdef HZ_PLATFORM_MACOS
                        std::static_pointer_cast<MetalFramebuffer>(surface)->SetWorldProducer();
#endif
                    }
                    surface->Bind();
                    surface->Clear(frame.Presentation.Background);
                    prepareLighting(surface,submission);
#ifdef HZ_PLATFORM_MACOS
                    if (view.ProfileOpaqueVisibility)
                        std::static_pointer_cast<MetalFramebuffer>(surface)->UseOpaqueCoverageSpecialization();
#endif
#ifdef HZ_PLATFORM_MACOS
                    const bool multisample=frame.Presentation.OpaqueSamples>1 && !spatial && !traceView;
                    if (multisample) std::static_pointer_cast<MetalFramebuffer>(surface)->BeginOpaqueMultisampling(frame.Presentation.OpaqueSamples);
#endif
                    Renderer3D::Render(submission,true,false,false,&view.ReflectionProbes,reflections,opaquePass);
#ifdef HZ_PLATFORM_MACOS
                    if (multisample) std::static_pointer_cast<MetalFramebuffer>(surface)->EndOpaqueMultisampling();
#endif
                    if (reflections) {
                        surface->Unbind();
                        target->Bind();
                        auto resolve = reflectionParameters(submission.Camera);
                        resolve.Options.w = fused ? (view.TileResolveSpatialReflections ? 4 : 2) : 0;
                        surface->ResolveReflectionsTo(target, resolve, planarSource);
                        planarSource.reset();
                    }
                    drawTransmission(target,submission);
                };
                if (traceView && reflections) {
                    drawOpaque(display, frame);
                    return;
                }
                if(reconstruct) {
                    auto ensure=[](Ref<Framebuffer>& target, const FramebufferSpecification& size) {
                        if(!target)target=Framebuffer::Create(size);
                        else if(target->GetSpecification().Width!=size.Width || target->GetSpecification().Height!=size.Height)target->Resize(size.Width,size.Height);
                    };
                    const bool fused = !optical && spatial && reflections && !planarSource && (view.FuseSpatialReflections || view.TileResolveSpatialReflections);
                    ensure(view.Motion, size);
#ifdef HZ_PLATFORM_MACOS
                    std::static_pointer_cast<MetalFramebuffer>(view.Motion)->SetTemporalProducer(useMetalFX ? MetalTemporalRole::Jittered : MetalTemporalRole::Center, submitted);
#endif
                    auto drawCenter = [&] {
                        view.Motion->Bind();
                        view.Motion->Clear(glm::vec4(0));
                        Renderer3D::Render(motion, false, false, true);
                        view.Motion->Unbind();
                    };
                    if (fused) {
                        view.Jittered.reset();
                        view.TemporalMetrics->Valid = false;
                        drawCenter();
                        drawOpaque(view.Radiance, sample, true);
#ifdef HZ_PLATFORM_MACOS
                        std::static_pointer_cast<MetalFramebuffer>(view.Radiance)->AttachSpatialReflectionCenter(view.Motion, submitted);
#endif
                    } else {
                        ensure(view.Jittered, opaqueSize);
#ifdef HZ_PLATFORM_MACOS
                        std::static_pointer_cast<MetalFramebuffer>(view.Jittered)->SetTemporalProducer(MetalTemporalRole::Radiance, submitted);
#endif
                        drawOpaque(view.Jittered,sample);view.Jittered->Unbind();
                        drawCenter();
                    if (useMetalFX) {
                        // Picking, post-reconstruction depth and shutter need the unjittered surface.
                        // Keep MetalFX depth and displacement tied to its jittered shading sample.
                        ensure(view.StableMotion,size);
#ifdef HZ_PLATFORM_MACOS
                        std::static_pointer_cast<MetalFramebuffer>(view.StableMotion)->SetTemporalProducer(MetalTemporalRole::Center, submitted);
#endif
                        motion.ReconstructionMotionJitterUV.reset();
                        motion.Camera.ViewProjection = frame.Camera.ViewProjection;
                        view.StableMotion->Bind();
                        view.StableMotion->Clear(glm::vec4(0));
                        Renderer3D::Render(motion,false,false,true);
                        view.StableMotion->Unbind();
                    }
                        if (geometryCoverage) {
                            auto coverageSize = size;
                            coverageSize.Width *= 2;
                            coverageSize.Height *= 2;
                            coverageSize.Attachments = {FramebufferTextureFormat::None,
                                FramebufferTextureFormat::RED_INTEGER, FramebufferTextureFormat::DEPTH32F};
                            ensure(view.CoverageRaster, coverageSize);
#ifdef HZ_PLATFORM_MACOS
                            std::static_pointer_cast<MetalFramebuffer>(view.CoverageRaster)->SetTemporalProducer(MetalTemporalRole::Coverage, submitted);
#endif
                            view.CoverageRaster->Bind();
                            view.CoverageRaster->Clear(glm::vec4(0));
                            Renderer3D::Render(motion, false, false, true);
                            view.CoverageRaster->Unbind();
                        }
                        view.Radiance->Bind();
#ifdef HZ_PLATFORM_MACOS
                        glm::mat4 direction(1);direction[3]=glm::vec4(-frame.Camera.Position,0);
                        auto skyMotion=motion.PreviousViewProjection*direction*glm::inverse(frame.Camera.ViewProjection);
                        const unsigned skyMode=frame.Camera.Orthographic?
                            (historyValid && frame.Camera.ToCamera==view.Temporal.Previous.Camera.ToCamera?2u:0u):1u;
                        if (scaler) std::static_pointer_cast<MetalFramebuffer>(view.Radiance)->ReconstructTemporal(view.Jittered,view.Motion,view.StableMotion,scaler,jitter,historyValid,submitted,view.Temporal.Submitted);
                        else std::static_pointer_cast<MetalFramebuffer>(view.Radiance)->ReconstructOpaque(view.Jittered,view.Motion,
                            jitter,historyValid,view.TemporalDebug,skyMotion,skyMode,submitted,view.Temporal.Submitted,view.TemporalMetrics,
                            layeredCoverage ? 2u : coverageEighths ? 1u : 0u, view.CoverageRaster);
#endif
                    }
                } else {
                    drawOpaque(view.Radiance,frame);
                }
                if (useMetalFX) {
                    raster.Viewport = {0,0,presentationSize.Width,presentationSize.Height};
                    RenderCommand::SetRasterState(raster);
                }
                drawAlpha(view.Radiance);
                auto worldState = raster;
                RenderCommand::SetRasterState(worldState);
                world2D();
                view.Radiance->Unbind();
                prepareShutter();
                presentationTarget->Bind();
                presentWorld();
            }
            else {
                view.Radiance.reset();
                if(anyShadows || ao) {
#ifdef HZ_PLATFORM_MACOS
                    auto target=std::static_pointer_cast<MetalFramebuffer>(display);
                    if(frame.AmbientOcclusionView)target->Resume(glm::vec4(frame.AmbientOcclusionView==3?0.f:1.f));
                    else target->Resume();
#endif
                }
                prepareLighting(display,frame);
                Renderer3D::Render(frame,frame.CaptureRadiance,false,false,&view.ReflectionProbes,false,opaquePass);
                if (display) drawTransmission(display,frame);
                drawAlpha(display);
                RenderCommand::SetRasterState(raster);
                world2D();
            }
            screenUI();
            // Use the actual fitted indices, including negative panel slots.
            // A held daylight revision is deliberately unavailable for editing.
            if (display && frame.Revision && !previous && !frame.CaptureRadiance) {
                auto& maps = view.ShadowMaps;
                maps.RejectedPanels = frame.Revision->RejectedPanels;
                if (frame.Light) {
                    maps.Sun = frame.Revision->DirectionalID;
                    maps.Travel = -frame.Light->ToLight;
                    maps.Incident = frame.Light->Incident;
                    maps.Cascades = shadows;
                }
                if (pointShadows) maps.Point = frame.LocalLights[pointLayout.LightIndex].Identity;
                for (unsigned slot = 0; slot < spotLayout.Count; ++slot) {
                    const int index = spotLayout.Data.LightIndices[slot];
                    if (index > 0) maps.Spots[slot] = frame.LocalLights[index - 1].Identity;
                    else maps.Panels[slot] = frame.RectLights[-index - 1].Identity;
                }
                maps.Scene = frame.SceneIdentity;
            }
            if(reconstruct) {
                auto& state=view.Temporal;state.Previous=MotionHistory(frame);state.Submitted=submitted;
                state.MetalFX=useMetalFX;state.Spatial=spatial;
                state.Jitter=jitter;state.JitteredViewProjection=sample.Camera.ViewProjection;
                state.Width=display->GetSpecification().Width;state.Height=display->GetSpecification().Height;
                state.CoverageEighths = coverageEighths;
                state.LayeredCoverage = layeredCoverage;
                if (temporal) ++state.Phase;
            }
        }
        catch (...)
        {
            view.ShadowMaps = {};
            view.Temporal={};
            view.Focus = {};
            if (view.Shutter.SpatialVectors) view.Shutter.SpatialVectors->Cancel();
            view.Shutter = {};
            Renderer2D::CancelScene();
            if(view.Jittered)view.Jittered->Cancel();
            if(view.ReflectionSurface)view.ReflectionSurface->Cancel();
            if(view.TransmissionLighting)view.TransmissionLighting->Cancel();
            if(view.Motion)view.Motion->Cancel();
            if(view.StableMotion)view.StableMotion->Cancel();
            if(presentationTarget != display) presentationTarget->Cancel();
            if(view.CoverageRaster)view.CoverageRaster->Cancel();
            if (view.AmbientDepth) view.AmbientDepth->Cancel();
            if (view.ShadowDepth) view.ShadowDepth->Cancel();
            if (view.SpotShadowDepth) view.SpotShadowDepth->Cancel();
            if (view.PointShadowDepth) view.PointShadowDepth->Cancel();
            if (view.Radiance) view.Radiance->Cancel();
            display->Cancel();
            throw;
        }
        return;
    }
    throw std::runtime_error("Scene rendering requires a supported native backend");
}
} // namespace Hazel
