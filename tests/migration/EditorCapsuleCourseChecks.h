void RecordCapsuleCourse(const std::filesystem::path& output)
{
    Check(MetalEditorTest(), "Capsule Course recording requires native Metal readback");
    std::filesystem::create_directories(output);
    std::ofstream trace(output / "frames.tsv");
    trace << "frame\tcase\tx\ty\tz\tsupport\thead\tceiling_display\tground\ttick\n";
    FramebufferSpecification spec;
    spec.Width = 960;
    spec.Height = 540;
    spec.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
                        FramebufferTextureFormat::DEPTH32F};
    const auto target = Framebuffer::Create(spec);
    unsigned frame = 0;
    struct Passage { const char* Name; glm::vec3 Spawn, Motion; unsigned Frames; bool Jump = false, Restart = false; };
    const Passage passages[] = {
        {"Wall slide", {0, .06f, 1.69f}, {1.3f, 0, -2.7f}, 30},
        {"Step 0.20 m", {-3.82f, .06f, .15f}, {0, 0, -2.5f}, 26},
        {"Step 0.54 m", {-1.16f, .06f, .15f}, {0, 0, -2.5f}, 26},
        {"Slope 28 deg", {1.6f, .06f, -2.9f}, {0, 0, -2.5f}, 28},
        {"Slope 58 deg", {4.2f, .06f, -2.9f}, {0, 0, -2.5f}, 28},
        {"Ceiling", {-4.7f, .06f, -4.49f}, {0, 0, 0}, 26, true},
        {"Drop and restart", {0, .06f, -5.6f}, {0, 0, -2.5f}, 48, false, true},
        {"Query-only gate", {4.8f, .06f, 2.2f}, {0, 0, -2.5f}, 28}
    };
    auto actor = m_Editor.m_EditorScene->GetEntityByUUID(120);
    Check(bool(actor), "Capsule Course fixture lost the review probe");
    auto& authoredPosition = actor.GetComponent<TransformComponent>().Translation;
    const auto start = authoredPosition;
    std::vector<char> rgb(size_t(spec.Width) * spec.Height * 3);
    for (const auto& pass : passages)
    {
        authoredPosition = pass.Spawn;
        Check(m_Editor.OnScenePlay(true), m_Editor.m_ActionError);
        authoredPosition = start;
        auto& session = m_Editor.m_RuntimeSession;
        auto& scene = *session.GetScene();
        auto probe = scene.GetEntityByUUID(120);
        probe.GetComponent<CapsuleProbe3DComponent>().ReviewControls = false;
        probe.GetComponent<TagComponent>().Tag = std::string("Capsule Course / ") + pass.Name;
        auto& world = *scene.GetPhysics3D();
        session.Resize(spec.Width, spec.Height);
        session.ResizeFramebuffer(spec.Width, spec.Height);
        session.SetRenderTarget(target);
        for (unsigned i = 0; i < pass.Frames; ++i, ++frame)
        {
            if (pass.Restart && i == pass.Frames - 10) world.RestartCapsule(120);
            const bool moving = i >= 6 && (!pass.Restart || i < pass.Frames - 10);
            world.SetIntent(120, moving ? pass.Motion : glm::vec3(0), pass.Jump && i == 6);
            target->Bind();
            target->Clear(scene.Presentation().Background);
            target->ClearAttachment(1, -1);
            session.Update(Timestep(1.f / 24));
            target->Unbind();
            Ref<const FramebufferReadback> image;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!image || !image->Completed)
            {
                target->Poll();
                if (!image) image = target->Submit();
                Check(std::chrono::steady_clock::now() < deadline, "Capsule Course readback timed out");
                std::this_thread::yield();
            }
            Check(image->Error.empty() && image->Color.size() * 3 == rgb.size(), "Capsule Course lost rendered color");
            for (size_t y = 0; y < spec.Height; ++y)
                for (size_t x = 0; x < spec.Width; ++x)
                {
                    const auto& pixel = image->Color[(spec.Height - y - 1) * spec.Width + x];
                    for (int c = 0; c < 3; ++c)
                    {
                        const auto linear = std::clamp(pixel[c], 0.f, 1.f);
                        const auto srgb = linear <= .0031308f ? 12.92f * linear : 1.055f * std::pow(linear, 1.f / 2.4f) - .055f;
                        rgb[(y * spec.Width + x) * 3 + c] = char(std::lround(srgb * 255.f));
                    }
                }
            std::ofstream file(output / ("frame-" + std::to_string(1000 + frame) + ".ppm"), std::ios::binary);
            file << "P6\n" << spec.Width << ' ' << spec.Height << "\n255\n";
            file.write(rgb.data(), rgb.size());
            Check(bool(file), "Could not write native Capsule Course frame");
            const auto& state = *world.Capsule(120);
            trace << frame << '\t' << pass.Name << '\t' << state.Feet.x << '\t' << state.Feet.y << '\t'
                  << state.Feet.z << '\t' << int(state.Ground) << '\t' << state.HeadContact << '\t' << unsigned(state.RecentCeilingTicks) << '\t'
                  << uint64_t(state.GroundEntity) << '\t' << world.Clock().Ticks << '\n';
        }
        m_Editor.OnSceneStop();
    }
    Check(bool(trace), "Capsule Course motion trace could not be written");
    std::cout << "PASS: captured " << frame << " GPU-completed native Metal Capsule Course frames at 24 fps\n";
}

void CapsuleCourseWorkflow()
{
    if (m_CapsuleCourseQueued) return;
    m_CapsuleCourseQueued = true;
    Application::Get().SubmitToMainThread([this] {
        auto& editor = m_Editor;
        const bool relaunch = std::getenv("HAZEL_TEST_CAPSULE_RELAUNCH");
        if (!relaunch)
            Check(editor.OpenProject(m_Directory / "CapsuleCourse.hproj"), "Cannot open Capsule Course in Hazelnut");
        Check(bool(editor.m_EditorScene), "Hazelnut did not restore the course scene");
        auto& scene = *editor.m_EditorScene;
        auto actor = scene.GetEntityByUUID(120);
        auto ramp = scene.GetEntityByUUID(104);
        Check(actor && actor.GetComponent<CapsuleProbe3DComponent>().ReviewControls && ramp &&
              ramp.GetComponent<StaticCollider3DComponent>().Hull.size() == 8, "Course lost authored probe or hull");
        Check(editor.m_SceneHierarchyPanel.SetSelectedEntity(ramp), "Could not select authored ramp");
        if (!relaunch)
        {
            Check(editor.SaveScene(), "Capsule Course save failed");
            editor.m_Authoring->FlushWorkspace();
        }
        if (const auto* output = std::getenv("HAZEL_TEST_CAPSULE_RECORD")) RecordCapsuleCourse(output);
        Check(editor.OnScenePlay(true), editor.m_ActionError);
        auto live = editor.m_RuntimeSession.GetScene();
        Check(live->GetPhysics3D() && live->GetPhysics3D()->Capsule(120), "Hazelnut Play did not create the capsule");
        auto& session = editor.m_RuntimeSession;
        FramebufferSpecification spec;
        spec.Width = 640;
        spec.Height = 360;
        spec.Attachments = {FramebufferTextureFormat::RGBA16F, FramebufferTextureFormat::RED_INTEGER,
                            FramebufferTextureFormat::Depth};
        const auto target = EditorTestTarget(spec);
        session.Resize(spec.Width, spec.Height);
        session.ResizeFramebuffer(spec.Width, spec.Height);
        session.SetRenderTarget(target);
        target->Bind();
        target->ClearEditor(live->Presentation().Background);
        target->ClearAttachment(1, -1);
        session.Update(Timestep(1.f / 30));
        target->Unbind();
        CompleteEditorTarget(target);
        Check(live->GetPhysics3D()->Clock().Ticks == 2, "Native Hazelnut render did not advance the 3D clock");
        editor.OnSceneStop();
        Check(!live->GetPhysics3D() && !scene.GetPhysics3D(), "Hazelnut Stop leaked the course world");
        GraphGraphicsValid("Capsule Course authoring and Play");
        std::cout << "PASS: native Hazelnut Capsule Course " << (relaunch ? "relaunch" : "save") << '\n';
        m_Done = true;
        Application::Get().GetWindow().RequestClose();
    });
}

bool m_CapsuleCourseQueued = false;
