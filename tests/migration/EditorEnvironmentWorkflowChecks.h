// Continues the existing native authoring fixture with its actual document/job
// owners and ImGui widget activation. No Python authoring or desktop service.
void EnvironmentWorkflowUpdate()
{
    auto &a = *m_Editor.m_Authoring;
    auto assets = Project::GetActive()->GetAssets();
    if (m_ImportPhase == 200)
    {
        m_ImportStarted = std::chrono::steady_clock::now();
        m_ImportPreferences = a.m_Preferences;
        a.m_Preferences.SDK = (m_Directory / "missing-environment-sdk").generic_u8string();
        a.m_Preferences.Python = (m_Directory / "missing-environment-python").generic_u8string();
        auto bytes =
            FileDocument::Read(Resources::Resolve("Templates/Native/Environment_v1/Neutral.hdr"));
        FileSystem::WriteFileAtomically(
            assets->Root() / "Native/EnvironmentSource.hdr",
            [&](auto &o) { o.write(bytes.data(), std::streamsize(bytes.size())); });
        assets->Refresh();
        Check(bool(m_Editor.m_ContentBrowserPanel->CreateEnvironment),
              "Native environment Content Browser action missing");
        m_Editor.m_ContentBrowserPanel->CreateEnvironment("Native/Environments");
        a.m_Environments.m_CreateValues.Profile = {16, 16, 8, 128};
        m_ImportPhase = 201;
        m_ImportWait = 2;
        return;
    }
    Check(std::chrono::steady_clock::now() - m_ImportStarted < std::chrono::seconds(30),
          "Native environment authoring workflow exceeded its bound at phase "+std::to_string(m_ImportPhase));
    if (m_ImportWait)
    {
        --m_ImportWait;
        return;
    }
    auto &panel = a.m_Environments;
    if (m_ImportPhase == 204)
    {
        Check(panel.HasDocument() &&
                  panel.m_Document->Draft().Image == "Native/EnvironmentSource.hdr",
              "Native environment Create/source selector failed: " + panel.m_Error);
        m_ImportPhase = 205;
        return;
    }
    if (m_ImportPhase == 208)
    {
        Check(panel.Dirty() && panel.CanUndo() && panel.m_Document->Draft().Profile.Samples == 256,
              "Native environment quality edit omitted file history");
        m_ImportPhase = 209;
        return;
    }
    if (m_ImportPhase == 210)
    {
        Check(!panel.Dirty() &&
                  ReadEnvironment(assets->Root() / panel.Name()).Profile.Samples == 256,
              "Native environment Save failed");
        a.m_ActiveDocument = EditorDocument::Environment;
        Check(a.UndoRedo(false) && panel.Dirty() &&
                  panel.m_Document->Draft().Profile.Samples == 128,
              "Environment undo after Save");
        Check(a.UndoRedo(true) && !panel.Dirty(), "Environment redo exact saved state");
        m_ImportPhase = 211;
        return;
    }
    if (m_ImportPhase == 212)
    {
        if (a.m_Tools.Busy())
            return;
        if(a.m_Report.Operation<=m_ActivatedToolReport) {m_ImportPhase=211;return;}
        Check(a.m_Report.Success && !a.m_Report.Python,
              "Native environment preparation failed or used Python: " + a.m_Report.Output);
        auto accepted = ReadPreparedEnvironment(assets->Root(), panel.Name());
        m_NativeEnvironmentAcceptance = Read(assets->Root() / EnvironmentAcceptance(panel.Name()));
        Check(accepted.Specular.Side == 16 && accepted.Specular.EncodingVersion == 2 &&
                  accepted.Specular.Mips.size() == 3 &&
                  accepted.Specular.Side >> (accepted.Specular.Mips.size()-1) == 4 &&
                  accepted.PreparationRecipe == EnvironmentPreparationRecipe && !panel.Dirty(),
              "Preparation failed complete mips or dirtied authored history");
        ImGui::SetWindowPos("Scene Settings", {20, 20}, ImGuiCond_Always);
        ImGui::SetWindowSize("Scene Settings", {760, 650}, ImGuiCond_Always);
        const auto settings = m_Editor.m_EditorScene->Presentation();
        a.m_ShowSceneSettings = true;
        a.m_PresentationScene = m_Editor.m_EditorScene->GetIdentity();
        a.m_ScenePresentationDraft = settings;
        m_ImportPhase = 213;
        return;
    }
    if (m_ImportPhase == 215)
    {
        Check(a.m_ScenePresentationDraft.Environment.Asset ==
                  "Native/Environments/NewEnvironment.henv",
              "Native scene environment named selector failed");
        a.m_ScenePresentationDraft.Environment.Yaw = glm::radians(90.f);
        a.m_ScenePresentationDraft.Environment.Gain = .75f;
        m_ImportPhase = 216;
        return;
    }
    if (m_ImportPhase == 217)
    {
        auto scene = m_Editor.m_EditorScene;
        auto instance = scene->Presentation().Environment;
        Check(instance.Asset == "Native/Environments/NewEnvironment.henv" && instance.Gain == .75f,
              "Native scene environment Apply did not author values");
        a.m_ActiveDocument = EditorDocument::Scene;
        Check(a.UndoRedo(false) && scene->Presentation().Environment.Asset.empty() &&
                  a.UndoRedo(true) && scene->Presentation().Environment == instance,
              "Scene environment Undo/Redo");
        auto state = SceneSerializer(scene).CaptureAuthoredState();
        Check(m_Editor.SaveScene() && m_Editor.OpenScene(m_Editor.m_EditorScenePath) &&
                  SceneSerializer(m_Editor.m_EditorScene).CaptureAuthoredState() == state,
              "Scene environment save/reopen");
        auto source = assets->Root() / "Native/EnvironmentSource.hdr",
             offline = assets->Root() / "Native/EnvironmentSource.offline";
        std::filesystem::rename(source, offline);
        Check(m_Editor.OnScenePlay(true),
              "Accepted lighting required HDR source or script SDK for Play");
        m_Editor.OnSceneStop();
        std::filesystem::rename(offline, source);
        Check(SceneSerializer(m_Editor.m_EditorScene).CaptureAuthoredState() == state,
              "Environment Play/Stop changed authored settings");
        a.m_ShowSceneSettings = false;
        FileSystem::WriteFileAtomically(source, [&](auto &o) { o << "malformed HDR candidate"; });
        m_ImportPhase = 218;
        return;
    }
    if (m_ImportPhase == 219)
    {
        if (a.m_Tools.Busy())
            return;
        if(a.m_Report.Operation<=m_ActivatedToolReport) {m_ImportPhase=218;return;}
        Check(!a.m_Report.Success && a.m_Report.Output.find("Radiance") != std::string::npos &&
                  Read(assets->Root() / EnvironmentAcceptance(panel.Name())) ==
                      m_NativeEnvironmentAcceptance,
              "Native failed preparation replaced acceptance or hid diagnostics");
        auto bytes =
            FileDocument::Read(Resources::Resolve("Templates/Native/Environment_v1/Neutral.hdr"));
        FileSystem::WriteFileAtomically(
            assets->Root() / "Native/EnvironmentSource.hdr",
            [&](auto &o) { o.write(bytes.data(), std::streamsize(bytes.size())); });
        // Cancellation before process launch is deterministic and uses the same
        // owned native job API as the visible Cancel preparation button.
        a.PrepareEnvironment(std::filesystem::u8path(panel.Name()));
        Check(a.m_Tools.Busy(), "Native preparation cancellation job missing");
        a.m_Tools.Cancel();
        m_ImportPhase = 220;
        return;
    }
    if (m_ImportPhase == 220)
    {
        if (a.m_Tools.Busy())
            return;
        Check(a.m_Report.Outcome == ToolOutcome::Cancelled &&
                  Read(assets->Root() / EnvironmentAcceptance(panel.Name())) ==
                      m_NativeEnvironmentAcceptance,
              "Native cancelled job changed accepted generation");
        m_CloseEnvironment = std::filesystem::u8path(panel.Name());
        a.m_Preferences = m_ImportPreferences;
        m_Editor.m_ActionError.clear();
        Check(EditorGraphicsValid(), "Environment native UI graphics errors");
        std::cout
            << "PASS: native environment ImGui create/HDR selector/quality/save, file undo/redo, "
               "SDK-free prepare job, scene named selection/Apply/history/save/reopen/Play with "
               "HDR unavailable, failure/cancel retention\n";
        m_ImportPhase = 221;
        return;
    }
    if (m_ImportPhase == 221)
    {
        if (m_CloseCycle == 4)
        {
            Check(EditorGraphicsValid(), "Graphics error after document retirement");
            std::cout << "PASS: Material and Environment ImGui title-bar close, repeated reopen, and post-close selection\n";
            if (m_CloseFixture)
            {
                const auto material = "Imported/LiveBasis/materials/21265d1b04b81b51.hmat";
                a.SelectAsset(material);
                Check(a.m_ActiveDocument == EditorDocument::Material && a.SaveActive(),
                      "LiveBasis was not saved as the active document");
                m_Done = true;
                Application::Get().GetWindow().RequestClose();
                return;
            }
            if (BeginNativeCapture()) return;
            m_Done = true;
            Application::Get().Close();
            return;
        }
        if (m_CloseInput == 0)
        {
            const auto material = m_CloseFixture ? "Imported/LiveBasis/materials/21265d1b04b81b51.hmat"
                                                  : "Native/Materials/NewMaterial.hmat";
            a.SelectAsset(m_CloseCycle % 2 == 0 ? m_CloseEnvironment : std::filesystem::path(material));
            if (m_CloseFixture && m_CloseCycle == 1 && !m_CloseCancelDone)
            {
                auto &document = *a.m_Materials.m_Document;
                auto draft = document.Draft();
                Check(std::abs(draft.Roughness - .38f) < .00001f &&
                          draft.Textures[0].Image == "ColorAlphaBasis/images/0.htex" &&
                          draft.Textures[0].S == TextureWrap::ClampToEdge,
                      "Saved texture fixture does not have the expected values");
                draft.Roughness = .51f;
                document.Preview(std::move(draft));
                document.Finish();
            }
            m_CloseInput = 1;
        }
        return;
    }
    if (m_ImportPhase == 222)
    {
        const bool environment = m_CloseCycle % 2 == 0;
        if (m_CloseFixture && m_CloseCycle == 1 && !m_CloseCancelDone)
        {
            Check(a.m_Documents.Pending() && a.m_Documents.Intent() == OperationIntent::CloseMaterial &&
                      a.m_Materials.Dirty(), "Dirty title-bar close lost its guarded material draft");
            m_ImportPhase = 223;
            return;
        }
        Check(!(environment ? panel.HasDocument() : a.m_Materials.HasDocument()),
              "Title-bar close did not retire the document after UI submission");
        Check(a.m_ActiveDocument == EditorDocument::Scene && !a.m_Documents.Pending(),
              "Clean title-bar close did not restore scene commands");
        const auto target = m_Editor.m_EditorScene->GetEntityByUUID(901);
        if (target)
            Check(m_Editor.m_SceneHierarchyPanel.SetSelectedEntity(target) &&
                      m_Editor.m_SceneHierarchyPanel.GetSelectedEntity() == target,
                  "Scene selection failed following document close");
        if (m_CloseFixture)
            Check(m_Editor.m_SceneHierarchyPanel.GetSelectedEntity() &&
                      m_Editor.m_SceneHierarchyPanel.GetSelectedEntity().GetName() == "Saved LiveBasis edit",
                  "Document close changed the selected fixture entity");
        ++m_CloseCycle;
        m_CloseInput = 0;
        m_ImportPhase = 221;
    }
    if (m_ImportPhase == 224 && !a.m_Documents.Pending())
    {
        Check(a.m_Materials.HasDocument() && a.m_Materials.Dirty() &&
                  a.m_ActiveDocument == EditorDocument::Material &&
                  std::abs(a.m_Materials.m_Document->Draft().Roughness - .51f) < .00001f,
              "Cancel lost the material draft or its active document");
        Check(a.UndoRedo(false) && !a.m_Materials.Dirty(), "Cancelled close damaged material undo");
        m_CloseCancelDone = true;
        m_CloseInput = 0;
        m_ImportPhase = 221;
    }
}
void DrawEnvironmentWorkflow()
{
    auto &a = *m_Editor.m_Authoring;
    if (m_ImportPhase == 223)
    {
        auto &stack = ImGui::GetCurrentContext()->OpenPopupStack;
        if (!stack.empty() && stack.back().Window)
        {
            auto *window = stack.back().Window;
            if (ActivateWorkflowItem(window, window->GetID("Cancel")))
                m_ImportPhase = 224;
        }
        return;
    }
    if (m_ImportPhase == 221)
    {
        if (m_CloseInput == 0)
            return;
        if (m_CloseFixture && m_CloseCycle == 0 && m_CloseInput == 1)
        {
            const auto *assetsWindow = ImGui::FindWindowByName("Content Browser");
            Check(assetsWindow && assetsWindow->DockId && assetsWindow->DockTabIsVisible &&
                      !m_Editor.m_ShowStats, "Fresh editor workspace hid Assets behind a diagnostics tab");
        }
        const bool environment = m_CloseCycle % 2 == 0;
        auto *window = ImGui::FindWindowByName(environment ? "###Environment" : "###Material");
        Check(window && window->Active, "Document close input window failed to open");
        if (m_CloseInput == 1 && window->DockIsActive)
        {
            // The title-bar fixture exercises the floating window chrome. Explicitly
            // detach this document as an artist can, before aiming at its title bar.
            ImGui::DockContextQueueUndockWindow(ImGui::GetCurrentContext(),window);
            return;
        }
        if (m_CloseInput == 1 && MetalEditorTest())
        {
            // Cocoa's visible GLFW window can overwrite synthetic cursor input
            // with the native pointer. Activate the actual title-bar widget
            // through ImGui's menu-layer navigation on this backend.
            const auto id = window->GetID("#CLOSE");
            ImGui::FocusWindow(window);
            auto &context = *ImGui::GetCurrentContext();
            context.NavInitRequest = false;
            ImGui::SetNavID(id, ImGuiNavLayer_Menu, window->NavRootFocusScopeId, ImRect(0, 0, 0, 0));
            ImGui::ActivateItem(id);
#ifdef HZ_PLATFORM_MACOS
            if (m_CloseFixture && !environment && std::getenv("HAZEL_EDITOR_CAPTURE") && !m_NativeCapture)
                m_NativeCapture = static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting();
#endif
            m_CloseInput = 3;
            return;
        }
        const auto bar = window->TitleBarRect();
        const auto padding = ImGui::GetStyle().FramePadding;
        const float fontSize = window->CalcFontSize();
        const glm::vec2 closeCenter{bar.Max.x - padding.x - fontSize / 2, bar.Min.y + padding.y + fontSize / 2};
        if (m_CloseInput == 1)
        {
            ImGui::FocusWindow(window);
            ImGui::BringWindowToDisplayFront(window);
            QueueWorkflowPointer(window, closeCenter, 1);
        }
        else if (m_CloseInput == 2)
            QueueWorkflowPointer(window, closeCenter, 0);
        else
        {
            Check(bool(a.m_QueuedDocumentAction), "ImGui title-bar click did not request close");
            Check(environment ? a.m_Environments.HasDocument() : a.m_Materials.HasDocument(),
                  "Close retired the document inside ImGui");
            m_ImportPhase = 222;
        }
        ++m_CloseInput;
        return;
    }
    auto activate = [&](const char *windowName, const char *button) {
        auto w = ImGui::FindWindowByName(windowName);
        Check(w && w->Active, std::string("Environment UI owner missing at phase ") +
                                  std::to_string(m_ImportPhase) + ": " + windowName);
        return ActivateWorkflowItem(w,w->GetID(button));
    };
    auto picker = [&](const char *windowName, const char *key) {
        auto w = ImGui::FindWindowByName(windowName);
        Check(w && w->Active, "Environment named selector owner missing");
        if(std::string(windowName)=="Scene Settings") {
            const auto childID=w->GetID("Scene settings fields");ImGuiWindow* fields=nullptr;
            for(auto* child:w->DC.ChildWindows)if(child->ChildId==childID)fields=child;
            Check(fields&&fields->Active,"Scene Settings scrolling field owner missing");w=fields;
        }
        if (w->Hidden || w->SkipItems)
            return false;
        auto row = ImHashStr(key, 0, w->ID), table = ImHashStr("##property", 0, row);
        return ActivateWorkflowProperty(w,table);
    };
    auto select = [&](const std::vector<AssetPickerState::Choice> &choices,
                      const std::filesystem::path &path) {
        auto &stack = ImGui::GetCurrentContext()->OpenPopupStack;
        Check(!stack.empty() && stack.back().Window, "Environment named selector popup missing");
        auto w = stack.back().Window;
        if (w->Hidden || w->SkipItems)
            return false;
        auto it =
            std::find_if(choices.begin(), choices.end(), [&](auto &c) { return c.Path == path; });
        Check(it != choices.end(), "Environment selector omitted owned asset");
        auto seed = ImHashStr(it->Path.generic_u8string().c_str(), 0, w->ID);
        if(!FocusWorkflowWindow(w))return false;
        ImGui::ActivateItem(ImHashStr("##material-choice", 0, seed));
        m_ImportWait = 2;
        return true;
    };
    const char *window = "Environment: Native/Environments/NewEnvironment.henv###Environment";
    if (m_ImportPhase == 201)
    {
        if (picker("Create environment", "source"))
            m_ImportPhase = 202;
    }
    else if (m_ImportPhase == 202 && !m_ImportWait)
    {
        if (select(a.m_Environments.m_Picker.Choices, "Native/EnvironmentSource.hdr"))
            m_ImportPhase = 203;
    }
    else if (m_ImportPhase == 203 && !m_ImportWait)
    {
        if (activate("Create environment", "Create"))
            m_ImportPhase = 204;
    }
    else if (m_ImportPhase == 205)
    {
        if (activate(window, "Preparation quality"))
            m_ImportPhase = 206;
    }
    else if (m_ImportPhase == 206 && !m_ImportWait)
    {
        auto w = ImGui::FindWindowByName(window);
        auto tree = ImHashStr("Preparation quality", 0, w->ID), row = ImHashStr("samples", 0, tree),
             table = ImHashStr("##property", 0, row);
        if(ActivateWorkflowProperty(w,table))m_ImportPhase = 207;
    }
    else if (m_ImportPhase == 207 && !m_ImportWait)
    {
        auto &stack = ImGui::GetCurrentContext()->OpenPopupStack;
        Check(!stack.empty() && stack.back().Window, "Environment quality combo missing");
        auto w = stack.back().Window;
        if (!w->Hidden && !w->SkipItems)
        {
            if(!FocusWorkflowWindow(w))return;
            ImGui::ActivateItem(w->GetID("256"));
            m_ImportWait = 2;
            m_ImportPhase = 208;
        }
    }
    else if (m_ImportPhase == 209)
    {
        if (activate(window, "Save"))
            m_ImportPhase = 210;
    }
    else if (m_ImportPhase == 211)
    {
        if (activate(window, "Prepare lighting"))
            m_ImportPhase = 212;
    }
    else if (m_ImportPhase == 213)
    {
        if (picker("Scene Settings", "environment"))
            m_ImportPhase = 214;
    }
    else if (m_ImportPhase == 214 && !m_ImportWait)
    {
        if (select(a.m_EnvironmentPicker.Choices, "Native/Environments/NewEnvironment.henv"))
            m_ImportPhase = 215;
    }
    else if (m_ImportPhase == 216)
    {
        if (activate("Scene Settings", "Apply scene settings"))
            m_ImportPhase = 217;
    }
    else if (m_ImportPhase == 218)
    {
        if (activate(window, "Prepare lighting"))
            m_ImportPhase = 219;
    }
}
