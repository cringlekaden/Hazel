// Release Metal. Only the temporary Starter2D copy built by the identity fixture is writable.
void BrandingWorkflow()
{
    auto& panel = *m_Editor.m_Authoring;
    const auto path = m_Directory / "Game/Starter2D.hproj";
    Check(std::filesystem::is_regular_file(m_Directory/".branding-fixture"), "Use the disposable branding fixture");
    Check(++m_Frame < 900, "Branding workflow timed out at step " + std::to_string(m_ImportPhase));
    if (m_Frame < 12 || m_ImportWait-- > 0) return;
    auto next = [&] { ++m_ImportPhase; m_ImportWait = 4; };
    auto pick = [&](const char* key) {
        auto window = SpriteChild(ImGui::FindWindowByName("Project Settings"), "/Application settings");
        Check(window && window->Active, "Application tab missing");
        if (ActivateWorkflowProperty(window, ImHashStr("##property", 0, window->GetID(key)))) next();
    };
    auto select = [&](const AssetPickerState& picker, const char* image) {
        auto& popup = ImGui::GetCurrentContext()->OpenPopupStack;
        Check(!popup.empty() && popup.back().Window, "Application image chooser missing");
        auto window = popup.back().Window;
        if (window->Hidden || window->SkipItems || !FocusWorkflowWindow(window)) return;
        Check(std::any_of(picker.Choices.begin(), picker.Choices.end(),
            [&](const auto& choice) { return choice.Path == image; }), "Application image missing from picker");
        ImGui::ActivateItem(ImHashStr("##material-choice", 0, ImHashStr(image, 0, window->ID)));
        next();
    };
    auto save = [&] {
        auto* window = ImGui::FindWindowByName("Project Settings");
        Check(window && window->Active && panel.ApplicationValid(), "Invalid application settings draft");
        const auto scope = window->GetID(m_Editor.m_ProjectPath.generic_u8string().c_str());
        if (ActivateWorkflowItem(window, ImHashStr("Save", 0, scope))) next();
    };
    auto saved = [&] {
        auto project = Project::LoadCandidate(path);
        Check(bool(project), "Saved project did not reopen");
        return project->GetConfig().Application;
    };
    switch (m_ImportPhase) {
        case 0:
            if (SpriteCapture("launcher")) { panel.m_ShowNew = true; next(); }
            break;
        case 1:
            if (SpriteCapture("create")) { panel.m_ShowNew = false; panel.m_ShowAbout = true; next(); }
            break;
        case 2:
            if (SpriteCapture("about")) {
                panel.m_ShowAbout = false;
                Application::Get().SubmitToMainThread([this, path] {
                    if (MetalEditorTest() && std::getenv("HAZEL_EDITOR_RECORD"))
                        m_BrowserCaptures["startup"] = static_cast<MetalRendererAPI&>(
                            RenderCommand::Backend()).CaptureEditorFrameForTesting();
                    Check(m_Editor.OpenProject(path), "Starter open failed");
                    m_Editor.m_Authoring->OpenProjectSettings();
                });
                next();
            }
            break;
        case 3:
            Check(panel.m_IconPreview.Image && panel.m_SplashPreview.Image, "Legacy project lost default imagery");
            if (SpriteCapture("defaults")) {
                panel.m_ApplicationDraft.DisplayName = "Moon Garden";
                panel.m_ApplicationDraft.Splash = SplashMode::Custom;
                next();
            }
            break;
        case 4: pick("app-icon"); break;
        case 5: select(panel.m_IconPicker, "Art/hud_player_yellow.png"); break;
        case 6: pick("splash-image"); break;
        case 7: select(panel.m_SplashPicker, "Art/background_clouds.png"); break;
        case 8:
            if (SpriteCapture("custom")) save();
            break;
        case 9:
            Check(saved().Icon == "Art/hud_player_yellow.png" && saved().SplashImage == "Art/background_clouds.png" &&
                  saved().DisplayName == "Moon Garden", "Custom settings failed to persist");
            panel.m_ApplicationDraft.Splash = SplashMode::Disabled;
            next();
            break;
        case 10:
            if (SpriteCapture("disabled")) save();
            break;
        case 11:
            Check(saved().Splash == SplashMode::Disabled && saved().SplashImage.empty(),
                  "Disabled splash retained a dependency");
            panel.m_ApplicationDraft.Splash = SplashMode::Custom;
            panel.m_ApplicationDraft.SplashImage = "Art/Missing.png";
            next();
            break;
        case 12:
            Check(!panel.ApplicationValid(), "Missing custom image accepted");
            panel.m_ApplicationDraft.SplashImage = "Art/background_clouds.png";
            next();
            break;
        case 13:
            save();
            break;
        case 14:
            Check(saved().Splash == SplashMode::Custom && panel.m_SplashPreview.Image, "Custom image recovery failed");
            Application::Get().SubmitToMainThread([this] {
                Check(m_Editor.OpenProject(m_Directory/"Other/Starter2D.hproj"), "Project switch failed");
            });
            next();
            break;
        case 15:
            Check(panel.m_ApplicationDraft.Icon.empty() && panel.m_SplashPreview.Reference == "Brand/hero.png",
                  "Project switch retained another project's image");
            ImGui::SetWindowFocus("Project Settings");
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
            next();
            break;
        case 16:
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
            Check(!panel.m_ShowProject, "Escape did not dismiss Project Settings");
            m_Done = true;
            Application::Get().GetWindow().RequestClose();
            break;
    }
}
