// Modified in this fork from TheCherno/Hazel 1feb705.
#include <Hazel.h>
#include <Hazel/Core/EntryPoint.h>

#include "Authoring/ConsoleModel.h"
#include "Authoring/RendererLaunch.h"
#include "EditorLayer.h"

namespace Hazel {

    class EarlyConsole {
      protected:
        Scope<ConsoleSession> m_Console;
        explicit EarlyConsole(Scope<ConsoleSession> console) : m_Console(std::move(console)) {}
    };

    class Hazelnut : private EarlyConsole, public Application {
      public:
        Hazelnut(const ApplicationSpecification &spec, Scope<ConsoleSession> console)
            : EarlyConsole(std::move(console)), Application(spec) {
            PushLayer(CreateScope<EditorLayer>(m_Console->Model));
        }
    };

    Scope<Application> CreateApplication(ApplicationCommandLineArgs args) {
        auto console =
            CreateScope<ConsoleSession>(); // Captures CPU prelaunch and renderer startup alike.
        ApplicationSpecification spec;
        spec.Name = "Hazelnut";
        spec.WindowTitle = spec.Name;
        spec.ShowSplash = true;
        spec.CommandLineArgs = args;

        spec.Resources = Resources::Defaults(spec.Name, spec.Resources);
        Resources::Configure(spec.Resources);
        std::vector<std::string> arguments;
        for (int i = 0; i < args.Count; ++i)
            arguments.emplace_back(args[i]);
        const auto rendering = EditorRendererLaunch::Read(arguments);
        const auto& backend = rendering.BackendOverride;
        spec.ProjectBackend = rendering.Backend;
        spec.RequestedBackend = backend.value_or(rendering.Backend);
        spec.BackendCLIOverride = backend.has_value();
        const auto availability = RendererAPI::GetBackendAvailability();
        const auto projectBackend = rendering.LegacyPreview ? RendererBackend::Automatic : rendering.Backend;
        const auto selected = RendererPolicy::SelectBackend(projectBackend, backend, availability);
        spec.GraphicsAPI = selected == RendererBackend::Metal ? RendererAPI::API::Metal : RendererAPI::API::None;
        if (spec.GraphicsAPI == RendererAPI::API::None)
            throw std::runtime_error(RendererPolicy::BackendFailure(backend.value_or(projectBackend), availability));
        spec.Rendering = rendering.Settings;
        spec.WindowVSync = rendering.VSync;
        HZ_CORE_INFO("Editor renderer launch policy: {}",
                     rendering.Project.empty() ? "engine defaults"
                                               : rendering.Project.generic_u8string());
        return CreateScope<Hazelnut>(spec, std::move(console));
    }

} // namespace Hazel
