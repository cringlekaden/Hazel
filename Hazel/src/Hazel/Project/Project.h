// Modified in this fork from TheCherno/Hazel 1feb705.
// Target Project API with release-safe active-project checks.
#pragma once

#include <string>
#include <filesystem>
#include <stdexcept>
#include <vector>
#include <optional>
#include "Hazel/Renderer/RendererPolicy.h"
#include "Hazel/Scene/SceneDefaults.h"
#include "Hazel/UI/UIBindings.h"

#include "Hazel/Core/Base.h"
#include "Hazel/Core/DocumentLoadReport.h"

namespace Hazel {
    class Scene;
    class ProjectAssets;

    enum class SplashMode { Hazel, Custom, Disabled };

    struct ApplicationIdentity
    {
        std::string DisplayName; // Empty follows the project name.
        std::filesystem::path Icon, SplashImage;
        SplashMode Splash = SplashMode::Hazel;
    };

	struct ProjectConfig
	{
		std::string Name = "Untitled";
        ApplicationIdentity Application;
        const std::string& DisplayName() const { return Application.DisplayName.empty() ? Name : Application.DisplayName; }
        NewSceneDefaults SceneDefaults;
        // Entry index is the persistent bit number in authored 3D category masks.
        std::vector<std::string> CollisionLayers;
        static bool ValidCollisionLayers(const std::vector<std::string>& names);
        uint32_t CollisionBit(const std::string& name) const;
        std::string ScriptProject;
        std::string SaveNamespace; // Optional stable game-owned identity, independent of project location/name.
        std::optional<RuntimeRendererRequests> Rendering;
        std::optional<GameUI::UIBindings> UIBindings;
        int AuthoringVersion=0; // Existing projects remain unstamped; no template rewrite.

		std::filesystem::path StartScene;
        std::filesystem::path CameraTour; // Optional asset-relative player camera track.

		std::filesystem::path AssetDirectory;
		std::filesystem::path ScriptModulePath;
	};

	class Project
	{
	public:
		static const std::filesystem::path& GetProjectDirectory()
		{
			if (!s_ActiveProject) throw std::logic_error("No active Hazel project");
			return s_ActiveProject->m_ProjectDirectory;
		}

		static std::filesystem::path GetAssetDirectory()
		{
			if (!s_ActiveProject) throw std::logic_error("No active Hazel project");
			return GetProjectDirectory() / s_ActiveProject->m_Config.AssetDirectory;
		}

		// TODO(Yan): move to asset manager when we have one
		static std::filesystem::path GetAssetFileSystemPath(const std::filesystem::path& path)
		{
			if (!s_ActiveProject) throw std::logic_error("No active Hazel project");
			return ResolveAssetPath(GetAssetDirectory(), path);
		}

		static std::filesystem::path NormalizeAssetPath(const std::filesystem::path& path);
		static std::filesystem::path ResolveOwnedAsset(const std::filesystem::path& root, const std::filesystem::path& reference);
		static std::filesystem::path ResolveAssetPath(const std::filesystem::path& assetRoot, const std::filesystem::path& reference);
		static std::filesystem::path MakeAssetReference(const std::filesystem::path& assetRoot, const std::filesystem::path& loadedPath);
		std::filesystem::path GetAssetRoot() const { return m_ProjectDirectory / m_Config.AssetDirectory; }

		Ref<Scene> LoadScene(const std::filesystem::path& assetReference) const;
		Ref<ProjectAssets> GetAssets() const;
        void ReleaseAssets() {m_Assets.reset();}

        ProjectConfig& GetConfig() { return m_Config; }
        GameUI::UIBindings GetUIBindings() const {return m_Config.UIBindings.value_or(GameUI::UIBindings::Defaults());}
        RuntimeRendererRequests GetRendererRequests() const { return m_Config.Rendering.value_or(RuntimeRendererRequests{}); }

		static Ref<Project> GetActive() { return s_ActiveProject; }

        // Sorted root-level descriptors only; hosts decide how to select/open them.
        static std::vector<std::filesystem::path> Discover(const std::filesystem::path& directory);
		static Ref<Project> New();
		static Ref<Project> Load(const std::filesystem::path& path);
		static Ref<Project> LoadCandidate(const std::filesystem::path& path, DocumentLoadReport* report = nullptr);
		static void SetActive(const Ref<Project>& project) { s_ActiveProject = project; }
		static bool SaveActive(const std::filesystem::path& path);
	private:
		ProjectConfig m_Config;
		std::filesystem::path m_ProjectDirectory;
		mutable Ref<ProjectAssets> m_Assets;

		inline static Ref<Project> s_ActiveProject;
	};

}
