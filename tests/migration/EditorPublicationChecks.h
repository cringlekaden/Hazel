// Exercise the production controller with harmless close counters.
bool ResolveSaveAndContinue()
{
    auto& panel = *m_Editor.m_Authoring;
    panel.m_ResolvingDocumentAction = true;
    const bool ok = panel.m_Documents.Resolve(GuardChoice::SaveAndContinue,
        [&](const auto& doc) { return panel.SaveDocument(doc); });
    panel.m_ResolvingDocumentAction = false;
    return ok;
}

void CheckSceneContinuation()
{
    auto& panel = *m_Editor.m_Authoring;
    auto scene = m_Editor.m_EditorScene;
    const auto path = m_Editor.m_EditorScenePath;
    int calls = 0;
    scene->SetName("First");
    panel.Guard(OperationIntent::CloseEditor, [&] { ++calls; return true; });
    {
        OperationProgress::Scope later([&](const std::string& step, size_t, size_t) {
            if (step == "Verifying published document") scene->SetName("After");
        });
        Check(!ResolveSaveAndContinue() && !calls && panel.m_Documents.Pending() &&
              panel.m_SceneHistory.Dirty(panel.SceneText()) && Read(path).find("First") != std::string::npos,
              "Close discarded a later edit");
    }
    Check(ResolveSaveAndContinue() && calls == 1 && !panel.m_SceneHistory.Dirty(panel.SceneText()) &&
          Read(path).find("After") != std::string::npos, "Save and Continue retry");
    std::cout << "PASS same-document edit blocked and retry continued once" << std::endl;
}

void CheckMaterialContinuation()
{
    auto& editor = m_Editor;
    auto& panel = *editor.m_Authoring;
    auto& guard = panel.m_Documents;
    auto& materials = panel.m_Materials;
    const auto path = editor.m_EditorScenePath;
    const auto material = Project::GetAssetDirectory() / "Native/Direct_v1/Surface.hmat";
    Check(materials.Open(material), materials.m_Error);
    auto dirty = [&] { return panel.m_SceneHistory.Dirty(panel.SceneText()); };
    for (bool initial : {true, false})
        for (bool inject : {false, true})
        {
            auto scene = editor.m_EditorScene;
            if (initial) scene->SetName(scene->GetName() + " A");
            auto draft = materials.m_Document->Draft();
            draft.DoubleSided = !draft.DoubleSided;
            materials.m_Document->Edit(draft);
            const auto bytes = WriteMaterialText(draft);
            Check(dirty() == initial && materials.Dirty() && Read(material) != bytes, "Invalid save fixture");
            int calls = 0, publications = 0, matched = 0;
            panel.Guard(OperationIntent::CloseEditor, [&] { ++calls; return true; });
            Check(guard.Pending() && guard.Affected().size() == (initial ? 2u : 1u), "Wrong guard list");
            bool ok = false;
            {
                OperationProgress::Scope edit([&](const std::string& step, size_t, size_t) {
                    if (step != "Verifying published document") return;
                    ++publications;
                    if (Read(material) != bytes) return;
                    Check(materials.Dirty() && !dirty() && Read(path) == editor.m_SceneFile.Original(),
                          "Missed material publication boundary");
                    ++matched;
                    if (!inject) return;
                    auto cube = scene->GetEntityByUUID(2);
                    auto before = UIEditValues::Capture(cube), after = before;
                    after.Transform->Translation.x += .25f;
                    UIInspectorEditing inspector;
                    PropertyUI::EditActivity activity;
                    activity.Changed = activity.Committed = true;
                    Check(inspector.Edit(*scene, &panel.m_SceneHistory, cube.GetUUID(), "Late transform",
                                         before, after, activity, 0), inspector.Error());
                });
                ok = ResolveSaveAndContinue();
            }
            Check(matched == 1 && publications == (initial ? 2 : 1) && !materials.Dirty() &&
                  Read(material) == bytes && dirty() == inject, "Wrong document saved or injection missed");
            std::cout << "CONTINUE initial=" << initial << " inject=" << inject << " materialAt=" << publications
                      << " matches=" << matched << " sceneDirty=" << dirty() << " materialDirty=" << materials.Dirty()
                      << " returned=" << ok << " calls=" << calls << " pending=" << guard.Pending() << std::endl;
            if (!inject)
            {
                Check(ok && calls == 1 && !guard.Pending(), "Ordinary close did not continue exactly once");
                continue;
            }
            Check(!ok && calls == 0 && guard.Pending() && !guard.Error().empty() &&
                  guard.Affected().size() == 1 && guard.Affected().front().Kind == EditorDocument::Scene &&
                  !guard.Results().empty() && guard.Results().back().Outcome == SaveOutcome::Saved, "Close ignored an outstanding scene");
            const auto edited = panel.SceneText();
            Check(panel.m_SceneHistory.Undo(*scene) && !dirty() && panel.m_SceneHistory.Redo(*scene) &&
                  dirty() && panel.SceneText() == edited, "Late Inspector command lost Undo or Redo");
            Check(ResolveSaveAndContinue() && calls == 1 && !guard.Pending() && !dirty() &&
                  guard.Results().size() == 1 && guard.Results().front().Document.Kind == EditorDocument::Scene &&
                  Read(material) == bytes, "Retry must save only the scene and continue once");
            Check(editor.OpenScene(path) && panel.SceneText() == edited && !dirty(), "Reopen lost the late edit");
            std::cout << "PASS late edit undo, redo, scene-only retry, one continuation and reopen" << std::endl;
        }
    materials.Close();
}

int m_ContinueCalls = 0;
void SaveAndContinueWorkflow()
{
    auto& panel = *m_Editor.m_Authoring;
    auto& guard = panel.m_Documents;
    if (++m_Frame == 4)
    {
        EditorDocumentChecks();
        CheckMaterialContinuation();
        CheckSceneContinuation();
        auto close = [this] { ++m_ContinueCalls; return true; };
        auto scene = m_Editor.m_EditorScene;
        scene->SetName("Generation");
        panel.Guard(OperationIntent::CloseEditor, close);
        {
            OperationProgress::Scope change([&](const std::string& step, size_t, size_t) {
                if (step == "Verifying published document") ++panel.m_ProjectGeneration;
            });
            Check(!ResolveSaveAndContinue() && guard.Pending() && !m_ContinueCalls &&
                  !guard.Error().empty() && !panel.m_SceneHistory.Dirty(panel.SceneText()),
                  "Stale workspace continued after publication");
        }
        guard.Resolve(GuardChoice::Cancel);
        scene->SetName("Before modal");
        panel.Guard(OperationIntent::CloseEditor, close);
        OperationProgress::Scope edit([&](const std::string& step, size_t, size_t) {
            if (step == "Verifying published document") scene->SetName("Modal retry");
        });
        Check(!ResolveSaveAndContinue() && guard.Pending() && !m_ContinueCalls && !guard.Error().empty(),
              "Missing retry prompt");
    }
    if (m_Frame == 7)
    {
        auto* modal = ImGui::FindWindowByName("Unsaved changes");
        Check(modal && modal->WasActive && !m_ContinueCalls &&
              ActivateWorkflowItem(modal, modal->GetID("Save and Continue")), "Missing Save and Continue button");
    }
    if (m_Frame == 11)
    {
        Check(!guard.Pending() && m_ContinueCalls == 1 && !panel.m_SceneHistory.Dirty(panel.SceneText()) &&
              Read(m_Editor.m_EditorScenePath).find("Modal retry") != std::string::npos && EditorGraphicsValid(),
              "Modal retry failed or continued twice");
        std::cout << "PASS generation change blocked, Cancel, rendered modal and queued retry once" << std::endl;
        m_Done = true;
        Application::Get().GetWindow().RequestClose();
    }
    Check(m_Frame < 90, "Close blocked after retry");
}

// Included in EditorWorkflowSmoke. The only stand-in is the chosen dialog path.
void PublicationWorkflow()
{
    namespace fs = std::filesystem;
    auto& editor = m_Editor;
    auto& panel = *editor.m_Authoring;
    const auto folder = Project::GetAssetDirectory() / "Scenes";
    auto dirty = [&] { return panel.Documents().front().Dirty; };
    auto external = [](const fs::path& path, const std::string& bytes) {
        FileSystem::WriteFileAtomically(path, [&](auto& out) { out << bytes; });
    };
    if (++m_Frame == 4)
    {
        Check(!m_SwitchProject.empty() && editor.m_EditorScene && !dirty(), "Open a disposable starter");
        auto scene = editor.m_EditorScene;
        for (int mode : {0, 1, 2}) // ordinary, new Save As, existing Save As
        {
            const auto original = editor.m_EditorScenePath;
            const auto target = mode ? folder / ("Target" + std::to_string(mode) + ".hazel") : original;
            scene->SetName("Revision D");
            Check(editor.SaveScene() && !dirty(), editor.m_ActionError);
            const auto d = Read(original);
            if (mode == 2) FileSystem::WriteNewFile(target, d);
            scene->SetName("Revision B");
            const auto b = SceneSerializer(scene).SerializeText();
            scene->SetName("Revision A");
            const auto a = SceneSerializer(scene).SerializeText();
            Check(a != b && a.size() == b.size() && dirty(), "Distinct equal-size scene revisions");
            const auto saved = panel.m_SceneHistory.SavedAuthored();
            bool fired = false;
            {
                OperationProgress::Scope writer([&](const std::string& step, size_t, size_t) {
                    if (step != "Verifying published document") return;
                    Check(!fired && Read(target) == a, "Did not intercept the submitted scene");
                    external(target, b);
                    fired = true;
                });
                Check(!(mode ? editor.SaveSceneAs(target) : editor.SaveScene()), "Accepted unseen B");
            }
            Check(fired && Read(target) == b && panel.m_ShowSaveConflict && panel.m_DifferentSceneTarget == (mode != 0) &&
                  editor.m_EditorScenePath == original && editor.m_SceneFile.Path() == original &&
                  editor.m_SceneFile.Original() == d && panel.m_SceneHistory.SavedAuthored() == saved &&
                  scene->GetName() == "Revision A" && dirty(), "Conflict lost the draft, path or baseline");
            auto recovery = target;
            recovery += ".hazel-recovery";
            Check(fs::exists(recovery) && editor.m_ActionError.find(recovery.generic_u8string()) != std::string::npos,
                  "No recovery instructions");
            fs::rename(recovery, folder / ("Retained" + std::to_string(mode)));
            scene->SetName("Revision C");
            // A refused Save As leaves Save pointing to the previous document.
            Check(editor.SaveScene() == (mode != 0) && Read(target) == b, "Save C overwrote unseen B");
            if (!mode)
            {
                Check(dirty(), "Refused ordinary save marked C clean");
                panel.SaveConflictCopy(folder / "Copy.hazel");
                Check(dirty() && Read(folder / "Copy.hazel") == SceneSerializer(scene).SerializeText(), "Lost C");
                Check(!editor.SaveSceneAs(target) && Read(target) == b, "Same-name Save As bypassed the conflict");
                fs::rename(target, folder / "External.hazel");
                FileSystem::WriteNewFile(target, d);
            }
            Check(editor.SaveSceneAs(target) && !dirty() && editor.m_SceneFile.Original() == Read(target) &&
                  editor.m_EditorScenePath == target, "Reviewed retry failed");
            if (mode) Check(Read(editor.m_SceneFile.Backup()) == b, "Existing Save As backup");
            Check(editor.OpenScene(target) && !dirty(), "Reopen after retry");
            scene = editor.m_EditorScene;
            Check(scene->GetName() == "Revision C", "Reopened wrong revision");
        }

        // Selection is a precondition. Do not switch between replace and
        // create merely because the other operation would now succeed.
        for (bool exists : {false, true})
        {
            const auto destination = folder / (exists ? "Removed.hazel" : "Appeared.hazel");
            const auto current = editor.m_EditorScenePath;
            const auto bytes = Read(current);
            if (exists) FileSystem::WriteNewFile(destination, bytes);
            scene->SetName("Selection");
            bool fired = false;
            OperationProgress::Scope writer([&](const std::string& step, size_t, size_t) {
                if (step != "Checking staged document") return;
                if (exists) fs::remove(destination);
                else FileSystem::WriteNewFile(destination, bytes);
                fired = true;
            });
            Check(!editor.SaveSceneAs(destination) && fired && dirty() && editor.m_EditorScenePath == current &&
                  (exists ? !fs::exists(destination) : Read(destination) == bytes), "Save As changed selection semantics");
        }

        const auto fresh = folder / "Fresh.hazel";
        scene->SetName("Saved A");
        {
            OperationProgress::Scope nextEdit([&](const std::string& step, size_t, size_t) {
                if (step == "Verifying published document") scene->SetName("Later C");
            });
            Check(editor.SaveSceneAs(fresh) && dirty() && editor.m_SceneFile.Original() == Read(fresh) &&
                  Read(fresh).find("Saved A") != std::string::npos, "Later edit was marked saved");
        }
        Check(editor.SaveScene() && !dirty() && Read(fresh).find("Later C") != std::string::npos, "Save pending C");
        CheckSceneContinuation();
        scene->SetName("Local A");
        Check(editor.SaveSceneAs(folder / "Last.hazel") && !dirty(), "New Save As control");
        external(editor.m_EditorScenePath, Read(fresh));
        const auto alias = folder / "last.hazel";
        if (fs::exists(alias))
            Check(!editor.SaveSceneAs(alias) && Read(alias) == Read(fresh), "Alias bypassed active baseline");
        scene->SetName("Pending");
        Check(!panel.SaveActive() && dirty() && panel.m_ShowSaveConflict, "Missed post-return conflict");
    }
    if (m_Frame == 7)
    {
        const auto* popup = ImGui::FindWindowByName("Review save conflict");
        Check(popup && popup->WasActive && panel.m_ShowSaveConflict, "Conflict feedback did not render");
        panel.SaveConflictCopy(folder / "Pending.hazel");
        Check(dirty() && !panel.m_ShowSaveConflict, "Save Copy dismissed pending changes");
        Check(editor.SaveSceneAs(folder / "Resolved.hazel") && !dirty(), "Could not resolve conflict");
        Check(editor.OpenScene(editor.m_EditorScenePath) && editor.m_EditorScene->GetName() == "Pending" &&
              !dirty(), "Reopen lost local edits");
        Check(editor.OpenProject(m_SwitchProject), editor.m_ActionError);
    }
    if (m_Frame == 11)
    {
        Check(fs::equivalent(editor.m_ProjectPath, m_SwitchProject) && !dirty() && EditorGraphicsValid(),
              "Switch left stale save state");
        std::cout << "PASS publication, Save As ownership, conflict UI, Save Copy, retry, reopen and switch" << std::endl;
        m_Done = true;
        Application::Get().GetWindow().RequestClose();
    }
    Check(m_Frame < 90, "Close blocked after switching projects");
}
