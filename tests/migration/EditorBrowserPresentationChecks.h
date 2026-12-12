ImGuiID m_BrowserCaptureHook = 0;
std::filesystem::path m_BrowserGLCapture;

// Uses the same copied project and window dimensions for matched Metal stills.
// The OpenGL run replays finalized native draw data into an owned framebuffer.
bool BrowserCapture(const std::string& name)
{
    const auto record = FileSystem::GetEnvironmentPath("HAZEL_EDITOR_RECORD");
    if (record.empty())
        return true;
    if (MetalEditorTest())
        return SpriteCapture(name);
    const auto file = record / (name + ".ppm");
    if (!std::filesystem::exists(file))
    {
        std::filesystem::create_directories(record);
        if (!m_BrowserCaptureHook)
        {
            ImGuiContextHook hook;
            hook.Type = ImGuiContextHookType_RenderPost;
            hook.UserData = this;
            hook.Callback = [](ImGuiContext*, ImGuiContextHook* installed) {
                auto& runner = *static_cast<EditorWorkflowSmoke*>(installed->UserData);
                if (!runner.m_BrowserGLCapture.empty())
                {
                    runner.CaptureEditorOpenGLFrame(runner.m_BrowserGLCapture);
                    runner.m_BrowserGLCapture.clear();
                }
            };
            m_BrowserCaptureHook = ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
        }
        m_BrowserGLCapture = file;
        return false;
    }
    return true;
}

void BrowserLayout(ImGuiWindow* window, ImVec2 position, ImVec2 size)
{
    const auto origin = ImGui::GetMainViewport()->Pos;
    ImGui::SetWindowPos(window, {origin.x + position.x, origin.y + position.y});
    ImGui::SetWindowSize(window, size);
}

void BrowserPresentation()
{
    auto& browser = *m_Editor.m_ContentBrowserPanel;
    auto* window = ImGui::FindWindowByName("Content Browser");
    if (!window || !window->Active)
        return;
    const auto frame = ++m_GalleryFrames;
    if (frame == 1)
    {
        auto* native = static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow());
        glfwSetWindowSize(native, 1280, 800);
        ImGui::DockContextProcessUndockWindow(ImGui::GetCurrentContext(), window);
        BrowserLayout(window, {220,395}, {840,395});
        Check(browser.Restore("Textures", "", 0, 80), "Cannot restore SpriteEditing browser");
        float x = 1, y = 1;
        glfwGetWindowContentScale(native, &x, &y);
        std::cout << "Browser display scale " << x << " x " << y << '\n';
    }
    if (frame >= 24 && frame < 32)
        BrowserCapture("wide");
    if (frame == 32)
        BrowserLayout(window, {220,275}, {215,515});
    if (frame >= 42 && frame < 48)
    {
        auto* results = SpriteChild(window, "/Asset entries");
        Check(browser.m_LastColumns == 1 && results && results->ScrollMax.x == 0,
              "Narrow browser must have one column and no horizontal scrolling");
        BrowserCapture("narrow");
    }
    if (frame == 48)
    {
        BrowserLayout(window, {220,395}, {840,395});
        Check(browser.Restore("Textures", "", 0, 80, true), "Cannot restore SpriteEditing list");
    }
    if (frame >= 60 && frame < 68)
        BrowserCapture("list");
    if (frame == 68)
        browser.Reveal(browser.m_BaseDirectory / "Textures/Tree.png");
    if (frame == 74)
    {
        auto& nav = *ImGui::GetCurrentContext();
        auto* results = SpriteChild(window, "/Asset entries");
        Check(results && nav.NavWindow == results &&
            nav.NavId == ImHashStr("##file", 0, results->GetID("Textures/Tree.png")) &&
            results->Scroll.y > 0 &&
            ImGui::WindowRectRelToAbs(results, results->NavRectRel[ImGuiNavLayer_Main]).Overlaps(results->ClipRect),
            "Reveal did not focus and scroll the offscreen Tree tile");
        auto* sidebar = ImGui::FindWindowByName("Scene Hierarchy");
        Check(sidebar && sidebar->DockId, "Native sidebar dock is unavailable");
        ImGui::DockBuilderDockWindow("Content Browser", sidebar->DockId);
        ImGui::SetWindowFocus("Content Browser");
        Check(browser.Restore("Textures", "", 0, 80), "Cannot restore narrow dock");
        ImGui::SetScrollY(results, 0);
    }
    if (frame >= 84 && frame < 90)
    {
        Check(window->DockId && browser.m_LastColumns == 1, "Narrow dock did not retain a single column");
        BrowserCapture("docked-narrow");
    }
    const bool testDetached = std::getenv("HAZEL_TEST_PRIMARY_DISPLAY") != nullptr;
    if (testDetached && frame == 90)
    {
        int x, y, width, height;
        glfwGetMonitorWorkarea(glfwGetPrimaryMonitor(), &x, &y, &width, &height);
        auto* main = static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow());
        glfwRestoreWindow(main);
        glfwSetWindowPos(main, x + 4, y + 32);
        glfwSetWindowSize(main, width / 2 - 16, std::min(720, height - 64));
        ImGui::DockContextProcessUndockWindow(ImGui::GetCurrentContext(), window);
        ImGui::SetWindowSize(window, {float(width / 2 - 32), float(std::min(600, height - 64))});
        ImGui::SetWindowPos(window, {float(x + width / 2 + 8), float(y + 32)});
        ImGui::FocusWindow(window);
    }
    if (testDetached && frame == 102)
    {
        Check(window->Viewport && window->Viewport != ImGui::GetMainViewport() &&
              window->Viewport->PlatformHandle && window->Viewport->DpiScale > 0,
              "Detached Content Browser did not acquire a native window");
        auto* hierarchy = ImGui::FindWindowByName("Scene Hierarchy");
        Check(hierarchy && hierarchy->DockId, "Hierarchy dock retired during detachment");
        ImGui::DockBuilderDockWindow("Content Browser", hierarchy->DockId);
        ImGui::FocusWindow(window);
    }
    if (frame == (testDetached ? 115 : 90))
    {
        if (testDetached)
        {
            Check(window->DockId && window->Viewport == ImGui::GetMainViewport(),
                  "Content Browser did not return to the main viewport");
            std::cout << "PASS: primary-display Content Browser native detach and redock\n";
        }
        Check(EditorGraphicsValid(), "Browser presentation produced a graphics error");
        std::cout << "PASS: matched SpriteEditing layouts, single-column overflow and offscreen reveal\n";
        m_Done = true;
        Application::Get().GetWindow().RequestClose();
    }
}

void BrowserJourney()
{
    auto& browser = *m_Editor.m_ContentBrowserPanel;
    auto& a = *m_Editor.m_Authoring;
    auto& nav = *ImGui::GetCurrentContext();
    auto* window = ImGui::FindWindowByName("Content Browser");
    if (!window || !window->Active)
        return;
    auto* results = SpriteChild(window, "/Asset entries");
    const auto root = browser.m_BaseDirectory;
    const auto first = root / "Incoming/A/Review.glb";
    const auto second = root / "Incoming/B/Review.glb";
    const auto published = root / "Incoming/B/Imported/Review/Model.hprefab";
    const auto missing = root / "Incoming/Recovery/Published/Model.hprefab";
    const auto broken = root / "Incoming/Recovery/Damaged Rook.gltf";
    const auto entryFor = [&](const std::filesystem::path& path) {
        return std::find_if(browser.m_Entries.begin(), browser.m_Entries.end(),
            [&](const auto& entry) { return entry.Path == path; });
    };
    if (++m_GalleryFrames == 1)
        m_ImportStarted = std::chrono::steady_clock::now();
    Check(std::chrono::steady_clock::now() - m_ImportStarted < std::chrono::seconds(85),
          "Content Browser journey timed out at stage " + std::to_string(m_GalleryStep));
    if (m_ImportWait)
    {
#ifdef HZ_PLATFORM_MACOS
        if (MetalEditorTest() && std::getenv("HAZEL_EDITOR_RECORD") && m_GalleryFrames % 3 == 0 &&
            m_CloseCaptures.size() < 120 && (m_CloseCaptures.empty() || m_CloseCaptures.back()->Completed))
            m_CloseCaptures.push_back(static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting());
#endif
        --m_ImportWait;
        return;
    }
    const auto tap = [&](ImGuiKey key) {
        nav.IO.AddKeyEvent(key, true);
        nav.IO.AddKeyEvent(key, false);
    };
    const auto advance = [&](unsigned wait = 5) {
        ++m_GalleryStep;
        std::cout << "Browser journey stage " << m_GalleryStep << std::endl;
        m_ImportWait = wait;
    };
    const auto popup = [&]() -> ImGuiWindow* {
        return nav.OpenPopupStack.empty() ? nullptr : nav.OpenPopupStack.back().Window;
    };
    const auto search = [&]() { return ActivateWorkflowItem(window, window->GetID("##search")); };
    const auto import = [&]() {
        auto* dialog = ImGui::FindWindowByName("Import glTF");
        return dialog && dialog->Active && ActivateWorkflowItem(dialog, dialog->GetID("Import"));
    };
    const auto viewport = [&]() { return ImGui::FindWindowByName("Viewport"); };
    const auto viewportPoint = [&]() {
        return glm::vec2(m_Editor.m_ViewportBounds[0]) + glm::vec2(160,100);
    };

    switch (m_GalleryStep)
    {
    case 0:
    {
        glfwSetWindowSize(static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow()), 1280, 800);
        ImGui::DockContextProcessUndockWindow(ImGui::GetCurrentContext(), window);
        BrowserLayout(window, {220,355}, {840,435});
        const auto asset = entryFor(missing);
        Check(asset != browser.m_Entries.end() && !asset->MissingSource.empty() && !asset->Manifest.empty(),
              "Accepted prefab did not retain its identity and report the missing original");
        Check(entryFor(first) != browser.m_Entries.end() && entryFor(second) != browser.m_Entries.end(),
              "Fixture duplicate sources disappeared");
        browser.Reveal(missing);
        advance(10);
        break;
    }
    case 1:
        Check(nav.NavWindow == results, "Reveal did not focus the accepted prefab");
        tap(ImGuiKey_Enter);
        advance(10);
        break;
    case 2:
        Check(a.m_PrefabScene && a.m_PrefabReference == "Incoming/Recovery/Published/Model.hprefab",
              "Enter did not open the accepted prefab with a missing original");
        if (BrowserCapture("00-existing-prefab"))
        {
            a.ClosePrefab();
            browser.Reveal(broken);
            advance(10);
        }
        break;
    case 3:
        Check(nav.NavWindow == results, "Reveal did not focus first import");
        if (BrowserCapture("01-needs-import"))
        {
            tap(ImGuiKey_Enter);
            advance();
        }
        break;
    case 4:
        Check(a.m_ShowImport, "Enter did not open the focused first import: " + browser.m_Selected.generic_u8string());
        if (import())
            advance();
        break;
    case 5:
        if (a.m_Tools.Busy() || !browser.m_ImportStatus.count(broken))
            break;
        Check(!a.m_Report.Success && entryFor(broken) != browser.m_Entries.end(),
              "Failed first import removed the recoverable source");
        a.m_ShowImport = false;
        a.m_Console.Visible = false;
        Check(browser.Restore(".", "Incoming", 0, 80), "Cannot open mixed search");
        advance(16);
        break;
    case 6:
        if (!BrowserCapture("02-mixed-states"))
            break;
        if (search())
            advance();
        break;
    case 7:
        // Use the active text widget. The query is then committed by Tab.
        Check(nav.ActiveId == window->GetID("##search"), "Search did not get keyboard focus");
        nav.IO.AddKeyEvent(nav.IO.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl, true);
        tap(ImGuiKey_A);
        nav.IO.AddKeyEvent(nav.IO.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl, false);
        advance(1);
        break;
    case 8:
        nav.IO.AddInputCharactersUTF8("Review");
        advance();
        break;
    case 9:
        Check(browser.Search() == "Review", "Search text did not reach the native input");
        if (nav.NavWindow != results)
        {
            tap(ImGuiKey_Tab);
            m_ImportWait = 3;
            break;
        }
        Check(browser.m_Selected == first && !a.m_ShowImport, "Tab did not focus the first duplicate without opening it");
        if (BrowserCapture("03-keyboard-results"))
        {
            tap(ImGuiKey_RightArrow);
            advance();
        }
        break;
    case 10:
        Check(browser.m_Selected == second, "Right Arrow did not move to the second duplicate");
        if (ActivateWorkflowItem(window, window->GetID("View")))
            advance();
        break;
    case 11:
        if (auto* view = popup(); view && view->Active && ActivateWorkflowItem(view, view->GetID("List")))
            advance();
        break;
    case 12:
    {
        Check(browser.ListView() && browser.m_Selected == second, "Changing view lost selected duplicate");
        if (auto* view = popup(); view && view->Active &&
            ActivateWorkflowProperty(view, ImHashStr("##property", 0, view->GetID("size"))))
            advance();
        break;
    }
    case 13:
        tap(ImGuiKey_RightArrow);
        advance();
        break;
    case 14:
        Check(browser.Thumbnail() > 80 && browser.m_Selected == second, "Tile density change lost value or selection");
        // Escape deactivates the slider, then closes the view menu.
        if (popup())
        {
            tap(ImGuiKey_Escape);
            m_ImportWait = 3;
            break;
        }
        if (BrowserCapture("04-list-selection"))
            advance();
        break;
    case 15:
        if (nav.NavWindow != results)
        {
            tap(ImGuiKey_Tab);
            m_ImportWait = 3;
            break;
        }
        Check(browser.m_Selected == second && !a.m_ShowImport, "Returning from View changed the active duplicate");
        tap(ImGuiKey_Enter);
        advance();
        break;
    case 16:
        Check(a.m_ShowImport && std::filesystem::u8path(a.m_ImportSource) == second,
              "Enter opened the wrong source");
        if (BrowserCapture("05-import-dialog") && import())
            advance();
        break;
    case 17:
        if (a.m_Tools.Busy() || browser.m_Selected != published)
            break;
        Check(a.m_Report.Success && browser.Search().empty() && browser.TypeFilter() == 0 &&
              entryFor(first) != browser.m_Entries.end() && entryFor(second) == browser.m_Entries.end() &&
              entryFor(published.parent_path() / "Import.himport") == browser.m_Entries.end(),
              "Publication hid the wrong source or left generated metadata visible");
        a.m_Console.Visible = false;
        advance(12);
        break;
    case 18:
    {
        Check(results && nav.NavWindow == results && nav.NavId ==
            ImHashStr("##file", 0, results->GetID("Incoming/B/Imported/Review/Model.hprefab")),
            "Published asset did not get keyboard focus");
        if (!BrowserCapture("06-published"))
            break;
        const auto rect = ImGui::WindowRectRelToAbs(results, results->NavRectRel[ImGuiNavLayer_Main]);
        const auto center = rect.GetCenter();
        m_SpriteJourney.PressPoint = {center.x, center.y};
        QueueWorkflowPointer(results, m_SpriteJourney.PressPoint, 1);
        m_GalleryPickerFrames = unsigned(m_Editor.m_EditorScene->GetAllEntitiesWith<MeshRendererComponent>().size());
        advance(0);
        break;
    }
    case 19:
        QueueWorkflowPointer(results, m_SpriteJourney.PressPoint + glm::vec2(30,0));
        advance(0);
        break;
    case 20:
        if (!ImGui::GetDragDropPayload())
        {
            QueueWorkflowPointer(results, m_SpriteJourney.PressPoint + glm::vec2(30,0));
            break;
        }
        Check(ImGui::GetDragDropPayload()->IsDataType("CONTENT_BROWSER_ITEM"), "Drag changed payload type");
        QueueWorkflowPointer(viewport(), viewportPoint());
        advance(0);
        break;
    case 21:
        QueueWorkflowPointer(viewport(), viewportPoint());
        if (BrowserCapture("07-drag-to-viewport"))
            advance(0);
        break;
    case 22:
        QueueWorkflowPointer(viewport(), viewportPoint(), 0);
        advance(8);
        break;
    case 23:
        Check(m_Editor.m_EditorScene->GetAllEntitiesWith<MeshRendererComponent>().size() > m_GalleryPickerFrames,
              "Viewport did not instantiate the published prefab from the tile payload");
        if (BrowserCapture("08-instantiated"))
        {
            Check(EditorGraphicsValid(), "Browser walkthrough produced a graphics error");
            Check(m_Editor.SaveScene(), "Cannot save the disposable scene after the viewport drop");
            std::cout << "PASS: prefab open, keyboard search, Tab, arrows, density, failed first import, publication, reveal and viewport drop\n";
            m_Done = true;
            Application::Get().Close();
        }
        break;
    }
}
