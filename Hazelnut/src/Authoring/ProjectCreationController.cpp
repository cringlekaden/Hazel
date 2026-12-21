#include "AuthoringPanel.h"
#include "AuthoringReadiness.h"
#include "EditorLayer.h"
#include "Hazel/Core/BuildIdentity.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Core/InstallationLayout.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Project/ProjectCreation.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Utils/PlatformUtils.h"
#include "UI/PropertyUI.h"
#include <algorithm>
#include <imgui.h>

namespace Hazel
{
namespace
{
const char *SetupTitle(SetupOperation operation)
{
    return operation == SetupOperation::Export ? "Build Settings" : "Build Scripts";
}
const char *ReadinessStatus(const ToolReport *report)
{
    if (!report) return "Checked when started";
    if (report->Success || report->PrerequisitesReady) return "Tools checked";
    if (report->Outcome == ToolOutcome::Cancelled) return "Check cancelled";
    switch (report->Recovery)
    {
        case ToolRecovery::InstallTools: return "Build tools need attention";
        case ToolRecovery::InstallPython: return "Python 3.9+ is required";
        case ToolRecovery::AutomaticSDK:
        case ToolRecovery::AutomaticPython: return "Machine override needs attention";
        default: return "Checked on retry";
    }
}
void ReportDiagnostics(const ToolReport &report)
{
    if (!ImGui::TreeNode("Tool diagnostics"))
        return;
    if (!report.SDK.Root.empty())
        PropertyUI::ReadOnly("tool-folder", "Tools folder", report.SDK.Root.generic_u8string().c_str());
    if (!report.SDK.Source.empty())
        ImGui::TextWrapped("%s · %s\n%s", report.SDK.Source.c_str(), report.SDK.Status(),
                           report.SDK.Diagnostic.c_str());
    if (!report.Python.Executable.empty())
        PropertyUI::ReadOnly("python", "Interpreter", report.Python.Executable.generic_u8string().c_str());
    if (!report.Python.Source.empty())
        ImGui::TextWrapped("%s · Python %s", report.Python.Source.c_str(), report.Python.Version.c_str());
    ImGui::TextWrapped("Exit code %d", report.ExitCode);
    ImGui::TreePop();
}
}

bool AuthoringPanel::CreateProject(const std::string &name, const std::string &identifier,
                                   const std::filesystem::path &destination)
{
    if (!Require(EditorAction::CreateProject))
        return false;
    m_NewProjectError.clear();
    try
    {
        const auto result = ProjectCreation::Create({name, identifier, destination,
                                                    Resources::Resolve("Templates"), 1, m_NewStarter == 1});
        m_CreatedProject = result.Descriptor;
        Notify("Created " + result.Descriptor.generic_u8string());
        if (!m_Editor.OpenProject(result.Descriptor))
        {
            m_NewProjectError = "The project was created. Open it again to retry.";
            return false;
        }
        if (m_NewStarter == 1)
            m_Editor.m_NavigationCamera.RestoreOrbit({0, 0, 0}, glm::radians(22.f), glm::radians(-32.f), 4.5f);
        m_ShowNew = false;
        m_CreatedProject.clear();
        return true;
    }
    catch (const std::exception &error)
    {
        m_NewProjectError = error.what();
        return m_Editor.ActionFailed(m_NewProjectError);
    }
}

void AuthoringPanel::ShowSetupOperation(SetupOperation operation)
{
    m_ShowBuild |= operation == SetupOperation::BuildScripts;
    m_ShowExport |= operation == SetupOperation::Export;
    m_PinnedSetupOperation = 0;
    m_RepairInstructions = SetupOperation::None;
    ImGui::SetWindowFocus(SetupTitle(operation));
}

bool AuthoringPanel::StartSetup(SetupOperation operation, std::string packageName,
                                std::filesystem::path destination, ReviewAction review)
{
    if (!Require(EditorAction::StartTool))
        return false;
    try
    {
        m_Editor.m_ProjectFile.Check();
        const auto &identity = BuildIdentity::Current();
        ToolRequest request;
        request.Setup = operation;
        request.Label = SetupTitle(operation);
        request.Python = std::filesystem::u8path(m_Preferences.Python);
        request.SDK = std::filesystem::u8path(m_Preferences.SDK);
        request.AutomaticSDK = m_Preferences.SDK.empty();
        request.Project = m_Editor.m_ProjectPath;
        request.Generation = m_ProjectGeneration;
        request.Cache = Resources::Get().UserData / "authoring";
        if (operation == SetupOperation::Export)
        {
            if (RendererPolicy::RequiresMigration(Project::GetActive()->GetRendererRequests()))
                throw std::runtime_error("In Project Settings, choose Migrate to Automatic, then Save before exporting.");
            request.PackageName = std::move(packageName);
            request.Review = review;
            if (review != ReviewAction::None && destination.empty()) destination = request.Cache;
            request.Arguments = {"editor-export", request.Project.generic_u8string(), "--name",
                                 request.PackageName, "--output", destination.generic_u8string()};
            const auto &settings = m_BuildSettings;
            const auto &plan = settings.Review;
            if (review != ReviewAction::Refresh &&
                (!plan || settings.Stale || !plan->Blockers.empty() || plan->Ambiguous ||
                 m_Preferences.SDK != settings.SDK ||
                 m_Preferences.Python != settings.Python))
                throw std::runtime_error("Refresh the review and resolve any blockers first.");
            if (review == ReviewAction::None)
            {
                if (!plan->Saved)
                    throw std::runtime_error("Save the reviewed selection before exporting.");
                request.Label = "Export Game";
                const auto archive = request.PackageName + "-" + identity.System + "-" +
                                     identity.Architecture + "-Release" + (identity.System == "linux" ? ".tar.gz" : ".zip");
                request.Artifact = destination / archive;
                request.Arguments.insert(request.Arguments.end(), {"--plan-id", plan->ID});
            }
            else
            {
                request.Label = review == ReviewAction::Save ? "Save selection" : "Review game files";
                if (settings.Editing)
                {
                    request.Arguments.push_back("--replace-selection");
                    for (const auto &path : settings.Include) request.Arguments.push_back("--include=" + path);
                    for (const auto &path : settings.Exclude) request.Arguments.push_back("--exclude=" + path);
                }
                if (review == ReviewAction::Save)
                    request.Arguments.insert(request.Arguments.end(), {"--save-selection", plan->ID});
            }
        }
        else
        {
            if (auto warning=ScriptEngine::ReloadWarning()) throw std::runtime_error(warning);
            std::filesystem::create_directories(request.Cache);
            request.Artifact = Project::ResolveOwnedAsset(Project::GetAssetDirectory(),
                                                         Project::GetActive()->GetConfig().ScriptModulePath);
            request.StagedModule = request.Cache / ("candidate-" + std::to_string(uint64_t(UUID())) + ".dll");
            request.Arguments = {"script-build", request.Project.generic_u8string(), "--config",
                                 identity.ToolConfiguration(), "--stage-module", request.StagedModule.generic_u8string()};
            request.Completion = ToolCompletion::ReloadScripts;
        }
        if (!m_Tools.Start(std::move(request)))
            return m_Editor.ActionFailed("Could not start the tool operation. Open Console for details.");
        m_SetupAttempt = {m_Tools.Operation(), m_ProblemSequence,
                          m_Editor.m_EditorScene ? m_Editor.m_EditorScene->GetIdentity() : 0};
        m_PinnedSetupOperation = 0;
        m_RepairInstructions = SetupOperation::None;
        return true;
    }
    catch (const std::exception &error)
    {
        return m_Editor.ActionFailed(error.what());
    }
}

const ToolReport *AuthoringPanel::SetupReport(SetupOperation operation) const
{
    const ToolReport *latest = nullptr;
    for (auto it = m_SetupHistory.rbegin(); it != m_SetupHistory.rend(); ++it)
    {
        if (it->Request.Generation != m_ProjectGeneration || it->Request.Setup != operation)
            continue;
        if (it->Operation == m_PinnedSetupOperation) return &*it;
        if (!latest) latest = &*it;
    }
    return latest;
}

void AuthoringPanel::RecoverSetup(uint64_t id)
{
    const auto found = std::find_if(m_SetupHistory.begin(), m_SetupHistory.end(), [&](const ToolReport &report)
    {
        return report.Operation == id && report.Request.Generation == m_ProjectGeneration;
    });
    if (found == m_SetupHistory.end())
        return;
    ShowSetupOperation(found->Request.Setup);
    m_PinnedSetupOperation = id;
    // The current form remains the user's draft. The operation's inputs are shown separately.
}

bool AuthoringPanel::UseAutomatic(ToolRecovery recovery)
{
    try
    {
        auto preferences = m_Preferences;
        const bool sdk = recovery == ToolRecovery::AutomaticSDK;
        auto &overridePath = sdk ? preferences.SDK : preferences.Python;
        const auto previous = overridePath;
        overridePath.clear();
        const bool draftMatches = m_Draft.AcceptedBytes == m_Preferences.AcceptedBytes &&
                                  m_Draft.ObservedExists == m_Preferences.ObservedExists;
        preferences.Save();
        m_Preferences = std::move(preferences);
        if (draftMatches)
        {
            m_Draft.AcceptedBytes = m_Preferences.AcceptedBytes;
            m_Draft.ObservedExists = m_Preferences.ObservedExists;
        }
        auto &draft = sdk ? m_Draft.SDK : m_Draft.Python;
        if (draft == previous) draft.clear();
        return true;
    }
    catch (const std::exception &error)
    {
        return m_Editor.ActionFailed(error.what());
    }
}

bool AuthoringPanel::ToolStatus(SetupOperation operation, bool showingAttemptedInputs)
{
    const bool exporting = operation == SetupOperation::Export;
    if (m_Tools.Busy() && m_Tools.Request().Setup == operation)
    {
        const auto id = m_Tools.Operation();
        const auto stage = m_Editor.m_Console->OperationStage(id);
        ImGui::TextWrapped("%s", m_Tools.Cancelling() ? "Cancelling…" :
                           !stage.empty() ? stage.c_str() : "Starting…");
        if (m_Tools.CanCancelExport() && !m_Tools.Cancelling() &&
            ImGui::Button(m_Tools.Request().Review == ReviewAction::Refresh ? "Cancel Review" : "Cancel Export"))
            m_Tools.CancelExport();
        if (ImGui::Button("View progress in Console")) m_Console.ShowOperation(id);
        return false;
    }

    const auto *report = SetupReport(operation);
    if (!report)
        return false;
    const auto &request = report->Request;
    const bool reviewing = request.Review != ReviewAction::None;
    bool primary = false;
    if (report->Success)
    {
        if (reviewing) return false;
        ImGui::TextUnformatted(exporting ? "Game package ready" : "Scripts built and reloaded");
        if (exporting)
        {
            ImGui::TextWrapped("%s", request.Artifact.generic_u8string().c_str());
            primary = showingAttemptedInputs;
            const bool reveal = primary ? PropertyUI::PrimaryButton("Reveal Package") : ImGui::Button("Reveal Package");
            if (reveal && !FileDialogs::RevealFile(request.Artifact.generic_u8string()))
                m_Editor.ActionFailed("Can't reveal the package. Check the location shown above.");
        }
    }
    else if (report->ActivationFailed)
        ImGui::TextWrapped("Build finished, but activation failed. Check the module and assigned script classes in Console.");
    else if (report->Outcome == ToolOutcome::Cancelled)
        ImGui::TextUnformatted(!exporting ? "Build cancelled." :
                               reviewing ? "Review cancelled. Your choices are still here." :
                                           "Export cancelled. Your choices are still here.");
    else
    {
        const bool resetSDK = report->Recovery == ToolRecovery::AutomaticSDK &&
                              request.SDK == std::filesystem::u8path(m_Preferences.SDK);
        const bool resetPython = report->Recovery == ToolRecovery::AutomaticPython &&
                                 request.Python == std::filesystem::u8path(m_Preferences.Python);
        switch (report->Recovery)
        {
            case ToolRecovery::AutomaticSDK:
            case ToolRecovery::AutomaticPython:
                ImGui::TextWrapped("The custom tool selection failed.");
                if (resetSDK || resetPython)
                {
                    ImGui::BeginDisabled(m_Tools.Busy());
                    primary = true;
                    if (PropertyUI::PrimaryButton("Use Automatic")) UseAutomatic(report->Recovery);
                    ImGui::EndDisabled();
                }
                else ImGui::TextWrapped("Tool selection changed. Retry to check it.");
                break;
            case ToolRecovery::InstallTools:
            case ToolRecovery::InstallPython:
                ImGui::TextWrapped("%s", report->Recovery == ToolRecovery::InstallPython ?
                                   "Install Python 3.9 or newer, then retry. Hazelnut will find it automatically." :
                                   "The required build tools could not be validated.");
                if (report->Recovery == ToolRecovery::InstallTools && m_RepairInstructions != operation)
                {
                    primary = true;
                    if (PropertyUI::PrimaryButton("Install Build Tools"))
                        m_RepairInstructions = operation;
                }
                if (report->Recovery == ToolRecovery::InstallTools && m_RepairInstructions == operation)
                {
                    const auto &layout = InstallationLayout::Current();
                    const bool installed = report->SDK.Installed || report->SDK.Source == "Editor installation";
                    if (installed)
                    {
                        ImGui::TextWrapped("Place the matching HazelAuthoringTools folder beside %s. Return here and Retry.",
                                           layout.Bundled ? "Hazelnut.app" : "the Hazelnut executable");
                    }
                    else ImGui::TextWrapped("%s", HazelSDK::SetupInstructions());
                    const auto folder = layout.Bundled ? layout.Executables.parent_path().parent_path().parent_path()
                                                       : layout.Executables;
                    if (ImGui::Button("Open installation folder")) FileDialogs::OpenPath(folder.generic_u8string());
                }
                break;
            case ToolRecovery::ChangeDestination:
                ImGui::TextWrapped("A package or checksum already exists here. Change the name or folder and retry.");
                break;
            default:
                ImGui::TextWrapped("%s stopped: %s. See Console for the fix, then retry.",
                                   exporting ? "Export" : "Build", report->Stage.c_str());
                break;
        }
        if (exporting && !reviewing && !showingAttemptedInputs)
            ImGui::TextWrapped("Attempted package · %s", request.Artifact.generic_u8string().c_str());
    }
    if (ImGui::Button("View operation in Console")) m_Console.ShowOperation(report->Operation);
    ReportDiagnostics(*report);
    return primary;
}

void AuthoringPanel::Readiness()
{
    AuthoringReadinessInput input;
    input.Project = bool(Project::GetActive());
    input.AssemblyLoaded = ScriptEngine::IsInitialized();
    input.ClassesAvailable = true;
    if (m_Editor.m_EditorScene)
        for (auto handle : m_Editor.m_EditorScene->GetAllEntitiesWith<ScriptComponent>())
        {
            const auto &name = Entity(handle, m_Editor.m_EditorScene.get()).GetComponent<ScriptComponent>().ClassName;
            if (!name.empty())
            {
                input.AssignedScripts = true;
                input.ClassesAvailable &= ScriptEngine::EntityClassExists(name);
            }
        }
    const auto readiness = AuthoringReadiness::Evaluate(input);
    const auto &restart = RenderingRestartReason();
    PropertyUI::ReadOnly("editing-ready", "Editing / saving", readiness.EditReason.c_str());
    PropertyUI::ReadOnly("play-ready", "Prepared Play", restart.empty() ? readiness.PlayReason.c_str() : restart.c_str());
    const auto *build = SetupReport(SetupOperation::BuildScripts);
    const auto *exporting = SetupReport(SetupOperation::Export);
    const auto status = [&](SetupOperation operation, const ToolReport *report)
    {
        if (!input.Project) return "Open a project";
        if (m_Tools.Busy() && m_Tools.Request().Setup == operation) return "Checking or working";
        if (report && (report->Request.SDK != std::filesystem::u8path(m_Preferences.SDK) ||
                       report->Request.Python != std::filesystem::u8path(m_Preferences.Python)))
            return "Tool selection changed";
        return ReadinessStatus(report);
    };
    PropertyUI::ReadOnly("scripts-ready", "Script build", status(SetupOperation::BuildScripts, build));
    PropertyUI::ReadOnly("export-ready", "Standalone export", BuildIdentity::Current().ExportSupported ?
                         status(SetupOperation::Export, exporting) : "Unavailable on this target");
    if (build || exporting)
    {
        if (ImGui::CollapsingHeader("Last tool selections"))
        {
            for (const auto *report : {build, exporting})
            {
                if (!report) continue;
                ImGui::PushID(report->Request.Label.c_str());
                ImGui::TextUnformatted(report->Request.Label.c_str());
                ReportDiagnostics(*report);
                ImGui::PopID();
            }
        }
    }
}

void AuthoringPanel::Diagnostics()
{
    if (!m_ShowDiagnostics)
        return;
    ImGui::SetNextWindowSize({580, 470}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Diagnostics", &m_ShowDiagnostics))
    {
        ImGui::TextDisabled("Effective state for this editor session");
        Readiness();
        DeviceDiagnostics();
        if (ImGui::CollapsingHeader("Installation paths"))
        {
            const auto &layout = InstallationLayout::Current();
            PropertyUI::ReadOnly("executables", "Editor executables", layout.Executables.generic_u8string().c_str());
            PropertyUI::ReadOnly("resources", "Resources", layout.ResourceRoot.generic_u8string().c_str());
            PropertyUI::ReadOnly("user-data", "Editor data", Resources::Get().UserData.generic_u8string().c_str());
        }
    }
    ImGui::End();
}
} // namespace Hazel
