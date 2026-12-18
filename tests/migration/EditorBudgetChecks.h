// Included inside EditorWorkflowSmoke to use the existing friend seam.
static int CheckDocumentBudget(const std::filesystem::path& root)
{
    namespace fs = std::filesystem;
    Check(root.is_absolute() && fs::create_directory(root), "Use an empty disposable project");
    Log::Init();
    ConsoleSession console;
    ApplicationSpecification spec;
    spec.Name = "Save regression";
    Application app(spec);
    glfwHideWindow(static_cast<GLFWwindow*>(app.GetWindow().GetNativeWindow()));
    auto project = Project::New();
    project->GetConfig().AssetDirectory = "Assets";
    project->GetConfig().StartScene = "Budget.hazel";
    const auto assets = root / "Assets", path = assets / "Budget.hazel";
    fs::create_directory(assets);
    Check(Project::SaveActive(root / "Budget.hproj"), "Budget project setup");
    EditorLayer e(console.Model);
    e.m_Authoring = CreateScope<AuthoringPanel>(e);
    auto& panel = *e.m_Authoring;
    auto scene = CreateRef<Scene>();
    auto selected = scene->CreateEntity("Selected");
    selected.AddComponent<UIRectComponent>();
    auto large = scene->CreateEntity("Small");
    e.m_EditorScene = e.m_ActiveScene = scene;
    e.m_SceneHierarchyPanel.SetContext(scene);
    e.m_SceneHierarchyPanel.SetSelectedEntity(selected);
    e.m_EditorScenePath = path;
    SceneSerializer(scene).Serialize(path.generic_u8string());
    e.m_SceneFile.Open(path, true);
    panel.MarkSceneSaved();
    auto& history = panel.m_SceneHistory;
    const auto saved = history.SavedAuthored(), original = e.m_SceneFile.Original();
    for (int step : {7, 13}) {
        UIInspectorEditing edit;
        auto before = UIEditValues::Capture(selected), next = before;
        next.Rect->Offset.x = float(step);
        PropertyUI::EditActivity action;
        action.Changed = action.Committed = true;
        Check(edit.Edit(*scene, &history, selected.GetUUID(), "Offset", before, next, action, 0), "History setup");
    }
    Check(history.Undo(*scene), "Undo setup");
    const auto operations = history.Operations();
    auto& tag = large.GetComponent<TagComponent>().Tag;
    tag.assign(67108864, 'B');
    const auto draft = AssetHash(panel.SceneText());
    const auto existing = assets / "Existing.hazel", fresh = assets / "New.hazel";
    FileSystem::WriteNewFile(existing, original);
    Check(!e.SaveScene() && e.m_ActionError.find("67108864") != std::string::npos, "Oversized Save");
    Check(!e.SerializeScene(scene, existing) && !e.SerializeScene(scene, fresh), "Oversized Save As");
    panel.m_ShowSaveConflict = true;
    panel.m_ConflictDocument = EditorDocument::Scene;
    panel.m_ConflictIdentity = scene->GetIdentity();
    const auto copy = assets / "copy.txt";
    try { panel.SaveConflictCopy(copy); }
    catch (const std::runtime_error& error) {
        Check(std::string(error.what()).find("67108864") != std::string::npos, error.what());
    }
    Check(!fs::exists(copy) && panel.m_ShowSaveConflict && !fs::exists(fresh) &&
          FileDocument::Read(existing) == original && FileDocument::Read(path) == original &&
          e.m_SceneFile.Original() == original && e.m_SceneFile.NeedsBackup() && e.m_SceneFile.Backup().empty() &&
          e.m_EditorScenePath == path && e.m_SceneHierarchyPanel.GetSelectedEntity() == selected &&
          history.SavedAuthored() == saved && history.Operations() == operations && history.CanUndo() && history.CanRedo() &&
          panel.Documents().front().Dirty && AssetHash(panel.SceneText()) == draft, "Lost draft, selection or history");
    Check(history.Undo(*scene) && selected.GetComponent<UIRectComponent>().Offset.x == 0 &&
          history.Redo(*scene) && AssetHash(panel.SceneText()) == draft, "Undo or redo lost refused draft");
    std::cout << "PASS editor refusal and history" << std::endl;
    panel.m_ShowSaveConflict = false;
    tag = "Reduced";
    auto prefab = panel.m_PrefabScene = CreateRef<Scene>();
    auto entity = prefab->CreateEntity("Prefab");
    panel.m_PrefabReference = "Second.hprefab";
    const auto second = assets / panel.m_PrefabReference;
    Prefab::Save(assets, panel.m_PrefabReference, prefab, entity, true);
    panel.m_PrefabFile.Open(second, true);
    panel.m_PrefabHistory.Bind(prefab->GetIdentity());
    panel.m_PrefabHistory.MarkSaved(SceneSerializer(prefab).CaptureAuthoredState());
    auto& name = entity.GetComponent<TagComponent>().Tag;
    name.assign(33554432, 'C'); // Included twice in the final prefab.
    panel.SaveAll();
    auto resolve = [&] {
        panel.m_ResolvingDocumentAction = true;
        bool ok = panel.m_Documents.Resolve(GuardChoice::SaveAndContinue, panel.Documents(),
                                            [&](const auto& doc) { return panel.SaveDocument(doc); });
        panel.m_ResolvingDocumentAction = false;
        return ok;
    };
    Check(!resolve() && panel.m_Documents.Pending(), "Save All continued after refusal");
    const auto& results = panel.m_Documents.Results();
    Check(results.size() == 2 && results[0].Outcome == SaveOutcome::Saved &&
          results[1].Outcome == SaveOutcome::Failed && results[1].Message.find("67108864") != std::string::npos &&
          !panel.Documents()[0].Dirty && panel.Documents()[1].Dirty && panel.m_PrefabFile.NeedsBackup() &&
          panel.m_PrefabFile.Original() == FileDocument::Read(second), "Wrong partial result");
    const auto stamp = fs::last_write_time(path);
    const auto bytes = FileDocument::Read(path);
    name = "Reduced prefab";
    Check(resolve() && !panel.m_Documents.Pending() && fs::last_write_time(path) == stamp &&
          FileDocument::Read(path) == bytes && !panel.Documents()[1].Dirty, "Retry rewrote sibling");
    for (int i=0; i<2; ++i) {
        auto other = CreateRef<Scene>();
        Check(SceneSerializer(other).Deserialize(path.generic_u8string()) && other->FindEntityByName("Reduced") &&
              Prefab::GetEntity(Prefab::Load(assets, panel.m_PrefabReference, true)).GetName() == name, "Reopen");
    }
    std::cout << "PASS editor partial Save All, retry and reopen twice" << std::endl;
    return 0;
}
