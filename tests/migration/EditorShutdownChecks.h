// Included in EditorWorkflowSmoke. Each case runs one real Application to shutdown.
std::string_view ShutdownCase() const
{
    const auto* scenario = std::getenv("HAZEL_TEST_SHUTDOWN");
    Check(scenario && *scenario, "Choose a shutdown case");
    return scenario;
}

bool m_CloseRequested = false, m_StopPressed = false;
uint64_t m_OriginalScene = 0;
std::string m_InitialBytes;

void ShutdownEdit(bool gesture)
{
    auto& panel = *m_Editor.m_Authoring;
    auto scene = m_Editor.m_EditorScene;
    Check(panel.Require(EditorAction::EditScene) && panel.Require(EditorAction::EditAsset), "Authoring blocked");
    auto cube = scene->GetEntityByUUID(2);
    auto before = UIEditValues::Capture(cube), after = before;
    after.Transform->Translation.x += .25f;
    UIInspectorEditing inspector;
    PropertyUI::EditActivity activity;
    activity.Changed = true;
    activity.Committed = !gesture;
    Check(inspector.Edit(*scene, &panel.m_SceneHistory, cube.GetUUID(), "Shutdown edit",
                         before, after, activity, gesture ? 123 : 0), inspector.Error());
    if (gesture)
    {
        Application::Get().GetWindow().RequestClose();
        Check(!m_Editor.m_RetryCloseAfterStill && panel.m_SceneHistory.Active() &&
              !panel.m_Documents.Pending(), "Deferred close cancelled a new transaction");
        inspector.Finish(*scene, &panel.m_SceneHistory, false);
    }
    auto& material = *panel.m_Materials.m_Document;
    auto draft = material.Draft();
    draft.DoubleSided = !draft.DoubleSided;
    material.Edit(draft);
    Check(material.Dirty() && panel.m_SceneHistory.Dirty(panel.SceneText()), "Expected two late drafts");
}

// Application drains queued callbacks before polling Studio. This gives deterministic
// ordering even when the actual worker or writer finishes within a single frame.
void DuringShutdown()
{
    auto& panel = *m_Editor.m_Authoring;
    auto& guard = panel.m_Documents;
    const auto mode = ShutdownCase();
    Check(m_Editor.m_Studio.Busy() && m_Editor.m_RetryCloseAfterStill && !guard.Pending(), "Missed drain");
    if (mode == "project")
    {
        Check(!m_SwitchProject.empty() && m_Editor.OpenProject(m_SwitchProject), m_Editor.m_ActionError);
        Check(!m_Editor.m_RetryCloseAfterStill, "Project inherited exit request");
        return;
    }
    if (mode == "tool")
    {
        ToolRequest missing;
        missing.NativeExecutable = m_Directory / "no-such-producer"; // Rejected before subprocess launch.
        Check(panel.m_Tools.Start(missing), "Start controlled tool failure");
        panel.RequestClose();
        Check(panel.m_ExitAfterJob && !m_Editor.m_RetryCloseAfterStill, "Two quit requests armed");
        panel.m_ExitAfterJob = false; // Console Cancel Exit
        return;
    }
    ShutdownEdit(mode == "gesture");
    if (mode == "cancel")
    {
        Application::Get().GetWindow().RequestClose();
        Check(guard.Pending() && !guard.Resolve(GuardChoice::Cancel) && !guard.Pending() &&
              !m_Editor.m_RetryCloseAfterStill, "Second Cancel left obsolete close armed");
    }
}

void BeginShutdown()
{
    auto& panel = *m_Editor.m_Authoring;
    auto& guard = panel.m_Documents;
    auto& app = Application::Get();
    const auto mode = ShutdownCase();
    m_CloseRequested = true;
    m_OriginalScene = m_Editor.m_EditorScene->GetIdentity();
    m_InitialBytes = Read(m_Editor.m_EditorScenePath);
    if (mode == "save" || mode == "saved" || mode == "discard" || mode == "cancel" ||
        mode == "initial" || mode == "buttons" || mode == "ordinary")
        m_Editor.m_EditorScene->SetName("Initial draft");
    app.GetWindow().RequestClose();
    if (mode == "buttons")
    {
        Check(guard.Pending() && !m_Editor.m_Studio.Cancelling(), "Dirty close skipped choice");
        return;
    }
    if (mode == "initial" || mode == "ordinary")
    {
        Check(guard.Pending() && !guard.Resolve(GuardChoice::Cancel) && !guard.Pending() &&
              !app.IsClosing() && !m_Editor.m_Studio.Cancelling(), "Initial Cancel did not preserve session");
        app.GetWindow().RequestClose();
    }
    if (mode == "discard")
    {
        // Force the old early choice below the UI. It cannot discard any later edit.
        panel.m_ResolvingDocumentAction = true;
        const bool dispatched = guard.Resolve(GuardChoice::Discard);
        panel.m_ResolvingDocumentAction = false;
        Check(dispatched && Read(m_Editor.m_EditorScenePath) == m_InitialBytes, "Early Discard wrote scene");
    }
    else if (guard.Pending())
        Check(ResolveSaveAndContinue() && Read(m_Editor.m_EditorScenePath).find("Initial draft") != std::string::npos,
              "Initial save failed");
    if (mode == "ordinary")
    {
        Check(app.IsClosing() && !guard.Results().empty(), "Ordinary close deferred");
        app.GetWindow().RequestClose();
        // A replay would start a fresh guard and clear the completed save results.
        Check(!guard.Results().empty(), "Repeated close replayed a completed guard");
        m_Done = true;
        return;
    }
    if (mode == "unchanged")
        app.GetWindow().RequestClose(); // Coalesce repeated requests during the same drain.
    Check(m_Editor.m_RetryCloseAfterStill && m_Editor.m_Studio.Cancelling() && !app.IsClosing(), "Expected drain");
    if (mode == "unchanged" || mode == "saved" || mode == "initial")
        m_Done = true; // No further input. The background tick must finish the close.
    else if (mode != "replace")
        app.SubmitToMainThread([this] { DuringShutdown(); });
}

void ShutdownFrame()
{
    if (m_CloseRequested && ShutdownCase() == "replace" && m_Editor.m_EditorScene->GetIdentity() == m_OriginalScene)
    {
        auto& panel = *m_Editor.m_Authoring;
        panel.Guard(OperationIntent::NewScene, [this] { m_Editor.NewScene(); return true; });
        Check(panel.m_QueuedDocumentAction && !m_Editor.m_RetryCloseAfterStill, "Queued operation kept stale quit");
    }
}

void ShutdownWorkflow()
{
    auto& panel = *m_Editor.m_Authoring;
    auto& studio = m_Editor.m_Studio;
    auto& guard = panel.m_Documents;
    const auto mode = ShutdownCase();
    Check(++m_Frame < 8000, "Shutdown timeout");
    if (m_Frame < 4 || m_Done) return;
    if (m_Frame == 4)
    {
        Check(panel.m_Materials.Open("Native/Direct_v1/Surface.hmat"), "Starter material");
        if (mode == "ordinary") return BeginShutdown();
        m_Editor.m_NavigationCamera.SetNavigation(EditorNavigation::Orbit);
        studio.m_Camera = 0;
        studio.m_Width = "256";
        studio.m_Height = "144";
        studio.m_Samples = mode == "export" ? "1" : "1024";
        studio.m_Draft.Depth = 2;
        studio.Start(m_Editor);
        Check(studio.Busy(), studio.m_Error);
        return;
    }
    if (!m_CloseRequested)
    {
        if (mode == "export")
        {
            if (studio.Busy()) return;
            Check(studio.m_Result.Job && studio.m_Result.Job->HasImage(), studio.m_Error);
            studio.m_Folder = m_Directory.generic_u8string();
            studio.m_Name = "during-close";
            studio.Export();
            Check(studio.m_Result.Job->Status().Phase == StillPhase::Exporting &&
                  !RenderCommand::Backend().ViewportSuspended(), "Export did not start");
        }
        else
        {
            Check(studio.m_Render.Job != nullptr, studio.m_Error);
            if (!studio.m_Render.Job->Status().PixelSamples) return;
        }
        return BeginShutdown();
    }
    if (mode == "buttons")
    {
        auto* modal = ImGui::FindWindowByName("Unsaved changes");
        if (!modal || !modal->WasActive || studio.Cancelling()) return;
        if (studio.Busy())
        {
            if (!m_StopPressed)
                m_StopPressed = ActivateWorkflowItem(modal, modal->GetID("Stop Render Studio Job"));
            return;
        }
        Check(m_StopPressed && guard.Pending() && studio.m_Message == "Render cancelled", "Stop discarded drafts");
        m_Done = ActivateWorkflowItem(modal, modal->GetID("Discard"));
        return;
    }
    if (studio.Busy() || panel.m_Tools.Busy()) return;
    Check(!m_Editor.m_RetryCloseAfterStill && !Application::Get().IsClosing(), "Exit survived cancellation");
    if (mode == "replace" || mode == "project" || mode == "tool")
    {
        Check(!guard.Pending() && (mode == "tool" || m_Editor.m_EditorScene->GetIdentity() != m_OriginalScene),
              "Competing operation lost");
    }
    else
    {
        if (mode != "cancel" && mode != "gesture")
        {
            Check(guard.Pending() && guard.Intent() == OperationIntent::CloseEditor &&
                  guard.Affected().size() == 2, "Close missed later drafts");
            guard.Resolve(GuardChoice::Cancel);
        }
        Check(!guard.Pending() && panel.m_Materials.Dirty(), "Late draft inaccessible");
        const auto edited = panel.SceneText();
        const auto material = panel.m_Materials.m_Document->Draft();
        panel.m_ActiveDocument = EditorDocument::Scene;
        Check(panel.UndoRedo(false) && panel.UndoRedo(true) && panel.SceneText() == edited &&
              panel.m_Materials.UndoRedo(false) && panel.m_Materials.UndoRedo(true), "History lost");
        const auto path = m_Editor.m_EditorScenePath;
        panel.SaveAll();
        Check(ResolveSaveAndContinue() && m_Editor.OpenScene(path) && panel.SceneText() == edited &&
              !panel.m_SceneHistory.Dirty(panel.SceneText()) && !panel.m_Materials.Dirty() &&
              ReadMaterial(Project::GetAssetDirectory() / panel.m_Materials.Name()) == material,
              "Save and reopen lost late edits");
        std::cout << "SHUTDOWN retained both late edits, Undo/Redo, save and reopen" << std::endl;
    }
    m_Done = true;
    Application::Get().GetWindow().RequestClose();
}

void ShutdownResult()
{
    auto& studio = m_Editor.m_Studio;
    Check(m_Done && Application::Get().IsClosing() && !studio.Busy() && !m_Editor.m_RetryCloseAfterStill &&
          !m_Editor.m_Authoring->m_Documents.Pending(), "Unapproved or incomplete shutdown");
    if (ShutdownCase() == "buttons")
        Check(Read(m_Editor.m_EditorScenePath) == m_InitialBytes, "Discard wrote draft");
    if (ShutdownCase() == "export")
    {
        Check(studio.m_Message == "Export cancelled" && !std::filesystem::exists(m_Directory / "during-close"),
              "Cancelled export published");
        for (const auto& file : std::filesystem::directory_iterator(m_Directory))
            Check(file.path().filename().string().find(".hazel-still-") != 0, "Staging leaked");
    }
    std::cout << "PASS shutdown " << ShutdownCase() << " drained, no pending close" << std::endl;
}
