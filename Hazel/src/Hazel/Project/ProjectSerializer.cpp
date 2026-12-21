// Actual upstream project serializer; native UTF-8 I/O and transactional errors.
#include "hzpch.h"
#include "RendererRequestsSerializer.h"
#include "ProjectSerializer.h"
#include "Hazel/Assets/AssetData.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Core/DocumentSchema.h"
#include "Hazel/Core/FileDocument.h"

#include <fstream>
#include <stdexcept>
#include <yaml-cpp/yaml.h>

namespace Hazel {

	ProjectSerializer::ProjectSerializer(Ref<Project> project)
		: m_Project(project)
	{
	}

	std::string ProjectSerializer::SerializeText() const
	{
		if (!m_Project) throw std::runtime_error("No project to serialize");
		const auto& config = m_Project->GetConfig();

		YAML::Emitter out;
		{
			out << YAML::BeginMap; // Root
			out << YAML::Key << "Project" << YAML::Value;
			{
				out << YAML::BeginMap;// Project
				out << YAML::Key << "Version" << YAML::Value << 1;
                out << YAML::Key << "NewSceneDefaults" << YAML::Value << SceneDefaults::Encode(config.SceneDefaults);
                if (!config.CollisionLayers.empty())
                {
                    if (!ProjectConfig::ValidCollisionLayers(config.CollisionLayers)) throw std::runtime_error("Invalid project collision layers");
                    out << YAML::Key << "CollisionLayers" << YAML::Value << config.CollisionLayers;
                }
                if(config.Rendering)RendererRequestsSerializer::Write(out,*config.Rendering);
                if(config.UIBindings)out<<YAML::Key<<"UIBindings"<<YAML::Value<<YAML::Load(GameUI::SerializeBindings(*config.UIBindings));
                out << YAML::Key << "ScriptProject" << YAML::Value << config.ScriptProject;
                if(!config.SaveNamespace.empty())out<<YAML::Key<<"SaveNamespace"<<YAML::Value<<config.SaveNamespace;
                if(config.AuthoringVersion)out<<YAML::Key<<"AuthoringVersion"<<YAML::Value<<config.AuthoringVersion;
                out << YAML::Key << "Name" << YAML::Value << config.Name;
                const auto& app = config.Application;
                if (!app.DisplayName.empty() || !app.Icon.empty() || app.Splash != SplashMode::Hazel)
                {
                    out << YAML::Key << "Application" << YAML::Value << YAML::BeginMap;
                    if (!app.DisplayName.empty())
                        out << YAML::Key << "DisplayName" << YAML::Value << YAML::DoubleQuoted << app.DisplayName;
                    if (!app.Icon.empty())
                        out << YAML::Key << "Icon" << YAML::Value << YAML::DoubleQuoted << app.Icon.generic_u8string();
                    out << YAML::Key << "Splash" << YAML::Value <<
                        (app.Splash == SplashMode::Custom ? "Custom" : app.Splash == SplashMode::Disabled ? "Disabled" : "Hazel");
                    if (app.Splash == SplashMode::Custom)
                        out << YAML::Key << "SplashImage" << YAML::Value << YAML::DoubleQuoted << app.SplashImage.generic_u8string();
                    out << YAML::EndMap;
                }
                if (!config.CameraTour.empty())
                    out << YAML::Key << "CameraTour" << YAML::Value << config.CameraTour.generic_u8string();
				out << YAML::Key << "StartScene" << YAML::Value << config.StartScene.generic_u8string();
				out << YAML::Key << "AssetDirectory" << YAML::Value << config.AssetDirectory.generic_u8string();
				out << YAML::Key << "ScriptModulePath" << YAML::Value << config.ScriptModulePath.generic_u8string();
				out << YAML::EndMap; // Project
			}
			out << YAML::EndMap; // Root
		}

        if (!out.good()) throw std::runtime_error(out.GetLastError());
        FileDocument::Admit(out.size());
        return out.c_str();
    }
    bool ProjectSerializer::Serialize(const std::filesystem::path& filepath)
    {
		try { auto text=SerializeText(); FileSystem::WriteFileAtomically(filepath, [&](std::ostream& stream) { stream << text; }); }
		catch (const std::runtime_error& error) { HZ_CORE_ERROR("Project save '{}': {}", filepath.generic_u8string(), error.what()); return false; }
		return true;
	}

	bool ProjectSerializer::Deserialize(const std::filesystem::path& filepath)
	{
        m_Report={};
		if (!m_Project) return false;
		try
		{
			auto data = YAML::Load(FileDocument::Read(filepath));
            m_Report.Migration=DocumentSchema::Project(data);
			auto projectNode = data["Project"];
            if (!projectNode["Version"]) m_Report.Problems.push_back({0,"Encoding","Save adds Project Version: 1; original bytes are preserved first",{},true});
            if (!projectNode["ScriptProject"]) m_Report.Problems.push_back({0,"Script project","Known legacy default: project Name; Save writes ScriptProject explicitly",{},true});
			if (!projectNode) return false;
			if(projectNode["Version"] && projectNode["Version"].as<int>()!=1) return false;
            // Commit only a complete parse; preserve the active config on failure.
			ProjectConfig config;
            if (projectNode["CollisionLayers"]) config.CollisionLayers = projectNode["CollisionLayers"].as<std::vector<std::string>>();
            if(projectNode["NewSceneDefaults"])config.SceneDefaults=SceneDefaults::Read(projectNode["NewSceneDefaults"]);
            if(projectNode["UIBindings"])config.UIBindings=GameUI::ParseBindings(YAML::Dump(projectNode["UIBindings"]));
            if (projectNode["Rendering"]) {
                config.Rendering = RendererRequestsSerializer::Read(projectNode["Rendering"]);
                if (RendererPolicy::RequiresMigration(*config.Rendering))
                    m_Report.Problems.push_back({0, "Runtime rendering",
                        "This project requests retired OpenGL rendering. In Project Settings, choose Migrate to Automatic, then Save.",
                        {}});
                auto rendering = projectNode["Rendering"];
                if (config.Rendering->Version == 1 &&
                    (!rendering["VSync"] || !rendering["TextureSlots"] || !rendering["ShaderLoading"]))
                    m_Report.Problems.push_back({0, "Rendering defaults",
                        "Save writes omitted Rendering Version 1 defaults explicitly.", {}, true});
            }
			config.Name = projectNode["Name"].as<std::string>();
            if(projectNode["SaveNamespace"])config.SaveNamespace=projectNode["SaveNamespace"].as<std::string>();
            if(projectNode["AuthoringVersion"])config.AuthoringVersion=projectNode["AuthoringVersion"].as<int>();
            config.ScriptProject = projectNode["ScriptProject"] ? projectNode["ScriptProject"].as<std::string>() : config.Name;
			config.StartScene = Project::NormalizeAssetPath(std::filesystem::u8path(projectNode["StartScene"].as<std::string>()));
            if (auto app = projectNode["Application"])
            {
                auto& identity = config.Application;
                if (app["DisplayName"]) identity.DisplayName = app["DisplayName"].as<std::string>();
                if (app["Icon"]) identity.Icon = Project::NormalizeAssetPath(std::filesystem::u8path(app["Icon"].as<std::string>()));
                if (app["Splash"]) {
                    const auto mode = app["Splash"].as<std::string>();
                    identity.Splash = mode == "Custom" ? SplashMode::Custom :
                                      mode == "Disabled" ? SplashMode::Disabled : SplashMode::Hazel;
                }
                if (app["SplashImage"])
                    identity.SplashImage = Project::NormalizeAssetPath(std::filesystem::u8path(app["SplashImage"].as<std::string>()));
            }
            if (auto track = projectNode["CameraTour"]) {
                config.CameraTour = std::filesystem::u8path(track.as<std::string>());
                AssetPath(config.CameraTour, ".hcam");
            }
			config.AssetDirectory = Project::NormalizeAssetPath(std::filesystem::u8path(projectNode["AssetDirectory"].as<std::string>()));
			config.ScriptModulePath = Project::NormalizeAssetPath(std::filesystem::u8path(projectNode["ScriptModulePath"].as<std::string>()));
			m_Project->GetConfig() = std::move(config);
            m_Report.State=DocumentLoadState::Ready;
			return true;
		}
		catch (const std::exception& error)
		{
            m_Report.Error=error.what();
			HZ_CORE_ERROR("Failed to load project '{}': {}", filepath.generic_u8string(), error.what());
			return false;
		}
	}

}
