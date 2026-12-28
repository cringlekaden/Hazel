#pragma once
#include "Hazel/Core/Base.h"
#include "Hazel/Audio/AudioPlayback.h"
#include "Hazel/Core/Timestep.h"
#include "Hazel/Events/Event.h"
#include "Hazel/Project/RuntimeStorage.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "Hazel/Renderer/Cameras/NavigationCamera.h"
#include "Hazel/UI/UIActions.h"
#include <bitset>
#include <filesystem>
#include <functional>
#include <glm/glm.hpp>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tuple>

namespace Hazel {
    class Scene;
    class Project;
    class ScriptInitializationError;

    // Main-thread owner of one Play/player lifetime. Scene Refs may be retained by
    // panels; entity observations must be cleared whenever GetScene changes.
    // ScriptEngine borrows this session between Start and Stop, including OnCreate.
    class RuntimeSession {
    public:
        RuntimeSession();
        ~RuntimeSession();
        RuntimeSession(const RuntimeSession&) = delete;
        RuntimeSession& operator=(const RuntimeSession&) = delete;
        static void Validate(const Ref<Scene>& scene, bool validateScripts = true, bool requireRendering = true);
        // CPU authored requirements shared by runtime readiness and package audit.
        static std::set<std::string> RequiredScriptClasses(const Ref<Scene>& scene);
        // Interactive hosts only. Finish polling cancellation before passing
        // the result to Start. Validation and headless callers stay device-free.
        // refreshAssets runs once on the caller, including for silent scenes.
        static Scope<AudioPlayback> PrepareAudio(const Ref<Scene>& scene,
                                                 const std::function<void()>& refreshAssets = {});
        void Start(const Ref<Project>& project, const Ref<Scene>& authoredScene,
                   Scope<AudioPlayback> audio = {});
        // Player entry only. Poll loading progress without exposing an
        // unchecked scene to the host. False means startup was cancelled.
        bool StartPlayer(const Ref<Project>& project,
                         const std::function<bool(const std::string&)>& progress,
                         const std::function<void()>& configureHost);
        void Stop();
        // Hosts opt in before Start. Editor default remains isolated memory-only.
        void SetPersistentStorage(bool enabled) { CheckThread(); if(m_Scene)throw std::logic_error("Configure storage before Start");m_PersistentStorage=enabled; }
        RuntimeStorage& Storage() { CheckThread();if(!m_Scene)throw std::logic_error("Storage needs an active session");return m_Storage; }
        void SetPathView(const Ref<PathView>& paths) { CheckThread(); m_View.Paths=paths; }
        void SetRenderTarget(const Ref<Framebuffer> &target)
        {
            m_Display = target;
        }
        // Explicit host opt-in; overrides only the submitted view, never authored cameras.
        void SetCameraInspection(bool enabled);
        bool IsCameraInspectionEnabled() const {return bool(m_Inspection);}
        NavigationCamera* GetInspectionCamera(){return m_Inspection?&*m_Inspection:nullptr;}
        void ResetCameraInspection();
        void ResetCameraHistory() { CheckThread(); m_View.Reset(); }
        void CancelCameraInspectionGesture();
        void UpdateCameraInspection(Timestep timestep,bool focused,bool overImage);
        bool CameraInspectionGestureActive()const{return m_InspectionGesture!=InspectionGesture::Idle;}
        void Update(Timestep timestep);
        bool RequestSceneLoad(const std::filesystem::path& assetReference);
        const Ref<Scene>& GetScene() const { return m_Scene; }
        const Ref<Project>& GetProject() const { return m_Project; }
        uint64_t GetIdentity() const { return m_Identity; }
        // Also set by watcher-driven recreation outside Update. Cleared by a new Start.
        bool HasScriptFault() const { return m_ScriptFault; }
        const std::string& GetError() const { return m_Error; }
        void Resize(uint32_t width, uint32_t height);
        void ResizeFramebuffer(uint32_t width, uint32_t height);
        // Host supplies viewport-local coordinates, top-left origin. Inactive
        // viewports suppress input; the engine has no editor/ImGui dependency.
        void SetInput(glm::vec2 mousePosition, bool enabled);
        bool CaptureGameplayPointer(bool capture);
        bool GameplayPointerCaptured() const { return m_GameplayPointer; }
        void SetGameplayInputEnabled(bool enabled) {CheckThread();m_GameplayEnabled=enabled;}
        bool IsInputEnabled() const { return m_InputEnabled; }
        bool IsGameplayInputEnabled() const;
        bool IsGameplayMouseEnabled() const;
        bool WasGameplayKeyPressed(KeyCode key) const;
        void SubmitUIEvent(Event& event,glm::vec2 viewportMouse,bool enabled);

        const GameUI::UIBindings& GetUIBindings() const {return m_UIAdapter.Bindings();}
        GameUI::UIAction LastUIAction() const {return m_UIAdapter.LastAction();}
        bool IsUIGamepadArmed() const {return m_UIAdapter.GamepadReady();}
        GameUI::InputDevice GetUIDevice() const {return m_UIAdapter.Device();}
        uint64_t DroppedUIEdges() const {return m_UIAdapter.Dropped();}
        const std::string& UIBindingWarning() const {return m_UIBindingWarning;}
        void ApplyUIBindings(const GameUI::UIBindings& bindings); // Per-user full override; disk only for persistent sessions.
        void ResetUIBindings();
        void CancelUIGestures();
        float GetAudioVolume() const {CheckThread();return m_AudioVolume;}
        void SetAudioVolume(float volume);
        void RequestExit();
        bool ConsumeExitRequest(); // Host: Stop Play in editor; close player window.
        // Same production adapter/router boundary, with caller-supplied samples for deterministic hosts/tests.
        void RouteUIInput(const GameUI::DeviceSample& sample,float seconds,bool enabled);
        bool GetMouseWorldPosition(glm::vec2& position) const;
    private:
        friend class ScriptEngine;
        friend class Scene;
        static void ValidateSpawn(const Ref<Scene>& fragment, Scene& destination);
        enum class SceneInput { Authored, FreshDocument };
        static void ValidateScene(const Ref<Scene>& scene, bool validateScripts, bool requireRendering, SceneInput input);
        static void ValidateEntities(const Ref<Scene>& scene, SceneInput input, bool scripts, bool physics);
        void FailInitialization(const ScriptInitializationError& error);
        void CheckThread() const;
        void CheckStart(const Ref<Project>& project) const;
        void Activate(const Ref<Project>& project, const Ref<Scene>& authoredScene, Scope<AudioPlayback> audio);
        void CommitPendingTransition();
        void ClearGameplayKeyPresses();
        SceneRenderView m_View;
        std::optional<NavigationCamera> m_Inspection;
        NavigationCamera m_InspectionSeed;
        glm::vec2 m_InspectionPointer{};
        enum class InspectionGesture { Idle,Orbit,Pan,Dolly,Fly };
        InspectionGesture m_InspectionGesture=InspectionGesture::Idle;
        int m_InspectionButton=0;
        bool m_InspectionLatch=false,m_InspectionSeedPointer=true;
        Ref<Framebuffer> m_Display;
        Ref<Project> m_Project;
        Ref<Scene> m_Scene;
        std::optional<std::filesystem::path> m_Pending;
        std::thread::id m_Thread;
        uint64_t m_Identity = 0;
        uint32_t m_Width = 0, m_Height = 0;
        glm::vec2 m_FramebufferSize{};
        bool m_FramebufferExplicit = false;
        glm::vec2 m_Mouse = {};
        GameUI::UIInputAdapter m_UIAdapter;
        std::string m_UIBindingWarning;
        uint64_t m_UIEdgeScene=0;
        bool m_GameplayPointer=false;
        bool m_GameplayEnabled=false,m_UINeutralLatch=false;
        bool m_PreviousGameplayInput = false;
        std::bitset<std::tuple_size_v<decltype(GameUI::DeviceSample::Keys)>> m_NextKeyPresses, m_FrameKeyPresses;
        bool m_InputEnabled = false, m_Stopping = false, m_Updating = false;
        std::string m_Error;
        bool m_ScriptFault = false;
        RuntimeStorage m_Storage;
        bool m_PersistentStorage=false;
        float m_AudioVolume=1;
        bool m_ExitRequested=false;
    };
}
