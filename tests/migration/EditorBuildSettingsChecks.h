// Shared by installed editor journeys whose disposable projects have no
// script-only inputs. Make each newly ambiguous exclusion explicit.
bool ReviewFixtureForExport()
{
    auto &a = *m_Editor.m_Authoring;
    auto &settings = a.m_BuildSettings;
    auto *window = ImGui::FindWindowByName("Build Settings");
    if (!window || !window->Active || a.m_Tools.Busy()) return false;
    if (const auto *report = a.SetupReport(SetupOperation::Export);
        report && report->Request.Review != ReviewAction::None &&
        report->Request.SDK == std::filesystem::u8path(a.m_Preferences.SDK))
        Check(report->Success, a.m_Report.Output);
    const auto *plan = settings.Review.get();
    if (plan && plan->Ambiguous)
        for (const auto &file : plan->Files)
            if (file.Ambiguous) settings.Choose(file.Source, false);
    if (plan && !settings.Stale)
    {
        Check(plan->Blockers.empty(), plan->Blockers.empty() ? "" : plan->Blockers.front());
        if (plan->Saved) return true;
    }
    ActivateWorkflowItem(window, window->GetID(!plan ? "Review files" : settings.Stale ? "Refresh" : "Save selection"));
    return false;
}

#ifdef HZ_PLATFORM_MACOS
std::string m_ReviewedID;
std::chrono::steady_clock::time_point m_BuildFrame;
std::vector<double> m_BuildFrameTimes;
void BuildSettingsWorkflow()
{
    auto &editor = m_Editor;
    auto &a = *editor.m_Authoring;
    auto &draft = a.m_BuildSettings;
    auto *window = ImGui::FindWindowByName("Build Settings");
    const auto project = FileSystem::GetEnvironmentPath("HAZEL_TEST_BUILD_SETTINGS");
    const auto other = FileSystem::GetEnvironmentPath("HAZEL_TEST_BUILD_SWITCH");
    const auto extra = FileSystem::GetEnvironmentPath("HAZEL_TEST_BUILD_EXTRA").generic_u8string();
    const auto destination = m_Directory / "Game exports";
    const bool reopen = std::getenv("HAZEL_TEST_BUILD_REOPEN");
    const auto now = std::chrono::steady_clock::now();
    if (m_GalleryStep == 0) m_ImportStarted = now;
    if (a.m_Tools.Busy() && a.m_Tools.Request().Review == ReviewAction::Refresh)
        m_BuildFrameTimes.push_back(std::chrono::duration<double, std::milli>(now - m_BuildFrame).count());
    m_BuildFrame = now;
    if (now - m_ImportStarted > std::chrono::minutes(5))
        throw std::runtime_error("Build Settings timeout at " + std::to_string(m_GalleryStep) + " " +
                                 editor.m_ActionError + a.m_Report.Output);
    const auto next = [&] {
        ++m_GalleryStep;
        m_GalleryFrames = 0;
        std::cout << "Build Settings step " << m_GalleryStep << std::endl;
    };
    const auto click = [&](const char *name) {
        if (window && window->Active && ActivateWorkflowItem(window, window->GetID(name))) next();
    };
    const auto complete = [&] {
        if (a.m_Tools.Busy() || a.m_Report.Operation <= m_ActivatedToolReport) return false;
        if (!a.m_Report.Success) throw std::runtime_error(a.m_Report.Output);
        return true;
    };
    const auto finish = [&] {
        Check(EditorGraphicsValid(), "Build Settings graphics error");
        if (!m_BuildFrameTimes.empty())
        {
            std::sort(m_BuildFrameTimes.begin(), m_BuildFrameTimes.end());
            const size_t n = m_BuildFrameTimes.size();
            std::cout << "Review frame intervals n=" << n << " p50=" << m_BuildFrameTimes[n/2]
                      << " p95=" << m_BuildFrameTimes[n*95/100] << " max=" << m_BuildFrameTimes.back() << " ms\n";
        }
        a.FlushWorkspace();
        m_Done = true;
        Application::Get().GetWindow().RequestClose();
    };
    ++m_GalleryFrames;
    switch (m_GalleryStep)
    {
    case 0:
        Check(!project.empty() && !extra.empty() && !other.empty(), "Missing review fixtures");
        Check(editor.OpenProject(project), editor.m_ActionError);
        if (reopen)
            Check(a.m_ShowExport && a.m_ExportPath == destination.generic_u8string(), "Restart lost Build Settings");
        else
        {
            a.ShowSetupOperation(SetupOperation::Export);
            a.m_ExportPath = destination.generic_u8string();
            a.m_PackageName = "Game";
        }
        next();
        return;
    case 1:
        if (m_GalleryFrames < 6) return;
        Check(!a.m_Tools.Busy() && !draft.Review, "Opening Build Settings launched work");
        click("Review files");
        return;
    case 2:
        if (!complete()) return;
        Check(bool(draft.Review), "Missing plan");
        if (std::getenv("HAZEL_TEST_BUILD_BLOCKED")) {
            Check(!draft.Review->Blockers.empty() && a.m_Problems.count(AuthoringPanel::Issue::Export),
                  "Broken dynamic dependency was not reported");
            Check(a.m_Problems.at(AuthoringPanel::Issue::Export).Reason.find(std::getenv("HAZEL_TEST_BUILD_BLOCKED"))!=std::string::npos,
                  "Export problem did not name the broken dependency");
            std::cout << "PASS blocked dynamic dependency " << draft.Review->Blockers.front() << std::endl;
            a.ShowProblems();
            m_GalleryStep=18;
            return;
        }
        if (reopen)
        {
            Check(!a.m_Problems.count(AuthoringPanel::Issue::Export),"Repaired review reported a stale blocker");
            Check(draft.Review->Saved && draft.Include.count(extra), "Restart lost portable choices");
            std::cout << "PASS restart plan=" << draft.Review->ID << std::endl;
            finish();
            return;
        }
        if (std::getenv("HAZEL_TEST_BUILD_SECOND"))
            Check(draft.Review->Ambiguous>=3 && !draft.Review->Saved && draft.Include.empty() &&
                  a.m_Problems.count(AuthoringPanel::Issue::Export),"Missing explicit choices");
        if (!SpriteCapture("01-inventory")) return;
        draft.Path = extra;
        click("Include");
        return;
    case 3:
        Check(draft.Stale && draft.Include.count(extra), "Adding extra did not stale the review");
        click("Revert");
        return;
    case 4:
        if (!complete()) return;
        Check(!draft.Stale && !draft.Editing, "Cancelled changes affected review");
        draft.Path = extra;
        click("Include");
        return;
    case 5:
        if (auto* second=std::getenv("HAZEL_TEST_BUILD_SECOND"))
            if (!draft.Include.count(second)) draft.Choose(second,true);
        click("Refresh");
        return;
    case 6:
        if (!complete()) return;
        if (draft.Review->Ambiguous)
        {
            Check(draft.Review->Ambiguous == 1 && draft.Selected >= 0 &&
                  draft.Review->Files[draft.Selected].Source == "Assets/ignored.bin",
                  "Expected one synthetic unused binary after adding the scene");
            if (!draft.Exclude.count("Assets/ignored.bin"))
            {
                // This is a draft edit. Do not wait for a worker until Refresh.
                const auto previous = m_ActivatedToolReport;
                ActivateWorkflowItem(window, window->GetID("Exclude file"));
                m_ActivatedToolReport = previous;
            }
            else
                ActivateWorkflowItem(window, window->GetID("Refresh"));
            return;
        }
        Check(draft.Review->Blockers.empty() && draft.Include.count(extra),
              draft.Review->Blockers.empty() ? "Extra missing" : draft.Review->Blockers.front());
        m_ReviewedID = draft.Review->ID;
        draft.Search = extra;
        draft.Refilter = true;
        next();
        return;
    case 7:
        if (!SpriteCapture("02-extra")) return;
        if (draft.Review->Saved) next();
        else click("Save selection");
        return;
    case 8:
        if (!complete()) return;
        Check(draft.Review->Saved && draft.Review->ID == m_ReviewedID, "Saved review changed identity");
        a.m_ShowExport = false;
        next();
        return;
    case 9:
        Check(!window || !window->Active, "Build Settings stayed open");
        a.ShowSetupOperation(SetupOperation::Export);
        Check(draft.Review && draft.Review->ID == m_ReviewedID, "Close and reopen lost review");
        a.FlushWorkspace();
        Check(editor.OpenProject(other), editor.m_ActionError);
        Check(!draft.Review && draft.Include.empty() && a.m_ExportPath.empty(), "Project switch leaked review");
        next();
        return;
    case 10:
        Check(editor.OpenProject(project), editor.m_ActionError);
        Check(!draft.Review && a.m_ShowExport && a.m_ExportPath == destination.generic_u8string(),
              "Switch back lost local settings or reused stale review");
        next();
        return;
    case 11:
        click("Review files");
        return;
    case 12:
        if (!complete()) return;
        Check(draft.Review->Saved && draft.Review->ID == m_ReviewedID, "Reopened review drifted");
        if (!SpriteCapture("03-saved")) return;
        std::cout << "Verified editor plan=" << m_ReviewedID << " files=" << draft.Review->Included
                  << " bytes=" << draft.Review->Bytes << std::endl;
        for (const auto &entry : draft.Review->Files)
            if (!entry.Destination.empty())
                std::cout << "Member " << entry.Destination << " / " << entry.Reason << " / " << entry.Digest << '\n';
        std::filesystem::create_directories(destination);
        FileSystem::WriteNewFile(destination / "Game-macos-arm64-Release.zip.sha256", "sentinel");
        click("Export");
        return;
    case 13:
        if (a.m_Tools.Busy() || a.m_Report.Operation <= m_ActivatedToolReport) return;
        Check(!a.m_Report.Success && a.m_Report.Recovery == ToolRecovery::ChangeDestination &&
              Read(destination / "Game-macos-arm64-Release.zip.sha256") == "sentinel",
              "Checksum collision damaged an existing output");
        if (!SpriteCapture("04-collision")) return;
        std::filesystem::remove(destination / "Game-macos-arm64-Release.zip.sha256");
        click("Retry");
        return;
    case 14:
    {
        if (!complete()) return;
        Check(!a.m_Problems.count(AuthoringPanel::Issue::Export),"Successful retry left a current error");
        auto checksum = a.m_Report.Request.Artifact;
        checksum += ".sha256";
        Check(std::filesystem::is_regular_file(a.m_Report.Request.Artifact) && std::filesystem::is_regular_file(checksum),
              "Missing archive or checksum");
        if (!SpriteCapture("05-export")) return;
        auto *sidebar = ImGui::FindWindowByName("Scene Hierarchy");
        Check(sidebar && sidebar->DockId, "Missing hierarchy dock");
        ImGui::DockBuilderDockWindow("Build Settings", sidebar->DockId);
        ImGui::FocusWindow(window);
        next();
        return;
    }
    case 15:
    {
        if (m_GalleryFrames < 12 || !SpriteCapture("06-narrow")) return;
        Check(window->DockId && window->ScrollMax.x == 0, "Narrow dock did not fit");
        int x, y, w, h;
        glfwGetMonitorWorkarea(glfwGetPrimaryMonitor(), &x, &y, &w, &h);
        auto *main = static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow());
        glfwRestoreWindow(main);
        glfwSetWindowPos(main, x + 4, y + 32);
        glfwSetWindowSize(main, w / 2 - 16, std::min(740, h - 64));
        ImGui::DockContextProcessUndockWindow(ImGui::GetCurrentContext(), window);
        ImGui::SetWindowSize(window, {float(w / 2 - 32), float(std::min(750, h - 64))});
        ImGui::SetWindowPos(window, {float(x + w / 2 + 8), float(y + 32)});
        ImGui::FocusWindow(window);
        next();
        return;
    }
    case 16:
        if (m_GalleryFrames < 12) return;
        Check(window->Viewport && window->Viewport != ImGui::GetMainViewport() &&
              window->Viewport->PlatformHandle, "Build Settings did not detach");
        m_BrowserCaptureViewports["07-detached"] = window->Viewport->ID;
        if (!SpriteCapture("07-detached")) return;
        ImGui::DockBuilderDockWindow("Build Settings", ImGui::FindWindowByName("Scene Hierarchy")->DockId);
        ImGui::FocusWindow(window);
        next();
        return;
    case 18: {
        auto* problems=ImGui::FindWindowByName("Problems");
        if (!problems || !problems->Active || !SpriteCapture("08-dependency")) return;
        finish();
        return;
    }
    case 17:
        if (m_GalleryFrames < 12) return;
        Check(window->DockId && window->Viewport == ImGui::GetMainViewport(), "Redock failed");
        std::cout << "PASS Build Settings save/reopen/switch/retry, export, narrow dock, detach and redock\n";
        finish();
        return;
    }
}
#endif
