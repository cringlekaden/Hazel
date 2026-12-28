// Fresh installed project. Only the source glTF and its buffer come from the game.
void SurveyorWorkflow()
{
    auto& e=m_Editor;
    auto& a=*e.m_Authoring;
    auto& panel=a.m_SkeletalGraph;
    const auto project=m_Directory/"Field";
    const auto assets=project/"Assets";
    const auto click=[&](const char* title,const char* label) {
        auto* window=ImGui::FindWindowByName(title);
        return window && window->Active && ActivateWorkflowItem(window,window->GetID(label));
    };
    const auto next=[&] { ++m_GalleryStep; m_GalleryFrames=0; std::cout<<"Surveyor step "<<m_GalleryStep<<std::endl; };
    Check(++m_GalleryFrames<1800,"Surveyor timeout: "+e.m_ActionError+a.m_ImportError+a.m_Report.Output);
    const auto actor=[&](const Ref<Scene>& scene) {
        for(auto handle:scene->GetAllEntitiesWith<MeshRendererComponent>()) {
            Entity entity(handle,scene.get());
            if(entity.GetComponent<MeshRendererComponent>().Mesh.generic_u8string().find("Surveyor/")!=std::string::npos)
                return entity;
        }
        throw std::runtime_error("Missing imported Surveyor: "+e.m_ActionError);
    };
    switch(m_GalleryStep) {
    case 0:
        Check(!Project::GetActive() && std::filesystem::exists(m_Directory/".surveyor-fixture"),"Expected disposable source and fresh profile");
        if(std::getenv("HAZEL_TEST_SURVEYOR_REOPEN")) {
            Check(e.OpenProject(project/"Field.hproj"),e.m_ActionError);
            m_GalleryStep=12;
            return;
        }
        a.m_ShowNew=true;
        a.m_Name=a.m_Identifier="Field";
        a.m_NewStarter=1;
        a.m_NewProjectParent=m_Directory.generic_u8string();
        next();return;
    case 1:
        if(click("New Project","Create and Open")) next();
        return;
    case 2:
        if(e.m_ProjectPath.filename()!="Field.hproj")return;
        a.BeginImport({},m_Directory/"source/Source.gltf");
        a.m_ImportDestination="Surveyor";
        next();return;
    case 3:
        if(click("Import glTF","Import"))next();
        return;
    case 4:
        if(!a.m_Report.Operation || a.m_Tools.Busy())return;
        Check(a.m_Report.Success,a.m_Report.Output);
        a.m_ShowMesh=false;
        a.InstantiatePrefab(assets/"Surveyor/Model.hprefab");
        e.m_SceneHierarchyPanel.SetSelectedEntity(actor(e.m_EditorScene));
        e.m_ContentBrowserPanel->CreateSkeletalGraph({});
        next();return;
    case 5: {
        Check(panel.HasDocument(),e.m_ActionError);
        auto rig=actor(e.m_EditorScene);
        auto mesh=e.m_EditorScene->GetAssets()->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted;
        auto& draft=panel.m_Draft;
        draft.Parameters.push_back({"Stride",GraphParameterType::Float});
        for(const auto& clip:mesh->Geometry.Clips) {
            auto name=clip.Animation->Info().Name;
            if(name!="Idle_Loop" && name!="Walk_Loop")continue;
            SkeletalGraphState state;
            state.Name=name;state.ID=name=="Idle_Loop"?"rest":"step";state.Clip=clip.ID;
            draft.States.push_back(state);
        }
        Check(draft.States.size()==2,"Missing required locomotion takes");
        auto& root=draft.Poses->Root;
        root.Nodes.push_back({"idle",PoseOp::Player,"rest",PoseType::Pose,{}});
        root.Nodes.push_back({"walk",PoseOp::Player,"step",PoseType::Pose,{}});
        root.Nodes.push_back({"stride",PoseOp::Input,"Stride",PoseType::Float,{}});
        root.Nodes.push_back({"blend",PoseOp::Blend,{},PoseType::Pose,{}});
        root.Wires={{"a","idle","blend","A"},{"b","walk","blend","B"},{"weight","stride","blend","Weight"},{"result","blend","output","Pose"}};
        panel.m_EditPending = panel.m_Dirty = true;
        panel.FinishEdit();
        panel.Save(mesh);
        Check(Read(panel.m_File.Path()) == panel.CopyDraftText(), "Surveyor graph edits did not reach disk");
        panel.BindActor(rig.GetUUID());
        FileSystem::WriteFileAtomically(assets/"Scripts/Source/Example.cs",[](auto& out){
            out<<R"(using Hazel;
namespace Field {
    public class Example : Entity {
        void OnUpdate(float dt) {
            GetComponent<MeshRendererComponent>().SetAnimationFloat("Stride", Input.IsKeyDown(KeyCode.W) ? 1f : .65f);
        }
    }
})";
        });
        a.ShowSetupOperation(SetupOperation::BuildScripts);
        next();return;
    }
    case 6:
        if(click("Build Scripts","Build Scripts"))next();
        return;
    case 7:
        if(const auto* report=a.SetupReport(SetupOperation::BuildScripts);report && report->Operation > m_ActivatedToolReport &&
            !a.m_Tools.Busy()) {
            Check(report->Success && ScriptEngine::EntityClassExists("Field.Example"),a.m_Report.Output);
            a.m_ShowBuild=false;
            actor(e.m_EditorScene).AddComponent<ScriptComponent>().ClassName="Field.Example";
            Check(e.SaveScene(),e.m_ActionError);
            panel.m_Tool=SkeletalGraphPanel::Tool::Inputs;
            Check(e.OnScenePlay(true),e.m_ActionError);
            next();
        }
        return;
    case 8: {
        if(m_GalleryFrames<12)return;
        auto rig=actor(e.m_ActiveScene);
        auto mesh=e.m_ActiveScene->GetAssets()->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted;
        auto* live=e.m_ActiveScene->AnimationGraph(rig,mesh->Geometry);
        Check(live && std::abs(live->ParameterValue("Stride")-.65)<.001,"Script did not drive live Stride");
        std::cout<<"PASS: live Stride "<<live->ParameterValue("Stride")<<std::endl;
        e.OnSceneStop();next();return;
    }
    case 9:
        a.RequestAssetRelocation("Animation.hskgraph","Surveyor/Movement.hskgraph");
        next();return;
    case 10:
        if(actor(e.m_EditorScene).GetComponent<MeshRendererComponent>().SkeletalGraph!="Surveyor/Movement.hskgraph")return;
        a.RequestAssetRelocation("Surveyor","Native/Surveyor");
        next();return;
    case 11:
    case 12: {
        auto rig=actor(e.m_EditorScene);
        const auto& binding=rig.GetComponent<MeshRendererComponent>();
        if(binding.SkeletalGraph!="Native/Surveyor/Movement.hskgraph")return;
        Check(rig.GetComponent<ScriptComponent>().ClassName=="Field.Example" &&
              std::filesystem::is_regular_file(assets/binding.Mesh) && std::filesystem::is_regular_file(assets/binding.SkeletalGraph),"Lost binding");
        Check(Read(assets/binding.SkeletalGraph).find("Version: 6")!=std::string::npos,"Expected V6 graph");
        if(m_GalleryStep==11) {
            Check(e.SaveScene(),e.m_ActionError);
            m_Done=true;Application::Get().GetWindow().RequestClose();return;
        }
        a.ShowSetupOperation(SetupOperation::Export);
        a.m_ExportPath=(m_Directory/"export").generic_u8string();
        a.m_PackageName="Field";
        next();return;
    }
    case 13:
        if(ReviewFixtureForExport() && click("Build Settings","Export"))next();
        return;
    case 14:
        // Review and Save publish their own successful reports before Export starts.
        if(const auto* report=a.SetupReport(SetupOperation::Export); report && report->Operation > m_ActivatedToolReport &&
            report->Request.Review == ReviewAction::None && !a.m_Tools.Busy()) {
            Check(report->Success && std::filesystem::is_regular_file(report->Request.Artifact),a.m_Report.Output);
            std::cout<<"PASS: reopened Surveyor export "<<report->Request.Artifact<<std::endl;
            m_Done=true;Application::Get().GetWindow().RequestClose();
        }
    }
}
