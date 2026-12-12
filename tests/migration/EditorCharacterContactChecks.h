template<class Draw, class Record>
void RecordCharacterContacts(const std::filesystem::path& tracePath, const Ref<Framebuffer>& target,
                             Draw draw, Record record, bool recording)
{
    auto& editor = m_Editor;
    auto& session = editor.m_RuntimeSession;
    const auto authored = editor.m_EditorScene;
    auto actor = authored->GetEntityByUUID(120);
    auto camera = authored->GetPrimaryCameraEntity();
    const auto spawn = actor.GetComponent<TransformComponent>().Translation;
    const auto cameraTransform = camera.GetComponent<TransformComponent>();
    const auto& spec = target->GetSpecification();
    std::ofstream trace(tracePath);
    trace << "case\ttick\tframe\tcontact\tgraphGrounded\trawJump\trawLand\tjumpTick\tlandTick"
             "\tx\ty\tz\tvx\tvy\tvz\trequestX\trequestY\trequestZ"
             "\tresolvedX\tresolvedY\tresolvedZ\tstate\tdestination\tweight\tblocked\n";
    trace << std::setprecision(8);
    const bool extract = !std::getenv("HAZEL_TEST_CHARACTER_IN_PLACE");
    struct Passage
    {
        const char* Name;
        glm::vec3 Feet, Direction;
        float Speed;
        unsigned Ticks, Jump;
        glm::vec3 CameraOffset;
    };
    const Passage passages[] = {
        {"Shallow step", {-3.82f, .2f, -1.20f}, {0, 0, 1}, 1.35f, 130, 0, {4.6f, 2.6f, 2.6f}},
        {"Ledge drop", {0, 0, -5.90f}, {0, 0, -1}, 2.5f, 105, 0, {4.3f, 2.8f, 2.8f}},
        {"Standing jump", {0, 0, 3.24f}, {0, 0, 0}, 0.f, 128, 24, {4.2f, 2.8f, 2.8f}},
        {"Sideways jump", {-2.2f, 0, 3.24f}, {1, 0, 0}, 1.35f, 128, 34, {0, 2.8f, 4.8f}},
    };
    unsigned frame = 0;
    constexpr auto dt = float(PhysicsClock3D::Interval);
    for (const auto& pass : passages)
    {
        actor.GetComponent<TransformComponent>().Translation = pass.Feet;
        auto& placedCamera = camera.GetComponent<TransformComponent>();
        placedCamera.Translation = pass.Feet + pass.CameraOffset;
        const auto eye = placedCamera.Translation;
        const glm::vec3 aim = pass.Feet + glm::vec3(0, .85f, 0);
        placedCamera.Rotation = glm::eulerAngles(glm::quat_cast(glm::inverse(glm::lookAt(eye, aim, {0, 1, 0}))));
        Check(editor.OnScenePlay(true), editor.m_ActionError);
        actor.GetComponent<TransformComponent>().Translation = spawn;
        camera.GetComponent<TransformComponent>() = cameraTransform;
        auto live = session.GetScene();
        const auto player = live->GetEntityByUUID(120);
        auto rig = live->GetEntityByUUID(123);
        const auto mesh = live->GetAssets()->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted;
        auto* graph = live->AnimationGraph(rig, mesh->Geometry);
        Check(graph && graph->Graph().Definition.HasAirborne(), "Missing contact review graph");
        Check(live->SetCharacterRootMotion(player, extract), "Cannot set contact review motion mode");
        session.Resize(spec.Width, spec.Height);
        session.ResizeFramebuffer(spec.Width, spec.Height);
        session.SetRenderTarget(target);
        auto& physics = *live->GetPhysics3D();
        for (unsigned tick = 1; tick <= pass.Ticks; ++tick)
        {
            const bool moving = tick > 8 && pass.Speed > 0;
            live->SetCharacterMove(player, moving ? pass.Direction : glm::vec3(0), pass.Speed);
            if (moving) live->SetCharacterFacing(player, pass.Direction);
            if (tick == pass.Jump) live->RequestCharacterJump(player);
            const auto before = physics.Clock().Ticks;
            draw(*live, dt);
            Check(physics.Clock().Ticks == before + 1, "Contact capture skipped a fixed tick");
            Scene::CharacterMotion motion;
            Check(live->GetCharacterMotion(player, motion), "Contact review player is not active");
            const auto& capsule = *physics.Capsule(120);
            const auto sample = graph->Inspect();
            const auto& states = graph->Graph().Definition.States;
            const auto xyz = [&](glm::vec3 v) { trace << '\t' << v.x << '\t' << v.y << '\t' << v.z; };
            trace << pass.Name << '\t' << tick << '\t' << frame << '\t' << int(capsule.Ground)
                  << '\t' << sample.Grounded << '\t' << capsule.Jumped << '\t' << capsule.Landed
                  << '\t' << motion.JumpTick << '\t' << motion.LandTick;
            xyz(capsule.Feet);
            xyz(motion.Velocity);
            xyz({motion.RequestedPlanar.x, capsule.Requested.y, motion.RequestedPlanar.z});
            xyz(capsule.Resolved);
            trace << '\t' << states[sample.Active].Name << '\t'
                  << (sample.Transitioning ? states[sample.Destination].Name : "-")
                  << '\t' << sample.Weight << '\t' << motion.Blocked << '\n';
            if (tick % 2 == 0)
            {
                record(*live, player, pass.Name);
                ++frame;
            }
            else if (recording)
                CompleteEditorTarget(target);
        }
        editor.OnSceneStop();
    }
    Check(bool(trace), "Could not write contact review trace");
    GraphGraphicsValid("Character Course contact review");
    std::cout << "PASS: Character Course contact capture, " << frame << " scheduled frames\n";
}
