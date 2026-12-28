// CPU admission controls. Every refusal must leave the destination intact.
static void RefuseSpawn(const Ref<Scene>& world, Entity source, const char* reason)
{
    const auto children = world->GetChildren();
    const auto count = world->GetAllEntitiesWith<IDComponent>().size();
    const auto presentation = world->Presentation();
    std::string error;
    try { world->InstantiateEntity(source, {}); }
    catch (const std::exception& failure) { error = failure.what(); }
    if (error.empty() || error.find(reason) == std::string::npos)
        throw std::runtime_error(std::string("Expected spawn rejection for ") + reason + ". Received " + error);
    world->ValidateHierarchy();
    Check(world->GetChildren() == children && world->GetAllEntitiesWith<IDComponent>().size() == count &&
          world->Presentation() == presentation, "Failed spawn changed the world");
    std::cout << "PREFAB refused " << error << std::endl;
}

static void PrefabWorldChecks()
{
    Fixture files;
    auto authored = CreateRef<Scene>();
    authored->SetAssets(CreateRef<ProjectAssets>(files.Path));
    authored->Presentation().SceneReferred = true;
    authored->CreateEntityWithUUID(1,"Camera").AddComponent<CameraComponent>();
    authored->CreateEntityWithUUID(2,"Sun").AddComponent<DirectionalLightComponent>();
    RuntimeSession session;
    session.Start({}, authored);
    auto world = session.GetScene();
    auto prop = CreateRef<Scene>();
    auto root = prop->CreateEntityWithUUID(1,"Prop");
    auto child = prop->CreateEntityWithUUID(2,"Child");
    child.GetComponent<TransformComponent>().Translation.x = 2;
    prop->Reparent(child, root, TransformPolicy::KeepLocal);
    auto& target = ScriptEngine::GetScriptFieldMap(root)["Target"];
    target.Field = {ScriptFieldType::Entity, "Target"};
    target.SetValue<uint64_t>(77);
    RefuseSpawn(world, root, "Target");
    target.SetValue<uint64_t>(child.GetUUID());

    auto& daylight = world->Presentation().Daylight;
    daylight.Linked = true;
    daylight.Sun = 2;
    auto worldFailure = [&](const char* reason) {
        std::string failure;
        try { RuntimeSession::Validate(world); }
        catch (const std::exception& e) { failure = e.what(); }
        if (failure.find(reason) == std::string::npos)
            throw std::runtime_error(std::string("Expected world refusal for ") + reason + ". Received " + failure);
        RefuseSpawn(world, root, reason);
    };
    auto& camera = world->GetEntityByUUID(1).GetComponent<CameraComponent>();
    camera.Primary = false;
    worldFailure("primary world camera");
    camera.Primary = true;
    daylight.Sun = 3;
    worldFailure("Missing sun");
    daylight.Sun = 2;
    auto& sun = world->GetEntityByUUID(2).GetComponent<DirectionalLightComponent>();
    sun.Enabled = false;
    worldFailure("sun is disabled");
    sun.Enabled = true;
    RuntimeSession::Validate(world);

    auto other = CreateRef<Scene>();
    auto candidate = other->CreateEntity("Candidate");
    candidate.AddComponent<CameraComponent>();
    RefuseSpawn(world, candidate, "primary camera");
    candidate.RemoveComponent<CameraComponent>();
    candidate.AddComponent<DirectionalLightComponent>();
    RefuseSpawn(world, candidate, "directional light");
    candidate.RemoveComponent<DirectionalLightComponent>();
    candidate.AddComponent<MeshRendererComponent>().Mesh = "Missing.hmesh";
    RefuseSpawn(world, candidate, "Missing.hmesh");
    candidate.RemoveComponent<MeshRendererComponent>();
    candidate.AddComponent<CapsuleProbe3DComponent>();
    candidate.AddComponent<Rigidbody2DComponent>();
    RefuseSpawn(world, candidate, "exclusive ownership");
    candidate.RemoveComponent<Rigidbody2DComponent>();
    candidate.RemoveComponent<CapsuleProbe3DComponent>();
    candidate.AddComponent<SpotLightComponent>().OuterCone = 0;
    RefuseSpawn(world, candidate, "Spot half angles");
    candidate.RemoveComponent<SpotLightComponent>();

    const auto view = world->Presentation();
    TransformComponent place;
    place.Translation = {7,3,0};
    auto accepted = world->InstantiateEntity(root, place);
    const auto ids = world->GetChildren(accepted.GetUUID());
    Check(ids.size()==1 && ids.front()!=child.GetUUID() && accepted.GetUUID()!=root.GetUUID() &&
          world->GetRelationship(world->GetEntityByUUID(ids.front())).Parent == accepted.GetUUID() &&
          ScriptEngine::GetScriptFieldMap(accepted).at("Target").GetValue<uint64_t>() == uint64_t(ids.front()) &&
          world->GetWorldTransform(world->GetEntityByUUID(ids.front()))[3].x == 9 &&
          world->Presentation()==view && world->DaylightProblem().empty(),
          "Retry lost hierarchy, position, reference remapping or presentation");
    world->DestroyEntity(world->GetEntityByUUID(2));
    // The sun still has a registry entry until the next lifecycle flush.
    // A renderer-wide walk cannot inspect a retired transform at this point.
    Check(world->DaylightProblem().find("Missing sun") != std::string::npos, "Retiring sun still active");
    RefuseSpawn(world, root, "Missing sun");
    session.Stop();
    Check(!world->IsRunning() && world->GetChildren().size()==1 && !world->IsEntityValid(ids.front()),
          "Stop retained a pending prefab child");
    std::cout << "PASS prefab destination view, child references, retry and pending cleanup" << std::endl;
}

static void PrefabCapacityChecks()
{
    auto source = CreateRef<Scene>();
    auto candidate = source->CreateEntity("Addition");
    RuntimeSession session;
    auto scene = CreateRef<Scene>();
    scene->Presentation().SceneReferred = true;
    for (unsigned i=0; i<MaxLocalLights; ++i) scene->CreateEntity().AddComponent<PointLightComponent>();
    for (unsigned i=0; i<MaxRectLights; ++i) scene->CreateEntity().AddComponent<RectLightComponent>();
    session.Start({}, scene);
    const auto world = session.GetScene();
    candidate.AddComponent<SpotLightComponent>().CastShadows = true;
    RefuseSpawn(world, candidate, "shadow maps");
    candidate.GetComponent<SpotLightComponent>().CastShadows = false;
    RefuseSpawn(world, candidate, "320 enabled local lights");
    candidate.RemoveComponent<SpotLightComponent>();
    candidate.AddComponent<RectLightComponent>();
    RefuseSpawn(world, candidate, "rectangle lights");
    candidate.RemoveComponent<RectLightComponent>();
    session.Stop();

    auto display = CreateRef<Scene>();
    session.Start({}, display);
    candidate.AddComponent<RectLightComponent>();
    RefuseSpawn(session.GetScene(), candidate, "scene-referred");
    candidate.RemoveComponent<RectLightComponent>();
    candidate.AddComponent<CameraComponent>();
    auto camera = session.GetScene()->InstantiateEntity(candidate, {});
    Check(session.GetScene()->GetPrimaryCameraEntity() == camera, "Refused a first primary on an ordinary world");
    candidate.RemoveComponent<CameraComponent>();
    session.Stop();

    auto full = CreateRef<Scene>();
    for (size_t i=0; i<Scene::MaxEntities; ++i) full->CreateEntity();
    session.Start({}, full);
    RefuseSpawn(session.GetScene(), candidate, "10000-entity limit");
    session.Stop();
    std::cout << "PASS prefab combined light, shared shadow, camera and entity capacity" << std::endl;

    auto screens = CreateRef<Scene>();
    for (size_t i=0; i<RuntimeUI::MaxScreens; ++i)
        screens->CreateEntity().AddComponent<UICanvasComponent>().Screen.Managed = true;
    session.Start({}, screens);
    candidate.AddComponent<UICanvasComponent>().Screen.Managed = true;
    RefuseSpawn(session.GetScene(), candidate, "screen limit");
    candidate.GetComponent<UICanvasComponent>().Screen.Managed = false;
    auto panel = session.GetScene()->InstantiateEntity(candidate, {});
    Check(bool(panel), "Legal unmanaged canvas rejected");
    session.GetScene()->ValidateUI();
    session.Stop();
    auto rects = CreateRef<Scene>();
    for (size_t i = 0; i < GameUI::InputRouter::MaxButtons; ++i)
        rects->CreateEntity().AddComponent<UIRectComponent>();
    session.Start({}, rects);
    auto rectangle = source->CreateEntity("Rectangle");
    rectangle.AddComponent<UIRectComponent>();
    RefuseSpawn(session.GetScene(), rectangle, "declared rect limit");
    session.Stop();

    // A valid 17th field reaches combined control admission after the
    // relationships have been installed. Its entire subtree must unwind.
    auto entry = [](Entity field) {
        field.AddComponent<UIRectComponent>();
        field.AddComponent<TextComponent>();
        field.AddComponent<UIButtonComponent>().Kind = GameUI::ControlKind::TextEntry;
        field.AddComponent<UITextEntryComponent>();
    };
    auto form = CreateRef<Scene>();
    for (unsigned i = 0; i < 16; ++i) entry(form->CreateEntity());
    session.Start({}, form);
    auto field = source->CreateEntity("Field");
    entry(field);
    source->Reparent(field, candidate, TransformPolicy::KeepLocal);
    RefuseSpawn(session.GetScene(), candidate, "Text-entry declaration limit");
    field.RemoveComponent<UITextEntryComponent>();
    field.GetComponent<UIButtonComponent>().Kind = GameUI::ControlKind::Button;
    const auto active = session.GetScene();
    auto retry = active->InstantiateEntity(candidate, {});
    Check(active->GetSubtree(retry).size()==2 && active->GetAllEntitiesWith<IDComponent>().size()==18,
          "Control rollback leaked entities or broke retry");
    active->ValidateUI();
    session.Stop();
    Check(active->GetAllEntitiesWith<IDComponent>().size()==16, "Pending UI subtree survived Stop");
    std::cout << "PASS prefab screen capacity, control rollback and retry" << std::endl;
}
