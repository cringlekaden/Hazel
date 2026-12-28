#include "hzpch.h"
#include "RuntimeSession.h"
#include "RuntimeReadiness.h"
#include "Scene.h"
#include "SceneSerializer.h"
#include "Hazel/Core/OperationProgress.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Renderer/Scene/RenderRevision.h"
#include "Hazel/Renderer/Resources/EnvironmentResources.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include "Entity.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Core/Application.h"
#include "Hazel/Core/Input.h"
#include "Hazel/Events/KeyEvent.h"
#include "Hazel/Events/ApplicationEvent.h"
#include "Hazel/Events/MouseEvent.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Renderer/Renderer.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Scripting/ScriptInitializationError.h"
#include <glm/gtc/matrix_inverse.hpp>
#include <cmath>

namespace Hazel {
    static uint64_t s_NextSession = 0; // Main thread only.
    RuntimeSession::RuntimeSession() : m_Thread(std::this_thread::get_id()) {}
    RuntimeSession::~RuntimeSession() { Stop(); }
    void RuntimeSession::CheckThread() const {
        if (std::this_thread::get_id() != m_Thread) throw std::logic_error("RuntimeSession requires its main thread");
    }
    std::set<std::string> RuntimeSession::RequiredScriptClasses(const Ref<Scene>& scene) {
        if(!scene)throw std::runtime_error("No scene to inspect");
        std::set<std::string> result;
        for(auto handle:scene->GetAllEntitiesWith<ScriptComponent>()) {
            const auto& name=Entity(handle,scene.get()).GetComponent<ScriptComponent>().ClassName;
            if(name.empty())continue;
            if(name.size()>512 || std::any_of(name.begin(),name.end(),[](unsigned char c){return c<32 || c==127;}))
                throw std::runtime_error("Assigned script class name contains unsupported control characters or exceeds 512 bytes");
            result.insert(name);
        }
        return result;
    }
    static void ValidateScriptClasses(const Ref<Scene>& scene) {
        for (const auto& name : RuntimeSession::RequiredScriptClasses(scene)) {
            if (ScriptEngine::EntityClassExists(name)) continue;
            for (auto handle : scene->GetAllEntitiesWith<ScriptComponent>()) {
                Entity actor(handle, scene.get());
                if (actor.GetComponent<ScriptComponent>().ClassName == name)
                    throw ReadinessError(actor.GetUUID(), "ScriptComponent", actor.GetName() +
                        ": Runtime script class is unavailable: " + name +
                        ". Check the assignment or rebuild and reload the game module.");
            }
        }
    }

    void RuntimeSession::Validate(const Ref<Scene>& scene, bool validateScripts, bool requireRendering) {
        ValidateScene(scene, validateScripts, requireRendering, SceneInput::Authored);
    }

    static void ValidateWorldView(Scene& world)
    {
        const auto& view = world.Presentation();
        if (view.Daylight.Linked)
        {
            if (auto problem = world.DaylightProblem(); !problem.empty())
                throw ReadinessError(view.Daylight.Sun, "Environment", problem);
            if (!world.GetPrimaryCameraEntity())
                throw std::runtime_error("Linked daylight needs a primary world camera");
        }
        if (!view.Environment.Asset.empty() && view.Environment.Background && !world.GetPrimaryCameraEntity())
            throw std::runtime_error("Image environment background requires a primary world camera; add a camera or disable Image background in Scene Settings");
    }

    void RuntimeSession::ValidateEntities(const Ref<Scene>& scene, SceneInput input, bool scripts, bool physics)
    {
        scene->ValidateSprites();
        scene->ValidateUIImpl(true, true, input == SceneInput::FreshDocument);
        scene->ValidateHierarchy();
        if (physics) ValidatePhysicsReadiness(*scene);
        if (scripts) ValidateScriptClasses(scene);
    }

    void RuntimeSession::ValidateScene(const Ref<Scene>& scene, bool validateScripts, bool requireRendering, SceneInput input)
    {
        if (!scene) throw std::runtime_error("No scene to run");
        scene->ValidateMeshes(requireRendering);
        if (requireRendering) ValidateWorldView(*scene);
        else scene->Presentation().Validate();
        // Prefab document validation also runs during authoring and save.
        ValidateEntities(scene, input, validateScripts, requireRendering || validateScripts);
    }

    void RuntimeSession::ValidateSpawn(const Ref<Scene>& fragment, Scene& destination)
    {
        // Startup owns the environment dependency. Cameras and the linked sun
        // can retire during Play, so check their live destination identities.
        destination.Presentation().Validate();
        ValidateWorldView(destination);
        ValidateEntities(fragment, SceneInput::Authored, true, true);
        fragment->ValidateMeshBindings(&destination.Presentation(), nullptr);
    }

    // Only an explicit runtime request for the active project may lazily
    // initialize its prebuilt module. Validation and asset audits never load code.
    static void PrepareScripts(const Ref<Project>& project, const Ref<Scene>& scene) {
        if (!project || project != Project::GetActive() || ScriptEngine::IsInitialized() ||
            RuntimeSession::RequiredScriptClasses(scene).empty()) return;
        const auto module = Project::ResolveAssetPath(project->GetAssetRoot(), project->GetConfig().ScriptModulePath);
        try {
            if (!std::filesystem::is_regular_file(module))
                throw std::runtime_error("Missing game module " + module.generic_u8string() +
                    ". Build trusted sources or supply a matching .NET 10 DLL and its dependencies.");
            ScriptEngine::Init(module);
        } catch (const std::runtime_error& error) {
            for (auto handle : scene->GetAllEntitiesWith<ScriptComponent>()) {
                Entity actor(handle,scene.get());
                const auto& name=actor.GetComponent<ScriptComponent>().ClassName;
                if (!name.empty()) throw ReadinessError(actor.GetUUID(),"ScriptComponent",
                    actor.GetName() + " (" + name + "): " + error.what());
            }
            throw;
        }
    }

    Scope<AudioPlayback> RuntimeSession::PrepareAudio(const Ref<Scene>& scene,
                                                       const std::function<void()>& refreshAssets) {
        auto silent = [&]() -> Scope<AudioPlayback> {
            if (refreshAssets) refreshAssets();
            return {};
        };
        if (!scene || !scene->GetAssets()) return silent();
        bool assigned = false;
        for (auto handle : scene->GetAllEntitiesWith<AudioSourceComponent>()) {
            if (!Entity(handle, scene.get()).GetComponent<AudioSourceComponent>().Clip.empty()) {
                assigned = true;
                break;
            }
        }
        // Scripts can spawn a prefab or load a scene by name. A silent entry
        // scene alone cannot rule out a first cue in the middle of gameplay.
        if (!assigned && scene->GetAllEntitiesWith<ScriptComponent>().empty() &&
            scene->GetAllEntitiesWith<NativeScriptComponent>().empty()) return silent();

        auto prepare = [assigned, root = scene->GetAssets()->Root()]() -> Scope<AudioPlayback> {
            if (!assigned) {
                // Check names only. Never follow directory symlinks or decode
                // project assets here. A later source can still use PlayAudio.
                namespace fs = std::filesystem;
                std::error_code ec;
                fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
                for (; !ec && it != end; it.increment(ec))
                    if (it->path().extension() == ".wav" && it->is_regular_file(ec)) break;
                if (ec || it == end) return {};
            }
            return CreateScope<AudioPlayback>();
        };
#ifdef HZ_PLATFORM_MACOS
        // Core Audio can start off the UI thread. CPU joins on success and
        // cancellation. Only the main thread can install the result in a scene.
        return OperationProgress::CPU("Preparing audio", std::move(prepare), refreshAssets);
#else
        if (refreshAssets) refreshAssets();
        return prepare();
#endif
    }

    void RuntimeSession::CheckStart(const Ref<Project>& project) const {
        CheckThread();
        if (m_Updating || m_Stopping) throw std::logic_error("Cannot start a session inside its update/stop");
        if(project) {
            GameUI::Validate(project->GetUIBindings());
            RendererPolicy::Validate(project->GetRendererRequests());
            if(Application::TryGet()) {
                const auto reason=RendererPolicy::RestartReason(project->GetRendererRequests(),Renderer::GetResolution(),Renderer::GetCapabilities(),Application::Get().GetSpecification().ProjectBackend);
                if(!reason.empty())throw std::runtime_error(reason);
            }
        }
    }

    bool RuntimeSession::StartPlayer(const Ref<Project>& project,
                                     const std::function<bool(const std::string&)>& progress,
                                     const std::function<void()>& configureHost) {
        CheckThread();
        if (!project || m_Scene || m_Stopping || m_Updating)
            throw std::logic_error("Player startup requires a project and an idle session");
        if (!progress("Loading scene")) return false;
        Ref<Scene> scene;
        Scope<AudioPlayback> audio;
        // Distinguish a user cancellation from a document error. CPU work
        // joins on unwinding and the progress observer never reaches scripts.
        struct StartupCancelled {};
        try {
            OperationProgress::Scope loading([&](const auto& stage, size_t, size_t) {
                if (!progress(stage)) throw StartupCancelled{};
            });
            scene = SceneSerializer::LoadProjectScene(*project, project->GetConfig().StartScene, SceneSerializer::Admission::Runtime);
            if (!progress("Starting game")) return false;
            configureHost();
            audio = PrepareAudio(scene);
        } catch (StartupCancelled) {
            return false;
        }
        if (!progress("Starting scripts")) return false;
        CheckStart(project);
        // Validate after polling and audio startup. No dependency evidence
        // survives a request, even when the entry path has not changed.
        ValidateScene(scene, false, true, SceneInput::FreshDocument);
        PrepareScripts(project, scene);
        ValidateScriptClasses(scene);
        Activate(project, scene, std::move(audio));
        return true;
    }

    void RuntimeSession::Start(const Ref<Project>& project, const Ref<Scene>& authoredScene,
                               Scope<AudioPlayback> audio) {
        CheckStart(project);
        PrepareScripts(project, authoredScene);
        Validate(authoredScene);
        Activate(project, authoredScene, std::move(audio));
    }

    void RuntimeSession::Activate(const Ref<Project>& project, const Ref<Scene>& authoredScene,
                                  Scope<AudioPlayback> audio) {
        auto scene = Scene::Copy(authoredScene);
        // A programmatically created, asset-free scene may only have a
        // camera and a linked sun. Its publication pool is still per project.
        if (scene->Presentation().Daylight.Linked && !scene->GetAssets()) {
            if (!project) throw std::runtime_error("Linked daylight requires project assets");
            scene->SetAssets(project->GetAssets());
        }
        if (auto* current = ScriptEngine::GetRuntimeSession(); current && current != this)
            throw std::logic_error("Only one runtime session may use the script environment");
        Stop();
        auto root = FileSystem::GetEnvironmentPath("HAZEL_SAVE_ROOT");
        if (root.empty() && m_PersistentStorage) root = FileSystem::GetUserDataDirectory() / "Hazel/Games";
        m_Storage.Configure(root, project ? project->GetConfig().SaveNamespace : "", m_PersistentStorage);
        try {
            m_Project = project;
            m_Scene = std::move(scene);
            m_Scene->m_Audio = std::move(audio);
            m_Identity = ++s_NextSession;
            m_ScriptFault = false;
            m_Error.clear();
            m_UIBindingWarning.clear();
            m_UIAdapter.Configure(project ? project->GetUIBindings() : GameUI::UIBindings::Defaults());
            if (project && !project->GetConfig().SaveNamespace.empty()) {
                try {
                    const auto payload = m_Storage.ReadBindings();
                    if (!payload.empty() && payload != "default") {
                        try { m_UIAdapter.Configure(GameUI::ParseBindings(payload)); }
                        catch (...) { m_Storage.BlockBindings(); throw; }
                        HZ_CORE_INFO("Runtime UI: accepted player binding override ({})", project->GetConfig().SaveNamespace);
                    } else HZ_CORE_INFO("Runtime UI: project binding defaults ({})", project->GetConfig().SaveNamespace);
                } catch (const std::exception& error) {
                    m_UIBindingWarning = std::string("Using project controls. ") + error.what();
                    HZ_CORE_WARN("{}", m_UIBindingWarning);
                }
            }
            m_Scene->OnViewportResize(m_Width, m_Height);
            ScriptEngine::SetRuntimeSession(this);
            m_Scene->OnRuntimeStart();
        }
        catch (const ScriptInitializationError& error) { FailInitialization(error); throw; }
        catch (...) { Stop(); throw; }
    }
    void RuntimeSession::FailInitialization(const ScriptInitializationError& error) {
        if (m_ScriptFault) return;
        m_Error = error.what();
        m_ScriptFault = true;
        Stop();
    }
    void RuntimeSession::SetAudioVolume(float volume) {
        CheckThread();if(!m_Scene||m_Stopping)throw std::logic_error("Audio settings require an active session");
        m_Scene->SetAudioMasterVolume(volume);m_AudioVolume=volume;
    }
    void RuntimeSession::RequestExit() {CheckThread();if(m_Scene&&!m_Stopping)m_ExitRequested=true;}
    bool RuntimeSession::ConsumeExitRequest() {CheckThread();bool requested=m_ExitRequested;m_ExitRequested=false;return requested;}
    bool RuntimeSession::CaptureGameplayPointer(bool capture)
    {
        CheckThread();
        if (capture && (!m_Updating || !IsGameplayMouseEnabled() || !Application::TryGet() ||
                        !Input::IsFocused() || m_Stopping)) return false;
        if (capture != m_GameplayPointer && Application::TryGet()) Input::SetPointerCaptured(capture);
        m_GameplayPointer = capture;
        return true;
    }
    void RuntimeSession::Stop() {
        CaptureGameplayPointer(false);
        CancelCameraInspectionGesture();m_Inspection.reset();
        m_View.Reset();
        CheckThread();
        if (m_Stopping) return;
        if (m_Updating) throw std::logic_error("Cannot stop a scene inside its callback; request a transition instead");
        m_Stopping = true;
        ClearGameplayKeyPresses();
        m_UIAdapter.Cancel();m_UIEdgeScene=0;m_UINeutralLatch=false;
        m_ExitRequested=false;m_AudioVolume=1;
        m_Pending.reset(); m_Identity = 0; m_InputEnabled = m_PreviousGameplayInput = false;
        // Unbind before native OnDestroy, so retired callbacks cannot queue work.
        if (ScriptEngine::GetRuntimeSession() == this) ScriptEngine::SetRuntimeSession(nullptr);
        if (m_Scene) m_Scene->OnRuntimeStop();
        m_Storage.Clear();
        m_Scene.reset(); m_Project.reset(); m_Stopping = false;
    }
    bool RuntimeSession::RequestSceneLoad(const std::filesystem::path& reference) {
        CheckThread();
        if (!m_Scene || m_Stopping || !m_Project) return false;
        const auto normalized = Project::NormalizeAssetPath(reference).lexically_normal();
        const auto text = normalized.generic_u8string();
        if (normalized.empty() || normalized.has_root_path() || *normalized.begin() == ".." ||
            (text.size() > 1 && text[1] == ':') || normalized.extension() != ".hazel") {
            HZ_CORE_ERROR("Scene.LoadScene requires an asset-relative .hazel path: {}", text); return false;
        }
        if (m_Pending) {
            if (*m_Pending == normalized) return true;
            HZ_CORE_WARN("Scene transition already requested; ignoring '{}' (first request wins)", text); return false;
        }
        m_Pending = normalized;
        return true;
    }
    void RuntimeSession::CommitPendingTransition() {
        if (!m_Pending) return;
        auto reference = *m_Pending; m_Pending.reset();
        Ref<Scene> candidate;
        try {
            candidate = SceneSerializer::LoadProjectScene(*m_Project, reference, SceneSerializer::Admission::Runtime);
            ValidateScene(candidate, false, true, SceneInput::FreshDocument);
            PrepareScripts(m_Project, candidate);
            ValidateScriptClasses(candidate);
            candidate->OnViewportResize(m_Width, m_Height);
        } catch (const std::exception& error) {
            m_Error = "Scene transition '" + reference.generic_u8string() + "': " + error.what();
            HZ_CORE_ERROR("{}", m_Error); return;
        }
        // All callbacks/registry walks have returned. Retire observations before
        // starting the target, with the same domain and assembly watcher alive.
        m_Stopping = true;
        ScriptEngine::SetRuntimeSession(nullptr);
        CaptureGameplayPointer(false);
        m_View.Reset();
        auto audio = m_Scene->RetireRuntime();
        auto previous = std::move(m_Scene);
        m_Scene = std::move(candidate); m_Stopping = false;
        m_Scene->m_Audio = std::move(audio);
        ClearGameplayKeyPresses();
        CancelCameraInspectionGesture();m_Inspection.reset();
        m_Scene->SetAudioMasterVolume(m_AudioVolume);
        ScriptEngine::SetRuntimeSession(this);
        try { m_Scene->OnRuntimeStart(); m_Error.clear(); HZ_CORE_INFO("Runtime scene: {}", reference.generic_u8string()); }
        catch (const ScriptInitializationError&) { throw; }
        catch (const std::exception& error) {
            // Retire a partially started target just like Stop. Its OnDestroy
            // callbacks must not submit work into the recovered session.
            m_Stopping = true;
            ScriptEngine::SetRuntimeSession(nullptr);
            audio = m_Scene->RetireRuntime();
            m_Pending.reset();m_ExitRequested=false;
            m_Scene = std::move(previous);m_Stopping=false;
            m_Scene->m_Audio = std::move(audio);
            m_Error = "Cannot start target scene: " + std::string(error.what());
            // This is a restart of the previous scene, not rollback of scripts'
            // arbitrary side effects (including accepted storage/gain changes).
            m_Scene->SetAudioMasterVolume(m_AudioVolume);
            ScriptEngine::SetRuntimeSession(this);
            try { m_Scene->OnRuntimeStart(); }
            catch (const ScriptInitializationError&) { throw; }
            catch (...) { Stop(); throw; }
            HZ_CORE_ERROR("{}", m_Error);
        }
    }
    void RuntimeSession::Update(Timestep timestep) {
        CheckThread();
        if (!m_Scene) return;
        if (m_Updating) throw std::logic_error("Reentrant runtime update");
        try {
            CommitPendingTransition(); // One transition at most; target OnCreate waits one more frame.
            m_Updating = true;
            GameUI::DeviceSample sample;
            sample.Point = m_Mouse;
            if (Application::TryGet())
            {
                sample.Pad = Input::GetGamepad();
                for (auto binding : m_UIAdapter.Bindings().Actions)
                    for (int key : {binding.Key, binding.Alternate})
                        if (key >= 0) sample.Keys[size_t(key)] = Input::IsKeyPressed(KeyCode(key));
                for (auto key : {Key::LeftShift, Key::RightShift, Key::LeftControl, Key::RightControl,
                                 Key::LeftAlt, Key::RightAlt, Key::LeftSuper, Key::RightSuper})
                    sample.Keys[key] = Input::IsKeyPressed(key);
                const auto pointerButton = m_UIAdapter.Bindings().PointerButton;
                sample.Mouse[size_t(pointerButton)] = Input::IsMouseButtonPressed(MouseCode(pointerButton));
            }
            RouteUIInput(sample,timestep.GetSeconds(),m_InputEnabled&&!m_Inspection);
            SceneCameraView inspection;
            if(m_Inspection) {
                inspection={m_Inspection->GetViewProjection(),m_Inspection->GetPosition(),-m_Inspection->GetForwardDirection(),false};
                inspection.View=m_Inspection->GetViewMatrix();inspection.Projection=m_Inspection->GetProjection();
            }
            if (m_GameplayPointer && (!IsGameplayMouseEnabled() || !Input::IsFocused()))
                CaptureGameplayPointer(false);
            const bool gameplay = IsGameplayInputEnabled();
            if (m_PreviousGameplayInput && !gameplay) m_Scene->ClearCharacterCommands();
            m_PreviousGameplayInput = gameplay;
            m_FrameKeyPresses = gameplay ? m_NextKeyPresses : decltype(m_NextKeyPresses){};
            m_NextKeyPresses.reset();
            static const bool traceSun=DaylightTraceEnabled();
            const auto request=traceSun ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            m_Scene->OnUpdateRuntime(timestep, &m_View, m_Display, m_Inspection ? &inspection : nullptr, gameplay);
            if (traceSun && m_View.DaylightResources && m_View.DaylightRevision) {
                const auto& active=*m_View.DaylightRevision;
                std::printf("DAYLIGHT_FRAME start=%.9f request=%.9f active=%.9f cpu=%llu gpu=%llu revision=%llu haze=%.4f\n",
                    std::chrono::duration<double>(request.time_since_epoch()).count(),m_Scene->SolarTime(),active.SolarTime,
                    (unsigned long long)active.Environment->Generation,(unsigned long long)m_View.DaylightResources->Generation,
                    (unsigned long long)active.Serial,active.SolarHaze);
            }
            m_Updating = false;
        }
        catch (const ScriptInitializationError& error) {
            m_Updating = false; // The callback and lifecycle walk have unwound.
            FailInitialization(error);
        }
        catch (const ReadinessError& error) {
            m_Updating = false;
            m_Error = error.what();
            Stop();
        }
        catch (...) { m_Updating = false; throw; }
    }
    void RuntimeSession::Resize(uint32_t width, uint32_t height) {
        CheckThread(); m_Width = width; m_Height = height;
        if(m_Inspection){m_Inspection->SetViewportSize(width,height);m_InspectionSeed.SetViewportSize(width,height);}
        if (m_Scene) m_Scene->OnViewportResize(width, height);
        if(!width||!height)SetInput(m_Mouse,false);
    }
    void RuntimeSession::ResizeFramebuffer(uint32_t width,uint32_t height) {
        CheckThread();
        if (!width || !height) m_View.Suspend();
        m_FramebufferExplicit=true;m_FramebufferSize={width,height};
        if(m_Scene)m_Scene->SetUIFramebufferSize(m_FramebufferSize);
        if(!width||!height)SetInput(m_Mouse,false);
    }
    bool RuntimeSession::IsGameplayInputEnabled() const {return !m_Inspection&&m_InputEnabled&&m_GameplayEnabled&&!m_UINeutralLatch&&m_Width&&m_Height&&(!m_FramebufferExplicit||(m_FramebufferSize.x>0&&m_FramebufferSize.y>0))&&(!m_Scene||!m_Scene->IsGameplayInputBlocked());}
    bool RuntimeSession::IsGameplayMouseEnabled() const {return !m_Inspection&&m_InputEnabled&&m_GameplayEnabled&&!m_UINeutralLatch&&m_Width&&m_Height&&(!m_FramebufferExplicit||(m_FramebufferSize.x>0&&m_FramebufferSize.y>0))&&(!m_Scene||!m_Scene->IsGameplayPointerBlocked());}
    bool RuntimeSession::WasGameplayKeyPressed(KeyCode key) const
    {
        const auto index = size_t(key);
        return m_Updating && index < m_FrameKeyPresses.size() && m_FrameKeyPresses[index];
    }
    void RuntimeSession::ClearGameplayKeyPresses()
    {
        m_NextKeyPresses.reset();
        m_FrameKeyPresses.reset();
    }
    void RuntimeSession::SubmitUIEvent(Event& event,glm::vec2 mouse,bool enabled) {
        if (m_GameplayPointer && (event.GetEventType()==EventType::WindowLostFocus ||
            (event.GetEventType()==EventType::KeyPressed && static_cast<KeyPressedEvent&>(event).GetKeyCode()==Key::Escape)))
            CaptureGameplayPointer(false);
        if(m_Inspection){
            if(event.GetEventType()==EventType::WindowLostFocus||event.GetEventType()==EventType::WindowResize||
               (event.GetEventType()==EventType::MouseButtonReleased&&static_cast<MouseButtonReleasedEvent&>(event).GetMouseButton()==m_InspectionButton))CancelCameraInspectionGesture();
            if(enabled&&(CameraInspectionGestureActive()||(mouse.x>=0&&mouse.y>=0&&mouse.x<m_Width&&mouse.y<m_Height))&&event.GetEventType()==EventType::MouseScrolled)m_Inspection->Scroll(static_cast<MouseScrolledEvent&>(event).GetYOffset());
            return;
        }
        if(event.GetEventType()==EventType::WindowLostFocus || (event.GetEventType()==EventType::WindowResize&&(!static_cast<WindowResizeEvent&>(event).GetWidth()||!static_cast<WindowResizeEvent&>(event).GetHeight()))){SetInput(mouse,false);return;}
        if(!enabled||!m_Scene)return;
        if(m_UIEdgeScene!=m_Scene->GetIdentity()){m_UIAdapter.Cancel();m_UIEdgeScene=m_Scene->GetIdentity();}
        if(event.GetEventType()==EventType::MouseScrolled){auto &e=static_cast<MouseScrolledEvent&>(event);m_UIAdapter.ScrollEdge({e.GetXOffset(),e.GetYOffset()},mouse);}
        if(event.GetEventType()==EventType::MouseButtonPressed)m_UIAdapter.PointerEdge(static_cast<MouseButtonPressedEvent&>(event).GetMouseButton(),true,mouse,Input::IsKeyPressed(Key::LeftShift)||Input::IsKeyPressed(Key::RightShift));
        if(event.GetEventType()==EventType::MouseButtonReleased)m_UIAdapter.PointerEdge(static_cast<MouseButtonReleasedEvent&>(event).GetMouseButton(),false,mouse,Input::IsKeyPressed(Key::LeftShift)||Input::IsKeyPressed(Key::RightShift));
        const bool shift=Input::IsKeyPressed(Key::LeftShift)||Input::IsKeyPressed(Key::RightShift);
        const bool command=Input::IsKeyPressed(Key::LeftControl)||Input::IsKeyPressed(Key::RightControl)||Input::IsKeyPressed(Key::LeftAlt)||Input::IsKeyPressed(Key::RightAlt)||Input::IsKeyPressed(Key::LeftSuper)||Input::IsKeyPressed(Key::RightSuper);
        if(event.GetEventType()==EventType::KeyTyped){auto cp=static_cast<KeyTypedEvent&>(event).GetKeyCode();try{m_UIAdapter.TextEdge({Text::EditCommand::Insert,Text::EncodeScalar(cp)});}catch(const std::exception& e){HZ_CORE_WARN("Text input rejected: {}",e.what());}}
        if(event.GetEventType()==EventType::KeyPressed){auto& e=static_cast<KeyPressedEvent&>(event);
            const auto keyIndex = size_t(e.GetKeyCode());
            if (!e.IsRepeat() && keyIndex < m_NextKeyPresses.size() &&
                IsGameplayInputEnabled() && !m_Scene->IsUITextInputOwned())
                m_NextKeyPresses.set(keyIndex);
            if(m_Scene->IsUITextEditing()){
                const int mods=e.GetModifiers();bool sh=mods<0?shift:(mods&1)!=0;
                bool ctrl=mods<0?(Input::IsKeyPressed(Key::LeftControl)||Input::IsKeyPressed(Key::RightControl)):(mods&2)!=0;
                bool alt=mods<0?(Input::IsKeyPressed(Key::LeftAlt)||Input::IsKeyPressed(Key::RightAlt)):(mods&4)!=0;
                bool super=mods<0?(Input::IsKeyPressed(Key::LeftSuper)||Input::IsKeyPressed(Key::RightSuper)):(mods&8)!=0;
                using C=Text::EditCommand;std::optional<C> edit;auto key=e.GetKeyCode();
                if(!alt&&!super){
                    if(ctrl){switch(key){case Key::A:edit=C::All;break;case Key::C:edit=C::Copy;break;case Key::X:edit=C::Cut;break;case Key::V:edit=C::Paste;break;case Key::Z:edit=sh?C::Redo:C::Undo;break;case Key::Y:edit=C::Redo;break;default:break;}}
                    if(!edit)switch(key){case Key::Backspace:edit=C::Backspace;break;case Key::Delete:edit=C::Delete;break;case Key::Left:edit=C::Left;break;case Key::Right:edit=C::Right;break;case Key::Up:edit=C::Up;break;case Key::Down:edit=C::Down;break;case Key::Home:edit=C::Home;break;case Key::End:edit=C::End;break;case Key::Enter:case Key::KPEnter:if(!e.IsRepeat())edit=ctrl?C::Submit:C::Enter;break;case Key::Escape:if(!e.IsRepeat())edit=C::Cancel;break;case Key::Tab:if(!e.IsRepeat())edit=sh?C::Previous:C::Next;break;default:break;}
                }
                if(edit)m_UIAdapter.TextEdge({*edit,{},sh,ctrl});
            }else m_UIAdapter.KeyEdge(e.GetKeyCode(),true,e.IsRepeat(),shift,command);
        }
        if(event.GetEventType()==EventType::KeyReleased)m_UIAdapter.KeyEdge(static_cast<KeyReleasedEvent&>(event).GetKeyCode(),false,false,shift,command);
    }
    void RuntimeSession::CancelUIGestures(){CheckThread();ClearGameplayKeyPresses();if(m_Scene&&m_Scene->IsGameplayInputBlocked())m_UINeutralLatch=true;m_UIAdapter.Cancel();if(m_Scene){m_Scene->CancelUIInput();m_Scene->ClearCharacterCommands();}}
    void RuntimeSession::RouteUIInput(const GameUI::DeviceSample& sample,float seconds,bool enabled){
        CheckThread();if(!m_Scene)return;
        if(m_UIEdgeScene!=m_Scene->GetIdentity()){m_UIAdapter.Cancel();m_UIEdgeScene=m_Scene->GetIdentity();}
        bool neutral=!sample.Mouse[size_t(m_UIAdapter.Bindings().PointerButton)];
        for(auto binding:m_UIAdapter.Bindings().Actions)for(int key:{binding.Key,binding.Alternate})if(key>=0)neutral&=!sample.Keys[size_t(key)];
        for(auto key:{Key::LeftControl,Key::RightControl,Key::LeftAlt,Key::RightAlt,Key::LeftSuper,Key::RightSuper})neutral&=!sample.Keys[key];
        if(sample.Pad.Device>=0){for(bool down:sample.Pad.Buttons)neutral&=!down;for(float axis:sample.Pad.Sticks)neutral&=std::isfinite(axis)&&std::abs(axis)<=m_UIAdapter.Bindings().NeutralZone;}
        if(neutral)m_UINeutralLatch=false;
        const auto drops=m_UIAdapter.Dropped();
        auto frame=m_UIAdapter.Sample(sample,seconds,enabled&&m_Width&&m_Height&&(!m_FramebufferExplicit||(m_FramebufferSize.x>0&&m_FramebufferSize.y>0)),m_Scene->IsUISliderEditing(),m_Scene->IsUITextEditing());
        if(drops!=m_UIAdapter.Dropped()){
            static auto last=std::chrono::steady_clock::time_point{};
            const auto now=std::chrono::steady_clock::now();
            if(now-last>=std::chrono::seconds(1)){HZ_CORE_WARN("UI input edge limit (64): cancelling frame; dropped {}",m_UIAdapter.Dropped());last=now;}
        }
        if(m_FramebufferExplicit)m_Scene->SetUIFramebufferSize(m_FramebufferSize);
        m_Scene->UpdateUIInput(frame);
        if((m_Scene->IsGameplayInputBlocked()||(!frame.Enabled&&enabled))&&!neutral)m_UINeutralLatch=true;
    }
    void RuntimeSession::ApplyUIBindings(const GameUI::UIBindings& bindings){
        CheckThread();if(!m_Scene)throw std::logic_error("UI overrides require an active session");
        auto text=GameUI::SerializeBindings(bindings);
        // Write first. A failed persistent write cannot publish a false accepted override.
        if(m_Project&&!m_Project->GetConfig().SaveNamespace.empty())m_Storage.WriteBindings(text);
        else if(m_PersistentStorage)throw std::invalid_argument("Persistent UI overrides require a project SaveNamespace");
        CancelUIGestures();m_UIAdapter.Configure(bindings);m_UIBindingWarning.clear();
    }
    void RuntimeSession::ResetUIBindings(){
        CheckThread();if(!m_Scene)throw std::logic_error("UI overrides require an active session");
        if(m_Project&&!m_Project->GetConfig().SaveNamespace.empty())m_Storage.WriteBindings("default");
        else if(m_PersistentStorage)throw std::invalid_argument("Persistent UI overrides require a project SaveNamespace");
        CancelUIGestures();m_UIAdapter.Configure(m_Project?m_Project->GetUIBindings():GameUI::UIBindings::Defaults());m_UIBindingWarning.clear();
    }

    void RuntimeSession::SetInput(glm::vec2 position, bool enabled) {
        CheckThread(); m_Mouse = position;
        m_InputEnabled = enabled&&m_Width&&m_Height&&(!m_FramebufferExplicit||(m_FramebufferSize.x>0&&m_FramebufferSize.y>0));
        m_GameplayEnabled=m_InputEnabled;
        if(!m_InputEnabled){ClearGameplayKeyPresses();if(m_Scene&&m_Scene->IsGameplayInputBlocked())m_UINeutralLatch=true;m_UIAdapter.Cancel();m_UIEdgeScene=0;if(m_Scene){m_Scene->CancelUIInput();m_Scene->ClearCharacterCommands();}}
    }
    bool RuntimeSession::GetMouseWorldPosition(glm::vec2& position) const {
        if (!m_Scene || !IsGameplayMouseEnabled() || !m_Width || !m_Height || m_Mouse.x < 0 || m_Mouse.y < 0 || m_Mouse.x >= m_Width || m_Mouse.y >= m_Height) return false;
        auto camera = m_Scene->GetActiveCameraEntity();
        if (!camera) return false;
        const auto viewProjection = m_Scene->EvaluateShot(0,ViewSurface::Full({m_Width,m_Height})).ViewProjection;
        const auto inverse = glm::inverse(viewProjection);
        glm::vec4 rayNear = inverse * glm::vec4(2*m_Mouse.x/m_Width-1, 1-2*m_Mouse.y/m_Height, -1, 1);
        glm::vec4 rayFar = inverse * glm::vec4(2*m_Mouse.x/m_Width-1, 1-2*m_Mouse.y/m_Height, 1, 1);
        if (std::abs(rayNear.w)<1e-7f || std::abs(rayFar.w)<1e-7f) return false;
        rayNear /= rayNear.w; rayFar /= rayFar.w;
        const auto ray = rayFar-rayNear;
        if (std::abs(ray.z)<1e-7f) return false;
        const float distance = -rayNear.z/ray.z; // Example interaction is on world z=0.
        position = glm::vec2(rayNear+distance*ray);
        return std::isfinite(position.x) && std::isfinite(position.y) && distance >= 0 && distance <= 1;
    }
}
