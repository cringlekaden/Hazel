#pragma once
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Core/WindowPlacement.h"
#include <glm/glm.hpp>
#include "Hazel/Scene/SceneDefaults.h"
#include "Hazel/Renderer/RendererPolicy.h"
#include "Hazel/Renderer/Scene/PathOptions.h"
#include <map>
#include <set>
namespace Hazel {
    struct EditorLaunch {
        std::filesystem::path Project, Scene;
        std::optional<RendererBackend> BackendOverride;
        bool Explicit = false, Restore = true, PathTrace = false, PresentationViewport = false;
        bool DaylightReview = false;
        PathOptions Paths;
        std::string Error;
        static EditorLaunch Parse(const std::vector<std::string> &args);
        static std::filesystem::path DefaultProject();
        std::filesystem::path ProjectToOpen(bool restorePreference,
                                            const std::string &remembered) const;
    };
    struct EditorSessionState {
        WindowPlacement Window;
        std::string LastProject, ConsoleSearch;
        unsigned Panels = 7, Severities = 0x3f, Sources = 0x7f;
        bool Follow = true;
    };
    struct ProjectWorkspace {
        std::string Scene, BrowserFolder = ".", BrowserSearch, Sheet, SpriteGraph, SkeletalGraph, Prefab, Material, Environment,
                           ActiveAsset, ExportFolder,
                           ExportName = "Game";
        uint64_t Entity = 0, Region = 0, Clip = 0;
        int BrowserType = 0;
        bool BrowserList = false;
        std::map<std::string,std::string> ImportFailures;
        float Thumbnail = 80, Pitch = 0, Yaw = 0, Distance = 10;
        glm::vec3 Focus{0};
        EditorNavigation Navigation=EditorNavigation::Orbit;
        glm::vec2 PlanarFocus{0};
        float PlanarSize=10;
        int Gizmo = -1, SurfaceView = 0;
        bool WorldGizmo = false;
        float FieldOfView = 30, CameraSpeed = 3;
        bool ObjectIcons = true, SelectionDetails = true;
        bool Grid=true, HasNavigation=false;
        bool SheetVisible = false, PrefabVisible = false, BuildSettingsVisible = false;
        std::map<std::string, bool> Sections;
    };
    // Machine-local DTO persistence. No active project, ImGui, asset loads or runtime state.
    class EditorState {
      public:
        EditorState(bool primary, std::string instance);
        EditorSessionState Session;
        std::string Diagnostic;
        ProjectWorkspace LoadWorkspace(const std::filesystem::path &descriptor);
        void SaveSession(bool reset = false);
        void SaveWorkspace(const std::filesystem::path &descriptor, const ProjectWorkspace &value,
                           bool reset = false);
        void Associate(const std::filesystem::path &previous, const std::filesystem::path &current);
        static std::filesystem::path WorkspaceLocation(const std::filesystem::path &descriptor);
        static std::string Encode(const EditorSessionState &value);
        static std::string Encode(const ProjectWorkspace &value);

      private:
        std::string Read(const std::filesystem::path &path);
        void Write(const std::filesystem::path &path, const std::string &text, bool reset);
        bool m_Primary;
        std::string m_Instance;
        std::map<std::filesystem::path, FileDocument> m_Files;
        std::set<std::filesystem::path> m_Invalid;
        std::map<std::filesystem::path, std::string> m_LastWritten;
    };
} // namespace Hazel
