// Maintained game-facing data checked through real scene/session services.
// Synthetic devices establish routing, not physical controller/reader acceptance.
static void ValidateExampleDocuments(const Ref<Project>& project) {
    const auto root=project->GetAssetRoot();
    for(const auto& item:std::filesystem::recursive_directory_iterator(root)) {
        const auto ext=item.path().extension();
        if(ext!=".hazel"&&ext!=".hprefab")continue;
        auto relative=std::filesystem::relative(item.path(),root);
        auto scene=ext==".hazel"?project->LoadScene(relative):Prefab::Load(root,relative);
        scene->ValidateHierarchy();scene->ValidateSprites();scene->ValidateUI();
        for(auto handle:scene->GetAllEntitiesWith<ScriptComponent>()) {
            const auto& name=Entity(handle,scene.get()).GetComponent<ScriptComponent>().ClassName;
            Check(name.empty()||ScriptEngine::EntityClassExists(name),"An example document retains an unavailable script class");
        }
    }
}

static void TutorialIntegrationChecks(const std::filesystem::path& source,
                                      const std::filesystem::path& captures,
                                      const Ref<Framebuffer>& framebuffer) {
    auto project=Project::Load(source);Check(bool(project),"Cannot load UI tutorial project");
    ScriptEngine::Init(Project::GetAssetFileSystemPath(project->GetConfig().ScriptModulePath));
    ValidateExampleDocuments(project);
    auto authored=project->LoadScene("Scenes/UI Tutorial.hazel");
    const auto baseline=SceneSerializer(authored).CaptureAuthoredState();
    RuntimeSession session;session.Resize(1024,600);session.ResizeFramebuffer(1024,600);
    framebuffer->Resize(1024,600);
    session.Start(project,authored);
    GameUI::DeviceSample sample;sample.Point={1000,590};session.SetInput(sample.Point,true);
    auto update=[&](bool capture=false){
        framebuffer->Bind();framebuffer->Clear({.025f,.04f,.055f,1});
        session.GetScene()->OnUpdateRuntime(.016f,nullptr,framebuffer);
        Check(session.GetScene()->GetUIError().empty() && session.GetScene()->RenderError().empty(),
              "Tutorial published a layout/resource error");
        if (!capture) {framebuffer->Unbind();framebuffer->Cancel();}
    };
    auto neutral=[&]{sample.Keys.fill(false);sample.Mouse.fill(false);session.RouteUIInput(sample,.016f,true);update();};
    neutral();neutral();
    auto scene=session.GetScene();
    auto named=[&](const char* name){auto e=scene->FindEntityByName(name);Check(bool(e),name);return uint64_t(e.GetUUID());};
    auto accept=[&](uint64_t id){
        neutral();Check(scene->FocusUI(id),"Tutorial control was not focus eligible");
        sample.Keys[Key::Enter]=true;session.RouteUIInput(sample,.016f,true);update();neutral();
    };
    const auto owner=named("UI Tutorial owner"),main=named("UI Tutorial"),pages=named("Tutorial pages");
    Check(scene->GetUIDiagnostics().EventOwner==owner&&scene->GetUIDiagnostics().Scope==main,"Tutorial event recipient does not match its authored owner");
    accept(named("Advance preview"));Check(std::abs(scene->GetUIProgress(named("Preview progress"))-.35f)<.001f,"Tutorial button event did not reach its owner exactly once");
    auto invoker=named("Open tutorial dialog"),modal=named("Tutorial confirmation");
    accept(invoker);Check(scene->IsUIScreenOpen(modal)&&scene->IsGameplayInputBlocked(),"Tutorial modal did not open/block gameplay");
    sample.Keys[Key::Escape]=true;session.RouteUIInput(sample,.016f,true);update();neutral();
    Check(!scene->IsUIScreenOpen(modal)&&scene->GetUIDiagnostics().Focus==invoker,"Tutorial Cancel failed to restore the invoking focus");
    for(auto tab:{"Layout tab","Text tab","Controls tab","Compose tab","Welcome tab"}) {
        accept(named(tab));
        Check(scene->GetUISelection(pages)==named(tab),"Tutorial tab did not commit through shared selection");
        for(auto size:{glm::uvec2(1024,600),glm::uvec2(1280,720)}) {
            framebuffer->Resize(size.x,size.y);
            session.Resize(size.x,size.y);session.ResizeFramebuffer(size.x,size.y);update(true);
            const auto path=captures/(std::string("UI-Tutorial-")+tab+"-"+std::to_string(size.x)+".ppm");
            Capture(path,size.x,size.y);
            const auto* bounds=scene->GetUISnapshot().Find(pages);
            Check(bounds&&bounds->Bounds.Size.x>800&&bounds->Bounds.Size.y>350,"Tutorial page lost its usable arranged area");
        }
    }
    accept(named("Controls tab"));
    auto view=named("Controls page scroll"),slider=named("Preview amount");
    Check(scene->EnsureUIVisible(view,slider,true),"Tutorial control could not be revealed");neutral();
    scene->SetUISliderValue(slider,50);update();
    Check(scene->GetUISliderValue(slider)==50,"Tutorial silent slider setter failed");
    const auto before=scene->FindEntityByName("Event feedback").GetComponent<TextComponent>().TextString;
    update();Check(scene->FindEntityByName("Event feedback").GetComponent<TextComponent>().TextString==before,"Silent setter generated a tutorial user event");
    accept(slider);Check(scene->IsUISliderEditing(),"Tutorial slider did not enter adjustment");
    scene->SetUISliderValue(slider,75);update();neutral();
    Check(!scene->IsUISliderEditing()&&scene->GetUISliderValue(slider)==75&&std::abs(scene->GetUIProgress(named("Preview progress"))-.75f)<.001f,"Interrupted slider terminal overwrote the newer silent value/preview");
    const auto entry=named("Your display name");scene->SetUITextEntry(entry,u8"Renée");update();
    Check(scene->GetUITextEntry(entry)==u8"Renée","Tutorial entry lost its UTF-8 runtime value");
    Check(scene->EnsureUIVisible(view,entry,true),"Tutorial text field could not be revealed");
    accept(entry);Check(scene->IsUITextEditing(),"Tutorial Accept did not acquire text editing");
    KeyTypedEvent typed('!');session.SubmitUIEvent(typed,sample.Point,true);
    session.RouteUIInput(sample,.016f,true);update();
    auto edited=scene->GetUITextEntry(entry);
    Check(std::count(edited.begin(),edited.end(),'!')==1,"Committed tutorial text was lost or delivered twice");
    // Editing commands follow key events, not physical key-to-character polling.
    KeyPressedEvent cancelText(Key::Escape,false);session.SubmitUIEvent(cancelText,sample.Point,true);
    sample.Keys[Key::Escape]=true;session.RouteUIInput(sample,.016f,true);update();
    KeyReleasedEvent releaseText(Key::Escape);session.SubmitUIEvent(releaseText,sample.Point,true);neutral();
    Check(!scene->IsUITextEditing()&&scene->GetUITextEntry(entry)==u8"Renée"&&scene->IsUIScreenOpen(main)&&scene->FindEntityByName("Event feedback").GetComponent<TextComponent>().TextString.find("TextCancelled")==0,"Text Cancel leaked to the tutorial screen or restored stale source");
    const auto choice=named("Choose preview"),trigger=scene->GetEntityByUUID(choice).GetComponent<UIDropdownComponent>().Trigger;
    const auto selection=scene->GetUISelection(choice);
    Check(scene->EnsureUIVisible(view,trigger,true),"Scrolled tutorial dropdown could not be revealed");accept(trigger);
    Check(scene->IsUIDropdownOpen(choice),"Tutorial scrolled dropdown did not open");
    sample.Keys[Key::Escape]=true;session.RouteUIInput(sample,.016f,true);update();neutral();
    Check(!scene->IsUIDropdownOpen(choice)&&scene->GetUISelection(choice)==selection&&scene->GetUIDiagnostics().Focus==trigger,"Popup Cancel changed selection or lost return focus");
    for(int i=0;i<3;++i)update();
    const auto generation=scene->GetUISnapshot().Generation;
    const auto resources=Font::Resources();const auto prepared=scene->GetUIDiagnostics().PreparedRebuilds;
    for(int i=0;i<8;++i)update();
    Check(scene->GetUISnapshot().Generation==generation&&Font::Resources().LayoutBuilds==resources.LayoutBuilds&&Font::Resources().Generations==resources.Generations&&scene->GetUIDiagnostics().PreparedRebuilds==prepared,"Warm tutorial rebuilt unchanged layout, shaping, pages or prepared data");
    session.Stop();Check(SceneSerializer(authored).CaptureAuthoredState()==baseline,"Tutorial runtime state changed authored content");
    session.Start(project,authored);neutral();Check(scene!=session.GetScene(),"Tutorial Play did not replace runtime state");
    scene=session.GetScene();Check(scene->GetUITextEntry(named("Your display name"))=="Keeper","Tutorial Stop retained runtime text");session.Stop();
    std::cout<<"PASS: tutorial authored documents/prefabs, typed owner delivery, modal Cancel/return, tabs, 1024x600/1280x720, focus reveal, silent values/text and Play isolation\n";
}
