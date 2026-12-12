// Native widgets and runtime, using the runner's disposable copy of SpriteEditing.
struct SpriteJourney
{
    unsigned Stage = 0, PlaybackSamples = 0, RegionInputStep = 0;
    uint32_t OriginalX = 0;
    SceneTarget Retired{};
    glm::vec2 PressPoint{};
    ImGuiID NumericField = 0;
    bool ClosePressed = false;
    std::set<size_t> PlayedFrames;
    std::string OriginalSheet, OriginalScene;
    std::vector<double> FrameTimes;
    std::chrono::steady_clock::time_point Previous{};
} m_SpriteJourney;

struct WorkflowPointerInput
{
    ImGuiID Viewport = 0, Hook = 0;
    glm::vec2 Position{};
    int Button = -1;
} m_WorkflowPointer;

void OnDetach() override
{
    if (auto *context = ImGui::GetCurrentContext())
    {
        if (m_WorkflowPointer.Hook)
            ImGui::RemoveContextHook(context, m_WorkflowPointer.Hook);
        if (m_BrowserCaptureHook)
            ImGui::RemoveContextHook(context, m_BrowserCaptureHook);
    }
}

void QueueWorkflowPointer(ImGuiWindow *window, glm::vec2 position, int button = -1)
{
    auto &pointer = m_WorkflowPointer;
    if (!pointer.Hook)
    {
        ImGuiContextHook hook;
        hook.Type = ImGuiContextHookType_NewFramePre;
        hook.UserData = &pointer;
        hook.Callback = [](ImGuiContext *context, ImGuiContextHook *self)
        {
            auto &input = *static_cast<WorkflowPointerInput *>(self->UserData);
            if (!input.Viewport) return;
            // GLFW supplies the physical pointer before NewFrame. Replace that
            // sample only for the frame driven by the native-widget test.
            auto &queue = context->InputEventsQueue;
            for (int i = queue.Size - 1; i >= 0; --i)
                if (queue[i].Type == ImGuiInputEventType_MousePos || queue[i].Type == ImGuiInputEventType_MouseViewport)
                    queue.erase(queue.Data + i);
            context->IO.AddMouseViewportEvent(input.Viewport);
            context->IO.AddMousePosEvent(input.Position.x, input.Position.y);
            if (input.Button >= 0) context->IO.AddMouseButtonEvent(0, input.Button != 0);
            input.Viewport = 0;
            input.Button = -1;
        };
        pointer.Hook = ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
    }
    pointer.Viewport = window->Viewport->ID;
    pointer.Position = position;
    pointer.Button = button;
}

bool SpriteCapture(const std::string &name)
{
#ifdef HZ_PLATFORM_MACOS
    if (MetalEditorTest() && std::getenv("HAZEL_EDITOR_RECORD"))
    {
        auto &capture = m_BrowserCaptures[name];
        if (!capture) capture = static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting();
        return capture->Completed;
    }
#else
    (void)name;
#endif
    return true;
}
ImGuiWindow *SpriteChild(ImGuiWindow *root, const char *label)
{
    for (auto *window : ImGui::GetCurrentContext()->Windows)
        if (window->Active && window->RootWindow == root->RootWindow &&
            std::string_view(window->Name).find(label) != std::string_view::npos)
            return window;
    return nullptr;
}
void SpriteJourneyRelaunch()
{
    auto &editor = m_Editor;
    auto &journey = m_SpriteJourney;
    auto &a = *editor.m_Authoring;
    const AnimationReference expected{"Textures/Lanterns.hsprites", 0x201};
    if (m_Frame == 1)
    {
        glfwSetWindowSize(static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow()), 1280, 800);
        Check(editor.m_EditorScenePath.filename() == "Meadow.hazel", "Relaunch did not restore Meadow");
        auto entity = editor.m_EditorScene->GetEntityByUUID(24);
        Check(entity && entity.GetName() == "Seed0" && entity.HasComponent<SpriteAnimationComponent>() &&
              entity.GetComponent<SpriteAnimationComponent>().DefaultClip == expected,
              "Saved Seed0 clip assignment did not survive relaunch");
        auto assets = editor.m_EditorScene->GetAssets();
        const auto sheet = assets->Sheet(expected.Sheet);
        const auto &clip = sheet->Clip(expected.Clip);
        Check(sheet->Region(0x102).Rect.X == 11 && sheet->Region(0x102).Pivot == glm::vec2(.5f) &&
              clip.Frames.size() == 5 && clip.Frames[0].Region == 0x103 &&
              clip.Frames[1].Region == 0x104 && clip.Frames[2].Region == 0x102 &&
              clip.Frames[2].Duration == .25 && clip.Frames[4].Region == 0x102 && clip.Loop,
              "Saved packed IDs, region geometry, pivot, order or duration differ from the authored version");
        a.GuardPlay(false);
        return;
    }
    if (editor.m_SceneState != EditorLayer::SceneState::Play)
    {
        Check(m_Frame < 15, "Relaunch could not start Play: " + editor.m_ActionError);
        return;
    }
    auto entity = editor.m_ActiveScene->GetEntityByUUID(24);
    const auto &animation = entity.GetComponent<SpriteAnimationComponent>();
    Check(animation.Error.empty() && animation.Resolved && animation.Playback.Playing,
          "Seed0 animation did not start");
    const auto &clip = animation.Resolved->Definition();
    SpritePlayback oracle;
    oracle.Scrub(clip, animation.Playback.Time);
    const auto *sprite = editor.m_ActiveScene->RenderedSprite(entity);
    Check(oracle.Frame == animation.Playback.Frame && sprite &&
          sprite == animation.Resolved->Frames[oracle.Frame].get(),
          "Saved scene displayed a different frame from SpritePlayback");
    journey.PlayedFrames.insert(oracle.Frame);
    if (m_Frame % 4 == 0 && journey.PlaybackSamples < 28 &&
        SpriteCapture("play-" + std::to_string(100 + journey.PlaybackSamples)))
        ++journey.PlaybackSamples;
    if (journey.PlayedFrames.size() < clip.Frames.size() || journey.PlaybackSamples < 28)
        return;
    Check(EditorGraphicsValid(), "Saved playback produced a graphics validation error");
    std::cout << "PASS: saved Meadow relaunched, Seed0 resolved all five timed frames in Play\n";
    editor.OnSceneStop();
    m_Done = true;
    Application::Get().GetWindow().RequestClose();
}
void SpriteAuthoringWorkflow()
{
    auto &editor = m_Editor;
    auto &a = *editor.m_Authoring;
    auto &panel = a.m_Sprites;
    auto &journey = m_SpriteJourney;
    ++m_Frame;
    Check(m_Frame < 800, "Sprite authoring timed out at stage " + std::to_string(journey.Stage));
    if (m_CloseRelaunch)
    {
        SpriteJourneyRelaunch();
        return;
    }
    const auto sheetPath = editor.m_ProjectPath.parent_path() / "Assets/Textures/Lanterns.hsprites";
    if (m_Frame == 1)
    {
        glfwSetWindowSize(static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow()), 1280, 800);
        Check(editor.OpenScene(sheetPath.parent_path().parent_path() / "Scenes/Meadow.hazel"), "Could not open Meadow");
        auto target = editor.m_EditorScene->GetEntityByUUID(24);
        Check(target && target.GetName() == "Seed0" && editor.m_SceneHierarchyPanel.SetSelectedEntity(target),
              "Could not select Seed0");
        a.SelectAsset(sheetPath);
        journey.OriginalSheet = Read(sheetPath);
        journey.OriginalScene = Read(editor.m_EditorScenePath);
        return;
    }
    auto &io = ImGui::GetIO();
    auto *window = ImGui::FindWindowByName("###Sprite Sheet");
    const auto *main = ImGui::GetMainViewport();
    const auto now = std::chrono::steady_clock::now();
    if (journey.Previous != std::chrono::steady_clock::time_point{})
        journey.FrameTimes.push_back(std::chrono::duration<double, std::milli>(now - journey.Previous).count());
    journey.Previous = now;
    auto advance = [&] { ++journey.Stage; };
    auto activate = [&](ImGuiWindow *owner, const char *label) {
        return ActivateWorkflowItem(owner, owner->GetID(label));
    };
    auto mouse = [&](ImGuiWindow *owner, glm::vec2 p, int button = -1) {
        QueueWorkflowPointer(owner, p, button);
    };
    auto fitWindow = [&](ImGuiWindow *owner, ImVec2 position, ImVec2 size) {
        ImGui::SetWindowPos(owner, {main->Pos.x + position.x, main->Pos.y + position.y}, ImGuiCond_Always);
        ImGui::SetWindowSize(owner, size, ImGuiCond_Always);
    };
    if (m_Frame < 5) return;
    if (journey.Stage <= 31)
    {
        Check(window && window->Active && panel.HasDocument() && panel.m_Texture,
              "Native Lanterns canvas did not render: " + panel.m_Error);
        if (m_Frame == 5)
        {
            panel.RestoreSelection(0x102, 0x201, true);
            ImGui::FocusWindow(window);
            int x = 0, y = 0;
            auto *native = static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow());
            glfwGetFramebufferSize(native, &x, &y);
            std::cout << "Sprite fixture framebuffer " << x << 'x' << y
                      << ", native content scale " << Application::Get().GetWindow().GetContentScale() << '\n';
        }
        const bool narrow = journey.Stage >= 28 && journey.Stage <= 29;
        fitWindow(window, narrow ? ImVec2(20, 50) : ImVec2(145, 56), narrow ? ImVec2(525, 690) : ImVec2(990, 690));
        auto &sheet = panel.m_Document->Draft();
        auto &clip = sheet.Clips.front();
        const auto &region = sheet.Region(0x102);
        auto *canvas = SpriteChild(window, "/Pixel canvas_");
        auto *cards = SpriteChild(window, "/Filmstrip_");
        auto *workspace = SpriteChild(window, "/Sheet workspace_");
        auto *properties = SpriteChild(window, "/Region properties_");
        Check(canvas && cards && workspace, "Sprite workspace children were not laid out");
        const auto canvasStart = canvas->DC.CursorStartPos;
        const glm::vec2 regionPoint = glm::vec2(canvasStart.x, canvasStart.y) + panel.m_Pan +
            (glm::vec2(region.Rect.X, region.Rect.Y) + 12.f) * panel.m_Zoom;
        const auto cardsStart = cards->DC.CursorStartPos;
        const glm::vec2 firstCard{cardsStart.x + 28.f, cardsStart.y + 32.f};
        const float stride = cards->CalcFontSize() * 8.4f + ImGui::GetStyle().ItemSpacing.x;
        const auto clipScope = ImHashStr(SpriteIDText(clip.ID).c_str(), 0, workspace->ID);
        auto activateClip = [&](const char *label) {
            return ActivateWorkflowItem(workspace, ImHashStr(label, 0, clipScope));
        };
        auto activateSheet = [&](const char *label) {
            const auto scope = ImHashStr(std::to_string(panel.Identity()).c_str(), 0, window->ID);
            return ActivateWorkflowItem(window, ImHashStr(label, 0, scope));
        };
        switch (journey.Stage)
        {
        case 0:
            if (m_Frame < 12 || !SpriteCapture("00-workspace")) return;
            if (std::getenv("HAZEL_TEST_SPRITE_BASELINE"))
            {
                m_Done = true;
                Application::Get().GetWindow().RequestClose();
                return;
            }
            journey.OriginalX = region.Rect.X;
            mouse(canvas, regionPoint);
            advance();
            break;
        case 1:
            ImGui::FocusWindow(canvas);
            ImGui::BringWindowToDisplayFront(window);
            journey.PressPoint = regionPoint;
            mouse(canvas, journey.PressPoint, 1);
            advance();
            break;
        case 2:
            if (panel.m_Gesture != 2)
            {
                const auto &context = *ImGui::GetCurrentContext();
                std::cerr << "Pointer probe " << io.MousePos.x << ',' << io.MousePos.y
                          << ", expected " << regionPoint.x << ',' << regionPoint.y
                          << ", hovered " << (context.HoveredWindow ? context.HoveredWindow->Name : "-")
                          << ", nav " << (context.NavWindow ? context.NavWindow->Name : "-")
                          << ", down/click " << io.MouseDown[0] << '/' << io.MouseClicked[0]
                          << ", group " << ImGui::GetFrameCount() << ", selected " << panel.m_Selected
                          << ", gesture " << panel.m_Gesture << '\n';
            }
            Check(panel.m_Gesture == 2 && panel.m_Selected == 0x102, "Pointer hit a different region: " +
                std::to_string(panel.m_Selected) + " @" + std::to_string(io.MousePos.x) + "," + std::to_string(io.MousePos.y) +
                " start " + std::to_string(panel.m_DragStart.x) + "," + std::to_string(panel.m_DragStart.y) +
                " expected " + std::to_string(journey.PressPoint.x) + "," + std::to_string(journey.PressPoint.y));
            mouse(canvas, journey.PressPoint + glm::vec2(3.f * panel.m_Zoom, 0));
            advance();
            break;
        case 3:
            Check(!panel.Dirty() && panel.m_GestureRect.X == journey.OriginalX + 3,
                  "Pointer stage did not snap: dirty=" + std::to_string(panel.Dirty()) +
                  " gesture=" + std::to_string(panel.m_Gesture) + " staged X=" + std::to_string(panel.m_GestureRect.X) +
                  " pointer=" + std::to_string(io.MousePos.x) + "," + std::to_string(io.MousePos.y));
            mouse(canvas, journey.PressPoint + glm::vec2(3.f * panel.m_Zoom, 0), 0);
            advance();
            break;
        case 4:
            Check(panel.Dirty() && region.Rect.X == 11 && panel.CanUndo(),
                  "Completed pointer gesture was not committed");
            if (!SpriteCapture("01-region-edit")) return;
            ImGui::FocusWindow(canvas);
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddKeyEvent(ImGuiKey_Z, true);
            advance();
            break;
        case 5:
            Check(region.Rect.X == journey.OriginalX && !panel.Dirty() && panel.CanRedo(),
                  "Ctrl+Z failed to undo the entire pointer gesture");
            io.AddKeyEvent(ImGuiKey_Z, false);
            io.AddKeyEvent(ImGuiKey_Y, true);
            advance();
            break;
        case 6:
            if (journey.RegionInputStep == 0)
            {
                io.AddKeyEvent(ImGuiKey_Y, false);
                io.AddKeyEvent(ImGuiMod_Ctrl, false);
                Check(region.Rect.X == 11 && panel.Dirty(), "Ctrl+Y failed to redo the gesture");
                Check(properties, "Region properties are unavailable at review width");
                const auto regionScope = ImHashStr(SpriteIDText(region.ID).c_str(), 0, properties->ID);
                const auto table = ImHashStr("##property", 0, ImHashStr("X", 0, regionScope));
                if (!ActivateWorkflowProperty(properties, table)) return;
                journey.NumericField = ImHashStr("##value", 0, table);
                ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
                ++journey.RegionInputStep;
                return;
            }
            if (journey.RegionInputStep == 1)
            {
                Check(ImGui::GetActiveID() == journey.NumericField, "Could not focus numeric region bounds");
                io.AddInputCharactersUTF8("10");
                ++journey.RegionInputStep;
                return;
            }
            if (journey.RegionInputStep == 2)
            {
                io.AddKeyEvent(ImGuiKey_Enter, true);
                ++journey.RegionInputStep;
                return;
            }
            io.AddKeyEvent(ImGuiKey_Enter, false);
            Check(region.Rect.X == 10 && panel.UndoRedo(false) && panel.m_Document->Draft().Region(0x102).Rect.X == 11,
                  "Numeric bounds did not commit and undo independently");
            mouse(cards, firstCard);
            advance();
            break;
        case 7:
            mouse(cards, firstCard, 1);
            advance();
            break;
        case 8:
            mouse(cards, firstCard + glm::vec2(stride, 0));
            advance();
            break;
        case 9:
            mouse(cards, firstCard + glm::vec2(2 * stride, 0));
            advance();
            break;
        case 10:
            mouse(cards, firstCard + glm::vec2(2 * stride, 0), 0);
            advance();
            break;
        case 11:
            Check(clip.Frames[0].Region == 0x103 && clip.Frames[2].Region == 0x102 &&
                  panel.m_SelectedFrame == 2, "Drag reorder did not move the selected frame");
            if (activateClip("Move left")) advance();
            break;
        case 12:
            Check(clip.Frames[1].Region == 0x102 && panel.m_SelectedFrame == 1,
                  "Keyboard-equivalent move left did not retain the moved frame");
            if (activateClip("Move right")) advance();
            break;
        case 13:
            Check(clip.Frames[2].Region == 0x102 && panel.m_SelectedFrame == 2,
                  "Keyboard-equivalent move right did not retain the moved frame");
            if (activateClip("Add selected region")) advance();
            break;
        case 14:
        {
            Check(clip.Frames.size() == 5 && panel.m_SelectedFrame == 4, "Add selected region did not append and select");
            panel.SelectFrame(clip, 2);
            auto key = ImHashStr("Frame duration (s)", 0, clipScope);
            auto table = ImHashStr("##property", 0, key);
            if (ActivateWorkflowProperty(workspace, table))
            {
                journey.NumericField = ImHashStr("##value", 0, table);
                ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
                advance();
            }
            break;
        }
        case 15:
            Check(ImGui::GetActiveID() == journey.NumericField,
                  "Duration input was not activated: active=" + std::to_string(ImGui::GetActiveID()) +
                  " expected=" + std::to_string(journey.NumericField));
            io.AddInputCharactersUTF8("0.25");
            advance();
            break;
        case 16:
            io.AddKeyEvent(ImGuiKey_Enter, true);
            advance();
            break;
        case 17:
            io.AddKeyEvent(ImGuiKey_Enter, false);
            Check(clip.Frames[2].Duration == .25, "Keyboard duration entry left " +
                  std::to_string(clip.Frames[2].Duration) + ": " + panel.m_Error);
            Check(properties && properties->Active, "Numeric region properties are not available in the workspace");
            ImGui::SetScrollY(workspace, 0);
            if (activateClip("Play preview###preview-toggle")) advance();
            break;
        case 18:
            Check(panel.m_Playback.Playing && editor.m_SceneState == EditorLayer::SceneState::Edit,
                  "Preview Play did not start independently of scene Play");
            panel.m_Playback.Reset(true);
            panel.Tick(.18);
            Check(panel.m_Playback.Frame == 1, "Unequal-duration preview missed the first boundary");
            panel.Tick(.18);
            Check(panel.m_Playback.Frame == 2, "Preview missed the longer frame boundary");
            panel.Tick(SpritePlayback::Duration(clip) - .36 + .02);
            Check(panel.m_Playback.Frame == 0 && std::abs(panel.m_Playback.Time - .02) < 1e-8,
                  "Loop preview did not preserve the remainder");
            clip.Loop = false;
            panel.m_Playback.Reset(true);
            panel.Tick(SpritePlayback::Duration(clip));
            Check(panel.m_Playback.Frame == 4 && !panel.m_Playback.Playing && panel.m_Playback.Finished,
                  "Non-looping preview did not hold the last frame and finish");
            clip.Loop = true;
            panel.SelectFrame(clip, 2);
            ImGui::SetScrollY(workspace, 0);
            if (activateClip("Next")) advance();
            break;
        case 19:
            Check(panel.m_Playback.Frame == 3, "Preview next did not step from the selected frame");
            if (activateClip("Previous")) advance();
            break;
        case 20:
            Check(panel.m_Playback.Frame == 2, "Preview previous did not step");
            // Ctrl-click reopening the native slider's temporary number field
            // is unnecessary here. Its nav activation and Right apply scrubbing.
            if (activateClip("##preview-time")) advance();
            break;
        case 21:
            io.AddKeyEvent(ImGuiKey_RightArrow, true);
            advance();
            break;
        case 22:
            io.AddKeyEvent(ImGuiKey_RightArrow, false);
            Check(panel.m_Playback.Time > .36 && !panel.m_Playback.Playing,
                  "Keyboard scrub failed to move the independent preview cursor");
            if (!SpriteCapture("02-filmstrip")) return;
            ImGui::ClearActiveID();
            journey.Retired = a.AssignmentTarget();
            editor.m_SceneHierarchyPanel.SetSelectedEntity({});
            advance();
            break;
        case 23:
        {
            Check(!panel.Assign(true, clip.ID) && Read(sheetPath) == journey.OriginalSheet,
                  "Unavailable assignment changed the saved sheet");
            auto scene = editor.m_EditorScene;
            auto retired = scene->CreateEntity("Retired target");
            const auto id = retired.GetUUID();
            editor.m_SceneHierarchyPanel.SetSelectedEntity(retired);
            const auto stale = a.AssignmentTarget();
            scene->DestroyEntity(retired);
            auto replacement = scene->CreateEntityWithUUID(id, "Replacement");
            Check(!panel.Assign(true, clip.ID, stale) && !panel.AssignClip({"Textures/Lanterns.hsprites", clip.ID}, stale) &&
                  !replacement.HasComponent<SpriteAnimationComponent>(), "Replaced entity accepted the retired target");
            scene->DestroyEntity(replacement);
            editor.m_SceneHierarchyPanel.SetSelectedEntity(scene->GetEntityByUUID(journey.Retired.Entity));
            panel.m_Error.clear();
            const auto title = window->TitleBarRect();
            journey.PressPoint = {title.Max.x - 2 * ImGui::GetStyle().FramePadding.x - window->CalcFontSize() / 2,
                                  title.Min.y + window->CalcFontSize() / 2};
            ImGui::FocusWindow(window);
            ImGui::BringWindowToDisplayFront(window);
            mouse(window, journey.PressPoint, 1);
            journey.ClosePressed = true;
            advance();
            break;
        }
        case 24:
        {
            if (journey.ClosePressed)
            {
                mouse(window, journey.PressPoint, 0);
                journey.ClosePressed = false;
                return;
            }
            auto &stack = ImGui::GetCurrentContext()->OpenPopupStack;
            if (stack.empty() || !stack.back().Window) return;
            Check(panel.Dirty() && panel.HasDocument(), "Dirty close retired the sheet before Guard resolution");
            if (activate(stack.back().Window, "Cancel")) advance();
            break;
        }
        case 25:
            if (a.m_Documents.Pending()) return;
            editor.m_Console->Clear();
            Check(panel.Dirty() && panel.HasDocument() &&
                  sheet.Region(0x102).Rect.X == 11, "Dirty-close Cancel did not retain the draft");
            // Introduce a valid version-1 broken reference, then recover it
            // by Undo. Save still permits unresolved IDs for repair workflows.
            clip.Frames[0].Region = 0xf00d;
            panel.m_Document->Changed();
            panel.SelectFrame(clip, 0);
            try { panel.m_Document->PreviewClip(clip.ID); Check(false, "Broken region accepted by preview"); }
            catch (const std::exception &error)
            {
                Check(std::string_view(error.what()).find("Missing/retired sprite region") != std::string_view::npos,
                      "Missing region produced a different diagnostic");
            }
            advance();
            break;
        case 26:
        {
            if (!SpriteCapture("03-missing-region")) return;
            const auto key = ImHashStr("frame-region", 0, clipScope);
            if (ActivateWorkflowProperty(workspace, ImHashStr("##property", 0, key)))
                advance();
            break;
        }
        case 27:
        {
            if (clip.Frames[0].Region != 0x103)
            {
                auto &stack = ImGui::GetCurrentContext()->OpenPopupStack;
                if (stack.empty() || !stack.back().Window) return;
                auto *popup = stack.back().Window;
                const auto item = ImHashStr("Seed", 0, ImHashStr(SpriteIDText(0x103).c_str(), 0, popup->ID));
                ActivateWorkflowItem(popup, item);
                return;
            }
            Check(panel.m_Document->PreviewClip(clip.ID).ID == clip.ID, "Replacement did not repair missing frame");
            io.FontGlobalScale = 1.25f;
            ImGui::SetScrollY(workspace, 0);
            advance();
            break;
        }
        case 28:
            if ((properties && properties->Active) || canvas->Size.x > 525) return;
            Check(canvas->Size.x > 440, "Narrow layout did not give the source canvas the available width");
            if (SpriteCapture("04-narrow")) advance();
            break;
        case 29:
            io.FontGlobalScale = 1.f;
            ImGui::SetScrollY(workspace, 0);
            advance();
            break;
        case 30:
            if (activateSheet("Save sheet")) advance();
            break;
        case 31:
            Check(!panel.Dirty() && Read(sheetPath) != journey.OriginalSheet &&
                  Read(editor.m_EditorScenePath) == journey.OriginalScene, "Save sheet touched the scene or did not publish");
            if (activateSheet("Assign clip")) advance();
            break;
        }
        return;
    }

    const auto scene = editor.m_EditorScene;
    auto target = scene->GetEntityByUUID(24);
    switch (journey.Stage)
    {
    case 32:
        Check(target.HasComponent<SpriteAnimationComponent>() &&
              target.GetComponent<SpriteAnimationComponent>().DefaultClip == AnimationReference{"Textures/Lanterns.hsprites", 0x201} &&
              a.m_SceneHistory.UndoName() == "Assign sprite clip" && Read(editor.m_EditorScenePath) == journey.OriginalScene,
              "Native assignment did not create a separately dirty scene action: " + panel.m_Error + " " + editor.m_ActionError);
        if (!SpriteCapture("05-assigned")) return;
        a.m_ActiveDocument = EditorDocument::Scene;
        Check(a.UndoRedo(false) && !scene->GetEntityByUUID(24).HasComponent<SpriteAnimationComponent>() &&
              a.UndoRedo(true) && scene->GetEntityByUUID(24).HasComponent<SpriteAnimationComponent>(),
              "Scene history did not undo and redo the assignment");
        Check(editor.SaveScene() && Read(editor.m_EditorScenePath) != journey.OriginalScene,
              "Independent scene save did not persist the assignment");
        panel.RequestClose();
        advance();
        break;
    case 33:
        if (panel.HasDocument()) return;
        a.SelectAsset(sheetPath.parent_path().parent_path() / "Fonts/Corpus.hfont");
        advance();
        break;
    case 34:
        if (!a.m_Fonts.HasDocument()) return;
        if (auto *font = ImGui::FindWindowByName("Font Family"); font && font->Active)
        {
            fitWindow(font, {160, 72}, {545, 370});
            ImGui::FocusWindow(font);
            if (!a.m_Fonts.m_PreviewOutput) return;
            a.m_Fonts.m_Style = int(FontStyle::Bold);
            a.m_Fonts.m_Preview = u8"café Ελληνικά Привет مرحبا שלום 123";
            a.m_Fonts.m_SpecimenStale = true;
            advance();
        }
        break;
    case 35:
        Check(a.m_Fonts.m_PreviewFont && a.m_Fonts.m_PreviewOutput &&
              a.m_Fonts.m_PreviewFont->GetPath().filename() == "Corpus.ttf" &&
              a.m_Fonts.m_AtlasCoverage.find("0 .notdef") != std::string::npos && !a.m_Fonts.Dirty(),
              "Font specimen did not shape the requested text with the Regular fallback: " + a.m_Fonts.m_SpecimenError);
        if (!SpriteCapture("06-font")) return;
        a.m_Fonts.RequestClose();
        advance();
        break;
    case 36:
        if (a.m_Fonts.HasDocument()) return;
        Check(!a.m_Fonts.m_PreviewOutput, "Closing the font retained its specimen framebuffer");
        a.SelectAsset(sheetPath.parent_path().parent_path() / "Styles/Interface.hstyle");
        advance();
        break;
    case 37:
        if (!a.m_Styles.HasDocument()) return;
        if (auto *style = ImGui::FindWindowByName("UI Style"); style && style->Active)
        {
            fitWindow(style, {160, 72}, {570, 330});
            ImGui::FocusWindow(style);
            advance();
        }
        break;
    case 38:
    {
        auto &style = a.m_Styles;
        Check(style.m_Preview && style.m_Output && style.m_SpecimenError.empty() &&
              !style.Dirty(), "Real style control specimen failed: " + style.m_SpecimenError);
        const auto focus = style.m_Preview->GetUIDiagnostics().Focus;
        Check(focus && style.m_Preview->GetEntityByUUID(focus).GetName() == "Focused",
              "Style specimen did not draw the runtime focused state");
        GameUI::Action action;
        Check(!style.m_Preview->ConsumeUIAction(0, action), "Preview emitted a control action");
        if (!SpriteCapture("07-style")) return;
        style.RequestClose();
        advance();
        break;
    }
    case 39:
        if (a.m_Styles.HasDocument()) return;
        Check(!a.m_Styles.m_Output && EditorGraphicsValid(), "Style close retained its output or produced a GPU error");
        std::sort(journey.FrameTimes.begin(), journey.FrameTimes.end());
        std::cout << "Sprite journey frame interval ms median "
                  << journey.FrameTimes[journey.FrameTimes.size() / 2] << " p95 "
                  << journey.FrameTimes[journey.FrameTimes.size() * 95 / 100] << '\n';
#ifdef HZ_PLATFORM_MACOS
        rusage usage{};
        if (getrusage(RUSAGE_SELF, &usage) == 0)
            std::cout << "Sprite authoring process peak resident bytes " << usage.ru_maxrss << '\n';
#endif
        std::cout << "PASS: native Meadow sprite editing, drag reorder, keyboard history and transport, recovery, independent saves, font and style specimens\n";
        m_Done = true;
        Application::Get().GetWindow().RequestClose();
        break;
    }
}
