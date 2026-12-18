// Installed Phase 4 journey. The launcher swaps disposable tool components outside
// the read-only sandbox; this runner drives the actual Hazelnut widgets.
enum class SetupStep
{
    NewProject, Create, Inspect2D, AddComponent, FilterComponent, CommitComponent, ComponentHistory, Edit, CancelGuard, Missing, RequestIncompatible, Incompatible,
    RequestMatched, StaleOverride, Automatic, CancelExport, Cancelled, ContentArchive,
    Collision, CreateScripted, Inspect3D, Build, BuildFailure, ScriptedArchive, Done
};
SetupStep m_SetupStep = SetupStep::NewProject;
bool m_SetupWaiting = false;
uint64_t m_SetupOperation = 0;
std::filesystem::path m_SetupArchive, m_SetupModule;
std::filesystem::file_time_type m_SetupArchiveTime;
std::string m_SetupAssembly, m_SetupSource, m_SetupDraft;
std::chrono::steady_clock::time_point m_SetupDeadline{}, m_SetupReviewHold{};

void InstalledSetupWorkflow()
{
    auto &e = m_Editor;
    auto &a = *e.m_Authoring;
    const auto destination = m_Directory / "Game exports";
    if (m_SetupDeadline == std::chrono::steady_clock::time_point{})
        m_SetupDeadline = std::chrono::steady_clock::now() + std::chrono::minutes(4);
    Check(std::chrono::steady_clock::now() < m_SetupDeadline,
          "Installed setup timed out at step " + std::to_string(static_cast<int>(m_SetupStep)) +
              ": " + a.m_Report.Output + " / " + e.m_ActionError);
    const auto advance = [&](SetupStep step)
    {
        m_SetupStep = step;
        m_SetupWaiting = false;
        if (MetalEditorTest() && std::getenv("HAZEL_TEST_SETUP_MOVIE"))
            m_SetupReviewHold = std::chrono::steady_clock::now() + std::chrono::milliseconds(750);
    };
    const auto click = [&](const char *window, const char *label)
    {
        auto *owner = ImGui::FindWindowByName(window);
        return owner && owner->Active && ActivateWorkflowItem(owner, owner->GetID(label));
    };
    const auto openNew = [&](const char *name)
    {
        a.m_ShowNew = true;
        a.m_Name = a.m_Identifier = name;
        a.m_NewProjectError.clear();
        a.m_NewProjectParent = m_Directory.generic_u8string();
        ImGui::SetWindowFocus("New Project");
    };
    const auto openExport = [&](const char *name)
    {
        a.ShowSetupOperation(SetupOperation::Export);
        a.m_ExportPath = destination.generic_u8string();
        a.m_PackageName = name;
    };
    const auto operate = [&](SetupOperation operation, const char *button) -> const ToolReport *
    {
        const char *window = operation == SetupOperation::Export ? "Build Settings" : "Build Scripts";
        if (!m_SetupWaiting)
        {
            if (click(window, button))
            {
                m_SetupOperation = a.m_Report.Operation;
                m_SetupWaiting = true;
            }
            return nullptr;
        }
        const auto *report = a.SetupReport(operation);
        if (!report || report->Operation <= m_SetupOperation || a.m_Tools.Busy())
            return nullptr;
        const auto operations = e.m_Console->Operations();
        const auto logged = std::find_if(operations.begin(), operations.end(),
                                         [&](const auto &op) { return op.ID == report->Operation; });
        Check(logged != operations.end() && logged->Outcome == report->Outcome &&
              (!report->Success || logged->Artifact == report->Request.Artifact.generic_u8string()),
              "Setup and Console disagree about operation, result or artifact");
        std::cout << "Setup operation " << report->Operation << " " << report->Request.Label << " "
                  << ConsoleModel::OutcomeName(report->Outcome) << " " << report->Stage << "\n"
                  << logged->Diagnostic << std::endl;
        return report;
    };
    const auto repair = [&](const char *name)
    {
        const auto request = m_Directory / (std::string("request-") + name);
        if (!m_SetupWaiting)
        {
            FileSystem::WriteNewFile(request, "Swap the fixture component outside the editor sandbox.");
            m_SetupWaiting = true;
        }
        return std::filesystem::exists(m_Directory / (std::string("done-") + name));
    };

#ifdef HZ_PLATFORM_MACOS
    const auto movie = FileSystem::GetEnvironmentPath("HAZEL_TEST_SETUP_MOVIE");
    if (MetalEditorTest() && !movie.empty())
    {
        const auto now = std::chrono::steady_clock::now();
        FlushPoseFrame(movie);
        if (m_PendingPoseFrame)
            return;
        const bool stillPending = std::any_of(m_BrowserCaptures.begin(), m_BrowserCaptures.end(),
            [](const auto& item) { return item.second && !item.second->Completed; });
        if (!stillPending && now - m_SkeletalJourney.Previous >= std::chrono::milliseconds(200))
        {
            std::filesystem::create_directories(movie);
            m_SkeletalJourney.Previous = now;
            std::ofstream(movie / "times.tsv", m_PoseFrameCount ? std::ios::app : std::ios::trunc)
                << m_PoseFrameCount << '\t' << std::setprecision(15)
                << std::chrono::duration<double>(now.time_since_epoch()).count() << '\n';
            m_PendingPoseFrame = static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting();
            return;
        }
        if (now < m_SetupReviewHold)
            return;
    }
#endif
    switch (m_SetupStep)
    {
    case SetupStep::NewProject:
        Check(!Project::GetActive(), "Installed setup did not start with a fresh profile");
        glfwMaximizeWindow(static_cast<GLFWwindow *>(Application::Get().GetWindow().GetNativeWindow()));
        if (!a.m_ShowNew)
        {
            auto* launcher = SpriteChild(ImGui::FindWindowByName("Viewport"), "/Project launcher");
            if (launcher && SpriteCapture("project-launcher"))
                ActivateWorkflowItem(launcher, launcher->GetID("New Project..."));
            return;
        }
        openNew("Fern");
        advance(SetupStep::Create);
        return;
    case SetupStep::Create:
        if (!m_SetupWaiting)
        {
            if (!SpriteCapture("new-project")) return;
            m_SetupWaiting = click("New Project", "Create and Open");
        }
        if (Project::GetActive())
        {
            for (auto handle : e.m_EditorScene->GetAllEntitiesWith<SpriteRendererComponent>())
            {
                e.m_SceneHierarchyPanel.SetSelectedEntity(Entity(handle, e.m_EditorScene.get()));
                break;
            }
            advance(SetupStep::Inspect2D);
        }
        return;
    case SetupStep::Inspect2D:
        if (SpriteCapture("scene-2d")) advance(SetupStep::AddComponent);
        return;
    case SetupStep::AddComponent:
    {
        auto* properties = ImGui::FindWindowByName("Properties");
        auto entity = e.m_SceneHierarchyPanel.GetSelectedEntity();
        Check(properties && entity && !entity.HasComponent<PointLightComponent>(), "Missing starter selection");
        const auto scene = properties->GetID(std::to_string(e.m_EditorScene->GetIdentity()).c_str());
        const auto target = ImHashStr(std::to_string(uint64_t(entity.GetUUID())).c_str(), 0, scene);
        if (ActivateWorkflowItem(properties, ImHashStr("Add Component", 0, target)))
            advance(SetupStep::FilterComponent);
        return;
    }
    case SetupStep::FilterComponent:
    {
        auto& gui = *ImGui::GetCurrentContext();
        if (gui.OpenPopupStack.empty()) return;
        auto* popup = gui.OpenPopupStack.back().Window;
        if (!popup || gui.ActiveId != popup->GetID("##component-search")) return;
        gui.IO.AddInputCharactersUTF8("point");
        advance(SetupStep::CommitComponent);
        return;
    }
    case SetupStep::CommitComponent:
    {
        auto& gui = *ImGui::GetCurrentContext();
        if (gui.OpenPopupStack.empty()) return;
        auto* popup = gui.OpenPopupStack.back().Window;
        if (!popup || gui.InputTextState.CurLenA != 5) return;
        if (SpriteCapture("find-component") && ActivateWorkflowItem(popup, popup->GetID("Point Light")))
            advance(SetupStep::ComponentHistory);
        return;
    }
    case SetupStep::ComponentHistory:
    {
        auto& hierarchy = e.m_SceneHierarchyPanel;
        if (!hierarchy.GetSelectedEntity().HasComponent<PointLightComponent>()) return;
        const auto id = hierarchy.GetSelectedEntity().GetUUID();
        Check(a.UndoRedo(false) && !e.m_EditorScene->GetEntityByUUID(id).HasComponent<PointLightComponent>() &&
              a.UndoRedo(true) && e.m_EditorScene->GetEntityByUUID(id).HasComponent<PointLightComponent>() &&
              hierarchy.GetSelectedEntity().GetUUID() == id, "Component search edit lost history or selection");
        advance(SetupStep::Edit);
        return;
    }
    case SetupStep::Edit:
    {
        Check(e.m_ProjectPath.filename() == "Fern.hproj" && !ScriptEngine::IsInitialized(), "Unexpected content starter");
        const auto project = e.m_ProjectPath;
        auto &draft = e.m_EditorScene;
        draft->CreateEntity("Saved native edit").AddComponent<SpriteRendererComponent>();
        Check(e.SaveScene() && e.OnScenePlay(true), "Content editing or prepared Play required build tools");
        e.OnSceneStop();
        Check(!a.CreateProject("Fern", "Fern", project.parent_path()) && e.m_ProjectPath == project &&
              a.m_Name == "Fern" && a.m_NewProjectParent == m_Directory.generic_u8string(),
              "Project collision disturbed the initial project or its setup form");
        e.m_ActionError.clear();
        e.m_Console->Clear(); // Keep the deliberate collision out of the happy-path frame.
        draft->CreateEntity("Retained unsaved edit");
        m_SetupDraft = SceneSerializer(draft).CaptureAuthoredState();
        openExport("Fern");
        advance(SetupStep::Missing);
        return;
    }
    case SetupStep::CancelGuard:
        if (!m_SetupWaiting)
        {
            if (!ReviewFixtureForExport()) return;
            if (!SpriteCapture("export")) return;
            m_SetupWaiting = click("Build Settings", "Export");
        }
        else if (a.m_Documents.Pending())
        {
            auto *modal = ImGui::GetTopMostPopupModal();
            if (modal && ActivateWorkflowItem(modal, modal->GetID("Cancel")))
                advance(SetupStep::CancelExport);
        }
        return;
    case SetupStep::Missing:
        Check(SceneSerializer(e.m_EditorScene).CaptureAuthoredState() == m_SetupDraft &&
              a.m_PackageName == "Fern", "Opening review disturbed draft or inputs");
        if (!m_SetupWaiting)
            m_SetupWaiting = click("Build Settings", "Review files");
        else if (const auto *report = a.SetupReport(SetupOperation::Export))
        {
            Check(report->Recovery == ToolRecovery::InstallTools && report->SDK.State == SDKState::Missing &&
                  SceneSerializer(e.m_EditorScene).CaptureAuthoredState() == m_SetupDraft &&
                  a.m_PackageName == "Fern", "Missing tools did not retain saved-export form and scene draft");
            if (a.m_RepairInstructions == SetupOperation::None)
            {
                click("Build Settings", "Install Build Tools");
                return;
            }
            if (!SpriteCapture("install-build-tools")) return;
            advance(SetupStep::RequestIncompatible);
        }
        return;
    case SetupStep::RequestIncompatible:
        if (repair("incompatible")) advance(SetupStep::Incompatible);
        return;
    case SetupStep::Incompatible:
        if (const auto *report = operate(SetupOperation::Export, "Review files"))
        {
            Check(report->Recovery == ToolRecovery::InstallTools && report->SDK.State == SDKState::Incompatible,
                  "Wrong build identity passed tool selection");
            advance(SetupStep::RequestMatched);
        }
        return;
    case SetupStep::RequestMatched:
        if (repair("matched"))
        {
            a.m_Preferences.SDK = (m_Directory / "moved toolkit").generic_u8string();
            a.m_Preferences.Save();
            a.m_Draft = a.m_Preferences;
            a.m_Draft.ScriptEditor = (m_Directory / "unapplied preference").generic_u8string();
            advance(SetupStep::StaleOverride);
        }
        return;
    case SetupStep::StaleOverride:
        if (const auto *report = operate(SetupOperation::Export, "Review files"))
        {
            Check(report->Recovery == ToolRecovery::AutomaticSDK, "A stale explicit SDK was silently ignored");
            advance(SetupStep::Automatic);
        }
        return;
    case SetupStep::Automatic:
        if (!m_SetupWaiting)
        {
            if (!SpriteCapture("use-automatic")) return;
            m_SetupWaiting = click("Build Settings", "Use Automatic");
        }
        if (a.m_Preferences.SDK.empty())
        {
            std::string error;
            Check(EditorPreferences::Load(error).SDK.empty() && error.empty() && !a.m_Draft.ScriptEditor.empty() &&
                  a.m_Preferences.ScriptEditor.empty() && a.m_PackageName == "Fern",
                  "Automatic recovery changed other preferences or the export inputs");
            advance(SetupStep::CancelGuard);
        }
        return;
    case SetupStep::CancelExport:
        if (!m_SetupWaiting)
        {
            m_SetupOperation = a.m_Report.Operation;
            Check(SceneSerializer(e.m_EditorScene).CaptureAuthoredState() == m_SetupDraft,
                  "Export guard Cancel disturbed the saved-file draft");
            if (!a.m_Documents.Pending()) m_SetupWaiting = click("Build Settings", "Export");
        }
        else if (a.m_Documents.Pending())
        {
            auto *modal = ImGui::GetTopMostPopupModal();
            if (modal) ActivateWorkflowItem(modal, modal->GetID("Export Saved Files"));
        }
        else if (a.m_Tools.CanCancelExport())
        {
            const auto stage = e.m_Console->OperationStage(a.m_Tools.Operation());
            if (stage == "Checking the installed tools" && click("Build Settings", "Cancel Export"))
                advance(SetupStep::Cancelled);
        }
        return;
    case SetupStep::Cancelled:
        if (const auto *report = a.SetupReport(SetupOperation::Export); !a.m_Tools.Busy() && report &&
                report->Operation > m_SetupOperation)
        {
            Check(report->Outcome == ToolOutcome::Cancelled && !std::filesystem::exists(report->Request.Artifact) &&
                  a.m_PackageName == "Fern" && a.m_ExportPath == destination.generic_u8string(),
                  "Cancellation published an incomplete package or lost inputs");
            if (std::filesystem::is_directory(destination))
                Check(std::filesystem::is_empty(destination), "Cancellation left an owned export stage behind");
            if (SpriteCapture("cancelled"))
            {
                std::cout << "PASS: cancelled running export during " << report->Stage
                          << "; package and private stage absent\n";
                Check(SceneSerializer(e.m_EditorScene).CaptureAuthoredState() == m_SetupDraft && e.SaveScene(),
                      "Cancelled export disturbed the retained edit");
                advance(SetupStep::ContentArchive);
            }
        }
        return;
    case SetupStep::ContentArchive:
        if (!m_SetupWaiting && !ReviewFixtureForExport()) return;
        if (const auto *report = operate(SetupOperation::Export, "Export"))
        {
            Check(report->Success && report->SDK.Installed && std::filesystem::is_regular_file(report->Request.Artifact) &&
                  !ScriptEngine::IsInitialized(), "Offline content-only export failed");
            m_SetupArchive = report->Request.Artifact;
            m_SetupArchiveTime = std::filesystem::last_write_time(m_SetupArchive);
            if (!SpriteCapture("package-ready")) return;
            // Open the same export setup after selecting a previous attempt in Console.
            const auto previous = std::find_if(a.m_SetupHistory.begin(), a.m_SetupHistory.end(), [](const auto &item)
                                              { return item.Recovery == ToolRecovery::InstallTools; });
            Check(previous != a.m_SetupHistory.end(), "Missing earlier tool operation");
            a.RecoverSetup(previous->Operation);
            Check(a.SetupReport(SetupOperation::Export)->Operation == previous->Operation &&
                  a.m_PackageName == "Fern", "Operation history lost the selected result or draft");
            advance(SetupStep::Collision);
        }
        return;
    case SetupStep::Collision:
        if (const auto *report = operate(SetupOperation::Export, "Export"))
        {
            Check(report->Recovery == ToolRecovery::ChangeDestination &&
                  m_SetupArchiveTime == std::filesystem::last_write_time(m_SetupArchive), "Collision replaced an accepted package");
            if (!SpriteCapture("output-conflict")) return;
            a.m_ShowExport = false;
            openNew("Scripted");
            a.m_NewStarter = 1;
            advance(SetupStep::CreateScripted);
        }
        return;
    case SetupStep::CreateScripted:
        if (!m_SetupWaiting) m_SetupWaiting = click("New Project", "Create and Open");
        if (e.m_ProjectPath.filename() == "Scripted.hproj")
        {
            auto lights = e.m_EditorScene->GetAllEntitiesWith<DirectionalLightComponent>();
            Check(lights.begin() != lights.end(), "3D starter has no directional key light");
            e.m_SceneHierarchyPanel.SetSelectedEntity(Entity(*lights.begin(), e.m_EditorScene.get()));
            advance(SetupStep::Inspect3D);
        }
        return;
    case SetupStep::Inspect3D:
        if (SpriteCapture("scene-3d-light"))
        {
            a.ShowSetupOperation(SetupOperation::BuildScripts);
            advance(SetupStep::Build);
        }
        return;
    case SetupStep::Build:
        if (const auto *report = operate(SetupOperation::BuildScripts, "Build Scripts"))
        {
            Check(report->Success && ScriptEngine::EntityClassExists("Scripted.Example"),
                  "Build completed without reloading the expected managed class");
            m_SetupModule = report->Request.Artifact;
            m_SetupAssembly = Read(m_SetupModule);
            const auto source = Project::GetAssetDirectory() / "Scripts/Source/Example.cs";
            m_SetupSource = Read(source);
            auto entity = e.m_EditorScene->CreateEntityWithUUID(4242, "Game rules");
            entity.AddComponent<ScriptComponent>().ClassName = "Scripted.Example";
            const auto preferences = a.m_Preferences;
            a.m_Preferences.SDK = (m_Directory / "offline prepared Play").generic_u8string();
            a.m_Preferences.Python = a.m_Preferences.SDK;
            Check(e.SaveScene() && e.OnScenePlay(true), "Prepared scripted Play required build tools");
            e.OnSceneStop();
            a.m_Preferences = preferences;
            FileSystem::WriteFileAtomically(source, [](auto &out) { out << "deliberate malformed C#"; });
            advance(SetupStep::BuildFailure);
        }
        return;
    case SetupStep::BuildFailure:
        if (const auto *report = operate(SetupOperation::BuildScripts, "Build Scripts"))
        {
            Check(!report->Success && report->PrerequisitesReady && ScriptEngine::EntityClassExists("Scripted.Example") &&
                  Read(m_SetupModule) == m_SetupAssembly, "Failed compilation replaced the live assembly");
            FileSystem::WriteFileAtomically(Project::GetAssetDirectory() / "Scripts/Source/Example.cs",
                                           [&](auto &out) { out << m_SetupSource; });
            a.m_ShowBuild = false;
            openExport("Scripted");
            advance(SetupStep::ScriptedArchive);
        }
        return;
    case SetupStep::ScriptedArchive:
        if (!m_SetupWaiting && !ReviewFixtureForExport()) return;
        if (const auto *report = operate(SetupOperation::Export, "Export"))
        {
            Check(report->Success && std::filesystem::is_regular_file(report->Request.Artifact) &&
                  Read(m_SetupModule) == m_SetupAssembly && ScriptEngine::EntityClassExists("Scripted.Example"),
                  "Script compilation during export replaced the project's live module");
            advance(SetupStep::Done);
        }
        return;
    case SetupStep::Done:
        if (!m_SetupWaiting)
        {
            a.m_ShowExport = false;
            a.m_ShowDiagnostics = true;
            ImGui::SetWindowFocus("Diagnostics");
            m_SetupWaiting = true;
            return;
        }
        if (!SpriteCapture("diagnostics")) return;
        Check(EditorGraphicsValid(), "Installed setup encountered a graphics validation error");
        std::cout << "PASS: installed New Project, content edit and Play, missing and mismatched tools, override recovery, "
                     "guard and worker cancellation, collision, two offline exports, live build/reload and failed build preservation\n";
        m_Done = true;
        Application::Get().GetWindow().RequestClose();
        return;
    }
}
