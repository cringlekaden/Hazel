#include "RendererLaunch.h"
#include "EditorPreferences.h"
#include "EditorState.h"
#include "Hazel/Project/Project.h"
#include <stdexcept>
namespace Hazel {
    EditorRendererLaunch EditorRendererLaunch::Read(const std::vector<std::string> &arguments) {
        EditorRendererLaunch result;
        std::string diagnostic;
        const auto preferences = EditorPreferences::Load(diagnostic);
        result.Settings = RendererPolicy::Settings({});
        result.VSync = preferences.VSync;
        const auto launch = EditorLaunch::Parse(arguments);
        if (!launch.Error.empty())
            throw std::invalid_argument(launch.Error);
        result.BackendOverride = launch.BackendOverride;
        const EditorState state(false, "prelaunch-read-only");
        auto path = launch.ProjectToOpen(preferences.RestoreSession, state.Session.LastProject);
        if (path.empty() && !launch.Explicit && launch.Restore &&
            state.Session.LastProject.empty()) {
            path = EditorLaunch::DefaultProject();
        }
        if (!path.empty()) {
            if (const auto project = Project::LoadCandidate(path)) {
                result.Project = path;
                const auto requests = project->GetRendererRequests();
                result.Backend = requests.Backend;
                result.LegacyPreview = RendererPolicy::RequiresMigration(requests);
                if (!result.LegacyPreview)
                    result.Settings = RendererPolicy::Settings(requests);
            }
        }
        return result;
    }
} // namespace Hazel
