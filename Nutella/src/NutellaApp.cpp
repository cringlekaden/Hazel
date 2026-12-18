#include <Hazel.h>
#include <Hazel/Renderer/Scene/PathTrace.h>
#include <Hazel/Renderer/Scene/PresentationResolution.h>
#include <Hazel/Core/EntryPoint.h>
#include <Hazel/Core/FileSystem.h>
#include <Hazel/Core/OperationProgress.h>
#include <Hazel/Core/InstallationLayout.h>
#include <Hazel/Scene/RuntimeSession.h>
#include <Hazel/Scene/RuntimeCameraTour.h>
#include <Hazel/Events/KeyEvent.h>
#include <Hazel/Events/ApplicationEvent.h>
#include <Hazel/Scripting/ScriptEngine.h>
#include <Hazel/Scripting/ScriptInitializationError.h>
#include <iostream>
#include <cmath>
#include <cstdio>
#include <Hazel/Renderer/Resources/Framebuffer.h>
#include <Hazel/Renderer/Cameras/OrthographicProjection.h>
#include "Platform/macOS/Metal/MetalMemoryAdmissionError.h"

#include "RenderStill.h"

namespace Hazel {
    class RuntimeLayer : public Layer {
    public:
        explicit RuntimeLayer(Ref<Project> project,bool inspect,std::optional<PathOptions> pathTrace,bool daylight) : Layer("Nutella Runtime"),
            m_Inspect(inspect),m_Daylight(daylight),m_Project(std::move(project)) {
            if (pathTrace) { m_Paths=CreateRef<PathView>(); m_Paths->Options=*pathTrace; }
        }
        void OnAttach() override {
            auto& app = Application::Get();
            auto& window = app.GetWindow();
            const auto title = app.GetSpecification().WindowTitle;
            auto progress = [&](const std::string& phase) {
                if (app.IsClosing()) return false;
                window.SetTitle(title + " — " + phase);
                window.PollStartupEvents();
                if (app.IsClosing()) HZ_CORE_INFO("Startup cancelled during {}", phase);
                return !app.IsClosing();
            };
            if (!progress("Loading scene")) return;
            Ref<Scene> scene;
            {
                // Poll the native window while immutable parsing runs. The
                // observer ends before script startup and never swaps buffers.
                OperationProgress::Scope loading([&](const auto& stage, size_t, size_t) {
                    progress(stage);
                });
                scene = m_Project->LoadScene(m_Project->GetConfig().StartScene);
            }
            if (!progress("Starting game")) return;
            Project::SetActive(m_Project);
            if (const auto output = ReadPresentationExtent("HAZEL_OUTPUT_RESOLUTION"))
                window.SetFramebufferSize(output->x, output->y);
            m_Session.Resize(window.GetWidth(), window.GetHeight());
            m_Session.SetPersistentStorage(true);
            Scope<AudioPlayback> audio;
            {
                OperationProgress::Scope loading([&](const auto& stage, size_t, size_t) {
                    progress(stage);
                });
                audio = RuntimeSession::PrepareAudio(scene);
            }
            if (!progress("Starting scripts")) return;
            m_Session.Start(m_Project, scene, std::move(audio));
            if (!progress("Preparing the first frame")) return;
            // The watcher runs before this tick, including while minimized.
            Application::Get().SetBackgroundTick([this] {
                if (m_Session.HasScriptFault()) throw ScriptInitializationError(m_Session.GetError());
            });
            if (m_Paths) {
                app.SetSmokeReadiness([this, guided=m_Paths->Options.Denoised]() -> std::string {
                    if (guided != m_Paths->Options.Denoised)
                        throw std::runtime_error("Requested MetalFX preview fell back to Reference");
                    return m_MemoryError.empty() ? m_Paths->StartupWait() : m_MemoryError;
                });
                m_Session.SetPathView(m_Paths);
                if (!progress("Preparing scene assets for path tracing")) return;
                if (!m_Paths->Options.Denoised) RenderCommand::Backend().PreparePathTracing();
                m_Session.GetScene()->SealRenderScene(); // Prime accepted assets before the first gameplay tick.
                if (m_Paths->Options.Denoised) HZ_CORE_INFO("Requested MetalFX path reconstruction, {} spp, depth {}",
                    1u<<m_Paths->Options.Samples,m_Paths->Options.Depth);
                else HZ_CORE_INFO("Progressive path tracing enabled (320 px, depth 4)");
            } else if (m_Session.GetScene()->Presentation().Daylight.Linked) {
                // Build the first optical tables and resolve the accepted scene
                // after OnCreate, while the ordinary loading screen is still up.
                if (!progress("Preparing daylight and scene assets")) return;
                m_Session.GetScene()->SealRenderScene();
            }
            const auto& track = m_Project->GetConfig().CameraTour;
            if (!track.empty()) {
                auto camera = m_Session.GetScene()->GetPrimaryCameraEntity();
                if (!camera || uint64_t(m_Session.GetScene()->GetRelationship(camera).Parent) != 0 ||
                    camera.GetComponent<CameraComponent>().Camera.GetProjectionType() != SceneCamera::ProjectionType::Perspective)
                    throw std::runtime_error("Camera tour requires a root primary perspective camera");
                m_Tour.emplace(Project::ResolveOwnedAsset(m_Project->GetAssetRoot(), track));
                m_TourCamera = camera.GetUUID();
                m_TourScene = m_Session.GetScene()->GetIdentity();
                m_Original = camera.GetComponent<CameraComponent>();
                m_Tour->Apply(camera, m_Original, 0);
                HZ_CORE_INFO("Camera tour ready: {:.1f}s loop; Space pause, R restart, I inspect, [/] speed", m_Tour->Duration());
            }
            if (m_Daylight) {
                auto scene=m_Session.GetScene();
                if (!scene->Presentation().Daylight.Linked || m_Tour)
                    throw std::runtime_error("Use --daylight-review with a linked scene and no camera tour");
                // Lay out the optional review readout in the ordinary font
                // cache during startup. Do not build an atlas on the first Tab.
                if (!progress("Preparing review text")) return;
                auto font=Font::GetDefault();
                (void)font->PreparePages(*font->Layout("SOLAR 00:00  Haze 1.0",-1,false));
                HZ_CORE_INFO("Solar review: Space play/pause, [ ] scrub, 1/2/3/4/5 Headland time bookmarks, -/+ speed, J reverse, H haze, B metering, V camera, I inspect, Tab HUD, R reset");
            }
            if(m_Inspect)m_Session.SetCameraInspection(true);
            if (!progress(m_Paths ? m_Paths->StartupWait() : "Preparing the first frame")) return;
            m_Attached = true;
            HZ_CORE_INFO("Nutella ready: {}", m_Project->GetConfig().Name);
        }
        void OnEvent(Event& e) override {
            if (!m_Attached) return;
            if (e.GetEventType() == EventType::WindowResize) {
                const auto& resize = static_cast<const WindowResizeEvent&>(e);
                if (!resize.GetWidth() || !resize.GetHeight()) {
                    if (m_Paths) m_Paths->Suspend();
                    m_Session.ResizeFramebuffer(0,0);
                }
            }
            const bool focused = Application::Get().GetWindow().IsFocused();
            if (!m_Paths && focused && m_Composite && e.GetEventType() == EventType::KeyPressed) {
                const auto& key = static_cast<const KeyPressedEvent&>(e);
                if (!key.IsRepeat() && key.GetKeyCode() == Key::F9) {
                    m_Composite->ToggleReconstruction();
                    e.Handled = true;
                    return;
                }
            }
            if (focused && DaylightActive() && e.GetEventType()==EventType::KeyPressed) {
                const auto& key=static_cast<const KeyPressedEvent&>(e);
                if (!key.IsRepeat() && DaylightKey(key.GetKeyCode())) { e.Handled=true; return; }
            }
            if (focused && TourActive() && e.GetEventType() == EventType::KeyPressed) {
                const auto& key = static_cast<const KeyPressedEvent&>(e);
                if (!key.IsRepeat() && TourKey(key.GetKeyCode())) {
                    e.Handled = true;
                    return;
                }
            }
            m_Session.SubmitUIEvent(e, Input::GetMousePosition()-m_ContentOrigin, focused);
        }
        void OnDetach() override {
            if (m_Paths) {
                m_Paths->Suspend();
                RenderCommand::Backend().ReleaseAcceleration();
            }
            Application::Get().SetSmokeReadiness({});
            Application::Get().SetBackgroundTick({});
            if (m_Session.GetScene()) m_Session.Stop();
            m_Composite.reset();
            Project::SetActive(nullptr);
        }
        void OnUpdate(Timestep timestep) override try {
            auto& window = Application::Get().GetWindow();
            const auto framebuffer = window.GetFramebufferSize();
            const glm::uvec2 output{framebuffer.first, framebuffer.second};
            if (!output.x || !output.y) {
                if (m_Paths) m_Paths->Suspend();
                m_Session.ResizeFramebuffer(0,0);
                return;
            }
            const auto internal = m_Paths && m_Paths->Options.Denoised ? output : SceneRenderExtent(output,m_Session.GetScene()->Presentation().RenderScalePercent);
            const auto layout = ViewResolution::Fit(internal, output);
            const glm::vec2 pointsPerPixel = glm::vec2(window.GetWidth(),window.GetHeight()) / glm::vec2(output);
            m_ContentOrigin = pointsPerPixel * glm::vec2(layout.Output.Origin);
            const auto logical = glm::max(glm::round(pointsPerPixel * glm::vec2(layout.Output.Extent)), glm::vec2(1));
            m_Session.Resize(uint32_t(logical.x), uint32_t(logical.y));
            m_Session.SetInput(Input::GetMousePosition() - m_ContentOrigin, window.IsFocused());
            if (DaylightActive() && window.IsFocused()) {
                const int scrub=int(Input::IsKeyPressed(Key::RightBracket))-int(Input::IsKeyPressed(Key::LeftBracket));
                if (scrub && !m_Session.GetScene()->Presentation().Daylight.Manual) {
                    auto scene=m_Session.GetScene();
                    scene->SetDaylightPlaying(false);
                    scene->SetSolarTime(scene->SolarTime()+scrub*1.5*timestep.GetSeconds());
                }
            }
            m_Session.UpdateCameraInspection(timestep,window.IsFocused(),true);
            m_Session.ResizeFramebuffer(layout.Output.Extent.x, layout.Output.Extent.y);
            RenderCommand::SetViewport(0,0,output.x,output.y);
            if(!m_Composite) {
                FramebufferSpecification spec;spec.Width=internal.x;spec.Height=internal.y;
                spec.Attachments = {FramebufferTextureFormat::RGBA32F,
                                    FramebufferTextureFormat::RED_INTEGER,
                                    FramebufferTextureFormat::DEPTH32F};
                m_Composite = Framebuffer::Create(spec);
                if (!m_Paths) m_Composite->ConfigureSceneReconstruction();
            } else if(m_Composite->GetSpecification().Width!=internal.x || m_Composite->GetSpecification().Height!=internal.y)m_Composite->Resize(internal.x,internal.y);
            m_Composite->SetOutputSize(output);
            if (TourActive() && !m_Session.IsCameraInspectionEnabled()) {
                auto camera = m_Session.GetScene()->GetEntityByUUID(m_TourCamera);
                if (camera && camera.HasComponent<CameraComponent>()) {
                    m_Tour->Apply(camera, m_Original, m_TourTime);
                    auto& state = camera.GetComponent<CameraComponent>();
                    state.DepthOfField.Enabled = m_Original.DepthOfField.Enabled && m_Defocus;
                    state.MotionBlur.Enabled = m_Original.MotionBlur.Enabled && m_Shutter;
                    if (!m_Flare) state.LensEffects.FlareStrength = 0;
                    if (!m_Dirt) state.LensEffects.DirtStrength = 0;
                    state.ColorGrade = m_Grade ? m_Original.ColorGrade : ColorGradeSettings{};
                    state.ExposureOverride = m_Original.ExposureOverride;
                    if (m_Manual) {
                        CameraExposure exposure;
                        const auto& lens = *state.Camera.GetPhysicalCamera();
                        exposure.CompensationStops = float(std::clamp(lens.EV100() - PhysicalCamera::ReferenceEV100, -16., 16.));
                        state.ExposureOverride = exposure;
                    }
                }
                if (!m_Paused)
                    m_TourTime = std::fmod(m_TourTime + std::clamp(double(timestep.GetSeconds()), 0., .1) * m_TourSpeed,
                                          m_Tour->Duration());
            }
            m_Composite->Bind();
            m_Composite->Clear(m_Session.GetScene()->Presentation().Background);
            m_Composite->ClearAttachment(1, -1);
            m_Session.SetRenderTarget(m_Composite);
            m_Session.Update(timestep);
            if (m_Session.HasScriptFault()) {
                m_Composite->Cancel();
                throw ScriptInitializationError(m_Session.GetError());
            }
            if (!m_Session.GetScene()) {
                m_Composite->Cancel();
                throw std::runtime_error(m_Session.GetError());
            }
            auto composed = m_Composite;
            const bool daylightHUD=DaylightActive() && m_HUD;
            if (m_Composite->NeedsOutputComposition() && (daylightHUD || m_Composite->HasReconstructedPresentation() || m_Session.IsCameraInspectionEnabled() ||
                !m_Session.GetScene()->GetUISnapshot().PainterOrder.empty())) {
                composed = m_Composite->BeginOutputComposition(m_OutputComposition);
                m_Session.GetScene()->RenderUI();
            } else m_OutputComposition.reset();
            if (daylightHUD || (!DaylightActive() && m_Session.IsCameraInspectionEnabled())) {
                RenderCommand::StateScope scope;auto state=RenderCommand::GetRasterState();state.DepthTest=state.DepthWrite=false;state.PickingMask=glm::bvec4(false);RenderCommand::SetRasterState(state);
                Camera overlay(OrthographicProjection::Matrix(0,logical.x,0,logical.y,-1,1));
                Renderer2D::BeginScene(overlay,glm::mat4(1));
                Renderer2D::DrawQuad(glm::vec3(logical.x*.5f,logical.y-14.f,0),glm::vec2(logical.x,28),{.025f,.025f,.025f,1});
                std::string label;
                if (daylightHUD && !m_Session.IsCameraInspectionEnabled()) {
                    const auto& scene=m_Session.GetScene();
                    int minutes=int(SolarHour(scene->SolarTime())*60+.5)%1440;
                    const auto& d=scene->Presentation().Daylight;
                    if (d.Manual)
                        label=fmt::format("MANUAL    Az {:.1f}   El {:.1f}    Haze {:.2f}    |    H haze    B metering    V view    I inspect    Tab hide",
                            d.Azimuth+d.North,d.Elevation,scene->DaylightHaze());
                    else label=fmt::format("SOLAR   {:02}:{:02}   {}    {:.1f} min/s    Haze {:.2f}     |     Space pause    [ ] scrub    J reverse    1-5 times    H haze    B metering    V view    I inspect    Tab hide",
                        minutes/60,minutes%60,scene->DaylightPlaying() ? "Running" : "Paused",scene->DaylightRate(),scene->DaylightHaze());
                } else label="INSPECT: Alt/Space drag orbit | Shift drag pan | RMB + WASD Q/E | Shift fast Ctrl slow | Home reset | Esc release";
                Renderer2D::DrawString(label,Font::GetDefault(),glm::translate(glm::mat4(1),{8,logical.y-19.f,0})*glm::scale(glm::mat4(1),glm::vec3(13)),Renderer2D::TextParams{});
                Renderer2D::EndScene();
            }
            composed->Unbind();composed->EncodeOutput();
            if (m_Paths && m_Paths->Selected && std::getenv("HAZEL_PATH_TRACE"))
                HZ_CORE_INFO("PATH submitted={} completed={} displayed={}",m_Paths->Submitted(),
                    m_Paths->Completed ? m_Paths->Completed->Samples : 0u,m_Paths->Displayed());
            if (m_Starting) {
                const auto wait = m_Paths ? m_Paths->StartupWait() : std::string{};
                const auto& title = Application::Get().GetSpecification().WindowTitle;
                window.SetTitle(wait.empty() ? title : title + " — " + wait);
                m_Starting = !wait.empty();
            }
            m_MemoryError.clear();
            if(m_Session.ConsumeExitRequest())Application::Get().Close();
        }
        catch (const MetalMemoryAdmissionError& error) {
            if (m_OutputComposition) m_OutputComposition->Cancel();
            if (m_Composite) m_Composite->Cancel();
            if (m_MemoryError != error.what()) HZ_CORE_WARN("Nutella frame deferred: {}", error.what());
            m_MemoryError = error.what();
        }
    private:
        bool DaylightActive() const {
            return m_Daylight && m_Session.GetScene() && m_Session.GetScene()->Presentation().Daylight.Linked;
        }
        bool DaylightKey(KeyCode key) {
            auto scene=m_Session.GetScene();
            if (key==Key::I) {
                m_Session.SetCameraInspection(!m_Session.IsCameraInspectionEnabled());
                return true;
            }
            if (key==Key::Tab) { m_HUD=!m_HUD; return true; }
            if (key==Key::B) {
                if (m_Paths) {
                    HZ_CORE_WARN("Progressive views require manual exposure");
                    return true;
                }
                auto& settings=scene->Presentation();
                if (m_ReviewResponse && m_ReviewResponseScene==scene->GetIdentity()) {
                    settings.Exposure=m_ReviewResponse->first;
                    settings.Bloom=m_ReviewResponse->second;
                    m_ReviewResponse.reset();
                } else {
                    m_ReviewResponseScene=scene->GetIdentity();
                    m_ReviewResponse=std::make_pair(settings.Exposure,settings.Bloom);
                    settings.Exposure={ExposureMode::Automatic,.25f};
                    settings.Exposure.MaxGainStops=10;
                    settings.Exposure.BrighteningRate=5;
                    settings.Exposure.DarkeningRate=6;
                    settings.Bloom={true,.03f,.4f};
                }
                return true;
            }
            if (key==Key::V) {
                std::vector<uint64_t> ids;
                for (auto h:scene->GetAllEntitiesWith<CameraComponent>())
                    ids.push_back(Entity(h,scene.get()).GetUUID());
                if (!ids.empty()) {
                    std::sort(ids.begin(),ids.end());
                    const auto current=uint64_t(scene->GetActiveCameraEntity().GetUUID());
                    const auto next=std::upper_bound(ids.begin(),ids.end(),current);
                    m_Session.SetCameraInspection(false);
                    scene->SwitchCamera(next==ids.end() ? ids.front() : *next);
                    m_Session.ResetCameraHistory();
                }
                return true;
            }
            if (key==Key::H) {
                auto h=scene->DaylightHaze();
                scene->SetDaylightHaze(h<.9f ? 1.25f : h<2 ? 2.6f : .42f);
                return true;
            }
            if (scene->Presentation().Daylight.Manual) return false;
            if (key>=Key::D1 && key<=Key::D5) {
                constexpr double headlandBookmarks[]={6.42,12,17.62,18.16,18.43};
                scene->SetDaylightPlaying(false);
                scene->SetSolarTime(headlandBookmarks[key-Key::D1]);
                return true;
            }
            switch (key) {
                case Key::Space:
                    if (m_Session.IsCameraInspectionEnabled()) return false;
                    scene->SetDaylightPlaying(!scene->DaylightPlaying()); break;
                case Key::J: scene->SetDaylightRate(-scene->DaylightRate()); break;
                case Key::Minus:
                case Key::Equal: {
                    const float rate=scene->DaylightRate();
                    const float factor=key==Key::Minus ? .5f : 2.f;
                    scene->SetDaylightRate(std::copysign(std::clamp(std::abs(rate)*factor,.25f,240.f),rate));
                    break;
                }
                case Key::R: scene->ResetDaylight(); break;
                default: return false;
            }
            return true;
        }
        bool TourActive() const {
            return m_Tour && m_Session.GetScene() && m_Session.GetScene()->GetIdentity() == m_TourScene;
        }
        bool TourKey(KeyCode key) {
            if (key == Key::I) {
                m_Session.SetCameraInspection(!m_Session.IsCameraInspectionEnabled());
                return true;
            }
            auto& settings = m_Session.GetScene()->Presentation();
            if (key == Key::T) {
                if (!m_Composite->TemporalReconstructionActive())
                    settings.TemporalAA = !settings.TemporalAA;
                return true;
            }
            if (key == Key::Y) { settings.ScreenReflections.Enabled = !settings.ScreenReflections.Enabled; return true; }
            if (m_Session.IsCameraInspectionEnabled()) return false;
            switch (key) {
                case Key::Space: m_Paused = !m_Paused; break;
                case Key::R: m_TourTime = 0; m_Session.ResetCameraHistory(); break;
                case Key::LeftBracket: m_TourSpeed = std::max(.25, m_TourSpeed / 1.25); break;
                case Key::RightBracket: m_TourSpeed = std::min(2., m_TourSpeed * 1.25); break;
                case Key::D: m_Defocus = !m_Defocus; break;
                case Key::F: m_Flare = !m_Flare; break;
                case Key::G: m_Dirt = !m_Dirt; break;
                case Key::M: m_Shutter = !m_Shutter; break;
                case Key::E: m_Manual = !m_Manual; break;
                case Key::C: m_Grade = !m_Grade; break;
                default: return false;
            }
            return true;
        }
        glm::vec2 m_ContentOrigin{};
        bool m_Inspect=false, m_Starting=true, m_Attached=false, m_Daylight=false, m_HUD=false;
        std::optional<std::pair<CameraExposure,BloomSettings>> m_ReviewResponse;
        uint64_t m_ReviewResponseScene=0;
        std::optional<RuntimeCameraTour> m_Tour;
        uint64_t m_TourCamera = 0, m_TourScene = 0;
        CameraComponent m_Original;
        double m_TourTime = 0, m_TourSpeed = 1;
        bool m_Paused = false, m_Defocus = true, m_Shutter = true, m_Flare = true, m_Dirt = true;
        bool m_Grade = true, m_Manual = false;
        Ref<Project> m_Project;
        Ref<PathView> m_Paths;
        RuntimeSession m_Session;
        Ref<Framebuffer> m_Composite, m_OutputComposition;
        std::string m_MemoryError;
    };
    class Nutella : public Application {
    public:
        Nutella(const ApplicationSpecification& spec, const Ref<Project>& project,bool inspect,std::optional<PathOptions> pathTrace,bool daylight) : Application(spec) {
            PushLayer(CreateScope<RuntimeLayer>(project,inspect,pathTrace,daylight));
        }
    };
    Scope<Application> CreateApplication(ApplicationCommandLineArgs args) {
        if (args.Count>1 && std::string(args[1])=="--render-still") { StillCommand::Run(args); return nullptr; }
        bool help = false, list = false,inspect=false,daylight=false;
        bool limitTo30FPS = false;
        std::optional<PathOptions> pathTrace;
        std::optional<RendererBackend> backend;
        std::filesystem::path selected;
        for (int i = 1; i < args.Count; ++i) {
            const std::string argument(args[i]);
            if (const auto choice = RendererPolicy::ParseBackendOption(argument == "--metal-renderer2d" ? "--metal" : argument)) {
                if (backend) throw std::runtime_error("Specify only one backend override: --metal or --automatic");
                backend = choice;
            }
            else if (argument=="--path-trace" || argument.rfind("--path-denoised",0)==0) {
                if (pathTrace) throw std::runtime_error("Specify one path rendering mode");
                pathTrace=PathOptions::Parse(argument);
            }
            else if (argument=="--daylight-review") { if (daylight) throw std::runtime_error("Duplicate --daylight-review"); daylight=true; }
            else if(argument=="--inspect-camera"){if(inspect)throw std::runtime_error("Duplicate --inspect-camera");inspect=true;}
            else if (argument == "--fps-limit") {
                if (limitTo30FPS || ++i == args.Count || std::string(args[i]) != "30")
                    throw std::runtime_error("Use --fps-limit 30 once to cap Metal presentation");
                limitTo30FPS = true;
            }
            else if (argument == "--help") { if (help) throw std::runtime_error("Duplicate --help"); help = true; }
            else if (argument == "--list-projects") { if (list) throw std::runtime_error("Duplicate --list-projects"); list = true; }
            else if (argument == "--project") {
                if (!selected.empty()) throw std::runtime_error("Specify --project only once");
                if (++i == args.Count || std::string(args[i]).rfind("--", 0) == 0) throw std::runtime_error("--project requires a .hproj path");
                selected = std::filesystem::absolute(std::filesystem::u8path(args[i]));
            } else throw std::runtime_error("Unknown argument '" + argument + "'. Use Nutella --help.");
        }
        if ((help || list) && ((help && list) || !selected.empty() || daylight || inspect || pathTrace || backend || limitTo30FPS)) throw std::runtime_error("Use --help, --list-projects, or --project separately");
        if (help) {
            std::cout << StillCommand::Usage << "Nutella — Hazel standalone runtime\n"
                "  Nutella --metal                     Select Metal 4 (--automatic also available)\n"
                "  Nutella                        Run the only .hproj in the installed project directory\n"
                "  Nutella --project <file.hproj>  Run a selected project (relative to invocation directory)\n"
                "  Nutella --fps-limit 30          Limit Metal presentation to 30 FPS; use the macOS Window menu for full screen\n"
                "  Nutella --daylight-review       Enable temporary solar controls and Tab HUD on linked scenes\n"
                "  Nutella --inspect-camera        Opt in to transient perspective inspection; Home restores the authored view\n"
                "  --path-denoised[=50,1,4]       MetalFX scale percent (50/67/75/100), samples (1/2/4), depth (0..16)\n"
                "  --path-trace                   Progressive Metal mesh tracing, manual exposure, perspective camera\n"
                "  Nutella --list-projects         List sorted root-level candidates, without graphics/CoreCLR\n"
                "  Nutella --help                  Show usage, without graphics/CoreCLR\n"
                "A project descriptor configures StartScene and its asset root. Loose assets cannot start a game.\n"
                "Resources/CoreCLR/project locations follow the installation layout; writable data uses platform user data.\n"
                "HAZEL_RESOURCES, HAZEL_DOTNET and HAZEL_DATA explicitly override those roots.\n";
            return nullptr;
        }
        if (list || selected.empty()) {
            auto paths = Project::Discover(InstallationLayout::Current().RuntimeProject);
            if (list || paths.size() > 1)
                for (const auto& path : paths) std::cout << path.filename().generic_u8string() << '\n';
            if (list) return nullptr;
            if (paths.empty()) throw std::runtime_error("No root-level .hproj in Nutella's installation project directory. Extract a complete package or use --project <file.hproj>.");
            if (paths.size() != 1) throw std::runtime_error("Multiple projects found. Select one with Nutella --project <file.hproj>.");
            selected = paths.front();
        }
        if (selected.extension() != ".hproj") throw std::runtime_error("--project requires a .hproj file");
        auto project = Project::LoadCandidate(selected);
        if (!project) throw std::runtime_error("Cannot parse/open project: " + selected.generic_u8string());
        const auto requests = project->GetRendererRequests();
        if (RendererPolicy::RequiresMigration(requests))
            throw std::runtime_error("Project requests retired OpenGL rendering. In Hazelnut Project Settings, choose Migrate to Automatic, then Save.");
        const auto& config = project->GetConfig();
        if (config.Name.empty() || config.StartScene.empty() || config.ScriptModulePath.empty() ||
            config.StartScene.extension() != ".hazel" || config.ScriptModulePath.extension() != ".dll")
            throw std::runtime_error("Project requires Name, a .hazel StartScene, and a .dll ScriptModulePath");
        if (!std::filesystem::is_directory(project->GetAssetRoot()))
            throw std::runtime_error("Missing project asset root: " + project->GetAssetRoot().generic_u8string());
        const auto start=Project::ResolveAssetPath(project->GetAssetRoot(),config.StartScene);
        if(!std::filesystem::is_regular_file(start))throw std::runtime_error("Missing project dependency: "+start.generic_u8string());
        // The descriptor retains the eventual script-module location. Its file
        // is optional for native content; RuntimeSession rejects assigned classes
        // that are unavailable. Do not impose scripting readiness at CLI launch.
        ApplicationSpecification spec; spec.Name = "Nutella"; spec.CommandLineArgs = args; spec.EnableImGui = false;
        spec.WindowTitle = config.DisplayName();
        spec.ApplicationAssets = project->GetAssetRoot();
        spec.Icon = config.Application.Icon;
        spec.ShowSplash = config.Application.Splash != SplashMode::Disabled;
        if (config.Application.Splash == SplashMode::Custom)
            spec.SplashImage = config.Application.SplashImage;
        spec.ProjectBackend = project->GetRendererRequests().Backend;
        spec.RequestedBackend = backend.value_or(spec.ProjectBackend);
        spec.BackendCLIOverride = backend.has_value();
        const auto availability = RendererAPI::GetBackendAvailability();
        const auto selectedBackend = RendererPolicy::SelectBackend(spec.ProjectBackend, backend, availability);
        spec.GraphicsAPI = selectedBackend == RendererBackend::Metal ? RendererAPI::API::Metal : RendererAPI::API::None;
        if (spec.GraphicsAPI == RendererAPI::API::None)
            throw std::runtime_error(RendererPolicy::BackendFailure(spec.RequestedBackend, availability));
        spec.Rendering = RendererPolicy::Settings(requests);
        spec.Rendering.LimitPresentationTo30FPS = limitTo30FPS;
        spec.WindowVSync = limitTo30FPS || project->GetRendererRequests().VSync;
        return CreateScope<Nutella>(spec, project,inspect,pathTrace,daylight);
    }
}
