struct GraphJourney
{
    unsigned Stage = 0, Samples = 0;
    std::chrono::steady_clock::time_point Deadline{};
    SpriteID Ember = 0, Beacon = 0, Link = 0;
    size_t History = 0;
    glm::vec2 DragPoint{}, OldPosition{};
    std::string Draft;
    bool Waiting = false;
} m_GraphJourney;

void GraphGraphicsValid(const char* stage)
{
    if (MetalEditorTest())
    {
        Check(EditorGraphicsValid(), std::string("Metal graph validation failed at ") + stage);
        return;
    }
    const auto error = glGetError();
    Check(error == GL_NO_ERROR, std::string("OpenGL graph validation failed at ") + stage +
          " (GL error " + std::to_string(error) + ")");
}

void GraphPlaybackComparison(SpriteGraphPanel& panel)
{
    auto& editor = m_Editor;
    Check(editor.OnScenePlay(true), "Graph Play could not start: " + editor.m_ActionError);
    GraphGraphicsValid("start of exact-step Play");
    auto& scene = *editor.m_ActiveScene;
    // The exact-step comparison shares Scene's update and sprite selection.
    // The separate recorded Play run keeps the camera and normal render target.
    scene.GetPrimaryCameraEntity().GetComponent<CameraComponent>().Primary = false;
    auto lamp = scene.GetEntityByUUID(10);
    auto control = scene.GetEntityByUUID(20);
    auto& animation = lamp.GetComponent<SpriteAnimationComponent>();
    auto& other = control.GetComponent<SpriteAnimationComponent>();
    const auto& graph = panel.m_Draft.Graph;
    const auto ember = graph.Entry;
    const auto beacon = graph.Transitions.front().To;
    Check(animation.ResolvedGraph && other.ResolvedGraph == animation.ResolvedGraph &&
          animation.DefaultClip.Clip == 0x201 && other.DefaultClip.Clip == 0x201,
          "Graph did not resolve alongside both preserved direct clips");
    Check(!scene.SetSpriteGraphBool(lamp, "Wrong name", true), "Unknown Boolean was accepted");
    panel.RefreshAssets();
    panel.RefreshPreview();
    Check(panel.m_PreviewValid, "Saved graph did not validate for preview");
    panel.m_Preview.Reset(graph, panel.m_Playback, true);
    auto expect = [&](SpriteID state, size_t frame, SpriteID region)
    {
        Check(animation.GraphInstance.Active == state && animation.Playback.Frame == frame &&
              panel.m_Preview.Active == state && panel.m_Playback.Frame == frame &&
              panel.m_Playback.Time == animation.Playback.Time, "Preview and Play diverged on fixed updates");
        Check(animation.Resolved->Definition().Frames[frame].Region == region &&
              scene.RenderedSprite(lamp) == animation.Resolved->Frames[frame].get(),
              "Rendered sprite did not select the expected region");
        Check(other.GraphInstance.Active == ember && !other.GraphInstance.Value,
              "Setting one entity's Boolean changed a second graph instance");
    };
    const auto step = [&](float seconds)
    {
        panel.Tick(seconds);
        scene.OnUpdateRuntime(Timestep(seconds));
        GraphGraphicsValid("fixed-step Play");
    };
    expect(ember, 0, 0x101);
    step(.125f);
    expect(ember, 1, 0x102);
    step(.25f);
    expect(ember, 0, 0x101);
    Check(scene.SetSpriteGraphBool(lamp, "Switch", true) &&
          panel.m_Preview.SetBool(graph, "Switch", true), "Could not set the named Boolean");
    step(.125f);
    expect(beacon, 0, 0x103);
    step(.25f);
    expect(beacon, 1, 0x104);
    step(.5f);
    expect(beacon, 1, 0x104);
    Check(animation.Playback.Finished && panel.m_Playback.Finished, "Non-loop destination did not finish");
    step(.25f);
    expect(beacon, 1, 0x104);
    editor.OnSceneStop();
    GraphGraphicsValid("end of first fixed-step Play");

    Check(editor.OnScenePlay(true), "Repeated scene Play could not start");
    auto fresh = editor.m_ActiveScene->GetEntityByUUID(10);
    const auto& reset = fresh.GetComponent<SpriteAnimationComponent>();
    Check(reset.GraphInstance.Active == ember && !reset.GraphInstance.Value &&
          reset.Playback.Frame == 0 && reset.Playback.Time == 0, "Stop/Play did not reset the graph instance");
    editor.OnSceneStop();
    GraphGraphicsValid("end of repeated fixed-step Play");
    panel.ResetPreview();
    std::cout << "PASS: preview and actual Scene Play matched fixed update sequence, two instances, loop, hold and reset\n";
}

void GraphAssetScenarios(const std::filesystem::path& graphPath)
{
    auto& editor = m_Editor;
    const auto root = editor.m_EditorScene->GetAssets()->Root();
    const auto reference = graphPath.lexically_relative(root);
    const auto sheetReference = std::filesystem::path("Sprites/Signal.hsprites");
    const auto sheetPath = root / sheetReference;
    const auto sheetText = Read(sheetPath);
    const auto graph = ReadSpriteGraph(root, reference);
    {
        auto prefabScene = CreateRef<Scene>();
        prefabScene->SetAssets(editor.m_EditorScene->GetAssets());
        auto lamp = prefabScene->CreateEntity("Signal prefab");
        lamp.AddComponent<SpriteRendererComponent>();
        auto& animation = lamp.AddComponent<SpriteAnimationComponent>();
        animation.Graph = reference;
        animation.DefaultClip = {sheetReference, 0x201};
        const auto relative = std::filesystem::path("Signal.hprefab");
        FileSystem::WriteNewFile(root / relative, Prefab::Serialize(root, prefabScene, lamp));
        auto loaded = Prefab::Load(root, relative);
        const auto& roundTrip = Prefab::GetEntity(loaded).GetComponent<SpriteAnimationComponent>();
        Check(roundTrip.Graph == reference && roundTrip.DefaultClip == animation.DefaultClip &&
              !roundTrip.GraphInstance.Running, "Prefab lost graph or direct clip, or serialized transport");
        std::filesystem::remove(root / relative);
    }

    auto asset = ReadSpriteSheet(sheetPath);
    for (auto& clip : asset.Clips) if (clip.ID == 0x202) clip.Name = "Beacon renamed";
    SaveSpriteSheet(root, sheetReference, asset);
    auto assets = editor.m_EditorScene->GetAssets();
    assets->Reload(sheetReference);
    Check(assets->Graph(reference)->Clips.at(graph.Transitions.front().To)->Definition().Name == "Beacon renamed",
          "Renaming the clip broke its stable ID");
    asset.Clips.erase(std::remove_if(asset.Clips.begin(), asset.Clips.end(),
                      [](const auto& clip) { return clip.ID == 0x202; }), asset.Clips.end());
    SaveSpriteSheet(root, sheetReference, asset);
    assets->Reload(sheetReference);
    auto preview = Scene::Copy(editor.m_EditorScene);
    preview->PrepareSprites();
    auto lamp = preview->GetEntityByUUID(10);
    auto& animation = lamp.GetComponent<SpriteAnimationComponent>();
    Check(!animation.ResolvedGraph && animation.GraphError.find("Beacon") != std::string::npos &&
          animation.Resolved && animation.Resolved->ID == 0x201, "Missing graph clip did not select direct fallback");

    FileSystem::WriteFileAtomically(sheetPath, [&](auto& out) { out << sheetText; });
    assets->Reload(sheetReference);
    animation.Graph = "Sprites/Moved.hsgraph";
    animation.ResetRuntime();
    preview->PrepareSprites();
    Check(!animation.GraphError.empty() && animation.Resolved && animation.Resolved->ID == 0x201,
          "Missing graph did not preserve the direct clip");
    animation.DefaultClip = {};
    animation.ResetRuntime();
    preview->PrepareSprites();
    Check(preview->RenderedSprite(lamp) == lamp.GetComponent<SpriteRendererComponent>().Resolved.Data.get() &&
          preview->RenderedSprite(lamp), "Missing graph did not preserve the static sprite");
    std::cout << "PASS: prefab binding, stable clip rename and graph/clip fallback\n";
}

void SpriteGraphWorkflow()
{
    auto& editor = m_Editor;
    auto& authoring = *editor.m_Authoring;
    auto& panel = authoring.m_SpriteGraph;
    auto& run = m_GraphJourney;
    auto& io = ImGui::GetIO();
    const auto graphPath = editor.m_ProjectPath.parent_path() / "Assets/Sprite States.hsgraph";
    if (run.Deadline == std::chrono::steady_clock::time_point{})
        run.Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(38);
    Check(std::chrono::steady_clock::now() < run.Deadline,
          "Graph journey timed out at " + std::to_string(run.Stage) + " / " + editor.m_ActionError);
    const auto advance = [&] { ++run.Stage; run.Waiting = false; };
    const auto activate = [&](ImGuiWindow* window, const char* label) {
        return window && window->Active && ActivateWorkflowItem(window, window->GetID(label));
    };
    const auto popup = [&]() -> ImGuiWindow* {
        const auto& stack = ImGui::GetCurrentContext()->OpenPopupStack;
        return stack.empty() ? nullptr : stack.back().Window;
    };
    auto* graphWindow = ImGui::FindWindowByName("###Sprite Graph");
    const auto graphItem = [&](const char* label) {
        if (!graphWindow || !graphWindow->Active) return false;
        const auto tableID = graphWindow->GetID("Graph panes");
        const auto* table = ImGui::TableFindByID(tableID);
        const auto id = table && table->LastFrameActive == ImGui::GetFrameCount()
            ? ImHashStr(label, 0, tableID) : graphWindow->GetID(label);
        return ActivateWorkflowItem(graphWindow, id);
    };
    const auto chooseClip = [&](SpriteID clip) {
        if (!graphWindow) return false;
        auto* palette = SpriteChild(graphWindow, "Clip palette results");
        if (!palette) return false;
        const auto path = palette->GetID("Sprites/Signal.hsprites");
        const auto id = ImHashStr(SpriteIDText(clip).c_str(), 0, path);
        return ActivateWorkflowItem(palette, ImHashStr("##Add clip state", 0, id));
    };
    const auto pointer = [&](glm::vec2 position, int button = -1)
    {
        QueueWorkflowPointer(graphWindow, position, button);
    };
    const auto toScreen = [&](glm::vec2 point)
    {
        return panel.m_CanvasTop + (point * panel.m_Draft.Layout.Zoom + panel.m_Draft.Layout.Pan) * panel.m_CanvasUIScale;
    };
    const auto resize = [](int w, int h)
    {
        glfwSetWindowSize(static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow()), w, h);
    };

    if (m_CloseRelaunch)
    {
        switch (run.Stage)
        {
        case 0:
            resize(1600, 1040);
            Check(panel.HasDocument() && panel.m_Draft.Graph.States.size() == 2 &&
                  panel.m_Draft.Graph.States[0].Name == "Ember" && panel.m_Draft.Graph.States[1].Name == "Beacon" &&
                  panel.m_Draft.Graph.Parameter == "Switch" && panel.m_Draft.Graph.Transitions.size() == 1 &&
                  panel.m_Draft.Graph.Transitions[0].Equals, "Graph document or condition did not survive relaunch");
            Check(panel.Position(panel.m_Draft.Graph.States[1].ID) != glm::vec2(348, 56),
                  "Graph document lost its moved node position");
            for (auto id : {10, 20})
                Check(editor.m_EditorScene->GetEntityByUUID(id).GetComponent<SpriteAnimationComponent>().Graph ==
                      "Sprite States.hsgraph", "Saved graph assignment was lost after relaunch");
            GraphGraphicsValid("freshly relaunched editor");
            Application::Get().SubmitToMainThread([this, graphPath] {
                GraphAssetScenarios(graphPath);
                GraphGraphicsValid("asset fallback and reload");
                ++m_GraphJourney.Stage;
            });
            return;
        case 1:
            if (panel.m_AssetEpoch != editor.m_EditorScene->GetAssets()->Epoch()) return;
            Application::Get().SubmitToMainThread([this] {
                GraphPlaybackComparison(m_Editor.m_Authoring->m_SpriteGraph);
                if (auto output = FileSystem::GetEnvironmentPath("HAZEL_GRAPH_FIXTURE_OUTPUT"); !output.empty())
                    std::filesystem::copy(m_Editor.m_ProjectPath.parent_path(), output,
                                          std::filesystem::copy_options::recursive);
                ++m_GraphJourney.Stage;
            });
            return;
        case 2:
            GraphGraphicsValid("reset after exact-step Play");
            Application::Get().SubmitToMainThread([this] {
                Check(m_Editor.OnScenePlay(true), "Recorded Play could not start");
                m_Editor.m_SceneHierarchyPanel.SetSelectedEntity(m_Editor.m_ActiveScene->GetEntityByUUID(10));
                ++m_GraphJourney.Stage;
            });
            return;
        case 3:
        {
            GraphGraphicsValid("rendered entry frame");
            const auto sample = "entry-" + std::to_string(100 + run.Samples);
            if (!SpriteCapture(sample)) return;
            if (++run.Samples < 5) return;
            Check(editor.m_ActiveScene->SetSpriteGraphBool(editor.m_ActiveScene->GetEntityByUUID(10),
                                                          "Switch", true), "Recorded transition input failed");
            run.Samples = 0;
            advance();
            return;
        }
        case 4:
        {
            GraphGraphicsValid("rendered destination frame");
            const auto sample = "destination-" + std::to_string(100 + run.Samples);
            auto lamp = editor.m_ActiveScene->GetEntityByUUID(10);
            const auto& animation = lamp.GetComponent<SpriteAnimationComponent>();
            Check(animation.GraphInstance.Active == panel.m_Draft.Graph.Transitions.front().To,
                  "Recorded running entity did not transition");
            if (!SpriteCapture(sample)) return;
            if (++run.Samples < 25 || !animation.Playback.Finished) return;
            ImGui::SetWindowFocus("Viewport");
            advance();
            return;
        }
        case 5:
            if (!SpriteCapture("scene-play")) return;
            Application::Get().SubmitToMainThread([this] {
                m_Editor.OnSceneStop();
                GraphGraphicsValid("end of recorded Play");
                std::cout << "PASS: native relaunched graph and running-entity transition capture\n";
                m_Done = true;
                Application::Get().GetWindow().RequestClose();
            });
            return;
        }
    }

    switch (run.Stage)
    {
    case 0:
        resize(1600, 1040);
        Check(editor.m_SceneHierarchyPanel.SetSelectedEntity(editor.m_EditorScene->GetEntityByUUID(10)),
              "Could not select Signal lamp");
        advance();
        return;
    case 1:
        if (activate(ImGui::FindWindowByName("Content Browser"), "Create")) advance();
        return;
    case 2:
        if (activate(popup(), "Sprite Graph...")) advance();
        return;
    case 3:
        if (activate(ImGui::GetTopMostPopupModal(), "Create graph")) advance();
        return;
    case 4:
        if (!graphWindow || !graphWindow->DockIsActive || !panel.HasDocument() || panel.m_Choices.empty()) return;
        if (!SpriteCapture("new-graph")) return;
        if (chooseClip(0x201)) advance();
        return;
    case 5:
        if (panel.m_Draft.Graph.States.size() != 1) return;
        run.Ember = panel.m_Selection;
        if (chooseClip(0x202)) advance();
        return;
    case 6:
        if (panel.m_Draft.Graph.States.size() != 2) return;
        run.Beacon = panel.m_Selection;
        ImGui::FocusWindow(graphWindow);
        run.DragPoint = toScreen(panel.Position(0) + glm::vec2(86, 21));
        if (!run.Waiting)
        {
            pointer(run.DragPoint);
            run.Waiting = true;
            return;
        }
        pointer(run.DragPoint, 1);
        advance();
        return;
    case 7:
        if (panel.m_ConnectionFrom != std::optional<SpriteID>(0))
        {
            const auto* hovered = ImGui::GetCurrentContext()->HoveredWindow;
            std::cerr << "Entry port " << run.DragPoint.x << ',' << run.DragPoint.y
                      << " mouse " << io.MousePos.x << ',' << io.MousePos.y << " clicked "
                      << ImGui::IsMouseClicked(ImGuiMouseButton_Left) << " hovered "
                      << (hovered ? hovered->Name : "(none)") << " editable "
                      << bool(authoring.Availability(EditorAction::EditAsset)) << '\n';
            Check(false, "Pointer did not grab the Entry output");
        }
        pointer(toScreen(panel.Position(run.Ember) + glm::vec2(0, 43)), 0);
        advance();
        return;
    case 8:
        Check(panel.m_Draft.Graph.Entry == run.Ember, "Pointer did not connect Entry to Ember");
        run.DragPoint = toScreen(panel.Position(run.Ember) + glm::vec2(40, 10));
        pointer(run.DragPoint, 1);
        advance();
        return;
    case 9:
        Check(panel.m_Selection == run.Ember, "Pointer did not select Ember for keyboard connection");
        pointer(run.DragPoint, 0);
        advance();
        return;
    case 10:
        if (graphItem("##Connect to")) advance();
        return;
    case 11:
        if (auto* window = popup(); window && window->Active)
        {
            const auto id = window->GetID(SpriteIDText(run.Beacon).c_str());
            if (ActivateWorkflowItem(window, ImHashStr("Beacon", 0, id))) advance();
        }
        return;
    case 12:
        if (panel.m_Draft.Graph.Transitions.size() != 1) return;
        run.Link = panel.m_Draft.Graph.Transitions[0].ID;
        Check(panel.m_Draft.Graph.Transitions[0].From == run.Ember &&
              panel.m_Draft.Graph.Transitions[0].To == run.Beacon, "Keyboard link targeted the wrong states");
        panel.Connect(run.Ember, run.Beacon);
        Check(panel.m_Error.find("already exists") != std::string::npos, "Duplicate link did not get a repair diagnostic");
        panel.Connect(run.Ember, run.Ember);
        Check(panel.m_Error.find("different clip") != std::string::npos, "Self-link did not get a repair diagnostic");
        panel.m_Error.clear();
        run.OldPosition = panel.Position(run.Beacon);
        run.History = panel.m_Undo.size();
        run.DragPoint = toScreen(run.OldPosition + glm::vec2(37, 11));
        pointer(run.DragPoint, 1);
        advance();
        return;
    case 13:
        pointer(run.DragPoint + glm::vec2(28, 30));
        advance();
        return;
    case 14:
        pointer(run.DragPoint + glm::vec2(28, 30), 0);
        advance();
        return;
    case 15:
        Check(panel.m_Undo.size() == run.History + 1 && panel.Position(run.Beacon) != run.OldPosition,
              "Completed node movement did not create exactly one history entry");
        run.Draft = panel.CopyDraftText();
        ImGui::FocusWindow(graphWindow);
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(ImGuiKey_Z, true);
        advance();
        return;
    case 16:
        io.AddKeyEvent(ImGuiKey_Z, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        Check(panel.Position(run.Beacon) == run.OldPosition, "Graph keyboard undo did not restore position");
        advance();
        return;
    case 17:
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(ImGuiMod_Shift, true);
        io.AddKeyEvent(ImGuiKey_Z, true);
        advance();
        return;
    case 18:
        io.AddKeyEvent(ImGuiKey_Z, false);
        io.AddKeyEvent(ImGuiMod_Shift, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        Check(panel.CopyDraftText() == run.Draft, "Graph keyboard redo did not restore layout and IDs");
        panel.RequestClose();
        advance();
        return;
    case 19:
        if (activate(ImGui::GetTopMostPopupModal(), "Cancel")) advance();
        return;
    case 20:
        if (authoring.m_Documents.Pending()) return;
        Check(panel.HasDocument() && panel.Dirty() && panel.CopyDraftText() == run.Draft &&
              !authoring.m_Documents.Pending(), "Dirty-close Cancel failed to preserve the draft");
        Check(panel.m_PreviewValid && panel.m_Preview.Active == run.Ember && !panel.m_Preview.Value,
              "Editor preview did not start at Entry with false");
        if (const auto* modal = ImGui::FindWindowByName("Document operation"); modal && modal->Active) return;
        if (!SpriteCapture("graph")) return;
        if (graphItem("Play preview")) advance();
        return;
    case 21:
        if (!panel.m_Preview.Running || !SpriteCapture("preview-entry")) return;
        if (graphItem("###Preview Bool")) advance();
        return;
    case 22:
        if (panel.m_Preview.Active != run.Beacon || !SpriteCapture("preview-transition")) return;
        if (activate(graphWindow, "Save graph")) advance();
        return;
    case 23:
        if (panel.Dirty()) return;
        if (activate(graphWindow, "Assign graph")) advance();
        return;
    case 24:
        if (editor.m_EditorScene->GetEntityByUUID(10).GetComponent<SpriteAnimationComponent>().Graph.empty()) return;
        Check(editor.m_SceneHierarchyPanel.SetSelectedEntity(editor.m_EditorScene->GetEntityByUUID(20)),
              "Could not select the independent instance");
        advance();
        return;
    case 25:
        if (activate(graphWindow, "Assign graph")) advance();
        return;
    case 26:
        if (editor.m_EditorScene->GetEntityByUUID(20).GetComponent<SpriteAnimationComponent>().Graph.empty()) return;
        Check(editor.SaveScene(), "Could not save scene containing both graph assignments");
        Check(Read(graphPath).find("Editor preview") == std::string::npos &&
              Read(graphPath).find("Layout:") != std::string::npos, "Graph persisted preview or lost its layout section");
        if (!SpriteCapture("assigned")) return;
        resize(1030, 800);
        advance();
        return;
    case 27:
        if (!graphWindow || graphWindow->Size.x >= 690) return;
        if (!run.Waiting)
        {
            if (graphItem("Fit graph")) run.Waiting = true;
            return;
        }
        if (panel.m_Draft.Layout.Zoom == 1 || !SpriteCapture("compact")) return;
        Check(panel.UndoRedo(false) && !panel.Dirty(), "Compact fit could not be undone without changing the saved layout");
        FileSystem::WriteNewFile(graphPath.parent_path() / "Future.hsgraph", "SpriteStateGraph: 99\nFuture: [keep, original]\n");
        authoring.SelectAsset(graphPath.parent_path() / "Future.hsgraph");
        advance();
        return;
    case 28:
        if (panel.ReadOnlyReason().empty()) return;
        Check(panel.CopyDraftText() == "SpriteStateGraph: 99\nFuture: [keep, original]\n" && !panel.Dirty(),
              "Unknown format did not retain original bytes");
        if (!SpriteCapture("recovery")) return;
        panel.RequestClose();
        advance();
        return;
    case 29:
        if (panel.HasDocument()) return;
        std::filesystem::remove(graphPath.parent_path() / "Future.hsgraph");
        authoring.SelectAsset(graphPath);
        advance();
        return;
    case 30:
        if (panel.Reference() != "Sprite States.hsgraph") return;
        authoring.m_ActiveDocument = EditorDocument::SpriteGraph;
        authoring.FlushWorkspace();
        std::cout << "PASS: native docked graph creation, pointer links and layout, keyboard connect and history, dirty Cancel, assignment and recovery\n";
        m_Done = true;
        Application::Get().GetWindow().RequestClose();
        return;
    }
}

// Use the installed editor's export form on the saved authoring fixture.
void InstalledGraphExport()
{
    auto& authoring = *m_Editor.m_Authoring;
    auto& run = m_GraphJourney;
    if (run.Deadline == std::chrono::steady_clock::time_point{})
        run.Deadline = std::chrono::steady_clock::now() + std::chrono::minutes(3);
    Check(std::chrono::steady_clock::now() < run.Deadline,
          "Installed graph export timed out: " + authoring.m_Report.Output + " / " + m_Editor.m_ActionError);
    switch (run.Stage)
    {
    case 0:
        Check(m_Editor.OpenProject(m_Directory / "Signal/Signal.hproj"),
              "Installed editor could not open the authored graph project");
        authoring.ShowSetupOperation(SetupOperation::Export);
        authoring.m_ExportPath = (m_Directory / "Game exports").generic_u8string();
        authoring.m_PackageName = "Signal";
        ++run.Stage;
        return;
    case 1:
        if (auto* window = ImGui::FindWindowByName("Export Game"); window && window->Active)
            if (ActivateWorkflowItem(window, window->GetID("Export"))) ++run.Stage;
        return;
    case 2:
        if (const auto* report = authoring.SetupReport(SetupOperation::Export);
            report && report->Operation && !authoring.m_Tools.Busy())
        {
            Check(report->Success && std::filesystem::is_regular_file(report->Request.Artifact),
                  "Installed graph export failed: " + report->Output);
            std::cout << "PASS: installed Export Game published " << report->Request.Artifact << '\n'
                      << report->Output << std::endl;
            m_Done = true;
            Application::Get().GetWindow().RequestClose();
        }
        return;
    }
}
