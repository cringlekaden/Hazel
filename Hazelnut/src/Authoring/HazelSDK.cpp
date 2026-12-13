#include "HazelSDK.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Core/BuildIdentity.h"
#include "Hazel/Core/InstallationLayout.h"
#include <fstream>
#include <stdexcept>
#include <yaml-cpp/yaml.h>
namespace Hazel
{
namespace
{
YAML::Node Metadata(const std::filesystem::path &path)
{
    if (std::filesystem::file_size(path) > 65536)
        throw std::runtime_error("Tooling metadata exceeds 64 KiB: " + path.generic_u8string());
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot read tooling metadata: " + path.generic_u8string());
    auto data = YAML::Load(input); // Existing JSON manifests are also valid YAML.
    if (!data.IsMap())
        throw std::runtime_error("Expected a tooling metadata object: " + path.generic_u8string());
    return data;
}
bool File(const std::filesystem::path &path)
{
    return std::filesystem::is_regular_file(path) && std::filesystem::file_size(path) != 0;
}
} // namespace
const char *SDKSelection::Status() const
{
    switch (State)
    {
    case SDKState::Ready: return "Ready (SDK files checked)";
    case SDKState::Missing: return "Missing";
    case SDKState::Incompatible: return "Incompatible";
    case SDKState::PreparationRequired: return "Compatible checkout; preparation required";
    default: return "Not configured";
    }
}
const char *HazelSDK::SetupInstructions()
{
    return "Select the Hazel source checkout folder containing premake5.lua and scripts/hazel.py, "
           "not bin/Hazelnut or the application Resources folder. Clone cringlekaden/Hazel with "
           "--recurse-submodules and use a revision compatible with this editor. Install the "
           "documented prerequisites and canonical dependency setup first, then run python3 scripts/hazel.py build --config Debug "
           "(or Release for a Release editor) to prepare ScriptCore, native HazelProject, PackageAudit and pinned Premake. "
           "Build Scripts and Export check the required tools when started. Source-checkout export also needs "
           "the native build prerequisites. For packaged Hazelnut, install the matching HazelAuthoringTools "
           "component beside the application. Editing, native import and prepared Play need neither.";
}
SDKSelection HazelSDK::Validate(const std::filesystem::path &root, const std::string &source, const std::string &configuration)
{
    SDKSelection result{SDKState::NotConfigured, root, source, {}};
    if (root.empty())
    {
        result.Diagnostic = "No Hazel source SDK selected or discovered.";
        return result;
    }
    try
    {
        if (!root.is_absolute())
        {
            result.State = SDKState::Incompatible;
            result.Diagnostic = "SDK override must be an absolute folder; it is never resolved against the working directory.";
            return result;
        }
        result.State = SDKState::Missing;
        if (!std::filesystem::is_directory(root))
        {
            result.Diagnostic = "SDK folder is missing or unavailable: " + root.generic_u8string();
            return result;
        }
        result.Root = std::filesystem::weakly_canonical(root);
        const auto installed = result.Root / "authoring-tools.json";
        if (std::filesystem::is_regular_file(installed))
        {
            result.State = SDKState::Incompatible;
            const auto manifest = Metadata(installed);
            const auto &identity = BuildIdentity::Current();
            const auto editor = Metadata(InstallationLayout::Current().Metadata);
            if (manifest["version"].as<int>() != 1 ||
                manifest["platform"].as<std::string>() != identity.System ||
                manifest["architecture"].as<std::string>() != identity.Architecture ||
                manifest["configuration"].as<std::string>() != identity.ToolConfiguration() ||
                manifest["editor"].as<std::string>() != editor["authoring_identity"].as<std::string>())
            {
                result.Diagnostic = "Authoring tools and Hazelnut build identities differ. Install the matching component.";
                return result;
            }
            result.Installed = true;
            if (!File(result.Root / "scripts/hazel.py") || !File(result.Root / "TOOL-SHA256SUMS"))
            {
                result.State = SDKState::PreparationRequired;
                result.Diagnostic = "Authoring tools are incomplete. Reinstall the matching component.";
                return result;
            }
            result.State = SDKState::Ready;
            result.Diagnostic = "Matched installed authoring tools; the requested command checks component integrity.";
            return result;
        }
        // These are the current canonical CLI/preflight/template inputs, not a new SDK schema.
        for (const char *file : {"premake5.lua", "scripts/hazel.py", "scripts/internal/toolchain.json",
                                 "scripts/internal/authoring.py", "scripts/internal/packaging.py",
                                 "scripts/internal/child_tools.py", "Hazel/Resources/Templates/HazelScripts.csproj", "Hazel/Resources/Templates/Entity.cs", "Hazel/Resources/Templates/contract.json"})
            if (!File(result.Root / file))
            {
                result.Diagnostic = "SDK is incomplete; missing " + (result.Root / file).generic_u8string();
                return result;
            }
        result.State = SDKState::Incompatible;
        const auto authoring=Metadata(result.Root/"Hazel/Resources/Templates/contract.json");
        for(const char* field:{"Version","Generator","ScriptCore","Template"})if(authoring[field].as<int>()!=1) {
            result.Diagnostic="SDK authoring/ScriptCore contract differs; select matching SDK tools";return result;
        }
        const auto pins = Metadata(result.Root / "scripts/internal/toolchain.json");
        if (pins["premake"].as<std::string>() != HAZEL_TOOLCHAIN_PREMAKE ||
            pins["pyyaml"].as<std::string>() != HAZEL_TOOLCHAIN_PYYAML)
        {
            result.Diagnostic = "SDK pinned Premake/PyYAML contract differs from this editor. Select a compatible checkout and rebuild its tools.";
            return result;
        }
        const auto identity = BuildIdentity::Current();
        const auto selected = configuration.empty() ? identity.ToolConfiguration() : configuration;
        if (selected != "Debug" && selected != "Release") throw std::runtime_error("Unsupported SDK tool configuration: " + selected);
        const auto targets = pins["targets"];
        if (!targets || !targets.IsMap()) {
            result.Diagnostic = "SDK lacks the shared target identity contract; select a matching source revision and regenerate/build its tools.";
            return result;
        }
        const auto target = targets[identity.System];
        if (!target || !target.IsMap() || !target["architecture"].IsScalar() || !target["executable_suffix"].IsScalar() || target["architecture"].as<std::string>() != identity.Architecture ||
            target["executable_suffix"].as<std::string>() != identity.ExecutableSuffix) {
            result.Diagnostic = "SDK target identity differs from this editor: " + identity.System + "-" + identity.Architecture;
            return result;
        }
        result.State = SDKState::PreparationRequired;
        const auto products = identity.Products(result.Root, selected);
        const auto core = products / "Hazel-ScriptCore/Hazel-ScriptCore.dll";
        const auto generator = identity.NativeTool(result.Root, selected, "HazelProject");
        const auto audit = products / "PackageAudit/PackageAudit.dll";
        for (const auto &file : {identity.Premake(result.Root), core,generator,audit})
            if (!File(file))
            {
                result.Diagnostic = "Compatible SDK needs " + selected + " preparation; missing " + file.generic_u8string() +
                    ". Run scripts/hazel.py build --config " + selected + ".";
                return result;
            }
        result.State = SDKState::Ready;
        result.Diagnostic = "Compatible " + identity.OutputName(selected) + " SDK products found. Check script readiness validates the compiler/profile and managed/native contracts.";
        if (!identity.ExportSupported) result.Diagnostic += " Export/package support is not yet implemented for this target; script compilation is available.";
    }
    catch (const std::exception &error)
    {
        result.Diagnostic = error.what();
    }
    return result;
}
SDKSelection HazelSDK::Discover(const std::filesystem::path &configured)
{
    if (!configured.empty()) return Validate(configured);
    try
    {
        return Discover({}, FileSystem::GetExecutablePath());
    }
    catch (const std::exception &error)
    {
        return {SDKState::NotConfigured, {}, "Application location", error.what()};
    }
}
SDKSelection HazelSDK::Discover(const std::filesystem::path &configured,
                                const std::filesystem::path &executable)
{
    if (!configured.empty())
        return Validate(configured); // Invalid explicit choices never silently fall back.
    try
    {
        if (!executable.is_absolute())
            return {SDKState::Incompatible, {}, "Application location", "Application location must be absolute."};
        const auto app = std::filesystem::weakly_canonical(executable).parent_path();
        const auto layout = InstallationLayout::FromExecutable(std::filesystem::weakly_canonical(executable));
        const auto &metadata = layout.Metadata;
        if (std::filesystem::is_regular_file(metadata))
        {
            const auto data = Metadata(metadata);
            if (data["authoring_identity"])
            {
                const auto parent = layout.Bundled ? app.parent_path().parent_path().parent_path() : app;
                return Validate(parent / "HazelAuthoringTools", "Editor installation");
            }
            if (data["hazel_sdk"])
            {
                // Optional explicit package/application locator; current runtime packages omit it.
                auto root = std::filesystem::u8path(data["hazel_sdk"].as<std::string>());
                if (root.empty())
                    throw std::runtime_error("Application hazel_sdk locator is empty");
                if (!root.is_absolute()) root = metadata.parent_path() / root;
                return Validate(root, "Application build.json locator");
            }
            // A runtime package is not a development checkout, even if placed under bin/.
            return {SDKState::NotConfigured, {}, "Runtime application package",
                    "This package does not advertise a source SDK. Content editing, saving and prepared-project Play remain available."};
        }
        const auto configuration = app.parent_path().filename().u8string();
        const auto identity = BuildIdentity::Current();
        const bool development = configuration == identity.OutputName("Debug") ||
                                 configuration == identity.OutputName("Release") ||
                                 configuration == identity.OutputName("Dist");
        if (development && app.parent_path().parent_path().filename() == "bin" &&
            (app.filename() == "Hazelnut" || app.filename() == "MigrationEditorSmoke"))
            return Validate(app.parent_path().parent_path().parent_path(), "Development executable layout");
        return {SDKState::NotConfigured, {}, "Automatic discovery",
                "No SDK locator or supported development executable layout. Select a prepared Hazel source checkout."};
    }
    catch (const std::exception &error)
    {
        return {SDKState::Incompatible, {}, "Application build.json locator", error.what()};
    }
}
} // namespace Hazel
