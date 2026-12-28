// Shared by the authoring workflow and the isolated Play regression.
void CheckPrefabLifecycle(const std::filesystem::path& root, const TransformComponent& initial)
{
    auto childScene = CreateRef<Scene>();
    auto child = childScene->CreateEntity("Dynamic child");
    child.AddComponent<ScriptComponent>().ClassName = "Migration.LifecycleChild";
    auto& body = child.AddComponent<Rigidbody2DComponent>();
    body.GravityScale = 0;
    body.Type = Rigidbody2DComponent::BodyType::Dynamic;
    child.AddComponent<BoxCollider2DComponent>();
    Prefab::Save(root, "Prefabs/child.hprefab", childScene, child);

    auto scene = CreateRef<Scene>();
    auto spawner = scene->CreateEntity("Spawner");
    spawner.AddComponent<ScriptComponent>().ClassName = "Migration.LifecycleSpawner";
    auto& field = ScriptEngine::GetScriptFieldMap(spawner)["Child"];
    field.Field = {ScriptFieldType::Prefab, "Child"};
    field.AssetReference = "Prefabs/missing.hprefab";
    bool rejected = false;
    try { Prefab::Save(root, "Prefabs/missing-reference.hprefab", scene, spawner); }
    catch (const std::exception&) { rejected = true; }
    Check(rejected && !std::filesystem::exists(root/"Prefabs/missing-reference.hprefab"),
          "Missing typed prefab reference was accepted");
    field.AssetReference = "Prefabs/child.hprefab";

    RuntimeSession runtime;
    runtime.Start(Project::GetActive(), scene);
    // A rejected child must never schedule an extra startup or teardown.
    const auto world = runtime.GetScene();
    auto refuse = [&](const char* reason) {
        std::string error;
        try { world->InstantiateEntity(child, {}); }
        catch (const std::exception& e) { error = e.what(); }
        Check(error.find(reason) != std::string::npos && world->GetAllEntitiesWith<IDComponent>().size()==1 &&
              world->GetChildren().size()==1, "Invalid child admitted or wrong diagnostic. " + error);
        std::cout << "PREFAB refused " << error << std::endl;
    };
    child.GetComponent<ScriptComponent>().ClassName = "Unavailable.Spawn";
    refuse("Unavailable.Spawn");
    child.GetComponent<ScriptComponent>().ClassName = "Migration.LifecycleChild";
    auto& size = child.GetComponent<BoxCollider2DComponent>().Size;
    const auto valid = size;
    size.x = 0;
    refuse("Invalid box");
    size = valid;
    runtime.Update(.01f);
    const auto live = runtime.GetScene();
    auto spawned = live->FindEntityByName("Dynamic child");
    Check(bool(spawned), "Managed instantiation failed");
    const auto id = spawned.GetUUID();
    auto instance = ScriptEngine::GetEntityScriptInstance(id);
    Check(instance && instance->GetFieldValue<int>("Creates")==1 && instance->GetFieldValue<int>("Updates")==0 &&
          instance->GetFieldValue<float>("InitialX")==7 && instance->GetFieldValue<float>("InitialVelocityX")==1 &&
          instance->GetFieldValue<bool>("BodyReady"), "Wrong startup, transform, immediate 2D physics or first update");
    runtime.Update(.01f);
    auto parent = ScriptEngine::GetEntityScriptInstance(spawner.GetUUID());
    Check(parent && parent->GetFieldValue<bool>("InvalidatedImmediately") && !live->GetEntityByUUID(id) &&
          !instance->IsValid(), "Repeated managed destruction did not invalidate and clean up the instance");
    runtime.Update(.01f);
    Check(!live->GetEntityByUUID(spawner.GetUUID()) && !parent->IsValid(), "Self destruction retained managed handle");
    runtime.Stop();

    runtime.Start(Project::GetActive(), scene);
    const auto retained = runtime.GetScene();
    auto pending = Prefab::Instantiate(root, "Prefabs/child.hprefab", *retained, initial);
    const auto pendingID = pending.GetUUID();
    runtime.Stop();
    Check(!retained->GetEntityByUUID(pendingID) && !retained->IsRunning(), "Stop did not cancel pending instantiation");
}

// A closed dropdown still owns a screen slot for its popup.
void CheckPrefabOverlays()
{
    auto dropdown = DropdownFixture();
    auto panel = dropdown->GetEntityByUUID(100);
    auto& canvas = panel.GetComponent<UICanvasComponent>();
    canvas.Screen = {};
    canvas.Modal = false;
    dropdown->ValidateUI();
    auto screens = CreateRef<Scene>();
    for (size_t i = 0; i < RuntimeUI::MaxScreens; ++i)
        screens->CreateEntity().AddComponent<UICanvasComponent>().Screen.Managed = true;
    RuntimeSession session;
    session.Resize(400, 300);
    session.Start(Project::GetActive(), screens);
    auto active = session.GetScene();
    active->RefreshUI();
    auto refuse = [&](Entity incoming) {
        const auto prior = active->GetChildren();
        std::string reason;
        try { active->InstantiateEntity(incoming, {}); }
        catch (const std::exception& e) { reason = e.what(); }
        Check(reason.find("screen/owned-overlay limit") != std::string::npos && active->GetChildren()==prior,
              "Expected a combined screen and popup refusal. " + reason);
        active->RefreshUI();
        active->ValidateHierarchy();
    };
    refuse(panel);
    session.Stop();

    // The same composition can be loaded for repair. Full Play must reject it.
    auto combined = Scene::Copy(screens);
    combined->InstantiateEntity(panel, {});
    combined->ValidateUI(false, false);
    std::string error;
    try { RuntimeSession::Validate(combined); }
    catch (const std::exception& failure) { error = failure.what(); }
    Check(error.find("screen/owned-overlay limit") != std::string::npos, "Play admitted too many screens. " + error);

    screens->DestroyEntity(screens->GetEntityByUUID(screens->GetChildren().back()));
    auto screen = screens->GetEntityByUUID(screens->GetChildren().front());
    session.Start(Project::GetActive(), screens);
    active = session.GetScene();
    auto accepted = active->InstantiateEntity(panel, {});
    Check(bool(accepted), "Refused the last available popup slot");
    active->RefreshUI();
    refuse(screen);
    session.Stop();
    std::cout << "PASS prefab dropdown and managed screen capacity in both orders" << std::endl;
}

// The starter's Example component is attached to entity 7, a separate spawner.
// Both input edges go through GLFW in this process. No desktop key injection.
void PrefabAdmissionWorkflow()
{
    Check(++m_Frame < 90 && EditorGraphicsValid(), "Prefab Play check stalled");
    if (m_Frame != 4) return;
    Application::Get().SubmitToMainThread([this] {
        const auto authored = m_Editor.m_EditorScene;
        const auto project = Project::GetActive();
        const auto root = project->GetAssetRoot();
        const char* timing = std::getenv("HAZEL_TEST_SPAWN");
        if (timing && std::string_view(timing) == "lifecycle")
        {
            CheckPrefabLifecycle(root, {});
            CheckPrefabOverlays();
            std::cout << "PASS prefab lifecycle, Box2D, repeated Destroy and pending Stop" << std::endl;
            m_Done = true;
            Application::Get().GetWindow().RequestClose();
            return;
        }
        auto cube = authored->GetEntityByUUID(2);
        auto spawner = authored->GetEntityByUUID(7);
        const auto presentation = authored->Presentation();
        Check(cube && spawner && cube.HasComponent<MeshRendererComponent>() &&
              !cube.HasComponent<CameraComponent>() && !cube.HasComponent<ScriptComponent>() &&
              spawner.GetComponent<ScriptComponent>().ClassName == "Starter3D.Example",
              "Expected the starter cube and Example spawner");
        const auto& fields = ScriptEngine::GetScriptFieldMap(spawner);
        Check(fields.at("SpawnAsset").AssetReference == "Props/Cube.hprefab", "Missing SpawnAsset override");
        const auto file = m_Editor.m_EditorScenePath;
        const auto original = Read(file);
        Prefab::Save(root, "Props/Cube.hprefab", authored, cube);
        const auto count = authored->GetAllEntitiesWith<IDComponent>().size();
        Check(timing && (std::string_view(timing)=="create" || std::string_view(timing)=="update"),
              "Choose create or update for the first spawn");
        const bool initial = std::string_view(timing) == "create";
        std::cout << "PREFAB camera=1 prop=2 spawner=7 timing=" << timing
                  << " background=" << presentation.Environment.Background
                  << " lighting=" << presentation.Environment.Lighting
                  << " environment=" << !presentation.Environment.Asset.empty()
                  << " linked=" << presentation.Daylight.Linked << std::endl;
        const bool started = m_Editor.OnScenePlay(true);
        std::cout << "PREFAB Play=" << started << " " << m_Editor.m_ActionError << std::endl;
        Check(started, "Play failed. " + m_Editor.m_ActionError);
        auto& session = m_Editor.m_RuntimeSession;
        const auto live = session.GetScene();
        Check(live && live != authored && ScriptEngine::GetEntityScriptInstance(7), "Managed spawner was not initialized");
        FramebufferSpecification spec;
        spec.Width = 640;
        spec.Height = 360;
        spec.Attachments = {FramebufferTextureFormat::RGBA16F, FramebufferTextureFormat::RED_INTEGER,
                            MetalEditorTest() ? FramebufferTextureFormat::DEPTH32F : FramebufferTextureFormat::Depth};
        const auto target = EditorTestTarget(spec);
        session.Resize(spec.Width, spec.Height);
        session.ResizeFramebuffer(spec.Width, spec.Height);
        session.SetRenderTarget(target);
        session.SetInput({320,180}, true);
        session.SetGameplayInputEnabled(true);
        auto frame = [&](int key = 0) {
            auto* window = static_cast<GLFWwindow*>(Input::NativeWindow());
            if (key) _glfwInputKey(window, key, glfwGetKeyScancode(key), GLFW_PRESS, 0);
            target->Bind();
            target->ClearEditor(presentation.Background);
            target->ClearAttachment(1, -1);
            session.Update(Timestep(1.f/60));
            target->Unbind();
            if (key) _glfwInputKey(window, key, glfwGetKeyScancode(key), GLFW_RELEASE, 0);
            CompleteEditorTarget(target);
            std::cout << "PREFAB tick=" << key << " input=" << session.IsGameplayInputEnabled()
                      << " count=" << live->GetAllEntitiesWith<IDComponent>().size()
                      << " error=" << session.GetError() << std::endl;
            Check(session.GetScene() == live && live->RenderError().empty() && !session.HasScriptFault(),
                  "Play stopped. " + session.GetError() + live->RenderError());
        };
        auto verify = [&](size_t expected) {
            Check(live->Presentation() == presentation && live->DaylightProblem().empty() &&
                  live->GetPrimaryCameraEntity().GetUUID() == UUID(1), "Spawn changed the destination environment");
            live->ValidateHierarchy();
            Check(live->GetAllEntitiesWith<IDComponent>().size() == expected, "Unexpected runtime entity count");
        };
        verify(count + (initial ? 1 : 0));
        frame();
        uint64_t last = 0;
        for (int cycle = 0; cycle < 2; ++cycle)
        {
            if (cycle || !initial) frame(GLFW_KEY_SPACE);
            verify(count + 1);
            for (auto h : live->GetAllEntitiesWith<MeshRendererComponent>())
            {
                Entity prop(h, live.get());
                if (prop.GetUUID() == UUID(2)) continue;
                const auto id = uint64_t(prop.GetUUID());
                Check(id != last && !authored->IsEntityValid(id) && live->GetSubtree(prop).size() == 1 &&
                      prop.GetComponent<TransformComponent>().Translation == spawner.GetComponent<TransformComponent>().Translation &&
                      prop.GetComponent<MeshRendererComponent>().Mesh == cube.GetComponent<MeshRendererComponent>().Mesh,
                      "Wrong spawned prop, identity or transform");
                last = id;
            }
            Check(last && live->IsEntityValid(last), "Missing prop");
            frame(GLFW_KEY_R);
            verify(count);
            Check(!live->IsEntityValid(last), "Destroyed prop survived");
        }
        if (!initial && presentation.Environment.Background && !presentation.Environment.Asset.empty())
        {
            // Exercise the real serialized prop and the full Play check on the
            // same temporarily invalid destination. Restore it before drawing.
            auto refuse = [&](const char* reason) {
                for (bool spawning : {false, true})
                {
                    std::string error;
                    try
                    {
                        if (spawning) Prefab::Instantiate(root, "Props/Cube.hprefab", *live);
                        else RuntimeSession::Validate(live);
                    }
                    catch (const std::exception& e) { error = e.what(); }
                    Check(error.find(reason) != std::string::npos && live->GetAllEntitiesWith<IDComponent>().size()==count,
                          std::string("Expected refusal for ") + reason + ". Received " + error);
                    std::cout << "PREFAB " << (spawning ? "spawn" : "world") << " refused " << error << std::endl;
                }
            };
            auto& camera = live->GetEntityByUUID(1).GetComponent<CameraComponent>();
            camera.Primary = false;
            refuse("primary world camera");
            camera.Primary = true;
            live->Presentation() = ScenePresentation{};
            refuse("Lit materials require");
            live->Presentation() = presentation;
            RuntimeSession::Validate(live);

            auto probes = CreateRef<Scene>();
            auto source = probes->CreateEntity("Local probe");
            auto& probe = source.AddComponent<ReflectionProbeComponent>();
            probe.Enabled = true;
            probe.Environment = presentation.Environment.Asset;
            auto first = live->InstantiateEntity(source, {});
            auto second = live->InstantiateEntity(source, {});
            RuntimeSession::Validate(live);
            std::string failure;
            try { live->InstantiateEntity(source, {}); }
            catch (const std::exception& e) { failure = e.what(); }
            Check(failure.find("two enabled reflection probes") != std::string::npos,
                  "Third reflection probe admitted or wrong diagnostic. " + failure);
            verify(count + 2);
            std::cout << "PREFAB refused " << failure << std::endl;
            live->DestroyEntity(first);
            live->DestroyEntity(second);
            frame();
            verify(count);
            frame(GLFW_KEY_SPACE);
            verify(count + 1);
            frame(GLFW_KEY_R);
            verify(count);
        }
        session.SetRenderTarget(nullptr);
        m_Editor.OnSceneStop();
        Check(!session.GetScene() && m_Editor.m_ActiveScene == authored && Read(file) == original &&
              authored->GetAllEntitiesWith<IDComponent>().size()==count && authored->Presentation()==presentation,
              "Stop modified the authored scene");
        Check(m_Editor.OpenScene(file) && m_Editor.m_EditorScene->Presentation() == presentation &&
              m_Editor.m_EditorScene->GetAllEntitiesWith<IDComponent>().size()==count,
              "Reopen lost the authored world");
        std::cout << "PASS prefab managed Play, placement, destroy, respawn, Stop and reopen" << std::endl;
        m_Done = true;
        Application::Get().GetWindow().RequestClose();
    });
}
