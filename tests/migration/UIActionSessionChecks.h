// Production RuntimeSession adapter, Scene snapshot, native writes, managed API and storage.
static void UIActionSessionChecks(const Ref<Project>& project,const std::filesystem::path& directory) {
    using namespace GameUI;
    auto authored=Make("UI action API","Migration.UIActionsProbe");
    auto canvas=authored->CreateEntityWithUUID(80,"Action menu");auto& c=canvas.AddComponent<UICanvasComponent>();c.ReferenceSize={400,400};c.SafeInsets={0,0,0,0};c.Modal=true;
    for(uint64_t i=0;i<4;++i){auto e=authored->CreateEntityWithUUID(81+i,"Action button");authored->Reparent(e,canvas,TransformPolicy::KeepLocal);auto& r=e.AddComponent<UIRectComponent>();r.FixedSize={80,40};r.Offset={float((i%2)*120),float((i/2)*80)};auto& b=e.AddComponent<UIButtonComponent>();b.Action="test";b.TabOrder=int(i);}
    auto previous=project->GetConfig();project->GetConfig().SaveNamespace="ui-actions-test";project->GetConfig().StartScene="Scenes/Target.hazel";
    auto defaults=UIBindings::Defaults();defaults.Actions[size_t(UIAction::Accept)].Alternate=Key::Z;project->GetConfig().UIBindings=defaults;
    auto yaml=ProjectSerializer(project).SerializeText();auto descriptor=directory/"bindings.hproj";std::ofstream(descriptor)<<yaml;
    auto reopened=Project::LoadCandidate(descriptor);Check(reopened&&SerializeBindings(reopened->GetUIBindings())==SerializeBindings(defaults),"Project UI defaults lost persistence");
    const char* savedRoot=std::getenv("HAZEL_SAVE_ROOT");const std::string oldRoot=savedRoot?savedRoot:"";
    auto changeRoot=[](const std::string& root){
#ifdef HZ_PLATFORM_WINDOWS
        _putenv_s("HAZEL_SAVE_ROOT",root.c_str());
#else
        if(root.empty())unsetenv("HAZEL_SAVE_ROOT");else setenv("HAZEL_SAVE_ROOT",root.c_str(),1);
#endif
    };
    changeRoot((directory/"private-user").string());
    RuntimeSession session;session.SetPersistentStorage(true);session.Resize(400,400);session.Start(project,authored);
    Check(ScriptEngine::GetEntityScriptInstance(2)->GetFieldValue<bool>("Passed"),"Managed UI binding/settings round trips failed");
    DeviceSample sample;auto route=[&]{session.SetInput(sample.Point,true);session.RouteUIInput(sample,.016f,true);};
    route();sample.Pad.Device=0;route();sample.Pad.Buttons[size_t(GamepadButton::Right)]=true;route();
    auto scene=session.GetScene();Check(scene->GetUIDiagnostics().Focus==82&&scene->IsGameplayInputBlocked()&&!session.IsGameplayInputEnabled(),"Production spatial gamepad input / gameplay gate failed");
    sample.Pad.Buttons.fill(false);route();sample.Pad.Buttons[size_t(GamepadButton::A)]=true;route();Action action;
    Check(scene->ConsumeUIAction(0,action)&&action.Entity==82&&!scene->ConsumeUIAction(0,action),"Gamepad activation lost/duplicated at scene boundary");
    sample.Pad.Buttons.fill(false);route();sample.Pad.Buttons[size_t(GamepadButton::B)]=true;route();
    Check(!scene->ConsumeUICancel(0)&&scene->ConsumeUICancel(80)&&!scene->ConsumeUICancel(80),"Cancel escaped its current canvas scope or duplicated");
    sample.Pad.Buttons.fill(false);route();scene->GetEntityByUUID(82).GetComponent<UIRectComponent>().Visible=false;scene->RefreshUI();Check(scene->GetUIDiagnostics().Focus==81,"Native visibility mutation retained focus");
    // Pending cancellation must reconcile changed scope at delivery as activations do.
    sample.Pad.Buttons[size_t(GamepadButton::B)]=true;route();scene->GetEntityByUUID(80).GetComponent<UICanvasComponent>().Modal=false;Check(!scene->ConsumeUICancel(80),"Cancel targeted a retired modal scope");
    sample.Pad.Device=-1;sample.Pad.Buttons.fill(false);route();route();
    session.CancelUIGestures();route();
    for(auto key:{Key::Tab,Key::Enter}){KeyPressedEvent down(key);KeyReleasedEvent up(key);session.SubmitUIEvent(down,{300,300},true);session.SubmitUIEvent(up,{300,300},true);}
    route();Check(scene->ConsumeUIAction(0,action)&&action.Entity==81&&!scene->ConsumeUIAction(0,action),"Ordered host Tab/Accept edges were lost at nonmodal ownership entry");
    Check(scene->IsGameplayInputBlocked(),"Consumed quick UI gesture leaked to gameplay");
    sample.Keys[Key::Escape]=true;route();Check(scene->ConsumeUICancel(0)&&scene->IsGameplayInputBlocked(),"Nonmodal Cancel released its gameplay gate during the consumed frame");
    route();Check(!session.IsGameplayInputEnabled(),"Held consumed Cancel leaked to gameplay on the next update");
    sample.Keys.fill(false);route();Check(!scene->IsGameplayInputBlocked(),"Cancel did not release nonmodal keyboard ownership afterward");
    scene->GetEntityByUUID(80).GetComponent<UICanvasComponent>().Modal=true;scene->RefreshUI();route();
    MouseButtonPressedEvent pointerDown(Mouse::ButtonLeft);MouseButtonReleasedEvent pointerUp(Mouse::ButtonLeft);
    session.SubmitUIEvent(pointerDown,{10,10},true);session.SubmitUIEvent(pointerUp,{10,10},true);
    KeyPressedEvent rightDown(Key::Right);KeyReleasedEvent rightUp(Key::Right);
    session.SubmitUIEvent(rightDown,{10,10},true);session.SubmitUIEvent(rightUp,{10,10},true);route();
    Check(scene->GetUIDiagnostics().Focus==84&&scene->ConsumeUIAction(0,action)&&action.Entity==81&&!scene->ConsumeUIAction(0,action),"Ordered fresh navigation after a pointer click was lost/duplicated in the real scene");
    authored->GetEntityByUUID(2).RemoveComponent<ScriptComponent>();
    auto override=defaults;override.Actions[size_t(UIAction::Accept)].Key=Key::X;session.ApplyUIBindings(override);
    const auto folder = directory/"private-user/ui-actions-test";
    const auto legacy = folder/"slot-engine-ui-bindings.save", controls = folder/"@ui-bindings.save";
    Check(!std::filesystem::exists(legacy) && std::filesystem::is_regular_file(controls), "Public control key");
    session.Stop();
    const std::string prefix = "Version: 1\nOwner: ui-actions-test\nSlot: engine-ui-bindings\nPayload: ";
    const auto progress = prefix + "default";
    FileSystem::WriteNewFile(legacy, progress);
    session.Start(project,authored);
    Check(session.GetUIBindings().Actions[size_t(UIAction::Accept)].Key==Key::X &&
          session.Storage().Read("engine-ui-bindings")=="default", "Private override or legacy progress lost");
    auto trigger = [&](int key) {
        sample = {};
        route();
        KeyPressedEvent down(key);
        KeyReleasedEvent up(key);
        session.SubmitUIEvent(down,{300,300},true);
        session.SubmitUIEvent(up,{300,300},true);
        route();
        return session.GetScene()->ConsumeUIAction(0,action);
    };
    Check(!trigger(Key::Enter) && trigger(Key::X), "Effective Accept did not follow Apply");
    session.ResetUIBindings();
    Check(!trigger(Key::X) && trigger(Key::Enter), "Effective Accept did not follow Reset");
    session.Stop();
    session.Start(project,authored);
    Check(session.UIBindingWarning().empty() && session.GetUIBindings().Actions[size_t(UIAction::Accept)].Alternate==Key::Z &&
          FileDocument::Read(legacy)==progress, "Reset changed progress or lost custom defaults");
    session.Stop();
    const auto accepted = FileDocument::Read(controls);
    auto seed = [&](const auto& path,const auto& text) {
        FileSystem::WriteFileAtomically(path,[&](auto& out){out<<text;});
    };
    const std::string invalid = "Version: 1\nOwner: ui-actions-test\nSlot: '@ui-bindings'\nPayload: invalid";
    seed(controls,invalid);
    session.Start(project,authored);
    bool failed=false;
    try { session.ApplyUIBindings(override); } catch (const std::exception&) { failed=true; }
    Check(failed && !session.UIBindingWarning().empty() && FileDocument::Read(controls)==invalid &&
          session.GetUIBindings().Actions[size_t(UIAction::Accept)].Key==Key::Enter, "Invalid private settings replaced");
    session.Stop();
    seed(controls,accepted);
    session.Start(project,authored);
    session.ApplyUIBindings(override);
    seed(controls,accepted); // A different valid incumbent since Apply.
    failed=false;
    try { session.ResetUIBindings(); } catch (const std::exception&) { failed=true; }
    Check(failed && session.GetUIBindings().Actions[size_t(UIAction::Accept)].Key==Key::X &&
          FileDocument::Read(controls)==accepted && FileDocument::Read(legacy)==progress, "Refused Reset changed state");
    session.Stop();
    // Use independent namespaces so no legacy byte is removed to enter the test.
    int index = 0;
    for (const auto& value : std::vector<std::string>{"opaque game v8", SerializeBindings(override),
                                                      "default", "[broken", "future", "malformed", "bad-encoding", "case-alias"}) {
        const auto owner = "Legacy" + std::to_string(++index);
        project->GetConfig().SaveNamespace = owner;
        const auto dir = directory/"private-user"/owner;
        std::filesystem::create_directory(dir);
        const std::string slot = value == "case-alias" ? "Engine-UI-Bindings" : "engine-ui-bindings";
        const auto file = dir/("slot-" + slot + ".save");
        YAML::Node doc;
        doc["Version"] = value=="future" ? 9 : 1;
        doc["Owner"] = owner;
        doc["Slot"] = slot;
        doc["Payload"] = value;
        const auto bytes = value=="malformed" ? "[invalid" : value=="bad-encoding" ? "\xff" : YAML::Dump(doc);
        FileSystem::WriteNewFile(file,bytes);
        session.Start(project,authored);
        Check(!session.UIBindingWarning().empty() && session.GetUIBindings().Actions[size_t(UIAction::Accept)].Key==Key::Enter,
              "Inferred controls from ambiguous data");
        const bool readable = value != "future" && value != "malformed" && value != "bad-encoding";
        auto verifyRead = [&] {
            try {
                auto payload = session.Storage().Read(slot);
                Check(readable && payload == value, "Legacy progress reset or changed");
            } catch (const std::runtime_error& error) {
                Check(!readable && std::string(error.what()).find("Preserve the file") != std::string::npos,
                      "Missing legacy recovery diagnostic");
            }
        };
        verifyRead();
        for (const std::string key : {"engine-ui-bindings", "Engine-UI-Bindings"}) {
            bool refused = false;
            try { session.Storage().Write(key,"overwrite"); }
            catch (const std::runtime_error& error) {
                refused = std::string(error.what()).find("choose another slot") != std::string::npos;
            }
            Check(refused && FileDocument::Read(file)==bytes && !std::filesystem::exists(dir/"@ui-bindings.save"),
                  "Legacy refusal changed data");
        }
        session.ApplyUIBindings(override);
        session.Stop();
        session.Start(project,authored);
        Check(session.UIBindingWarning().empty() && session.GetUIBindings().Actions[size_t(UIAction::Accept)].Key==Key::X,
              "Private controls did not survive restart");
        verifyRead();
        session.ResetUIBindings();
        session.Stop();
        session.Start(project,authored);
        Check(session.UIBindingWarning().empty() && session.GetUIBindings().Actions[size_t(UIAction::Accept)].Key==Key::Enter &&
              FileDocument::Read(file)==bytes, "Legacy changed or reset did not survive restart");
        session.Stop();
    }
    project->GetConfig().SaveNamespace = "Unreadable";
    const auto unreadable = directory/"private-user/Unreadable/slot-engine-ui-bindings.save";
    std::filesystem::create_directory(unreadable.parent_path());
    FileSystem::WriteNewFile(unreadable, "[broken");
    session.Start(project, Make("Bad legacy", "Migration.LegacyReadProbe"));
    Check(ScriptEngine::GetEntityScriptInstance(2)->GetFieldValue<bool>("Passed") &&
          FileDocument::Read(unreadable)=="[broken", "Managed read hid unreadable progress");
    session.Stop();
#ifndef HZ_PLATFORM_WINDOWS
    const auto permissions = std::filesystem::status(unreadable).permissions();
    std::filesystem::permissions(unreadable, std::filesystem::perms::none);
    session.Start(project, Make("Denied legacy", "Migration.LegacyReadProbe"));
    Check(ScriptEngine::GetEntityScriptInstance(2)->GetFieldValue<bool>("Passed"),
          "Managed read hid permission error");
    session.Stop();
    std::filesystem::permissions(unreadable, permissions);
    Check(FileDocument::Read(unreadable)=="[broken", "Denied progress changed");
#endif
    project->GetConfig().SaveNamespace.clear();
    session.Start(project,authored);
    auto disabled = [&](auto operation) {
        try { operation(); } catch (const std::invalid_argument&) { return true; }
        return false;
    };
    Check(disabled([&]{ session.Storage().Read("score"); }) &&
          disabled([&]{ session.Storage().Write("score","1"); }) &&
          disabled([&]{ session.ApplyUIBindings(override); }) && disabled([&]{ session.ResetUIBindings(); }) &&
          session.GetUIBindings().Actions[size_t(UIAction::Accept)].Key==Key::Enter, "Blank namespace persisted");
    session.Stop();
    project->GetConfig()=previous;changeRoot(oldRoot);
    std::cout<<"PASS: production UI actions, spatial pad routing, scoped Cancel, native retirement, managed bindings and persistent/corrupt/reset/failed overrides\n";
}
