#pragma once
#include "Authoring/EditorPreferences.h"
#include "Authoring/EditorState.h"
#include "Authoring/RendererLaunch.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Core/UUID.h"
#include "Hazel/Project/RendererRequestsSerializer.h"

namespace Hazel {
    static void RendererPolicyChecks() {
        BackendAvailability available;
        available.Metal = true;
        BackendAvailability unavailable;
        unavailable.MetalReason = "Test platform lacks Metal 4";
        for (const auto request : {RendererBackend::Automatic, RendererBackend::Metal}) {
            Check(RendererPolicy::SelectBackend(request, {}, available) == RendererBackend::Metal,
                  "Native renderer selection failed");
            Check(RendererPolicy::SelectBackend(request, {}, unavailable) == RendererBackend::Unavailable,
                  "Unsupported request selected a renderer");
            Check(RendererPolicy::SelectBackend(RendererBackend::OpenGL, request, available) ==
                      RendererBackend::Unavailable,
                  "Standalone selection remapped a retired project request");
        }
        Check(RendererPolicy::BackendFailure(RendererBackend::Metal, unavailable).find(unavailable.MetalReason) !=
                  std::string::npos, "Explicit native request lost its availability reason");
        Check(RendererPolicy::ParseBackendOption("--metal") == RendererBackend::Metal &&
                  RendererPolicy::ParseBackendOption("--automatic") == RendererBackend::Automatic,
              "Native CLI options did not parse");
        const auto rejects = [](auto&& action) {
            try { action(); }
            catch (const std::exception&) { return true; }
            return false;
        };
        Check(rejects([] { RendererPolicy::ParseBackendOption("--opengl"); }) &&
                  rejects([] { EditorRendererLaunch::Read({"Hazelnut", "--opengl"}); }) &&
                  rejects([] { EditorRendererLaunch::Read({"Hazelnut", "--metal", "--automatic"}); }) &&
                  rejects([] { EditorRendererLaunch::Read({"Hazelnut", "--renderer=metal"}); }) &&
                  rejects([] { EditorRendererLaunch::Read({"Hazelnut", "--project"}); }),
              "Retired or malformed CLI requests were accepted");

        RendererCapabilities caps;
        caps.Metal = true;
        caps.MaxTextureSlots = 16;
        const auto selected = RendererPolicy::Resolve(RendererPolicy::Settings({}), caps);
        Check(selected.Requested.TextureSlots == 32 && selected.Effective.TextureSlots == 16 &&
                  !selected.TextureReason.empty(), "Batch policy lost its device limit");
        RuntimeRendererRequests small;
        small.TextureSlots = 2;
        Check(!RendererPolicy::RestartReason(small, selected, caps, RendererBackend::Automatic).empty(),
              "Different batch policy did not require restart");
        small.TextureSlots = 16;
        small.Backend = RendererBackend::Metal;
        Check(RendererPolicy::RestartReason(small, selected, caps, RendererBackend::Automatic).empty(),
              "Equivalent native policies required unnecessary recreation");
        for (auto slots : {0u, 1u, 33u, UINT32_MAX}) {
            auto bad = small;
            bad.TextureSlots = slots;
            Check(rejects([&] { RendererPolicy::Settings(bad); }), "Invalid batch request accepted");
        }
        caps.MaxTextureSlots = 1;
        Check(rejects([&] { RendererPolicy::Resolve({}, caps); }),
              "Unusable capability record produced a textured effective path");

        const auto prior = Resources::Get();
        const auto active = Project::GetActive();
        const auto root = std::filesystem::temp_directory_path() /
            std::filesystem::u8path("hazel renderer-é-" + std::to_string(uint64_t(UUID())));
        Resources::Configure({root, root, root / "data"});
        struct Cleanup {
            std::filesystem::path Root;
            ApplicationResourceSpecification Prior;
            ~Cleanup() {
                Resources::Configure(Prior);
                std::error_code e;
                std::filesystem::remove_all(Root, e);
            }
        } cleanup{root, prior};
        std::filesystem::create_directories(root / "Assets");
        auto project = CreateRef<Project>();
        auto& config = project->GetConfig();
        config.Name = "Policy Probe";
        config.ScriptProject = "PolicyProbe";
        config.AssetDirectory = "Assets";
        config.StartScene = "Start.hazel";
        config.ScriptModulePath = "Policy.dll";
        const auto path = root / "Policy.hproj";
        config.Rendering = RendererRequestsSerializer::Read(YAML::Load(
            "{Version: 1, Backend: OpenGL, ShaderLoading: GLSLCompatibility, VSync: false, TextureSlots: 2}"));
        const auto original = ProjectSerializer(project).SerializeText();
        FileSystem::WriteNewFile(path, original);
        DocumentLoadReport report;
        auto loaded = Project::LoadCandidate(path, &report);
        Check(loaded && RendererPolicy::RequiresMigration(loaded->GetRendererRequests()) &&
                  loaded->GetRendererRequests().TextureSlots == 2 && !loaded->GetRendererRequests().VSync &&
                  !report.Problems.empty() && FileDocument::Read(path) == original,
              "Version 1 read lost policy or changed source");
        Check(ProjectSerializer(loaded).SerializeText() == original,
              "Ordinary save serialization discarded the unresolved Version 1 request");
        const auto preview = EditorRendererLaunch::Read({"Hazelnut", "--project", path.generic_u8string()});
        Check(preview.Project == path && preview.LegacyPreview && preview.Backend == RendererBackend::OpenGL &&
                  preview.Settings.TextureSlots == 32 && FileDocument::Read(path) == original,
              "Editor legacy preview applied retired settings or wrote the source");
        const auto compatible = RendererRequestsSerializer::Read(YAML::Load("{Version: 1, TextureSlots: 4}"));
        const auto shaderOnly = RendererRequestsSerializer::Read(YAML::Load(
            "{Version: 1, Backend: Metal, ShaderLoading: GLSLCompatibility}"));
        Check(!RendererPolicy::RequiresMigration(compatible) && RendererPolicy::Settings(compatible).TextureSlots == 4 &&
                  RendererPolicy::RequiresMigration(shaderOnly) &&
                  rejects([&] { RendererPolicy::Settings(shaderOnly); }),
              "Version 1 compatibility policy lost native slots or ignored a retired shader path");

        auto migrated = RuntimeRendererRequests{};
        migrated.VSync = loaded->GetRendererRequests().VSync;
        loaded->GetConfig().Rendering = migrated;
        const auto text = ProjectSerializer(loaded).SerializeText();
        FileDocument descriptor;
        descriptor.Open(path, true);
        descriptor.Save(text, root / "recovery" / "rendering-v1");
        const auto converted = Project::LoadCandidate(path);
        Check(converted && converted->GetRendererRequests().Version == 2 &&
                  converted->GetRendererRequests().Backend == RendererBackend::Automatic &&
                  !converted->GetRendererRequests().VSync &&
                  FileDocument::Read(descriptor.Backup()) == original &&
                  text.find("TextureSlots") == std::string::npos && text.find("ShaderLoading") == std::string::npos,
              "Version 2 migration lost VSync, backup bytes or wrote obsolete settings");

        config.Rendering.reset();
        const auto unstamped = root / "Unstamped.hproj";
        FileSystem::WriteNewFile(unstamped, ProjectSerializer(project).SerializeText());
        const auto defaults = Project::LoadCandidate(unstamped);
        Check(defaults && !defaults->GetConfig().Rendering &&
                  defaults->GetRendererRequests().Backend == RendererBackend::Automatic,
              "Unstamped rendering did not use native Automatic");
        for (const auto* broken : {"{Version: 1, Backend: Vulkan}", "{Version: 1, TextureSlots: -1}",
                                   "{Version: 1, ShaderLoading: Vulkan}", "{Version: 2}", "{Version: 3}",
                                   "{Version: 2, Backend: OpenGL, VSync: true}",
                                   "{Version: 2, Backend: Metal, VSync: false, TextureSlots: 4}"}) {
            auto bad = YAML::Load(text);
            bad["Project"]["Rendering"] = YAML::Load(broken);
            const auto file = root / "Rejected.hproj";
            const auto bytes = YAML::Dump(bad);
            FileSystem::WriteFileAtomically(file, [&](auto& stream) { stream << bytes; });
            Check(!Project::LoadCandidate(file, &report) && !report.Error.empty() &&
                      FileDocument::Read(file) == bytes && Project::GetActive() == active,
                  "Malformed rendering settings changed source or the active project");
        }

        std::string diagnostic;
        auto prefs = EditorPreferences::Load(diagnostic);
        prefs.VSync = true;
        prefs.Save();
        EditorState state(true, "fixture");
        state.Session.LastProject = path.generic_u8string();
        state.SaveSession();
        const auto prefBytes = FileDocument::Read(EditorPreferences::Location());
        const auto sessionBytes = FileDocument::Read(Resources::Get().UserData / "session.yaml");
        const auto remembered = EditorRendererLaunch::Read({"Hazelnut"});
        const auto explicitPolicy = EditorRendererLaunch::Read({"Hazelnut", "--metal", unstamped.generic_u8string()});
        const auto missing = EditorRendererLaunch::Read({"Hazelnut", "--project", (root / "Missing.hproj").generic_u8string()});
        const auto noRestore = EditorRendererLaunch::Read({"Hazelnut", "--no-restore"});
        Check(!remembered.LegacyPreview && remembered.Project == path && remembered.VSync &&
                  explicitPolicy.Project == unstamped && explicitPolicy.BackendOverride == RendererBackend::Metal &&
                  missing.Project.empty() && noRestore.Project.empty(),
              "Editor prelaunch lost project precedence or editor VSync");
        Check(FileDocument::Read(EditorPreferences::Location()) == prefBytes &&
                  FileDocument::Read(Resources::Get().UserData / "session.yaml") == sessionBytes &&
                  FileDocument::Read(path) == text && Project::GetActive() == active,
              "Editor prelaunch changed accepted files");
        std::cout << "PASS: native renderer policy, retired rendering migration and backup, strict schema and read-only prelaunch\n";
    }
} // namespace Hazel
