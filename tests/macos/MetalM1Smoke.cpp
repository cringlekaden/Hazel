#include "Hazel/Core/Application.h"
#include "Hazel/Core/Log.h"
#include "Hazel/Core/Input.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Scene/RuntimeSession.h"
#include "Hazel/Scene/RuntimeCameraTour.h"
#include "Hazel/Scene/Scene.h"
#include "Hazel/Scene/Entity.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <array>
#include <algorithm>
#include <deque>
#include <set>
#include <utility>
#include "Hazel/Events/ApplicationEvent.h"
#include "Platform/macOS/Metal/MetalRendererAPI.h"
#include <GLFW/glfw3.h>
#include <QuartzCore/CABase.h>
#include <glad/glad.h>
#include <chrono>
#include <thread>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace Hazel;
using Clock=std::chrono::steady_clock;
void MetalM1Environment(GLFWwindow* window,const char* output);
void MetalM1UseTwoDrawables(GLFWwindow* window);
void MetalM1CheckDisplaySizedWindow(Hazel::Window& window);
bool MetalM1ClipboardRoundTrip();
static void Check(bool value,const char* text) { if(!value) throw std::runtime_error(text); }
static MetalRendererAPI& Backend() { return static_cast<MetalRendererAPI&>(RenderCommand::Backend()); }
static ApplicationSpecification Specification(const std::filesystem::path& output) {
    ApplicationSpecification s; s.Name="Hazel Metal 4 M1"; s.EnableImGui=false;
    s.GraphicsAPI=RendererAPI::API::Metal; s.RendererMode=RendererInitialization::PresentationOnly;
    s.Resources.Root=std::filesystem::absolute("Hazel/Resources"); s.Resources.UserData=output/"profile";
    return s;
}
#include "MetalEditorConsumers.h"
#include "SkeletalMetalChecks.h"
#include "SkeletalFixedMetalChecks.h"
#include "CharacterSilhouetteChecks.h"
#include "ExhibitionWalkChecks.h"
#include "TemporalEditorViews.h"
class EventProof final : public Layer {
public:
    unsigned Resizes=0;
    Ref<Project> QuadProject;
    RuntimeSession Session;
    Ref<Framebuffer> Display, Retirement;
    SceneRenderView StudyView;
    std::optional<RuntimeCameraTour> StudyTour;
    std::optional<CameraComponent> StudyCamera;
    std::pair<uint32_t, uint32_t> StudyExtent{};
    unsigned StudyFrame = 0;
    double StudyStart = 15.5;
    bool Audit = false, AuditTour = false;
    Clock::time_point TourStart;
    uint64_t Frames=0;
    bool Benchmark=false, FP32Display=false, TemporalAA=false;
    int AOQuality=-2; // -2 authored, -1 disabled, 0..3 explicit benchmark preset.
    struct Query {uint32_t ID=0;uint64_t Frame=0;bool Pending=false;};
    std::array<Query,16> Queries{};
    size_t NextQuery=0;
    bool QueryActive=false;
    std::deque<GLsync> GLPendingFrames;
    size_t GLPeakOutstanding = 0;
    void OnAttach() override {
        if (!QuadProject) return;
        Project::SetActive(QuadProject);
        Session.Resize(1280,720);
        Session.Start(QuadProject, QuadProject->LoadScene(QuadProject->GetConfig().StartScene));
        const auto study = FileSystem::GetEnvironmentPath("HAZEL_PRESENT_PAVILION").string();
        if (!study.empty()) {
            Check(Benchmark && (study == "authored" || study == "spatial" || study == "spatial-coarse-ao" ||
                study == "opaque-spatial" || study == "opaque-half-ao" || study == "fused" || study == "tile" ||
                study == "coverage" || study == "coverage-7" || study == "layered" || study == "layered-7" || study == "geometry-coverage"),
                "Invalid Pavilion presentation study mode");
            StudyTour.emplace(Project::ResolveOwnedAsset(QuadProject->GetAssetRoot(), QuadProject->GetConfig().CameraTour));
            StudyCamera = Session.GetScene()->GetPrimaryCameraEntity().GetComponent<CameraComponent>();
            StudyView.SpatialReconstruction = study == "spatial" || study == "spatial-coarse-ao" || study == "opaque-spatial" || study == "fused" || study == "tile";
            StudyView.ProfileOpaqueVisibility = study == "opaque-spatial" || study == "opaque-half-ao" || study == "fused" || study == "tile";
            StudyView.FuseSpatialReflections = study == "fused";
            StudyView.TileResolveSpatialReflections = study == "tile";
            StudyView.TemporalCoverageEighths = study == "coverage" || study == "layered" ? 8u :
                study == "coverage-7" || study == "layered-7" ? 7u : 0u;
            StudyView.TemporalGeometryCoverage = study == "geometry-coverage";
            StudyView.TemporalLayeredCoverage = study == "layered" || study == "layered-7";
            StudyView.ProfileHalfRateAO = study == "opaque-half-ao";
            StudyView.HalfResolutionSpatialAO = study == "spatial-coarse-ao" || study == "opaque-spatial" || study == "fused" || study == "tile";
            const auto clip = FileSystem::GetEnvironmentPath("HAZEL_PAVILION_AUDIT").string();
            Audit = !clip.empty();
            AuditTour = clip == "tour";
            if (!FileSystem::GetEnvironmentPath("HAZEL_PAVILION_PASS_TIMING").empty()) {
                StudyView.BloomMetrics = std::make_shared<BloomTiming>();
                StudyView.ExposureTiming = std::make_shared<ExposureMeterTiming>();
                StudyView.DefocusTiming = std::make_shared<DepthOfFieldTiming>();
                StudyView.ShutterTiming = std::make_shared<CameraMotionTiming>();
                StudyView.LensTiming = std::make_shared<LensEffectsTiming>();
            }
            if (Audit && !AuditTour) {
                const std::pair<const char*, double> poses[] = {{"arrival",8.5},{"exhibit",15.5},
                    {"helmet",25.5},{"archive",48.5},{"exit",62.5}};
                const auto* match = std::find_if(std::begin(poses),std::end(poses),[&](const auto& pose) {
                    return clip == pose.first;
                });
                Check(match != std::end(poses),"Unknown Pavilion audit clip");
                StudyStart = match->second;
            }
        }
        if(TemporalAA)Session.GetScene()->Presentation().TemporalAA=true;
        if(AOQuality>=-1) {
            auto& ao=Session.GetScene()->Presentation().AmbientOcclusion;
            ao.Enabled=AOQuality>=0;
            if(ao.Enabled)ao.Quality=unsigned(AOQuality);
        }
        if(Benchmark && Renderer::GetAPI()==RendererAPI::API::OpenGL) {
            GLint bits=0;glGetQueryiv(GL_TIME_ELAPSED,GL_QUERY_COUNTER_BITS,&bits);
            Check(bits>0,"OpenGL elapsed GPU timing unavailable");
            for(auto& query:Queries)glGenQueries(1,&query.ID);
        }
    }
    std::set<std::pair<unsigned,unsigned>> FramebufferExtents;
    void OnDetach() override { for(auto& q:Queries)if(q.ID)glDeleteQueries(1,&q.ID);
        for (auto fence : GLPendingFrames) glDeleteSync(fence);
        StudyView.Reset(); Session.Stop(); Display.reset(); Retirement.reset(); if(QuadProject) Project::SetActive(nullptr); }
    void OnUpdate(Timestep dt) override {
        if (!QuadProject) return;
        auto& window=Application::Get().GetWindow(); auto size=window.GetFramebufferSize();
        if (!size.first || !size.second) return;
        FramebufferExtents.insert(size);
        Session.Resize(window.GetWidth(),window.GetHeight()); Session.ResizeFramebuffer(size.first,size.second);
        Session.SetInput(Benchmark ? glm::vec2(-1,-1) : Input::GetMousePosition(),!Benchmark && window.IsFocused());
        const auto begin=Clock::now();
        const double mediaBegin = Audit ? CACurrentMediaTime() : 0;
        const bool metal=Renderer::GetAPI()==RendererAPI::API::Metal;
        const auto serial=Frames+1;
        if(Benchmark && !metal) {
            while (!GLPendingFrames.empty()) {
                const auto status=glClientWaitSync(GLPendingFrames.front(),0,0);
                Check(status != GL_WAIT_FAILED,"Cannot inspect native GL frame fence");
                if (status == GL_TIMEOUT_EXPIRED) break;
                glDeleteSync(GLPendingFrames.front());
                GLPendingFrames.pop_front();
            }
            for(auto& query:Queries)if(query.Pending) {
                GLint ready=0;glGetQueryObjectiv(query.ID,GL_QUERY_RESULT_AVAILABLE,&ready);
                if(ready){GLuint64 elapsed=0;glGetQueryObjectui64v(query.ID,GL_QUERY_RESULT,&elapsed);
                    std::printf("M4_BENCH_GPU frame=%llu ms=%.6f\n",(unsigned long long)query.Frame,double(elapsed)/1e6);query.Pending=false;}
            }
            auto& query=Queries[NextQuery];QueryActive=!query.Pending;
            if(QueryActive){query.Frame=serial;glBeginQuery(GL_TIME_ELAPSED,query.ID);}
        }
        if (!Display) {
            FramebufferSpecification spec; spec.Width=size.first;spec.Height=size.second;
            spec.Attachments={(metal || FP32Display) ? FramebufferTextureFormat::RGBA32F : FramebufferTextureFormat::RGBA16F,
                FramebufferTextureFormat::RED_INTEGER,metal ? FramebufferTextureFormat::DEPTH32F : FramebufferTextureFormat::Depth};
            Display=Framebuffer::Create(spec);
        } else Display->Resize(size.first,size.second);
        auto camera=Session.GetScene()->GetPrimaryCameraEntity();
        if(!Benchmark) camera.GetComponent<TransformComponent>().Translation.x=.35f*std::sin(float(Frames)*.03f);
        ++Frames;
        Display->Bind();
        if(metal) Display->Clear(Session.GetScene()->Presentation().Background);
        else {RenderCommand::SetClearColor(Session.GetScene()->Presentation().Background);RenderCommand::Clear();}
        Display->ClearAttachment(1,-1);
        const auto draws=RenderCommand::GetDrawSubmissionCount();
        const auto sceneStart=Clock::now();
        double cameraSeconds = -1;
        if (StudyTour) {
            const auto extent = std::pair<uint32_t, uint32_t>{size.first, size.second};
            if (extent != StudyExtent) {
                StudyExtent = extent;
                StudyFrame = 0;
                StudyView.Reset();
                TourStart = Clock::now();
            }
            cameraSeconds = AuditTour ? std::chrono::duration<double>(sceneStart - TourStart).count()
                : StudyStart + (Audit ? (int(StudyFrame) - 30) / 30.0 : StudyFrame / 30.0);
            ++StudyFrame;
            StudyTour->Apply(camera, *StudyCamera, cameraSeconds);
            Session.GetScene()->OnUpdateRuntime(AuditTour ? dt : Timestep(1.f / 30), &StudyView, Display);
        } else {
            Session.SetRenderTarget(Display);Session.Update(dt);
        }
        const auto sceneEnd=Clock::now();
        Check(Session.GetScene()->RenderError().empty(),"Production benchmark scene failed");
        Display->Unbind();Display->EncodeOutput();
        if(QueryActive) {glEndQuery(GL_TIME_ELAPSED);Queries[NextQuery].Pending=true;NextQuery=(NextQuery+1)%Queries.size();QueryActive=false;}
        if (Audit && !metal) {
            auto fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
            Check(fence != nullptr,"Cannot fence native GL frame");
            GLPendingFrames.push_back(fence);
            GLPeakOutstanding=std::max(GLPeakOutstanding,GLPendingFrames.size());
            std::printf("PAV_GL_QUEUE tick=%llu submitted_not_observed_complete=%zu\n",
                (unsigned long long)serial,GLPendingFrames.size());
        }
        if(Benchmark) {
            if (Audit) {
                std::printf("PAV_CPU tick=%llu start=%.9f end=%.9f pose=%.6f\n",
                    (unsigned long long)serial,mediaBegin,CACurrentMediaTime(),cameraSeconds);
            }
            std::printf("M4_BENCH_CPU frame=%llu pixels=%ux%u scene_ms=%.6f layer_ms=%.6f draws=%llu\n",
                (unsigned long long)serial,size.first,size.second,
                std::chrono::duration<double,std::milli>(sceneEnd-sceneStart).count(),
                std::chrono::duration<double,std::milli>(Clock::now()-begin).count(),
                (unsigned long long)(RenderCommand::GetDrawSubmissionCount()-draws));

        }
    }
    void OnEvent(Event& event) override { if(event.GetEventType()==EventType::WindowResize) ++Resizes;
        if(QuadProject)Session.SubmitUIEvent(event,Input::GetMousePosition(),Application::Get().GetWindow().IsFocused()); }
};
static void Print(const char* name,const MetalProofSnapshot& s) {
    std::cout<<name<<" submitted="<<s.Submitted<<" completed="<<s.Completed<<" verified="<<s.Verified
      <<" presented="<<s.Presented<<" completed_presented="<<s.CompletedPresented<<" feedbacks="<<s.Feedbacks
      <<" inflight="<<s.InFlight<<" peak_inflight="<<s.PeakInFlight<<" reuse="<<s.SlotReuses
      <<" bytes="<<s.ResourceBytes<<" peak_bytes="<<s.PeakResourceBytes<<" allocator_bytes="<<s.AllocatorBytes
      <<" peak_allocator_bytes="<<s.PeakAllocatorBytes<<" aborted="<<s.AbortedReservations
      <<" zero="<<s.SkippedZero<<" unavailable="<<s.SkippedUnavailable<<" hidden="<<s.SkippedHidden
      <<" pending_shutdown="<<s.PendingAtShutdown<<" shutdown_complete="<<s.ShutdownComplete
      <<" surface_detached="<<s.SurfaceDetached<<" device_released="<<s.DeviceReleased
      <<" residency_allocations="<<s.ResidencyAllocations<<" present_callbacks="<<s.PresentationCallbacks
      <<" zero_present_time="<<s.ZeroPresentationTime<<" pixels="<<s.PixelWidth<<'x'<<s.PixelHeight<<" logical="<<s.LogicalWidth<<'x'<<s.LogicalHeight
      <<" backing_scale="<<s.BackingScale<<" vsync="<<s.VSync<<" errors="<<s.Errors<<std::endl;
}
static int Benchmark(const std::filesystem::path& output,const std::filesystem::path& resources,bool metal,bool fp32=false, const std::filesystem::path& project={}, int aoQuality=-2, bool temporal=false)
{
    Log::Init();std::filesystem::create_directories(output);
    auto spec=Specification(output);spec.Name=metal?"M4 Metal benchmark":"M4 OpenGL benchmark";
    spec.GraphicsAPI=metal?RendererAPI::API::Metal:RendererAPI::API::OpenGL;
    spec.RendererMode=RendererInitialization::Drawing;spec.Resources.Root=resources;
    spec.Rendering.TextureSlots=4;spec.WindowVSync=false;
    std::shared_ptr<MetalProofObserver> observer;
    const bool localBenchmark=!FileSystem::GetEnvironmentPath("HAZEL_LOCAL_PRESENT_BENCHMARK").empty();
    const auto audit = FileSystem::GetEnvironmentPath("HAZEL_PAVILION_AUDIT").string();
    const bool sync = !audit.empty() && !FileSystem::GetEnvironmentPath("HAZEL_PAVILION_VSYNC").empty();
    spec.WindowVSync = sync;
    const bool capture = !audit.empty() && !FileSystem::GetEnvironmentPath("HAZEL_PAVILION_GPU_CAPTURE").empty();
    const bool include1440 = localBenchmark && !FileSystem::GetEnvironmentPath("HAZEL_PRESENT_1440").empty();
    const auto startup=Clock::now();
    {
        Application app(spec);if(metal)observer=Backend().Observe();
        auto* window=static_cast<GLFWwindow*>(app.GetWindow().GetNativeWindow());
        if (!audit.empty() && metal && std::getenv("HAZEL_PAVILION_TWO_DRAWABLES"))
            MetalM1UseTwoDrawables(window);
        if (!audit.empty() && metal && std::getenv("HAZEL_PAVILION_PACE")) {
            const auto* mode = glfwGetVideoMode(glfwGetPrimaryMonitor());
            Check(mode && mode->refreshRate > 0, "Pavilion pacing study requires the display refresh rate");
            const double interval = std::ceil(mode->refreshRate / 30.) / mode->refreshRate;
            const auto value = std::to_string(interval);
            Check(setenv("HAZEL_PAVILION_PRESENT_MIN_SECONDS",value.c_str(),1) == 0,"Cannot set test pacing interval");
            std::printf("PAV_PACE desktop_hz=%d requested_minimum_ms=%.6f\n",mode->refreshRate,interval*1000);
        }
        const auto initialPixels=app.GetWindow().GetFramebufferSize();
        const double physicalScale=double(initialPixels.first)/app.GetWindow().GetWidth();
        if(!audit.empty())glfwSetWindowSize(window,int(1920/physicalScale),int(1080/physicalScale));
        else if(localBenchmark)glfwSetWindowSize(window,int(1280/physicalScale),int(720/physicalScale));
        MetalM1Environment(window,(output/"environment.json").c_str());
        auto layer=CreateScope<EventProof>();auto* proof=layer.get();layer->Benchmark=true;layer->FP32Display=fp32;layer->AOQuality=aoQuality;layer->TemporalAA=temporal;
        layer->QuadProject=Project::LoadCandidate(project.empty()?std::filesystem::absolute("examples/RenderingReference/RenderingReference-IBLQuality-Photo.hproj"):project);
        auto requests=layer->QuadProject->GetRendererRequests();requests.TextureSlots=4;requests.VSync=sync;
        layer->QuadProject->GetConfig().Rendering=requests;
        app.PushLayer(std::move(layer));
        std::printf("M6_BENCH_STARTUP ms=%.6f\n",std::chrono::duration<double,std::milli>(Clock::now()-startup).count());
        uint64_t phaseStart=0,lastSubmitted=0;unsigned phase=0;auto start=Clock::now();
        auto previousTick=start;
        bool startedCapture = false, finishedCapture = false;
        app.SetBackgroundTick([&]{
            const auto now=Clock::now();
            if(proof->Frames) {
                const auto pixels=app.GetWindow().GetFramebufferSize();
                std::printf("M6_BENCH_PACING frame=%llu pixels=%ux%u ms=%.6f\n",
                    (unsigned long long)proof->Frames,pixels.first,pixels.second,
                    std::chrono::duration<double,std::milli>(now-previousTick).count());
            }
            previousTick=now;
            Check(now-start<std::chrono::seconds(90),"Production window benchmark timed out");
            if(observer && proof->Frames) {auto done=observer->Snapshot();if(done.Submitted>lastSubmitted) {
                lastSubmitted=done.Submitted;std::printf("M4_BENCH_JOIN cpu_frame=%llu submission=%llu\n",
                    (unsigned long long)proof->Frames,(unsigned long long)done.Submitted);
            }}
            if (!audit.empty()) {
                if (!metal) {
                    if (proof->Frames >= 120) {
                        std::printf("PAV_GL_FINAL peak_fences=%zu\n", proof->GLPeakOutstanding);
                        app.GetWindow().RequestClose();
                    }
                    return;
                }
                if (capture && !startedCapture && lastSubmitted >= 40) {
                    Backend().StartCapture(output/"pavilion.gputrace");
                    startedCapture = true;
                }
                if (startedCapture && !finishedCapture && lastSubmitted >= 41) {
                    Backend().StopCapture();
                    finishedCapture = true;
                }
                const auto state = observer->Snapshot();
                if ((audit == "tour" && now-start >= std::chrono::seconds(81)) ||
                    (audit != "tour" && state.CompletedPresented >= (capture ? 48u : 100u))) {
                    Print("PAV_QUEUE",state);
                    std::printf("PAV_ADMISSION busy=%llu unavailable=%llu hidden=%llu\n",
                        (unsigned long long)state.SkippedBusy,(unsigned long long)state.SkippedUnavailable,
                        (unsigned long long)state.SkippedHidden);
                    std::printf("PAV_MEMORY peak_native_bytes=%llu peak_tracked_bytes=%llu attachment_allocations=%llu attachment_reuses=%llu buffer_allocations=%llu buffer_reuses=%llu\n",
                        (unsigned long long)state.PeakNativeBytes,(unsigned long long)state.PeakTrackedBytes,
                        (unsigned long long)state.AttachmentAllocations,(unsigned long long)state.AttachmentReuses,
                        (unsigned long long)state.BufferAllocations,(unsigned long long)state.BufferReuses);
                    app.GetWindow().RequestClose();
                }
                return;
            }
            const auto completed=localBenchmark&&observer?observer->Snapshot().CompletedPresented:proof->Frames;
            if(completed-phaseStart>=(localBenchmark?120u:720u)) {
                if (phase == 0) {
                    ++phase;
                    phaseStart = completed;
                    glfwSetWindowSize(window, int(1920/(localBenchmark?physicalScale:1)),
                                      int(1080/(localBenchmark?physicalScale:1)));
                } else if (phase == 1 && include1440) {
                    ++phase;
                    phaseStart = completed;
                    auto* monitor = glfwGetPrimaryMonitor();
                    const auto* mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
                    Check(mode != nullptr, "1440p presentation requires a primary monitor");
                    // Reuse the current physical display mode. The decorated
                    // macOS window can otherwise be clamped below screen height.
                    glfwSetWindowMonitor(window, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
                } else app.GetWindow().RequestClose();
            }
        });
        app.Run();
    }
    if(observer) {auto done=observer->Snapshot();Check(done.Errors==0 && done.InFlight==0 && done.ResourceBytes==0 && done.AttachmentGenerations==0,"Production benchmark shutdown/lifetime failed");}
    if (!audit.empty())
        std::cout<<"PASS Pavilion audit window and retirement\n";
    else
        std::cout<<"PASS production window benchmark, authored camera/assets, four texture slots, VSync-off request, "<<(localBenchmark?"120 positive presentations":"720 CPU frames")<<" per extent\n";
    return 0;
}
int main(int argc,char** argv) {
    try {
        if (argc == 4 && std::string(argv[2]) == "--exhibition-walk")
            return ExhibitionWalkChecks(std::filesystem::absolute(argv[1]), std::filesystem::absolute(argv[3]));
        if (argc == 4 && std::string(argv[2]) == "--character-silhouette")
            return CharacterSilhouetteChecks(std::filesystem::absolute(argv[1]),std::filesystem::absolute(argv[3]));
        if (argc == 4 && std::string(argv[2]) == "--skeletal-fixed")
            return SkeletalFixedMetalChecks(std::filesystem::absolute(argv[1]), std::filesystem::absolute(argv[3]));
        if (argc == 4 && std::string(argv[2]) == "--skeletal")
            return SkeletalMetalChecks(std::filesystem::absolute(argv[1]), std::filesystem::absolute(argv[3]));
        if (argc == 4 && std::string(argv[2]) == "--point-shadow-editor-settings")
            return ShadowEditorSettingsProof(std::filesystem::absolute(argv[1]), std::filesystem::absolute(argv[3]), true);
        if(argc==4 && std::string(argv[2])=="--shadow-editor-settings")return ShadowEditorSettingsProof(std::filesystem::absolute(argv[1]),std::filesystem::absolute(argv[3]));
        if(argc==4 && std::string(argv[2])=="--local-light-views")return TemporalViewProof(std::filesystem::absolute(argv[1]),std::filesystem::absolute(argv[3]),true);
        if(argc==4 && std::string(argv[2])=="--taa-views")return TemporalViewProof(std::filesystem::absolute(argv[1]),std::filesystem::absolute(argv[3]));
        if (argc == 4 && std::string(argv[2]) == "--editor-consumers-quick") return EditorConsumerProof(std::filesystem::absolute(argv[1]),std::filesystem::absolute(argv[3]),100);
        if (argc == 4 && std::string(argv[2]) == "--editor-consumers") return EditorConsumerProof(std::filesystem::absolute(argv[1]),std::filesystem::absolute(argv[3]));
        if (argc == 4 && std::string(argv[2]) == "--editor-pending-shutdown") return EditorConsumerProof(std::filesystem::absolute(argv[1]),std::filesystem::absolute(argv[3]),900,true);
        if (argc == 4 && std::string(argv[2]) == "--editor-encode-recovery") return EditorConsumerProof(std::filesystem::absolute(argv[1]),std::filesystem::absolute(argv[3]),900,false,true,true);
        if (argc == 4 && std::string(argv[2]) == "--editor-encode-abort") return EditorConsumerProof(std::filesystem::absolute(argv[1]),std::filesystem::absolute(argv[3]),900,false,true);
        if((argc==6 || argc==7) && (std::string(argv[2])=="--benchmark-metal" || std::string(argv[2])=="--benchmark-opengl")) {
            const int quality=std::stoi(argv[5]);Check(quality>=-2 && quality<=3,"AO benchmark preset requires -2..3");
            return Benchmark(std::filesystem::absolute(argv[1]),std::filesystem::absolute(argv[3]),
                std::string(argv[2])=="--benchmark-metal",false,std::filesystem::absolute(argv[4]),quality,
                argc==7 && std::string(argv[6])=="--taa");
        }
        if(argc==4 && (std::string(argv[2])=="--benchmark-metal" || std::string(argv[2])=="--benchmark-opengl" || std::string(argv[2])=="--benchmark-opengl-fp32"))
            return Benchmark(std::filesystem::absolute(argv[1]),std::filesystem::absolute(argv[3]),std::string(argv[2])=="--benchmark-metal",std::string(argv[2])=="--benchmark-opengl-fp32");
        const bool temporalScene=argc==4 && std::string(argv[2])=="--taa";
        const bool xegtao=temporalScene || (argc==4 && std::string(argv[2])=="--xegtao");
        const bool renderer3D=xegtao || (argc==4 && std::string(argv[2])=="--renderer3d");
        const bool runtime=renderer3D || (argc==4 && std::string(argv[2])=="--renderer2d");
        const bool limited=argc==4 && std::string(argv[2])=="--quads-30fps";
        const bool quads=limited || runtime || (argc==4 && std::string(argv[2])=="--quads");
        Check(argc==2||argc==3||quads,"Usage: MetalM1Smoke <private-output-directory> [capture.gputrace]");
        Log::Init(); auto output=std::filesystem::absolute(argv[1]); std::filesystem::create_directories(output);
        auto spec=Specification(output);
        spec.Rendering.LimitPresentationTo30FPS = limited;
        if (quads) { spec.RendererMode=RendererInitialization::Drawing; spec.Resources.Root=std::filesystem::absolute(argv[3]); }
        Check(!RenderCommand::IsConfigured()&&glad_glGetString==nullptr,"Implicit OpenGL initialization before Metal startup");
        for(auto point:{MetalStartupFailure::AfterDevice,MetalStartupFailure::AfterQueue,MetalStartupFailure::AfterSurface}) {
            MetalRendererAPI::FailNextStartupForTesting(point);
            bool failed=false; try { Application rejected(spec); } catch(const std::runtime_error& e) { failed=std::string(e.what())=="Injected Metal startup failure"; }
            Check(failed&&!Application::TryGet()&&!RenderCommand::IsConfigured(),"Injected startup failure did not cleanly unwind");
            std::shared_ptr<MetalProofObserver> observer;
            {
                Application recovery(spec);
                observer=Backend().Observe();
                if (limited && point==MetalStartupFailure::AfterSurface)
                    MetalM1CheckDisplaySizedWindow(recovery.GetWindow());
            }
            Check(observer->Snapshot().DeviceReleased&&observer->Snapshot().SurfaceDetached,"Recovery startup did not retire native owners");
        }
        std::cout<<"PASS: device/queue/attached-surface startup failures each followed by successful Application recovery\n";
        std::shared_ptr<MetalProofObserver> observer;
        std::thread releaseGate;
        bool minimized=false,restored=false,skip=false,zero=false,scaled=false,scaleRecovered=false,vsyncOff=false,vsyncOn=false;
        unsigned events=0, framebufferExtents=0; uint64_t heldSubmission=0,scaledSubmission=0; bool gated=false,captureStarted=false,captureStopped=false;
        auto start=Clock::now(), phase=start, lastReport=start;
        try {
            Application application(spec); observer=Backend().Observe(); if(!quads) Backend().EnableTransferProof();
            if(argc==3) { Backend().StartCapture(std::filesystem::absolute(argv[2])); captureStarted=true; }
            auto* window=static_cast<GLFWwindow*>(application.GetWindow().GetNativeWindow());
            MetalM1Environment(window,(output/"environment.json").c_str());
            int initialWidth=0,initialHeight=0; glfwGetWindowSize(window,&initialWidth,&initialHeight);
            Check(glfwGetWindowAttrib(window,GLFW_CLIENT_API)==GLFW_NO_API&&glfwGetCurrentContext()==nullptr&&glad_glGetString==nullptr,
                  "Metal startup created or loaded OpenGL");
            auto eventLayer=CreateScope<EventProof>(); auto* eventProof=eventLayer.get();eventLayer->TemporalAA=temporalScene;
            if(quads) {
                const auto selected=FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT");
                auto projectPath=std::filesystem::absolute(xegtao ? "examples/RenderingReference/RenderingReference-XeGTAO.hproj" : renderer3D ? "examples/RenderingReference/RenderingReference-IBLQuality-Photo.hproj" : runtime ? "tests/fixtures/Renderer2D/Renderer2D.hproj" : "tests/fixtures/Renderer2D/Quads.hproj");
                if(renderer3D && !selected.empty())projectPath=selected.parent_path()/projectPath.filename();
                eventLayer->QuadProject=Project::LoadCandidate(projectPath);
            }
            application.PushLayer(std::move(eventLayer));
            bool immutable=false; try { RenderCommand::Configure(RendererAPI::API::OpenGL); } catch(const std::logic_error&) { immutable=true; }
            Check(immutable&&Renderer::GetAPI()==RendererAPI::API::Metal,"Backend changed during a live graphics lifetime");
            double firstPresentTime = 0;
            uint64_t firstPresentCount = 0;
            application.SetBackgroundTick([&] {
                auto s=observer->Snapshot(); const auto now=Clock::now();
                if (limited && s.Presented >= 5 && !firstPresentCount) {
                    firstPresentCount = s.Presented;
                    firstPresentTime = s.LastPresentedTime;
                }
                if (limited && s.Presented >= firstPresentCount + 20 && !minimized)
                    Check(s.LastPresentedTime - firstPresentTime >= (s.Presented - firstPresentCount) / 30.0 - .01,
                          "Player frame-rate limit exceeded before minimization");
                if(now-lastReport>std::chrono::seconds(2)) { Print("M1_PROGRESS",s); lastReport=now; }
                Check(now-start<std::chrono::seconds(30),"M1 native presentation timed out");
                Check(s.Errors==0,"Metal 4 reported a GPU/transfer error");
                RenderCommand::SetClearColor({float((s.Submitted%97)+1)/100,.18f,.3f,1}); RenderCommand::Clear();
                if(s.Submitted>=30&&!skip) { Backend().SkipNextDrawableForTesting(); skip=true; }
                if(s.Submitted>=40&&!zero) { Backend().OverrideNextExtentForTesting(0,0); zero=true; }
                if(!quads&&s.Submitted>=50&&!scaled) { Backend().OverrideNextExtentForTesting(2*initialWidth,2*initialHeight); scaledSubmission=s.Submitted; scaled=true; }
                if(scaled&&s.Submitted>scaledSubmission&&s.PixelWidth==unsigned(2*initialWidth)&&s.PixelHeight==unsigned(2*initialHeight)) {
                    Check(s.LogicalWidth==unsigned(initialWidth)&&s.LogicalHeight==unsigned(initialHeight),"Physical-pixel diagnostic changed logical window dimensions"); scaleRecovered=true;
                }
                if(s.Submitted>=60&&!minimized) { glfwIconifyWindow(window); minimized=true; phase=now; }
                if(minimized&&!restored&&now-phase>std::chrono::milliseconds(250)) {
                    Check(glfwGetWindowAttrib(window,GLFW_ICONIFIED),"GLFW window did not minimize");
                    Check(s.SkippedHidden>0,"Minimized surface was not skipped");
                    glfwRestoreWindow(window); glfwSetWindowSize(window,960,540); restored=true;
                }
                if(restored&&s.Submitted>=90&&!vsyncOff) {
                    Check(s.PixelWidth==unsigned(960*s.BackingScale)&&s.PixelHeight==unsigned(540*s.BackingScale),"Resized native framebuffer extent mismatch");
                    application.GetWindow().SetVSync(false); vsyncOff=true;
                }
                if(vsyncOff&&s.Submitted>=110&&!vsyncOn) {
                    Check(!s.VSync&&!application.GetWindow().IsVSync(),"Metal VSync-off policy lost");
                    application.GetWindow().SetVSync(true); vsyncOn=true;
                }
                if(captureStarted&&s.Submitted>=4&&!captureStopped) { Backend().StopCapture(); captureStopped=true; }

                if(s.CompletedPresented>=320&&!gated) {
                    Check((quads || s.Verified>=320)&&s.SkippedZero&&s.SkippedUnavailable&&(quads || scaleRecovered)&&restored&&vsyncOn&&s.VSync,
                          "Presentation count reached before window/lifetime exercises passed");
                    auto release=Backend().GateQueueForTesting();
                    releaseGate=std::thread([release,quads] { std::this_thread::sleep_for(std::chrono::milliseconds(quads ? 1000 : 250)); release(); });
                    heldSubmission=s.Submitted; gated=true;
                }
                // Two pending drawables can exhaust CAMetalLayer's acquisition pool while the queue is gated.
                // An earlier GPU-completed slot may still await feedback; otherwise fill the third slot with offscreen work.
                if (quads && gated && s.Submitted>=heldSubmission+2 && !eventProof->Retirement) {
                    FramebufferSpecification size;size.Width=size.Height=8;
                    size.Attachments={FramebufferTextureFormat::RGBA32F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::DEPTH32F};
                    eventProof->Retirement=Framebuffer::Create(size);eventProof->Retirement->Bind();eventProof->Retirement->Unbind();
                    auto accepted = eventProof->Retirement->Submit();
                    Check(bool(accepted) || observer->Snapshot().InFlight==3, "Third shared M1 slot is neither busy nor accepted");
                    if (!accepted) eventProof->Retirement->Cancel();
                    Check(observer->Snapshot().InFlight==3,"Three gated scene/offscreen slots were not retained");
                    events=eventProof->Resizes;framebufferExtents=unsigned(eventProof->FramebufferExtents.size());application.GetWindow().RequestClose();
                }
                if(!quads&&gated&&s.Submitted>=heldSubmission+3) { Check(s.InFlight==3,"Three pending frame slots were not held behind the diagnostic event"); events=eventProof->Resizes; application.GetWindow().RequestClose(); }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            });
            application.Run();
        } catch(...) { if(observer) Print("M1_FAILURE",observer->Snapshot()); if(releaseGate.joinable()) releaseGate.join(); throw; }
        if(releaseGate.joinable()) releaseGate.join();
        auto final=observer->Snapshot(); Print("M1_FINAL",final);
        Check(final.CompletedPresented>=300&&final.Submitted==final.Completed&&(quads || final.Completed==final.Verified),
              "Missing completed/presented/verified Metal 4 frames");
        Check(final.Feedbacks==final.Submitted&&final.Errors==0,"Metal 4 commit feedback errors or missing feedback");
        Check(final.InFlight==0&&final.PeakInFlight==3&&final.SlotReuses>=300&&final.PendingAtShutdown==3,
              "Frame reuse or pending-work shutdown not proven");
        Check(final.ResourceBytes==0&&final.AllocatorBytes==0&&final.ResidencyAllocations==0&&final.ShutdownComplete&&final.SurfaceDetached&&final.DeviceReleased,
              "GPU resources or native owners survived Application shutdown");
        Check(events>0&&!Application::TryGet()&&!RenderCommand::IsConfigured(),"GLFW events or application ownership contract failed");
        Check(argc!=3||(captureStarted&&captureStopped&&std::filesystem::exists(argv[2])),"GPU capture missing");
        // TAA uses three ordinary four-generation pools, two queue-ordered
        // scratch targets and two history generations: sixteen per extent. Count
        // actual extents because the native window manager may clamp sizes.
        std::cout<<"M1_ATTACHMENTS extents="<<framebufferExtents<<" allocations="<<final.AttachmentAllocations<<" reuses="<<final.AttachmentReuses<<" live="<<final.AttachmentGenerations<<" bytes="<<final.AttachmentBytes<<std::endl;
        if (quads) Check(final.AttachmentGenerations==0 && final.AttachmentBytes==0 && final.PeakAttachmentBytes>0 && final.AttachmentReuses>300 && final.AttachmentAllocations<=(temporalScene?16u*framebufferExtents+1u:xegtao?12u*framebufferExtents+1u:16u),
                         "Scene framebuffer generations survived shutdown");
        // The same process must return to the default production OpenGL path after Metal.
        { ApplicationSpecification gl; gl.Name="M1 OpenGL recovery"; gl.EnableImGui=false;
          gl.Resources.Root=std::filesystem::absolute("Hazel/Resources"); gl.Resources.UserData=output/"gl-profile"; Application application(gl);
          Check(Renderer::GetAPI()==RendererAPI::API::OpenGL&&glfwGetCurrentContext()!=nullptr,"OpenGL default/context not restored");
          application.GetWindow().OnUpdate(); }
        std::ofstream report(output/"summary.txt");
        report<<(quads ? "PASS Metal 4 integrated quad scene\nsubmitted=" : "PASS Metal 4 M1\nsubmitted=")<<final.Submitted<<"\ncompleted="<<final.Completed<<"\nverified="<<final.Verified
          <<"\npresented="<<final.Presented<<"\ncompleted_presented="<<final.CompletedPresented<<"\npeak_inflight="<<final.PeakInFlight
          <<"\nslot_reuses="<<final.SlotReuses<<"\npeak_resource_bytes="<<final.PeakResourceBytes<<"\npeak_allocator_bytes="<<final.PeakAllocatorBytes
          <<"\npeak_attachment_bytes="<<final.PeakAttachmentBytes<<"\nattachment_allocations="<<final.AttachmentAllocations<<"\nattachment_reuses="<<final.AttachmentReuses
          <<"\npending_at_shutdown="<<final.PendingAtShutdown<<"\nresize_events="<<events<<"\nerrors="<<final.Errors
          <<(quads ? "\nIntegrated scene used actual native framebuffer dimensions; backing scale was " : "\nNote: 2x drawable extent is explicitly injected; physical display backing scale was ")<<final.BackingScale<<".\n";
        std::cout<<(quads ? "PASS: integrated Scene quad/world/output presentation, bounded reuse, window recovery and pending-work shutdown; OpenGL default restored\n" : "PASS: native Metal 4 queue/allocator/render/transfer/barrier/residency/event execution, real presentation timestamps, bounded reuse, recovery and pending-work shutdown; OpenGL default restored\n");
        return 0;
    } catch(const std::exception& e) { std::cerr<<"FAIL: "<<e.what()<<'\n'; return 1; }
}
