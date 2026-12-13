void RefinementWorkflow() {
    auto& e = m_Editor;
    auto& a = *m_Editor.m_Authoring;
    const std::string mode = std::getenv("HAZEL_TEST_REFINEMENT");
    const auto project = m_Directory / "Game/Starter3D.hproj";
    Check(std::filesystem::exists(m_Directory / ".editor-refinement"), "Use a disposable copy");
    Check(++m_Frame < 600, "Refinement step " + std::to_string(m_ImportPhase));
    if (m_Frame < 10 || m_ImportWait-- > 0)
        return;
    auto next = [&] {
        ++m_ImportPhase;
        m_ImportWait = 5;
    };
    auto done = [&] {
        m_Done = true;
        Application::Get().GetWindow().RequestClose();
    };
    auto* settings = ImGui::FindWindowByName("Scene Settings");
    auto* viewport = ImGui::FindWindowByName("Viewport");
    auto button = [&](const char* label) {
        if (ActivateWorkflowItem(viewport, viewport->GetID(label)))
            next();
    };
    auto capture = [&](const char* label) {
        if (SpriteCapture(label))
            next();
    };
    auto select = [&](uint64_t id) {
        e.m_SceneHierarchyPanel.SetSelectedEntity(e.m_EditorScene->GetEntityByUUID(id));
    };
    auto resize = [](int w, int h) {
        glfwSetWindowSize(static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow()), w, h);
    };
    auto& gui = *ImGui::GetCurrentContext();
    switch (m_ImportPhase) {
    case 0:
        if (mode == "restore") {
            Check(m_Editor.m_ProjectPath == project, "Session did not restore");
            Check(e.m_EditorScene->Presentation().Reconstruction == ReconstructionMode::MetalFXTemporal &&
                      e.m_EditorScene->Presentation().RenderScalePercent == 67,
                  "Relaunch lost reconstruction");
            Check(a.m_Preferences.ShowColliders && !e.m_ShowGrid && e.m_WorldGizmo &&
                      std::abs(e.m_NavigationCamera.FieldOfView() - 48) < .01f && e.m_CameraSpeed == 6,
                  "Editor workspace or preferences lost");
            Check(Project::GetActive()->GetConfig().Application.DisplayName == "Green Studio" &&
                      Project::GetActive()->GetConfig().SceneDefaults.Presentation.OpaqueSamples == 2,
                  "Project settings lost");
            if (MetalEditorTest()) {
                Check(std::string(a.EffectiveReconstruction()) == "MetalFX Temporal",
                      "Expected MetalFX Temporal on M4");
            } else {
                Check(std::string(a.EffectiveReconstruction()) != "MetalFX Temporal", "GL reported MetalFX");
                Check(e.SaveScene() && Read(e.m_EditorScenePath).find("MetalFXTemporal") != std::string::npos,
                      "GL fallback overwrote scene request");
            }
            std::cout << "PASS: process restart, saved project, editor, workspace and MetalFX request. Active "
                      << a.EffectiveReconstruction() << std::endl;
            done();
            return;
        }
        if (mode == "visual") {
            Check(m_Editor.m_ProjectPath == project, "Run save first");
            auto* native = static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow());
            glfwSetWindowAttrib(native, GLFW_DECORATED, GLFW_FALSE);
            glfwSetWindowPos(native, 0, 0);
            resize(2560, 1440);
            e.m_ShowGrid = true;
            e.m_ShowPhysicsColliders = false;
            e.m_NavigationCamera.SetFieldOfView(35);
            e.m_NavigationCamera.RestoreOrbit({0, 0, 0}, .24f, -.4f, 7);
            auto& scene = *e.m_EditorScene;
            scene.GetEntityByUUID(1).GetComponent<TransformComponent>().Translation = {2, .5f, 1};
            scene.GetEntityByUUID(6).GetComponent<TransformComponent>().Translation = {-2, .55f, 0};
            auto probe = scene.CreateEntityWithUUID(103, "Reflection probe");
            probe.GetComponent<TransformComponent>().Translation = {1.3f, -.7f, 0};
            auto& p = probe.AddComponent<ReflectionProbeComponent>();
            p.InfluenceHalfSize = p.ProjectionHalfSize = glm::vec3(1);
            auto bulb = scene.CreateEntity("Point light");
            bulb.GetComponent<TransformComponent>().Translation = {-1.4f, -.6f, .1f};
            bulb.AddComponent<PointLightComponent>().Enabled = false;
            auto spot = scene.CreateEntity("Spot light");
            spot.GetComponent<TransformComponent>().Translation = {.6f, 1.3f, .5f};
            spot.AddComponent<SpotLightComponent>().Enabled = false;
            Check(e.SaveScene(), "Save visual copy");
            select(2);
            e.m_GizmoType = ImGuizmo::TRANSLATE;
            m_ImportPhase = 20;
            m_ImportWait = 15;
            return;
        }
        Application::Get().SubmitToMainThread([this, project] {
            Check(m_Editor.OpenProject(project), "Open Starter 3D");
            m_Editor.m_Authoring->m_ShowSceneSettings = true;
        });
        next();
        break;
    case 1: {
        auto* w = SpriteChild(settings, "/Scene settings fields");
        Check(w != nullptr, "Missing scene settings");
        if (ActivateWorkflowProperty(w, ImHashStr("##property", 0, w->GetID("scene-reconstruction"))))
            next();
        break;
    }
    case 2: {
        auto& stack = ImGui::GetCurrentContext()->OpenPopupStack;
        Check(!stack.empty(), "Combo did not open");
        auto* w = stack.back().Window;
        int index = 3;
        if (ActivateWorkflowItem(w, ImHashStr("MetalFX Temporal", 0, ImHashData(&index, sizeof(index), w->ID))))
            next();
        break;
    }
    case 3:
        Check(e.m_EditorScene->Presentation().Reconstruction == ReconstructionMode::MetalFXTemporal &&
                  a.m_SceneHistory.Dirty(a.SceneText()),
              "Reconstruction edit did not dirty the scene");
        Check(a.UndoRedo(false) && !a.m_SceneHistory.Dirty(a.SceneText()) && a.UndoRedo(true) && a.SaveActive(),
              "Undo, redo or ordinary Save failed");
        a.m_ShowSceneSettings = false;
        a.OpenProjectSettings();
        a.m_ApplicationDraft.DisplayName = "Green Studio";
        a.m_SceneDefaultsDraft.Presentation.OpaqueSamples = 2;
        next();
        break;
    case 4: {
        auto* window = ImGui::FindWindowByName("Project Settings");
        const auto scope = window->GetID(project.generic_u8string().c_str());
        if (ActivateWorkflowItem(window, ImHashStr("Save", 0, scope)))
            next();
        break;
    }
    case 5:
        Check(Project::GetActive()->GetConfig().Application.DisplayName == "Green Studio",
              "Project did not save");
        a.m_ShowProject = false;
        a.m_ShowPreferences = true;
        a.m_Draft.ShowColliders = true;
        next();
        break;
    case 6: {
        auto* window = ImGui::FindWindowByName("Editor Preferences");
        if (ActivateWorkflowItem(window, window->GetID("Save")))
            next();
        break;
    }
    case 7:
        Check(a.m_Preferences.ShowColliders, "Preferences did not save");
        a.m_ShowPreferences = false;
        e.m_NavigationCamera.SetFieldOfView(48);
        e.m_CameraSpeed = 6;
        e.m_ShowGrid = false;
        e.m_WorldGizmo = true;
        next();
        break;
    case 8:
        button("##play");
        break;
    case 9:
        Check(e.m_SceneState == EditorLayer::SceneState::Play, "Play button");
        button("##pause");
        break;
    case 10:
        Check(e.m_ActiveScene->IsPaused(), "Pause button");
        button("##step");
        break;
    case 11:
        button("##stop");
        break;
    case 12:
        Check(e.m_SceneState == EditorLayer::SceneState::Edit, "Stop Play");
        button("##simulate");
        break;
    case 13:
        Check(e.m_SceneState == EditorLayer::SceneState::Simulate, "Simulate button");
        button("##stop");
        break;
    case 14:
        Check(e.m_SceneState == EditorLayer::SceneState::Edit && EditorGraphicsValid(), "Stop simulation");
        button("##quality");
        break;
    case 15: {
        Check(!gui.OpenPopupStack.empty() && e.m_ViewportPage == 1, "Missing quick quality controls");
        auto* w = gui.OpenPopupStack.back().Window;
        Check(e.OverViewportControls(ImGui::GetMousePos()), "Popover allowed viewport input");
        if (ActivateWorkflowProperty(w, ImHashStr("##property", 0, w->GetID("bloom-enable"))))
            next();
        break;
    }
    case 16:
        Check(e.m_EditorScene->Presentation().Bloom.Enabled && a.m_SceneHistory.Dirty(a.SceneText()),
              "Quick quality did not edit the scene");
        ImGui::ClosePopupToLevel(0, true);
        Check(a.UndoRedo(false) && !a.m_SceneHistory.Dirty(a.SceneText()), "Undo viewport setting");
        std::cout << "PASS: direct settings, Undo/Redo, Save, project reopen, toolbar and preferences"
                  << std::endl;
        done();
        break;
    case 20:
        capture("workspace-3d");
        break;
    case 21:
        e.m_GizmoType = -1;
        select(1);
        next();
        break;
    case 22:
        capture("camera");
        break;
    case 23:
    case 24:
    case 25: {
        auto key = e.m_EditorScene->GetEntityByUUID(6);
        auto clip = e.m_NavigationCamera.GetViewProjection() * e.m_EditorScene->GetWorldTransform(key)[3];
        auto point =
            e.m_ViewportBounds[0] + (.5f + glm::vec2(.5f, -.5f) * glm::vec2(clip) / clip.w) * e.m_ViewportSize;
        ImGui::FocusWindow(viewport);
        QueueWorkflowPointer(viewport, point, m_ImportPhase == 24 ? 1 : 0);
        ++m_ImportPhase;
        break;
    }
    case 26:
        Check(e.m_SceneHierarchyPanel.GetSelectedEntity() == e.m_EditorScene->GetEntityByUUID(6),
              "Click light icon");
        capture("light");
        break;
    case 27:
        select(103);
        next();
        break;
    case 28:
        capture("probe");
        break;
    case 29:
        button("##visibility");
        break;
    case 30: {
        Check(!gui.OpenPopupStack.empty() && e.m_ViewportPage == 3, "Missing visibility controls");
        auto* window = gui.OpenPopupStack.back().Window;
        if (ActivateWorkflowProperty(window, ImHashStr("##property", 0, window->GetID("icons"))))
            next();
        break;
    }
    case 31:
        Check(!e.m_ObjectIcons && !a.m_SceneHistory.Dirty(a.SceneText()), "Icon visibility edited the scene");
        ImGui::ClosePopupToLevel(0, true);
        next();
        break;
    case 32:
        e.m_ObjectIcons = true;
        e.m_GameView = true;
        next();
        break;
    case 33:
        Check(e.m_ToolbarMin.x == e.m_ToolbarMax.x, "Toolbar visible in game view");
        capture("game-view");
        break;
    case 34:
        e.m_GameView = false;
        select(2);
        next();
        break;
    case 35:
        button("##camera");
        break;
    case 36:
        Check(!gui.OpenPopupStack.empty(), "Camera popover");
        capture("navigation");
        break;
    case 37:
        e.m_ViewportPage = 1;
        next();
        break;
    case 38:
        capture("quality");
        break;
    case 39:
        Check(!gui.OpenPopupStack.empty(), "Quality popover");
        ImGui::ClosePopupToLevel(0, true);
        a.m_ShowSceneSettings = true;
        next();
        break;
    case 40:
        capture("scene");
        break;
    case 41:
        a.m_ShowSceneSettings = false;
        a.OpenProjectSettings();
        next();
        break;
    case 42:
        capture("application");
        break;
    case 43:
        a.m_ProjectCategory = 3;
        next();
        break;
    case 44:
        capture("project");
        break;
    case 45:
        a.m_ShowProject = false;
        a.m_ShowPreferences = true;
        next();
        break;
    case 46:
        capture("preferences");
        break;
    case 47:
        a.m_ShowPreferences = false;
        a.SelectAsset(Project::GetAssetDirectory() / "Native/Direct_v1/Surface.hmat");
        next();
        break;
    case 48:
        capture("material");
        break;
    case 49:
        a.m_Materials.Close();
        resize(960, 740);
        next();
        break;
    case 50:
        capture("narrow");
        break;
    case 51:
        e.m_EditorScene->CreateEntity("Unsaved");
        a.Guard(OperationIntent::NewScene, [] { return false; });
        next();
        break;
    case 52:
        capture("modal");
        break;
    case 53: {
        auto* w = ImGui::FindWindowByName("Unsaved changes");
        if (ActivateWorkflowItem(w, w->GetID("Cancel")))
            next();
        break;
    }
    case 54:
        resize(2560, 1440);
        Application::Get().SubmitToMainThread(
            [this] { Check(m_Editor.OpenProject(m_Directory / "Other/Starter2D.hproj"), "Open Starter 2D"); });
        next();
        break;
    case 55:
        capture("workspace-2d");
        break;
    case 56: {
        auto* w = ImGui::FindWindowByName("Scene Hierarchy");
        if (ActivateWorkflowItem(
                w, ImHashStr("Add Entity", 0, w->GetID(std::to_string(e.m_EditorScene->GetIdentity()).c_str()))))
            next();
        break;
    }
    case 57:
        Check(!gui.OpenPopupStack.empty(), "Hierarchy menu");
        capture("menu");
        break;
    case 58:
        done();
        break;
    }
}
