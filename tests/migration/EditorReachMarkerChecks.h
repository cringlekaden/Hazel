void ReachMarkerWorkflow()
{
    auto& editor = m_Editor;
    auto& authoring = *editor.m_Authoring;
    auto& panel = authoring.m_SkeletalGraph;
    auto& run = m_SkeletalJourney;
    const bool relaunch = std::getenv("HAZEL_TEST_REACH_RELAUNCH");
    const bool previewOnly = std::getenv("HAZEL_TEST_REACH_PREVIEW");
    Check(std::chrono::steady_clock::now() < run.Deadline,
          "Native reach/marker authoring timed out at " + std::to_string(run.Stage));
    if (run.Stage == 0)
    {
        if (!relaunch) Check(editor.OpenProject(m_Directory / "ReachReview.hproj"), editor.m_ActionError);
        editor.m_ContentBrowserPanel->Visible = false;
        const auto scene = editor.m_EditorScene;
        Check(bool(scene), "Relaunch did not restore the saved reach scene");
        Check(editor.m_SceneHierarchyPanel.SetSelectedEntity(scene->GetEntityByUUID(123)), "Cannot select reach rig");
        if (!relaunch) authoring.SelectAsset(scene->GetAssets()->Root() / "ReachReview.hskgraph");
        ++run.Stage;
        return;
    }
    auto* window = ImGui::FindWindowByName("Animation Graph");
    if (!window || !window->Active) return;
    const auto scene = editor.m_EditorScene;
    auto rig = scene->GetEntityByUUID(123);
    auto& binding = rig.GetComponent<MeshRendererComponent>();
    const auto mesh = scene->GetAssets()->Mesh(binding.Mesh).Accepted;
    Check(bool(mesh), "Review rig is unavailable");
    if (run.Stage == 1)
    {
        if (!relaunch)
        {
            panel.m_Draft.Reach = TwoBoneReach{{"node:19", "node:18", "node:17"}, ReachSpace::World, 601,
                                               {0, 0, 0}, {-.9f, 1.03f, 3.36f}, 1.f, 8.f, 175.f};
            panel.m_Dirty = true;
        }
        else
        {
            Check(panel.m_Draft.Reach && panel.m_Draft.Reach->Joints[1] == "node:18" &&
                  panel.m_Draft.Reach->TargetEntity == 601 && panel.m_Draft.Reach->Space == ReachSpace::World &&
                  binding.SkeletalGraph == panel.Reference(), "Relaunch lost the chain, target or graph assignment");
        }
        ++run.Stage;
        return;
    }
    if (run.Stage == 2)
    {
        if (!panel.m_ClipPreview)
        {
            const auto table = window->GetID("GraphWorkspace");
            ActivateWorkflowItem(window, ImHashStr("Open Clip Document", 0, table));
            return;
        }
        panel.m_ClipPreview->Seek(.25);
        if (!relaunch)
        {
            auto& draft = panel.m_ClipMarkers[panel.m_MarkerClip];
            draft.push_back({"ReachContact", .25});
            draft.push_back({"Temporary", .75});
            draft.front().Time = .5;
            draft.pop_back();
            panel.m_MarkersDirty = true;
            authoring.m_ActiveDocument = EditorDocument::SkeletalGraph;
            Check(authoring.SaveActive(), "Reach graph and clip marker save failed");
            binding.SkeletalGraph = panel.Reference();
            scene->GetEntityByUUID(124).GetComponent<MeshRendererComponent>().SkeletalGraph = panel.Reference();
            Check(editor.SaveScene(), "Reach scene save failed");
            authoring.FlushWorkspace();
        }
        const auto& markers = panel.m_ClipMarkers.at(panel.m_MarkerClip);
        Check(markers.size() == 1 && markers[0].Name == "ReachContact" && markers[0].Time == .5,
              "Marker failed to round-trip in the clip document");
        if (previewOnly)
        {
            panel.m_ClipPreview.reset();
            panel.m_InspectedClip.reset();
            panel.Compile(*mesh);
        }
        ++run.Stage;
        return;
    }
#ifdef HZ_PLATFORM_MACOS
    if (run.Stage == 3 && MetalEditorTest() && std::getenv("HAZEL_EDITOR_CAPTURE"))
    {
        if (!m_NativeCapture)
            m_NativeCapture = static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting();
        if (!m_NativeCapture->Completed) return;
    }
#endif
    if (run.Stage != 3) return;
    ++run.Stage;
    Application::Get().SubmitToMainThread([this, relaunch, previewOnly] {
        if (relaunch && !previewOnly) CheckReachMarkerPlay();
        std::cout << "PASS: reach chain, world target, clip markers and graph assignment " << (relaunch ? "reloaded" : "saved") << '\n';
        m_Done = true;
        Application::Get().GetWindow().RequestClose();
    });
}

void CheckReachMarkerPlay()
{
    auto& editor = m_Editor;
    Check(editor.OnScenePlay(true), editor.m_ActionError);
    auto& session = editor.m_RuntimeSession;
    const auto scene = session.GetScene();
    FramebufferSpecification spec;
    const auto* recording = std::getenv("HAZEL_TEST_REACH_RECORD");
    spec.Width = recording ? 960 : 640;
    spec.Height = recording ? 540 : 360;
    spec.Attachments = {FramebufferTextureFormat::RGBA16F, FramebufferTextureFormat::RED_INTEGER,
                        MetalEditorTest() ? FramebufferTextureFormat::DEPTH32F : FramebufferTextureFormat::Depth};
    auto frame = EditorTestTarget(spec);
    session.Resize(spec.Width, spec.Height);
    session.ResizeFramebuffer(spec.Width, spec.Height);
    session.SetRenderTarget(frame);
    const auto draw = [&](bool capture = false) {
        frame->Bind();
        frame->ClearEditor(scene->Presentation().Background);
        frame->ClearAttachment(1, -1);
        session.Update(float(PhysicsClock3D::Interval));
        frame->Unbind();
        if (!capture) CompleteEditorTarget(frame);
    };
    const auto indicator = [&](UUID id) {
        return scene->GetEntityByUUID(id).GetComponent<TextComponent>().TextString;
    };
    auto rig = scene->GetEntityByUUID(123);
    auto secondRig = scene->GetEntityByUUID(124);
    auto mesh = scene->GetAssets()->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted;
    auto* first = scene->AnimationGraph(rig, mesh->Geometry);
    auto* second = scene->AnimationGraph(secondRig, mesh->Geometry);
    Check(first && second && first != second, "Shared graph instances were aliased");
    scene->SetPaused(true);
    for (unsigned tick = 1; tick <= 30; ++tick)
    {
        scene->Step();
        draw();
    }
    Check(indicator(621).find("waiting") != std::string::npos, "Marker fired before its managed boundary");
    const auto stationary = scene->GetPhysics3D()->Clock().Ticks;
    draw();
    Check(scene->GetPhysics3D()->Clock().Ticks == stationary && indicator(621).find("waiting") != std::string::npos,
          "Paused rendering dispatched a marker or advanced the graph");
    scene->Step();
    draw();
    Check(indicator(621).find("ReachContact  #1\nIdle_Loop  |  rig 123  |  tick 30") != std::string::npos &&
          indicator(622).find("ReachContact  #1\nIdle_Loop  |  rig 124  |  tick 30") != std::string::npos,
          "C# marker delivery, stamp or instance isolation failed");
    const auto inspect = [&](SkeletalGraphPlayback* playback) -> const ReachDiagnostics& {
        const auto& result = playback->InspectReach();
        Check(result.HasLimb && result.HasTarget, "Runtime reach diagnostics are missing");
        return result;
    };
    inspect(first);
    inspect(second);
    scene->SetPaused(false);
    auto target = scene->GetEntityByUUID(601);
    auto& position = target.GetComponent<TransformComponent>().Translation;
    const auto home = position;
    std::vector<char> rgb(size_t(spec.Width) * spec.Height * 3);
    std::ofstream trace;
    if (recording)
    {
        std::filesystem::create_directories(recording);
        trace.open(std::filesystem::path(recording) / "frames.tsv");
        trace << "frame\tcase\tresidual\tstatus\n";
    }
    unsigned frameIndex = 0;
    for (unsigned tick = 0; tick < (recording ? 225u : 15u); ++tick)
    {
        const unsigned phase = recording ? tick / 45 : tick / 3;
        const char* section[] = {"Reach", "Unreachable", "Weight zero", "Moving target", "Nearly straight"};
        position = home;
        if (phase == 1) position.z -= 1.f;
        if (phase == 3) position += glm::vec3(.25f * std::sin(float(tick) * .15f), .15f * std::sin(float(tick) * .1f), 0);
        if (phase == 4)
        {
            const auto& original = first->InspectReach().Original;
            const float length = glm::distance(original[0], original[1]) + glm::distance(original[1], original[2]);
            const auto reachTarget = original[0] + glm::normalize(glm::vec3(.32f, .02f, .35f)) * length * .996f;
            position = glm::vec3(scene->GetWorldTransform(rig) * glm::vec4(reachTarget, 1));
        }
        Check(scene->SetAnimationGraphFloat(rig, "ReachWeight", phase == 2 ? 0.f : 1.f), "Cannot set reach weight");
        const bool capture = recording && tick % 2 == 0;
        draw(capture);
        const auto& result = inspect(first);
        const auto& other = inspect(second);
        if (phase == 0) Check(result.Residual < .004f, "Saved reachable target missed");
        if (phase == 1) Check(result.Residual > .3f, "Unreachable target was not clamped");
        if (phase == 2) Check(result.Solved == result.Original && other.Solved != other.Original,
                              "Weight override changed the wrong instance");
        if (phase == 4) Check(result.Residual < .015f, "Nearly straight reach diverged");
        if (!capture) continue;
        Ref<const FramebufferReadback> data;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while ((!data || !data->Completed) && std::chrono::steady_clock::now() < deadline)
        {
            frame->Poll();
            if (!data) data = frame->Submit();
            std::this_thread::yield();
        }
        Check(data && data->Completed && data->Error.empty() && data->Color.size() * 3 == rgb.size(),
              "Reach qualification framebuffer did not complete");
        for (size_t y = 0; y < spec.Height; ++y)
            for (size_t x = 0; x < spec.Width; ++x)
                for (unsigned c = 0; c < 3; ++c)
                {
                    const auto value = std::clamp(data->Color[(spec.Height - y - 1) * spec.Width + x][c], 0.f, 1.f);
                    const auto srgb = value <= .0031308f ? 12.92f * value : 1.055f * std::pow(value, 1.f / 2.4f) - .055f;
                    rgb[(y * spec.Width + x) * 3 + c] = char(std::lround(srgb * 255));
                }
        trace << frameIndex << '\t' << section[phase] << '\t' << result.Residual << '\t' << result.Status << '\n';
        std::ofstream out(std::filesystem::path(recording) / ("frame-" + std::to_string(1000 + frameIndex++) + ".ppm"),
                          std::ios::binary);
        out << "P6\n" << spec.Width << ' ' << spec.Height << "\n255\n";
        out.write(rgb.data(), rgb.size());
        Check(bool(out), "Cannot write review frame");
    }
    position = home;
    auto actor = scene->GetEntityByUUID(120);
    const auto before = glm::vec3(scene->GetWorldTransform(actor)[3]);
    Check(scene->SetCharacterRootMotion(actor, false), "Cannot set in-place movement for the Jolt reach oracle");
    Check(scene->SetCharacterMove(actor, {0, 0, -1}, .4f), "Cannot move the reach actor");
    for (unsigned i = 0; i < 4; ++i) draw();
    const auto after = glm::vec3(scene->GetWorldTransform(actor)[3]);
    const auto hand = glm::vec3(scene->GetWorldTransform(rig) * glm::vec4(inspect(first).Solved[2], 1));
    Check(glm::distance(before, after) > .015f && glm::distance(hand, home) < .004f,
          "World reach used the pre-Jolt actor transform");
    Ref<Scene> fresh;
    const auto freshText = [&](UUID id) { return fresh->GetEntityByUUID(id).GetComponent<TextComponent>().TextString; };
    const auto renderFresh = [&] {
        frame->Bind();
        frame->ClearEditor(fresh->Presentation().Background);
        frame->ClearAttachment(1, -1);
        session.Update(float(PhysicsClock3D::Interval));
        frame->Unbind();
        CompleteEditorTarget(frame);
    };
    const auto stepFresh = [&] {
        fresh->Step();
        renderFresh();
    };
    const auto queueMarker = [&] {
        editor.OnSceneStop();
        Check(editor.OnScenePlay(true), "Cannot restart the reach scene");
        fresh = session.GetScene();
        Check(freshText(621).find("waiting") != std::string::npos, "Stop/restart preserved marker state");
        session.Resize(spec.Width, spec.Height);
        session.ResizeFramebuffer(spec.Width, spec.Height);
        session.SetRenderTarget(frame);
        fresh->SetPaused(true);
        for (unsigned tick = 0; tick < 30; ++tick) stepFresh();
    };
    queueMarker();
    Check(fresh->RequestCharacterRestart(fresh->GetEntityByUUID(120)), "Cannot restart only the first controller");
    stepFresh();
    Check(freshText(621).find("waiting") != std::string::npos && freshText(622).find("#1") != std::string::npos,
          "A controller restart leaked an obsolete callback or discarded another actor's marker");

    const auto checkWaiting = [&] {
        Check(freshText(621).find("waiting") != std::string::npos && freshText(622).find("waiting") != std::string::npos,
              "An obsolete marker reached a replacement");
    };
    queueMarker();
    const auto graphPath = fresh->GetAssets()->Root() / "ReachReview.hskgraph";
    const auto acceptedGraph = Read(graphPath);
    FileSystem::WriteFileAtomically(graphPath, [](auto& out) { out << "Version: 999"; });
    fresh->GetAssets()->Reload("ReachReview.hskgraph");
    stepFresh();
    Check(freshText(621).find("#1") != std::string::npos && freshText(622).find("#1") != std::string::npos,
          "A failed compatible graph reload lost a queued gameplay marker");
    const auto firstReceipt = freshText(621), secondReceipt = freshText(622);
    stepFresh();
    Check(freshText(621) == firstReceipt && freshText(622) == secondReceipt, "Retained graph replayed a delivered marker");
    FileSystem::WriteFileAtomically(graphPath, [&](auto& out) { out << acceptedGraph; });
    fresh->GetAssets()->Reload("ReachReview.hskgraph");
    queueMarker();
    fresh->GetAssets()->Reload("ReachReview.hskgraph");
    stepFresh();
    checkWaiting();
    queueMarker();
    Check(editor.ReloadScripts(), "Cannot reload the script assembly with queued markers");
    stepFresh();
    checkWaiting();
    queueMarker();
    const auto retired = fresh;
    Check(session.RequestSceneLoad("ReachReview.hazel"), "Cannot queue a scene replacement");
    renderFresh();
    fresh = session.GetScene();
    Check(retired != fresh, "Runtime did not replace the scene");
    checkWaiting();
    editor.OnSceneStop();
    GraphGraphicsValid("reach and marker Play");
    std::cout << "PASS: Play Step, world reach, marker isolation, restart, graph and script reload, and scene replacement\n";
}
