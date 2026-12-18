// Timings run separately, with frame capture and validation layers off.
void ReadinessCosts()
{
    using Clock=std::chrono::steady_clock;
    using Milliseconds=std::chrono::duration<double,std::milli>;
    auto& editor=m_Editor;
    auto& panel=*editor.m_Authoring;
    auto show=[](std::string name,std::vector<double> ms) {
        std::sort(ms.begin(),ms.end());
        const auto n=ms.size();
        std::cout<<"COST "<<name<<" n="<<n<<" min="<<ms.front()<<" p50="<<ms[n/2]
                 <<" p95="<<ms[n*95/100]<<" max="<<ms.back()<<" ms"<<std::endl;
    };
    if (m_Frame++==0) {
        Check(!std::getenv("HAZEL_EDITOR_RECORD"),"Disable capture for timing");
        Check(editor.OpenProject(m_Directory/"Body/Body.hproj"),editor.m_ActionError);
        Check(!editor.OnScenePlay(true),"Expected readiness issue for timings");
        return;
    }
    const auto now=Clock::now();
    if (m_Frame>20) m_PathTimes.push_back(Milliseconds(now-m_PathLast).count());
    m_PathLast=now;
    if (m_PathTimes.size()<120) return;
    show(panel.m_ShowProblems ? "problems-visible" : "problems-hidden",m_PathTimes);
    m_PathTimes.clear();
    if (++m_GalleryStep<4) {
        panel.m_ShowProblems=!panel.m_ShowProblems;
        m_Frame=1;
        return;
    }
    editor.m_EditorScene->GetEntityByUUID(42).GetComponent<StaticCollider3DComponent>().Radius=.05f;
    auto measure=[&](const char* name,auto action) {
        std::vector<double> ms;
        for (int i=0;i<40;++i) {
            const auto start=Clock::now();
            action();
            ms.push_back(Milliseconds(Clock::now()-start).count());
        }
        show(name,ms);
    };
    measure("body-validation",[&]{RuntimeSession::Validate(editor.m_EditorScene);});
    measure("body-play-stop",[&]{
        Check(editor.OnScenePlay(true),editor.m_ActionError);
        editor.OnSceneStop();
    });
    Check(editor.OpenProject(m_Directory/"Materials/TextureCompression.hproj"),editor.m_ActionError);
    measure("gallery-refresh-validation",[&]{
        Project::GetActive()->GetAssets()->Refresh();
        RuntimeSession::Validate(editor.m_EditorScene);
    });
    m_Done=true;
    Application::Get().Close();
}

// Controlled --installed-setup fixture. Only files beneath the disposable test
// directory are used. The launcher provides trusted Trial and Body projects.
void ReadinessWorkflow()
{
    if (std::getenv("HAZEL_TEST_READINESS_COST")) return ReadinessCosts();
    using Issue = AuthoringPanel::Issue;
    auto& editor=m_Editor;
    auto& panel=*editor.m_Authoring;
    auto& problems=panel.m_Problems;
    const auto trial=m_Directory/"Trial";
    const auto source=trial/"Assets/Scripts/Source/Trial.cs";
    const auto module=trial/"Assets/Scripts/Binaries/Trial.dll";
    auto next=[&] { ++m_GalleryStep; m_GalleryFrames=0; std::cout<<"Readiness "<<m_GalleryStep<<std::endl; };
    Check(++m_GalleryFrames<600,"Readiness timeout at "+std::to_string(m_GalleryStep));
    if (m_GalleryFrames<5 || panel.m_Tools.Busy()) return;
    switch (m_GalleryStep) {
    case 0:
        Check(Read(m_Directory/"fixture.txt")=="Hazel disposable Trial","Missing test fixture");
        Check(editor.OpenProject(trial/"Trial.hproj"),editor.m_ActionError);
        Check(panel.m_Preferences.SDK.empty() && panel.m_Preferences.Python.empty(),"Expected automatic tools");
        m_SetupAssembly=Read(module);
        {
            auto& name=editor.m_EditorScene->GetEntityByUUID(42).GetComponent<ScriptComponent>().ClassName;
            const auto original=name;
            name="Trial.DoesNotExist";
            Check(!editor.OnScenePlay(true) && !editor.OnScenePlay(true) && problems.size()==1 &&
                  problems.at(Issue::Play).EntityID==42 && problems.at(Issue::Play).Section=="Script" &&
                  panel.Locate(problems.at(Issue::Play)),"Missing class navigation or deduplication");
            name=original;
        }
        Check(editor.OnScenePlay(true),editor.m_ActionError);
        next(); return;
    case 1:
        if (editor.m_SceneState!=EditorLayer::SceneState::Edit) return;
        Check(problems.size()==1 && problems.at(Issue::Play).Reason.find("Trial.Child")!=std::string::npos &&
              !problems.at(Issue::Play).EntityID && !panel.m_ShowProblems,"Incorrect deferred fault");
        if (!SpriteCapture("01-stopped")) return;
        panel.ShowProblems();
        next(); return;
    case 2:
        if (!SpriteCapture("02-problems")) return;
        FileSystem::WriteFileAtomically(source,[](auto& out){out<<"deliberate compiler failure";});
        Check(panel.StartSetup(SetupOperation::BuildScripts),"Cannot start trusted build");
        next(); return;
    case 3:
        Check(!panel.m_Report.Success && panel.m_Report.PrerequisitesReady &&
              Read(module)==m_SetupAssembly && problems.count(Issue::Build) && problems.count(Issue::Play),
              "Failed compile lost previous state: "+panel.m_Report.Output);
        FileSystem::WriteFileAtomically(source,[&](auto& out){out<<Read(m_Directory/"Corrected.cs");});
        Check(panel.StartSetup(SetupOperation::BuildScripts),"Retry build");
        next(); return;
    case 4:
        Check(panel.m_Report.Success && Read(module)!=m_SetupAssembly && !problems.count(Issue::Build) &&
              problems.count(Issue::Play),"Build did not activate: "+panel.m_Report.Output);
        Check(editor.OnScenePlay(true),editor.m_ActionError);
        next(); return;
    case 5:
        Check(editor.m_SceneState==EditorLayer::SceneState::Play && problems.empty() &&
              editor.m_Console->Errors(),"Corrected Play failed or lost history");
        editor.OnSceneStop();
        Check(editor.OpenProject(m_Directory/"Body/Body.hproj"),editor.m_ActionError);
        Check(!editor.OnScenePlay(true) && problems.at(Issue::Play).EntityID==42,"Expected bad body");
        panel.ShowProblems();
        next(); return;
    case 6: {
        auto* window=ImGui::FindWindowByName("Problems");
        if (!window || !window->Active || !SpriteCapture("03-body")) return;
        const int issue=int(Issue::Play);
        if (ActivateWorkflowItem(window, ImHashStr("Show Collider 3D",0,ImHashData(&issue,sizeof(issue),window->ID)))) next();
        return;
    }
    case 7: {
        auto ball=editor.m_SceneHierarchyPanel.GetSelectedEntity();
        Check(ball && ball.GetUUID()==42 && ball.HasComponent<StaticCollider3DComponent>(), "Wrong Properties target");
        if (!SpriteCapture("04-properties")) return;
        ball.GetComponent<StaticCollider3DComponent>().Radius=.05f;
        Check(editor.SaveScene() && editor.OpenScene(editor.m_EditorScenePath) && editor.OnScenePlay(true),
              "Repaired sphere was not playable: "+editor.m_ActionError);
        editor.OnSceneStop();
        next(); return;
    }
    case 8:
        Check(problems.empty() && editor.m_Console->Errors(),"Stale indication or erased history");
        if (!SpriteCapture("05-repaired")) return;
        std::cout<<"PASS: deferred Trial.Child, automatic tools, failed build, staged repair, physics Properties and retry\n";
        panel.m_ShowProblems=false;
        Check(editor.OpenProject(m_Directory/"Materials/TextureCompression.hproj"),editor.m_ActionError);
        Check(editor.m_SceneHierarchyPanel.SetSelectedEntity(editor.m_EditorScene->FindEntityByName("ColorAlphaPNG size 1.0")),
              "Missing gallery slot");
        editor.m_SceneHierarchyPanel.RestoreSections({{"Transform",false},{"Mesh Renderer",true}});
        next(); return;
    case 9:
    case 11: {
        auto* window=ImGui::FindWindowByName("Properties");
        if (!window || !window->Active) return;
        auto entity=editor.m_SceneHierarchyPanel.GetSelectedEntity();
        auto mesh=editor.m_EditorScene->GetAssets()->Mesh(entity.GetComponent<MeshRendererComponent>().Mesh).Accepted;
        const auto& slot=mesh->Definition.Slots.front();
        auto seed=ImHashStr(std::to_string(editor.m_EditorScene->GetIdentity()).c_str(),0,window->ID);
        seed=ImHashStr(std::to_string(uint64_t(entity.GetUUID())).c_str(),0,seed);
        seed=ImHashStr("Mesh Renderer",0,seed);
        seed=ImHashStr("##component",0,seed);
        seed=ImHashStr(AssetKey(slot.ID).c_str(),0,seed);
        if (ActivateWorkflowItem(window,ImHashStr("Copy for this slot...",0,seed))) next();
        return;
    }
    case 10:
    case 12:
    case 13: {
        auto& stack=ImGui::GetCurrentContext()->OpenPopupStack;
        if (stack.empty() || !stack.back().Window) return;
        auto* popup=stack.back().Window;
        if (popup->Viewport) m_BrowserCaptureViewports[m_GalleryStep==10 ? "06-copy" : "07-collision"]=popup->Viewport->ID;
        if (m_GalleryStep==10 && !SpriteCapture("06-copy")) return;
        if (m_GalleryStep==13 && !SpriteCapture("07-collision")) return;
        if (m_GalleryStep==13) {
            auto& slots=editor.m_SceneHierarchyPanel.GetSelectedEntity().GetComponent<MeshRendererComponent>().Materials;
            Check(slots.size()==1 && slots.begin()->second=="Materials/MaterialCopy.hmat","Collision changed assignment");
        }
        if (ActivateWorkflowItem(popup,popup->GetID(m_GalleryStep==13 ? "Cancel" : "Copy and assign"))) next();
        return;
    }
    case 14: {
        auto scene=editor.m_EditorScene;
        auto mesh=scene->FindEntityByName("ColorAlphaPNG size 1.0");
        auto other=scene->FindEntityByName("ColorAlphaPNG size 0.45");
        Check(other.GetComponent<MeshRendererComponent>().Materials.empty(),"Assignment leaked to shared user");
        panel.m_ActiveDocument=EditorDocument::Scene;
        Check(panel.UndoRedo(false) && mesh.GetComponent<MeshRendererComponent>().Materials.empty() &&
              panel.UndoRedo(true) && mesh.GetComponent<MeshRendererComponent>().Materials.size()==1,
              "Isolated material assignment history");
        panel.SelectAsset("Materials/MaterialCopy.hmat");
        next(); return;
    }
    case 15: {
        Check(panel.m_Materials.HasDocument(),"Could not open isolated material: "+panel.m_Materials.m_Error+" "+editor.m_ActionError);
        auto& document=*panel.m_Materials.m_Document;
        if (m_CloseCycle==0 || m_CloseCycle==2) {
            auto value=document.Draft();
            if (m_CloseCycle==2) Check(value.Name=="Independent slot","Save and Continue lost material");
            value.Name=m_CloseCycle==0 ? "Independent slot" : "Discard me";
            document.Preview(value);
            document.Finish();
        }
        if (m_CloseCycle==3) Check(document.Draft().Name=="Independent slot" && !document.Dirty(),"Discard leaked into file");
        if (m_CloseCycle==1) Check(document.Draft().Name=="Independent slot" && document.Dirty(),"Cancel discarded draft");
        auto* material=ImGui::FindWindowByName("###Material");
        if (!material || !material->Active) return;
        if (material->DockIsActive) {
            ImGui::DockContextQueueUndockWindow(ImGui::GetCurrentContext(),material);
            return;
        }
        const auto id=material->GetID("#CLOSE");
        ImGui::FocusWindow(material);
        ImGui::GetCurrentContext()->NavInitRequest=false;
        ImGui::SetNavID(id,ImGuiNavLayer_Menu,material->NavRootFocusScopeId,ImRect(0,0,0,0));
        ImGui::ActivateItem(id);
        next(); return;
    }
    case 16: {
        if (m_CloseCycle==3) {
            Check(!panel.m_Materials.HasDocument() && !panel.m_Documents.Pending() && editor.SaveScene(),
                  "Clean material close or save failed");
            std::cout<<"PASS: detached material title bar, Cancel, Save, Discard and clean close\n";
            next(); return;
        }
        auto& stack=ImGui::GetCurrentContext()->OpenPopupStack;
        if (!panel.m_Documents.Pending() || stack.empty() || !stack.back().Window) return;
        auto* dialog=stack.back().Window;
        Check(panel.m_Materials.Dirty() && panel.m_Documents.Intent()==OperationIntent::CloseMaterial,
              "Dirty draft did not reach material guard");
        const char* option=m_CloseCycle==0 ? "Cancel" : m_CloseCycle==1 ? "Save and Continue" : "Discard";
        if (ActivateWorkflowItem(dialog,dialog->GetID(option))) next();
        return;
    }
    case 17:
        if (m_CloseCycle<3) {
            Check(!panel.m_Documents.Pending() && panel.m_Materials.HasDocument()==(m_CloseCycle==0),
                  "Wrong guard outcome");
            if (m_CloseCycle) panel.SelectAsset("Materials/MaterialCopy.hmat");
            ++m_CloseCycle;
            m_GalleryStep=14;
            next(); return;
        }
        Check(panel.StartImport(true,"ColorAlphaPNG/Import.himport"),"Reimport owned source");
        next(); return;
    case 18: {
        Check(panel.m_Report.Success,panel.m_Report.Output);
        const auto sceneFile=editor.m_EditorScenePath;
        Check(editor.OpenScene(sceneFile),editor.m_ActionError);
        auto scene=editor.m_EditorScene;
        auto mesh=scene->FindEntityByName("ColorAlphaPNG size 1.0");
        auto other=scene->FindEntityByName("ColorAlphaPNG size 0.45");
        auto slots=mesh.GetComponent<MeshRendererComponent>().Materials;
        Check(slots.size()==1 && scene->GetAssets()->Material(slots.begin()->second).Accepted->Name=="Independent slot" &&
              other.GetComponent<MeshRendererComponent>().Materials.empty(),"Refresh or reopen lost isolated material");
        Check(editor.OnScenePlay(true),editor.m_ActionError);
        editor.OnSceneStop();
        std::cout<<"PASS: TextureCompression shared users, isolated slot copy, collision, cancel, undo/redo, edit, save, reimport, reopen, Play/Stop\n";
        editor.m_Studio.Open();
        next(); return;
    }
    case 19:
    case 20:
    case 21:
    case 22: {
        auto* studio=ImGui::FindWindowByName("Render Studio");
        auto* view=ImGui::FindWindowByName("Viewport");
        if (!studio || !studio->Active || !view || !view->DockId) return;
        if (m_GalleryStep==19) {
            ImGui::DockContextQueueUndockWindow(ImGui::GetCurrentContext(),studio);
        } else if (m_GalleryStep==20) {
            if (studio->DockId) return;
            const auto origin=ImGui::GetMainViewport()->Pos;
            ImGui::SetWindowPos(studio,{origin.x+60,origin.y+60});
            ImGui::SetWindowSize(studio,{420,490});
            ImGui::FocusWindow(studio);
            Check(editor.OnScenePlay(true),editor.m_ActionError);
        } else if (m_GalleryStep==21) {
            Check(!studio->DockId && studio->Size.x==420 && editor.m_SceneState==EditorLayer::SceneState::Play,
                  "Studio detach or Play failed");
            if (studio->Viewport) m_BrowserCaptureViewports["08-studio"]=studio->Viewport->ID;
            if (!SpriteCapture("08-studio")) return;
            ImGui::FocusWindow(view);
            ImGui::DockBuilderDockWindow("Render Studio",view->DockId);
        } else {
            Check(studio->DockId==view->DockId,"Studio redock");
            editor.OnSceneStop();
            editor.m_Studio.Visible=false;
            std::cout<<"PASS: Studio programmatic detach, resize, Play, focus and redock\n";
            m_Done=true;
            Application::Get().Close();
            return;
        }
        next();
        return;
    }
    }
}
