// Included by EditorWorkflowSmoke. Each case gets a separate native process and project copy.
Ref<Scene> m_FaultDocument, m_FaultDraft, m_FaultWorld;
Ref<ScriptInstance> m_FaultSibling;
Ref<ScriptClass> m_SwitchedClass;
std::string m_SavedScene, m_EditedScene, m_SceneBytes, m_PrefabBytes, m_DraftState;
UUID m_FaultSelection{0};

static void QueueScriptReload(const std::filesystem::path& module)
{
    struct Witness final : LogReceiver {
        std::atomic<bool> Queued{false};
        void Receive(const LogRecord& record) override {
            if (record.Message.find("Queued script reload for generation ")==0) Queued=true;
        }
    };
    auto witness=std::make_shared<Witness>();
    auto subscription=Log::Observe(witness,spdlog::level::trace);
    // Hold the main thread until the watcher has actually submitted its work.
    std::filesystem::last_write_time(module,std::filesystem::file_time_type::clock::now());
    for (int i=0; i<300 && !witness->Queued; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    Check(witness->Queued,"No queued assembly watcher event");
    std::cout<<"SCRIPT watcher queued"<<std::endl;
}

void ScriptFaultChecks(std::string_view mode)
{
    auto& e=m_Editor;
    auto& a=*e.m_Authoring;
    auto& panel=e.m_SceneHierarchyPanel;
    auto& history=a.m_SceneHistory;
    const auto root=Project::GetAssetDirectory();
    const auto prefab=root/"Prefabs/Fault.hprefab";
    const auto module=root/"Scripts/Binaries/Regression.dll";
    auto probe=ScriptEngine::GetEntityClass("Migration.FaultSibling");
    const bool reload=mode=="reload" || mode=="watch";
    if (++m_Frame<3) return;
    Check(bool(probe),"Missing fault fixture");
    if (m_Frame==3) {
        Check(reload || mode=="deferred" || mode=="create" || mode=="initial","Unknown script fault case");
        e.NewScene();
        auto scene=m_FaultDocument=e.m_EditorScene;
        scene->OnViewportResize(640,480);
        scene->CreateEntity("Camera").AddComponent<CameraComponent>();
        auto sibling=scene->CreateEntityWithUUID(42,"Valid sibling");
        sibling.AddComponent<ScriptComponent>().ClassName="Migration.FaultSibling";
        sibling.AddComponent<Rigidbody2DComponent>();
        auto child=scene->CreateEntityWithUUID(43,"Child");
        child.AddComponent<ScriptComponent>().ClassName="Migration.FaultChild";
        child.AddComponent<Rigidbody2DComponent>();
        Prefab::Save(root,"Prefabs/Fault.hprefab",scene,child);
        if (mode!="initial") scene->DestroyEntity(child);
        Check(panel.AddUI(0) && panel.AddUI(3),"Cannot prepare editable button");
        auto button=panel.GetSelectedEntity();
        m_FaultSelection=button.GetUUID();
        e.m_EditorScenePath=root/"Scenes/Fault.hazel";
        Check(e.SaveScene(),e.m_ActionError);
        m_SceneBytes=Read(e.m_EditorScenePath);
        m_PrefabBytes=Read(prefab);
        m_SavedScene=a.SceneText();
        Check(e.m_UIEdit.Begin(scene,m_FaultSelection,4,&history) && e.m_UIEdit.Update({20,0}),"Gesture failed");
        e.m_UIEdit.Finish(false);
        m_EditedScene=a.SceneText();
        a.SelectAsset(prefab);
        m_FaultDraft=a.m_PrefabScene;
        Check(bool(m_FaultDraft),"Missing prefab draft");
        Prefab::GetEntity(m_FaultDraft).GetComponent<TagComponent>().Tag="Unsaved child";
        m_DraftState=SceneSerializer(m_FaultDraft).CaptureAuthoredState();
        a.m_ActiveDocument=EditorDocument::Scene;
        panel.SetSelectedEntity(button);
        Check(history.Dirty(m_EditedScene) && a.m_PrefabHistory.Dirty(m_DraftState),"No dirty inputs");
        probe->InvokeStatic("Configure",reload ? "valid" : mode.data());
        std::cout<<"SCRIPT CASE "<<mode<<" dirty scene + prefab, selection="<<uint64_t(m_FaultSelection)<<std::endl;
        const bool started=e.OnScenePlay(true);
        Check(started==(mode!="initial"),e.m_ActionError);
        m_FaultWorld=e.m_ActiveScene;
        m_FaultSibling=ScriptEngine::GetEntityScriptInstance(42);
        return;
    }
    if (m_Frame==4 && reload) {
        Check(probe->InvokeStatic("Matches","SUPCI")==1,"Did not spawn before reload");
        probe->InvokeStatic("Configure","reload");
        if (mode=="reload") Check(!e.ReloadScripts(),"Bad recreation reported success");
        else QueueScriptReload(module);
        return;
    }
    if (m_Frame<6) return;
    if (m_Frame==6) {
        std::cout<<"SCRIPT result edit="<<(e.m_SceneState==EditorLayer::SceneState::Edit)
                 <<" bound="<<bool(ScriptEngine::GetRuntimeSession())<<" error="<<e.m_ActionError<<std::endl;
        Check(e.m_SceneState==EditorLayer::SceneState::Edit && e.m_ActiveScene==m_FaultDocument &&
              e.m_EditorScene==m_FaultDocument && !ScriptEngine::GetRuntimeSession() &&
              !ScriptEngine::GetSceneContext(),"Fault left Play active");
        Check(e.m_RuntimeSession.HasScriptFault() &&
              e.m_ActionError.find("Migration.FaultChild on entity ")!=std::string::npos &&
              e.m_ActionError.find("Regression.dll generation ")!=std::string::npos &&
              e.m_ActionError.find(mode=="create" ? "fixture OnCreate rejected" : "fixture constructor rejected")!=std::string::npos,
              "Incomplete editor fault diagnostic");
        const auto& problem=a.m_Problems.at(AuthoringPanel::Issue::Play);
        Check(problem.Title.find("Play stopped") == 0 && !problem.EntityID &&
              problem.Reason.find("Migration.FaultChild")!=std::string::npos &&
              problem.Reason.find('\n')==std::string::npos && !a.Locate(problem),
              "Script fault notice missing or targeted a runtime entity");
        a.ShowProblems();
        if (reload) {
            // Replacement walks registry order. Either the sibling is never
            // started, or it starts once and must be retired without Update.
            Check(probe->InvokeStatic("Matches","C") || probe->InvokeStatic("Matches","SCD"),
                  "Replacement generation continued after failure");
        } else {
            Check(probe->InvokeStatic("Matches",mode=="initial" ? "SCD" : mode=="create" ? "SUPCID" : "SUPCD"),
                  "Incorrect callback count after failure");
        }
        if (mode!="initial")
            Check(m_FaultSibling && !m_FaultSibling->IsValid() && !m_FaultWorld->IsRunning() &&
                  !m_FaultWorld->GetEntityByUUID(42).GetComponent<Rigidbody2DComponent>().RuntimeBody,
                  "Retired instance or body survived Stop");
        Check(a.SceneText()==m_EditedScene && history.Dirty(a.SceneText()) &&
              panel.GetSelectedEntity() && panel.GetSelectedEntity().GetUUID()==m_FaultSelection &&
              a.m_PrefabScene==m_FaultDraft && SceneSerializer(m_FaultDraft).CaptureAuthoredState()==m_DraftState &&
              a.m_PrefabHistory.Dirty(m_DraftState),"Lost scene, selection or prefab draft");
        a.m_ActiveDocument=EditorDocument::Scene;
        Check(a.UndoRedo(false) && a.SceneText()==m_SavedScene && !history.Dirty(a.SceneText()) &&
              a.UndoRedo(true) && a.SceneText()==m_EditedScene && history.Dirty(a.SceneText()),"Lost undo/redo");
        Check(Read(e.m_EditorScenePath)==m_SceneBytes && Read(prefab)==m_PrefabBytes,"Implicit save");
        std::cout<<"SCRIPT intact dirty content, selection, undo, redo, disk and draft"<<std::endl;
        probe->InvokeStatic("Configure","valid");
        const auto logged=e.m_Console->Errors();
        Check(e.ReloadScripts() && e.OnScenePlay(true),e.m_ActionError);
        Check(!a.m_Problems.count(AuthoringPanel::Issue::Play) && logged && e.m_Console->Errors()>=logged,
              "Retry retained Play failure or erased Console history");
        return;
    }
    if (m_Frame==8) {
        Check(e.m_SceneState==EditorLayer::SceneState::Play && e.ReloadScripts(),e.m_ActionError);
        e.OnSceneStop();
        Check(!ScriptEngine::GetRuntimeSession(),"Failed ordinary Stop");
        Check(e.SaveScene(),e.m_ActionError);
        a.m_ActiveDocument=EditorDocument::Prefab;
        Check(a.SaveActive(),"Failed explicit draft save");
        a.ClosePrefab();
        const auto path=e.m_EditorScenePath;
        Check(e.OpenScene(path) && a.SceneText()==m_EditedScene &&
              Prefab::GetEntity(Prefab::Load(root,"Prefabs/Fault.hprefab")).GetName()=="Unsaved child",
              "Explicit save and reopen lost content");
        const auto next=m_Directory/"Next";
        std::filesystem::copy(e.m_ProjectPath.parent_path(),next,std::filesystem::copy_options::recursive);
        QueueScriptReload(module);
        Check(e.OpenProject(next/"Authoring.hproj"),e.m_ActionError);
        Check(!ScriptEngine::IsInitialized() && e.ReloadScripts(),"Explicit load in script-free replacement");
        m_SwitchedClass=ScriptEngine::GetEntityClass("Migration.FaultSibling");
    }
    if (m_Frame==11) {
        Check(m_SwitchedClass==probe && probe->IsValid() && !ScriptEngine::GetRuntimeSession() &&
              EditorGraphicsValid(),"Stale reload crossed project switch");
        std::cout<<"PASS: script fault "<<mode<<", editable drafts, valid retry, reload, Stop, save/reopen, switch\n";
        m_Done=true;
        Application::Get().Close();
    }
}
