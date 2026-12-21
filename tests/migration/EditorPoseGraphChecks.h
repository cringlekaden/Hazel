// Use real state creation controls for the owner-sized graph. Only the larger load control is synthesized.
void PoseWorkspaceScale(ImGuiWindow* document)
{
    auto& run = m_SkeletalJourney;
    auto& editor = m_Editor;
    auto& panel = editor.m_Authoring->m_SkeletalGraph;
    const auto trace = FileSystem::GetEnvironmentPath("HAZEL_GRAPH_PROFILE");
    Check(!trace.empty(),"Set HAZEL_GRAPH_PROFILE to the output trace prefix");
    if (run.Stage == 1)
    {
        panel.m_StateMachine = true;
        panel.m_Tool = SkeletalGraphPanel::Tool::Selection;
        run.Stage = 2;
        return;
    }
    if (run.Stage == 2)
    {
        ImGuiWindow* rail = nullptr;
        for (auto* w : ImGui::GetCurrentContext()->Windows)
            if (w->Active && w->ParentWindow == document && std::strstr(w->Name,"Inspector")) rail = w;
        if (!rail || !panel.m_Canvas) return;
        const auto count = panel.m_Draft.States.size();
        const bool matched = std::getenv("HAZEL_POSE_MATCHED_CANVAS") != nullptr;
        if (matched) run.Ninth = panel.m_Draft.States.at(8).ID;
        if (count == 9 && run.Ninth.empty()) run.Ninth = panel.m_SelectedState;
        if (count < 25) { ActivateWorkflowItem(rail,rail->GetID("Add clip state")); return; }
        Check(!run.Ninth.empty() && panel.m_Draft.Poses->States.count(run.Ninth),"Ninth machine state missing");
        auto rig = editor.m_SceneHierarchyPanel.GetSelectedEntity();
        auto mesh = editor.m_EditorScene->GetAssets()->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted;
        auto start = std::chrono::steady_clock::now();
        panel.Save(mesh);
        auto accepted = std::chrono::steady_clock::now();
        panel.Open(editor.m_EditorScene->GetAssets(),matched ? "Canvas.hskgraph" : "Directional.hskgraph");
        auto opened = std::chrono::steady_clock::now();
        panel.ValidateRevision(mesh);
        auto validated = std::chrono::steady_clock::now();
        Check(panel.m_Draft.Poses->States.size()==25 && panel.m_Draft.Poses->States.count(run.Ninth) && panel.m_Error.empty(),"25-state reopen");
        using ms = std::chrono::duration<double,std::milli>;
        std::cout << "25-state validated save " << ms(accepted-start).count() << " ms, reopen and validate "
                  << ms(validated-accepted).count() << " ms, validation " << ms(validated-opened).count() << " ms\n";
        panel.m_StateMachine = true;
        panel.m_Tool = SkeletalGraphPanel::Tool::Selection;
        ++run.Stage;
        run.Gesture = 0;
    }
    else if (run.Stage == 3 || run.Stage == 4)
    {
        if (++run.Gesture == 28)
        {
            Instrumentor::Get().BeginSession("State canvas",trace.string()+(run.Stage==3 ? ".25" : ".96"));
            run.Allocations = GraphImGuiAllocations;
        }
        if (run.Gesture < 108) return;
        Instrumentor::Get().EndSession();
        std::cout << panel.m_Draft.States.size() << " states, warm ImGui allocation calls across 80 frames "
                  << GraphImGuiAllocations-run.Allocations << "\n";
        Check(GraphImGuiAllocations==run.Allocations,"Warm editor allocated ImGui storage");
        if (run.Stage == 3)
        {
            while (panel.m_Draft.States.size()<96)
            {
                panel.InsertState(false);
                panel.BeginTransition(panel.StateIndex()-1,panel.StateIndex());
                panel.m_RuleAlways = true;
                Check(panel.CommitRule(),"Synthetic canvas edge failed");
                panel.m_SelectedEdge.clear();
            }
        }
        else ImGui::SetWindowFocus("Properties");
        ++run.Stage;
        run.Gesture = 0;
    }
    else if (run.Stage == 5)
    {
        if (++run.Gesture == 6) Instrumentor::Get().BeginSession("Hidden graph",trace.string()+".hidden");
        if (run.Gesture < 36) return;
        Instrumentor::Get().EndSession();
        Check(!panel.m_Visible && !panel.m_Target,"Hidden graph submitted a preview");
        std::cout << "PASS native 9/25-state creation, stable reopen, 96-state and hidden canvas controls\n";
        m_Done = true;
        Application::Get().Close();
    }
}

#ifdef HZ_PLATFORM_MACOS
std::shared_ptr<MetalEditorCapture> m_PendingPoseFrame;
unsigned m_PoseFrameCount = 0;
void FlushPoseFrame(const std::filesystem::path& directory)
{
    if (!m_PendingPoseFrame || !m_PendingPoseFrame->Completed) return;
    const auto& images = m_PendingPoseFrame->Images;
    auto main = std::find_if(images.begin(),images.end(),[](const auto& im){return im.Viewport==ImGui::GetMainViewport()->ID;});
    Check(main!=images.end(),"Missing native animation workspace drawable");
    std::ofstream file(directory/("frame-"+std::to_string(m_PoseFrameCount++)+".ppm"),std::ios::binary);
    file << "P6\n" << main->Width << ' ' << main->Height << "\n255\n";
    std::vector<char> row(main->Width*3);
    for (unsigned y=0;y<main->Height;++y)
    {
        const auto* src = main->BGRA.data()+size_t(y)*main->Width*4;
        for (unsigned x=0;x<main->Width;++x)
        {
            row[3*x]=char(src[4*x+2]); row[3*x+1]=char(src[4*x+1]); row[3*x+2]=char(src[4*x]);
        }
        file.write(row.data(),row.size());
    }
    Check(bool(file),"Incomplete native workspace frame");
    m_PendingPoseFrame.reset();
}
#endif
Ref<SkeletalGraphPlayback> m_AcceptedPoseDraft;

void PoseGraphWorkflow()
{
    auto& run = m_SkeletalJourney;
    auto& editor = m_Editor;
    auto& authoring = *editor.m_Authoring;
    auto& panel = authoring.m_SkeletalGraph;
    Check(std::chrono::steady_clock::now() < run.Deadline,"Pose workspace timed out at "+std::to_string(run.Stage));
    if (!run.Stage)
    {
        const bool matched = std::getenv("HAZEL_POSE_MATCHED_CANVAS") != nullptr;
        Check(editor.OpenProject(m_Directory/(matched ? "Locomotion.hproj" : "CharacterCourse.hproj")),editor.m_ActionError);
        auto rig = matched ? Entity{*editor.m_EditorScene->GetAllEntitiesWith<MeshRendererComponent>().begin(),editor.m_EditorScene.get()} :
                             editor.m_EditorScene->GetEntityByUUID(123);
        Check(editor.m_SceneHierarchyPanel.SetSelectedEntity(rig),"Cannot select rig");
        editor.m_NavigationCamera.SetNavigation(EditorNavigation::Orbit);
        editor.m_NavigationCamera.RestoreOrbit(glm::vec3(editor.m_EditorScene->GetRenderWorldTransform(rig)[3])+glm::vec3(0,1,0),.15f,.16f,4.2f);
        auto* native = static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow());
        glfwMaximizeWindow(native);
        authoring.SelectAsset(editor.m_EditorScene->GetAssets()->Root()/(matched ? "Canvas.hskgraph" : "Directional.hskgraph"));
        ++run.Stage;
        return;
    }
    auto* doc = ImGui::FindWindowByName("Animation Graph");
    if (doc && std::getenv("HAZEL_TEST_POSE_SCALE"))
    {
        if (run.Scan++ > 16) PoseWorkspaceScale(doc);
        return;
    }
    if (!doc || !doc->Active || !panel.m_PoseCanvas) return;
    auto* view = ImGui::FindWindowByName("Viewport");
    if (!view || !view->Active || doc->Hidden || run.Scan++ < 16) return;
    Check(doc->DockId && view->DockId && doc->DockId != view->DockId,"Graph and scene must occupy independent docks");
    Check(!panel.m_Target,"Bound workspace submitted an isolated preview");
#ifdef HZ_PLATFORM_MACOS
    if (MetalEditorTest() && std::getenv("HAZEL_EDITOR_RECORD"))
    {
        const auto now = std::chrono::steady_clock::now();
        const auto path = FileSystem::GetEnvironmentPath("HAZEL_EDITOR_RECORD");
        FlushPoseFrame(path);
        if (!m_PendingPoseFrame && (now-run.Previous >= std::chrono::milliseconds(run.Stage>=53 ? 500 : 80) ||
            (run.Stage==50 && !m_BrowserCaptures.count("active-transition")) || (run.Stage==2 && run.Scan>=50)))
        {
            run.Previous = now;
            m_PendingPoseFrame = static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting();
            std::filesystem::create_directories(path);
            std::ofstream(path/"times.tsv",m_PoseFrameCount==0 ? std::ios::trunc : std::ios::app)
                << std::setprecision(15) << m_PoseFrameCount << '\t' << std::chrono::duration<double>(now.time_since_epoch()).count() << '\t' << run.Stage << '\n';
        }
    }
#endif
    auto& hierarchy = editor.m_SceneHierarchyPanel;
    auto rig = hierarchy.GetSelectedEntity();
    if (run.Stage == 1)
    {
        Check(panel.m_Preview && panel.m_Error.empty(),"Migrated graph failed automatic validation: "+panel.m_Error);
        Check(editor.OnScenePlay(true),editor.m_ActionError);
        Check(hierarchy.GetSelectedEntity() && uint64_t(hierarchy.GetSelectedEntity().GetUUID()) == 123,"Selection lost on Play");
        ++run.Stage;
    }
    else if (run.Stage == 2)
    {
        if (run.Scan < 50) return;
        const auto active = editor.m_ActiveScene;
        auto first = active->AnimationGraph(rig,active->GetAssets()->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted->Geometry);
        Check(first && first->InspectNode({},"machine"),"Root graph has no evaluated machine");
#ifdef HZ_PLATFORM_MACOS
        if (MetalEditorTest() && std::getenv("HAZEL_EDITOR_CAPTURE"))
            m_NativeCapture = m_PendingPoseFrame ? m_PendingPoseFrame : static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting();
#endif
        Check(hierarchy.SetSelectedEntity(active->GetEntityByUUID(124)),"Second rig unavailable");
        ++run.Stage;
    }
    else if (run.Stage == 3 && run.Scan > 65)
    {
        Check(rig && uint64_t(rig.GetUUID()) == 124 && !panel.Dirty(),"Inspecting the second actor changed the document");
        editor.OnSceneStop();
        Check(uint64_t(hierarchy.GetSelectedEntity().GetUUID()) == 123,"Stop lost authoring selection");
        editor.m_ContentBrowserPanel->CreateSkeletalGraph(".");
        run.Stage = 4;
        run.Scan = 0;
    }
    else if (run.Stage >= 4)
    {
        namespace ed = ax::NodeEditor;
        auto& root = panel.m_Draft.Poses->Root;
        ImGuiWindow* rail = nullptr;
        for (auto* window : ImGui::GetCurrentContext()->Windows)
            if (window->Active && window->ParentWindow == doc && std::strstr(window->Name,"Inspector")) rail = window;
        Check(rail,"Missing graph rail");
        const auto mesh = editor.m_EditorScene->GetAssets()->Mesh(editor.m_EditorScene->GetEntityByUUID(123).GetComponent<MeshRendererComponent>().Mesh).Accepted;
        const auto& library = mesh->Geometry.Clips;
        const auto& clip = library.front();
        auto act = [&](ImGuiWindow* w,const char* label){return ActivateWorkflowItem(w,w->GetID(label));};
        auto next = [&] { ++run.Stage; if (std::getenv("HAZEL_TEST_POSE_TRACE")) std::cerr << "Stage " << run.Stage << "\n"; run.Gesture = 0; run.DragFrame = 0; };
        const auto point = [&](const std::string& node,const char* port) {
            ed::SetCurrentEditor(panel.m_PoseCanvas.get());
            auto* context = reinterpret_cast<ed::Detail::EditorContext*>(panel.m_PoseCanvas.get());
            const auto prefix = "@pose/"+std::to_string(panel.m_Scope.size())+"/"+panel.m_Scope+"/";
            auto* pin = context->FindPin(panel.CanvasID('P',prefix+node+"/"+port));
            Check(pin && pin->m_IsLive,"Cannot find visible pin: "+node+"/"+port);
            auto at = ed::CanvasToScreen(pin->m_Bounds.GetCenter());
            ed::SetCurrentEditor(nullptr);
            return glm::vec2(at.x,at.y);
        };
        const auto drag = [&](glm::vec2 a,glm::vec2 b) {
            const unsigned t = run.Gesture++;
            if (t <= 2) QueueWorkflowPointer(doc,a,t==2 ? 1 : -1);
            else if (t < 15) QueueWorkflowPointer(doc,glm::mix(a,b,float(t-2)/12.f),1);
            else if (t < 18) QueueWorkflowPointer(doc,b,t==17 ? 0 : 1);
            return t == 20;
        };
        const auto wire = [&](const std::string& src,const std::string& dest,const char* port) {
            const auto a = point(src,"result"), b = point(dest,port);
            return drag(a,b);
        };
        auto locate = [&](ImGuiID expected) {
            if (ImGui::GetCurrentContext()->HoveredId == expected) {run.Pointer = {ImGui::GetMousePos().x,ImGui::GetMousePos().y};return true;}
            Check(run.DragFrame < 120,"Cannot locate graph library row");
            QueueWorkflowPointer(rail,{rail->Pos.x+42,rail->Pos.y+float(++run.DragFrame)*3});
            return false;
        };
        const auto table = doc->GetID("GraphWorkspace");
        auto graphButton = [&](const char* name){return ActivateWorkflowItem(doc,ImHashStr(name,0,table));};
        auto opID = [&](PoseOp op){
            auto it = std::find_if(root.Nodes.begin(),root.Nodes.end(),[&](const auto& n){return n.Op==op;});
            return it == root.Nodes.end() ? std::string{} : it->ID;
        };
        auto menu = [&](ImGuiWindow* parent,ImGuiID id,const char* label,const char* itemScope=nullptr) {
            auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
            if (popups.empty()) ActivateWorkflowItem(parent,id);
            else if (auto* popup=popups.back().Window;popup && popup->Active && !popup->Appearing)
                ActivateWorkflowItem(popup,itemScope ? ImHashStr(label,0,popup->GetID(itemScope)) : popup->GetID(label));
        };
        auto create = [&](PoseOp op){
            if (!opID(op).empty()) return true;
            menu(doc,ImHashStr("+ Node",0,table),PoseOpName(op));
            return false;
        };
        auto openNode = [&](const std::string& id,const char* label) {
            const auto canvas = ImHashStr("Pose canvas",0,table);
            ActivateWorkflowItem(doc,ImHashStr(label,0,ImHashStr(id.c_str(),0,canvas)));
        };
        if (run.Stage == 4)
        {
            Check(panel.Reference().filename()=="Animation.hskgraph" && root.Nodes.size()==1 && root.Wires.empty(),"New graph must contain only Output Pose");
            const auto id = ImHashStr(clip.Animation->Info().Name.c_str(),0,rail->GetID(clip.ID.c_str()));
            if (locate(id)) next();
        }
        else if (run.Stage == 5)
        {
            if (drag(run.Pointer,{doc->Pos.x+doc->Size.x*.24f,doc->Pos.y+doc->Size.y*.40f})) next();
        }
        else if (run.Stage == 6)
        {
            Check(root.Nodes.size()==2 && root.Nodes.back().Op==PoseOp::Player,"Clip did not create an Animation Player");
            run.Ninth = root.Nodes.back().ID;
            if (wire(run.Ninth,"output","Pose")) next();
        }
        else if (run.Stage == 7)
        {
            Check(root.Wires.size()==1 && panel.m_Preview && panel.m_Error.empty(),"Direct pose connection did not validate: "+panel.m_Error);
            if (panel.Dirty()) act(doc,"Save");
            else if (rig.GetComponent<MeshRendererComponent>().SkeletalGraph != panel.Reference()) act(doc,"Bind to actor");
            else { Check(editor.SaveScene(),"Save bound actor"); next(); }
        }
        else if (run.Stage == 8)
        {
            if (editor.m_SceneState != EditorLayer::SceneState::Play)
            {
                Check(run.Gesture++ < 20,"Scene Play failed: "+editor.m_ActionError);
                if (run.Gesture == 1) authoring.InvokeRuntime(AuthoringPanel::RuntimeAction::Play);
                return;
            }
            next();
        }
        else if (run.Stage == 9)
        {
            if (run.Gesture++ < 24) return;
            auto* player = editor.m_ActiveScene->AnimationGraph(rig,mesh->Geometry);
            auto leaf = player ? player->InspectNode({},run.Ninth) : std::nullopt;
            Check(leaf && leaf->Time > 0,"Direct player failed in actual scene");
            std::cout << "PASS native clip drag -> pose wire -> scene Play, no manual compilation\n";
            Check(authoring.InvokeRuntime(AuthoringPanel::RuntimeAction::Stop),editor.m_ActionError);
            next();
        }
        else if (run.Stage == 10)
        {
            if (panel.m_Tool != SkeletalGraphPanel::Tool::Inputs) act(rail,"Inputs");
            else if (!panel.m_NewInput) act(rail,"+ Input");
            else if (ImGui::GetActiveID() == rail->GetID("Name")) next();
            else if (run.Gesture || locate(rail->GetID("Name")))
            {
                QueueWorkflowPointer(rail,run.Pointer,run.Gesture++ == 0 ? 1 : 0);
            }
        }
        else if (run.Stage == 11) {
            QueueWorkflowPointer(rail,run.Pointer,0);
            ImGui::GetIO().AddInputCharactersUTF8("Playback");
            next();
        }
        else if (run.Stage == 12)
        {
            if (panel.m_Draft.Parameters.empty()) {
                if (panel.m_ParameterID != "Playback")
                {
                    Check(run.Gesture++ < 15,"Input field contains '"+panel.m_ParameterID+"'");
                    return;
                }
                act(rail,"Create input");
            }
            else
            {
                Check(panel.m_Draft.Parameters.front().ID=="Playback" && panel.m_Draft.Parameters.front().Type==GraphParameterType::Float,
                      "Float input creation failed: "+panel.m_Draft.Parameters.front().ID+" type "+std::to_string(int(panel.m_Draft.Parameters.front().Type)));
                next();
            }
        }
        else if (run.Stage == 13)
        {
            if (locate(ImHashStr("Playback",0,rail->GetID("Playback")))) next();
        }
        else if (run.Stage == 14)
        {
            if (drag(run.Pointer,{doc->Pos.x+doc->Size.x*.13f,doc->Pos.y+doc->Size.y*.62f})) next();
        }
        else if (run.Stage == 15)
        {
            Check(root.Nodes.back().Op==PoseOp::Input,"Input drag failed");
            if (run.Gesture==17) run.DragStart=std::chrono::steady_clock::now();
            if (run.Gesture>17 && run.DragStart!=std::chrono::steady_clock::time_point{} &&
                panel.m_Preview && panel.m_Preview->Graph().Definition.Poses->Root.Wires.size()==2 && panel.m_Error.empty())
            {
                std::cout << "Pointer release to accepted input wire "
                          << std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-run.DragStart).count() << " ms\n";
                run.DragStart={};
            }
            if (wire(root.Nodes.back().ID,run.Ninth,"Rate")) next();
        }
        else if (run.Stage == 16)
        {
            Check(root.Wires.size()==2 && panel.m_Error.empty(),"Wired rate failed to validate");
            if (panel.Dirty()) act(doc,"Save");
            else
            {
                Check(panel.UndoRedo(false) && panel.m_Draft.Poses->Root.Wires.size()==1 && panel.UndoRedo(true) && panel.m_Draft.Poses->Root.Wires.size()==2,"Wire history lost identity");
                panel.Close();
                authoring.SelectAsset(editor.m_EditorScene->GetAssets()->Root()/"Animation.hskgraph");
                next();
            }
        }
        else if (run.Stage == 17)
        {
            Check(root.Wires.size()==2 && root.Nodes[1].ID==run.Ninth && panel.m_Preview,"Saved wires failed to reopen");
            if (editor.m_SceneState != EditorLayer::SceneState::Play)
            {
                Check(run.Gesture++ < 20,"Scene Play failed: "+editor.m_ActionError);
                if (run.Gesture == 1) authoring.InvokeRuntime(AuthoringPanel::RuntimeAction::Play);
                return;
            }
            next();
        }
        else if (run.Stage == 18)
        {
            if (panel.m_Tool != SkeletalGraphPanel::Tool::Inputs) act(rail,"Inputs");
            else if (!panel.m_OverrideActor) act(rail,"Test this actor");
            else
            {
                const auto valueID = ImHashStr("##value",0,rail->GetID("Playback"));
                if (ImGui::GetActiveID() == valueID) next();
                else
                {
                    run.Pointer = {rail->Pos.x+rail->Size.x-44,rail->Pos.y+ImGui::GetFrameHeight()*4.5f};
                    if (!run.Gesture)
                    {
                        const auto at = glm::vec2(run.Pointer.x,rail->Pos.y+float(++run.DragFrame)*3);
                        QueueWorkflowPointer(rail,at);
                        if (ImGui::GetCurrentContext()->HoveredId != valueID) return;
                        run.Pointer = {ImGui::GetMousePos().x,ImGui::GetMousePos().y};
                    }
                    QueueWorkflowPointer(rail,run.Pointer,run.Gesture++==0 ? 1 : 0);
                }
            }
        }
        else if (run.Stage == 19) {
            QueueWorkflowPointer(rail,run.Pointer,0);
            auto& io = ImGui::GetIO();
            if (run.Gesture++ == 0) { io.AddKeyEvent(ImGuiMod_Super,true); io.AddKeyEvent(ImGuiMod_Ctrl,true); io.AddKeyEvent(ImGuiKey_A,true); }
            else { io.AddKeyEvent(ImGuiKey_A,false); io.AddKeyEvent(ImGuiMod_Super,false); io.AddKeyEvent(ImGuiMod_Ctrl,false); io.AddInputCharactersUTF8("1.5"); next(); }
        }
        else if (run.Stage == 20) { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter,true); next(); }
        else if (run.Stage == 21)
        {
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter,false);
            if (run.Gesture++ < 16) return;
            auto* player = editor.m_ActiveScene->AnimationGraph(rig,mesh->Geometry);
            Check(player && player->ParameterValue("Playback")==1.5 && player->InspectNode({},run.Ninth)->Time>0 &&
                  panel.m_Draft.Parameters.front().Default==0 && !panel.Dirty(),"Transient live input did not drive the character independently of its default");
            Check(authoring.InvokeRuntime(AuthoringPanel::RuntimeAction::Stop),editor.m_ActionError);
            std::cout << "PASS native input creation, drag, rate wire, undo, redo, reopen and live actor test\n";
            next();
        }
        else if (run.Stage == 22)
        {
            if (panel.m_Tool != SkeletalGraphPanel::Tool::Inputs) act(rail,"Inputs");
            else if (!panel.m_NewInput) act(rail,"+ Input");
            else if (ImGui::GetActiveID() == rail->GetID("Name")) next();
            else if (run.Gesture || locate(rail->GetID("Name"))) QueueWorkflowPointer(rail,run.Pointer,run.Gesture++ == 0 ? 1 : 0);
        }
        else if (run.Stage == 23)
        {
            QueueWorkflowPointer(rail,run.Pointer,0); ImGui::GetIO().AddInputCharactersUTF8("Side"); next();
        }
        else if (run.Stage == 24)
        {
            if (panel.m_Draft.Parameters.size()==2) next();
            else if (panel.m_ParameterID == "Side") act(rail,"Create input");
        }
        else if (run.Stage == 25)
        {
            if (locate(ImHashStr("Side",0,rail->GetID("Side")))) next();
        }
        else if (run.Stage == 26)
        {
            if (drag(run.Pointer,{doc->Pos.x+doc->Size.x*.12f,doc->Pos.y+doc->Size.y*.36f})) next();
        }
        else if (run.Stage == 27) { if (create(PoseOp::Directional)) next(); }
        else if (run.Stage == 28)
        {
            if (!panel.m_EditingBlend) openNode(opID(PoseOp::Directional),"Edit samples");
            else next();
        }
        else if (run.Stage == 29)
        {
            auto& fan = *panel.m_Draft.States[panel.StateIndex()].Directional;
            if (fan.Points.size() < 4) menu(rail,rail->GetID("Add clip"),library[fan.Points.size()%library.size()].Animation->Info().Name.c_str(),
                                             library[fan.Points.size()%library.size()].ID.c_str());
            else if (panel.m_EditingBlend)
            {
                if (run.DragFrame++ < 6) return;
                if (run.Gesture==0)
                {
                    run.NinthPosition = fan.Points.front().Position;
                    run.Pointer = panel.m_BlendCenter + glm::vec2(run.NinthPosition.x,-run.NinthPosition.y)*panel.m_BlendScale;
                }
                if (run.Gesture<=20)
                {
                    drag(run.Pointer,run.Pointer+glm::vec2(15,12));
                }
                else
                {
                    Check(fan.Points.front().Position!=run.NinthPosition,"Directional sample pointer drag failed");
                    act(doc,"###root-path");
                }
            }
            else next();
        }
        else if (run.Stage == 30 || run.Stage == 31)
        {
            const std::string binding = run.Stage==30 ? "Side" : "Playback";
            const auto input = std::find_if(root.Nodes.begin(),root.Nodes.end(),[&](const auto& n){return n.Op==PoseOp::Input && n.Binding==binding;});
            Check(input!=root.Nodes.end(),"Axis input was not dropped");
            if (wire(input->ID,opID(PoseOp::Directional),run.Stage==30 ? "X" : "Y")) next();
        }
        else if (run.Stage == 32) { if (wire(opID(PoseOp::Directional),"output","Pose")) next(); }
        else if (run.Stage == 33)
        {
            Check(panel.m_Error.empty(),"Authored blend: "+panel.m_Error);
            if (panel.Dirty()) act(doc,"Save");
            else if (editor.m_SceneState == EditorLayer::SceneState::Edit) authoring.InvokeRuntime(AuthoringPanel::RuntimeAction::Play);
            else next();
        }
        else if (run.Stage == 34)
        {
            if (!panel.m_EditingBlend) openNode(opID(PoseOp::Directional),"Edit samples");
            else if (run.Gesture++ > 16)
            {
                auto& scene = *editor.m_ActiveScene;
                auto* evaluated = scene.AnimationGraph(rig,mesh->Geometry);
                const auto weights = evaluated->InspectDirectional(panel.StateIndex());
                Check(weights && weights->Neutral==1,"Live authored directional fan has incorrect neutral");
                if (!panel.m_OverrideActor) graphButton("Test position");
                else next();
            }
        }
        else if (run.Stage == 35)
        {
            const auto desired = panel.m_BlendCenter+glm::vec2(.36f,-.46f)*panel.m_BlendScale;
            if (!drag(panel.m_BlendCenter,desired)) return;
            auto* evaluated = editor.m_ActiveScene->AnimationGraph(rig,mesh->Geometry);
            const auto weights = evaluated->InspectDirectional(panel.StateIndex());
            Check(weights && weights->Neutral < .3 && weights->Phase>0,"Bound blend did not evaluate changed axes");
            authoring.InvokeRuntime(AuthoringPanel::RuntimeAction::Stop);
            act(doc,"###root-path");
            std::cout << "PASS authored and wired directional blend with four clips, running sector and phase\n";
            next();
        }
        else if (run.Stage == 36) { if (create(PoseOp::Machine)) next(); }
        else if (run.Stage == 37)
        {
            if (!panel.m_StateMachine) openNode(opID(PoseOp::Machine),"Open states");
            else if (panel.m_Draft.Poses->States.size()<2) act(rail,"Add clip state");
            else next();
        }
        else if (run.Stage == 38)
        {
            const auto& states = panel.m_Draft.States;
            const auto from = panel.m_Draft.Entry;
            auto target = std::find_if(states.begin(),states.end(),[&](const auto& state) {
                return state.ID!=states.at(from).ID && panel.m_Draft.Poses->States.count(state.ID);
            });
            Check(target!=states.end(),"No second state");
            const auto to = unsigned(target-states.begin());
            if (!panel.m_Draft.Transitions.empty())
            {
                const auto& edge = panel.m_Draft.Transitions.front();
                Check(panel.EdgeIndex()==0 && edge.From==from && edge.To==to &&
                      edge.Conditions.size()==1 && edge.Conditions.front().Parameter=="Side",
                      "Transition gesture created the wrong rule");
                next();
            }
            else if (panel.HasRuleDraft())
            {
                const auto& draft = *panel.m_RuleDraft;
                Check(draft.From==from && draft.To==to,"Transition gesture picked the wrong cards");
                ImGuiWindow* body = nullptr;
                ImGuiID header = 0;
                for (auto* win : ImGui::GetCurrentContext()->Windows)
                {
                    if (!win->Active || !win->ParentWindow) continue;
                    const auto key = ImHashStr(draft.ID.c_str(),0,win->ParentWindow->ID);
                    if (win->ChildId==ImHashStr("##rule-body",0,key)) { body = win; header = key; break; }
                }
                if (!body) { Check(run.DragFrame++<32,"Transition rule editor did not open"); return; }
                if (draft.Conditions.empty()) menu(body,body->GetID("##add"),"##input","Side");
                else ActivateWorkflowItem(body->ParentWindow,ImHashStr("Create",0,header));
            }
            else
            {
                if (run.DragFrame++==0) { panel.m_FrameGraph = true; return; }
                if (run.DragFrame<4) return;
                Check(run.Gesture<=20,"Handle drag did not start a transition draft");
                const auto& source = panel.m_StateMap.Cards.at(from);
                const auto& destination = panel.m_StateMap.Cards.at(to);
                ed::SetCurrentEditor(panel.m_Canvas.get());
                auto a = ed::CanvasToScreen({source.Max.x-15,source.Center().y});
                auto b = ed::CanvasToScreen(destination.Center());
                ed::SetCurrentEditor(nullptr);
                drag({a.x,a.y},{b.x,b.y});
            }
        }
        else if (run.Stage == 39)
        {
            const auto from = panel.m_Draft.Transitions.front().From;
            if (!panel.m_Scope.empty())
            {
                Check(panel.m_Scope==panel.m_Draft.States[from].ID,"Open entered the wrong pose");
                ImGui::GetIO().AddMouseButtonEvent(0,false);
                next();
                return;
            }
            if (run.Gesture==0) panel.m_FrameGraph = true;
            Check(run.Gesture<18,"Source card Open did not enter its pose");
            const auto& card = panel.m_StateMap.Cards.at(from);
            ed::SetCurrentEditor(panel.m_Canvas.get());
            auto point = ed::CanvasToScreen({card.Max.x-55,card.Center().y+9});
            ed::SetCurrentEditor(nullptr);
            QueueWorkflowPointer(doc,{point.x,point.y},run.Gesture++%6==4 ? 1 : 0);
        }
        else if (run.Stage == 40)
        {
            if (panel.m_Tool != SkeletalGraphPanel::Tool::Inputs) act(rail,"Inputs");
            else if (locate(ImHashStr("Playback",0,rail->GetID("Playback")))) next();
        }
        else if (run.Stage == 41)
        {
            if (drag(run.Pointer,{doc->Pos.x+doc->Size.x*.14f,doc->Pos.y+doc->Size.y*.32f})) next();
        }
        else if (run.Stage == 42)
        {
            const auto& body = panel.m_Draft.Poses->States.at(panel.m_Scope);
            Check(body.Nodes.back().Op == PoseOp::Input,"State subgraph input drop missing");
            if (wire(body.Nodes.back().ID,"motion","Rate")) next();
        }
        else if (run.Stage == 43)
        {
            if (!panel.m_Scope.empty()) act(doc,"###root-path");
            else if (create(PoseOp::Blend)) next();
        }
        else if (run.Stage == 44) { if (wire(opID(PoseOp::Directional),opID(PoseOp::Blend),"A")) next(); }
        else if (run.Stage == 45) { if (wire(opID(PoseOp::Machine),opID(PoseOp::Blend),"B")) next(); }
        else if (run.Stage == 46) { if (wire(opID(PoseOp::Blend),"output","Pose")) next(); }
        else if (run.Stage == 47)
        {
            if (!opID(PoseOp::Reach).empty()) { next(); return; }
            const auto& edge = panel.m_Draft.Transitions.front();
            Check(panel.m_Error.empty(),"Composite root failed: "+panel.m_Error+" from "+std::to_string(edge.From)+
                  " to "+std::to_string(edge.To)+" of "+std::to_string(panel.m_Draft.States.size()));
            Check(root.Wires.end()!=std::find_if(root.Wires.begin(),root.Wires.end(),[&](const auto& w){return w.Source==opID(PoseOp::Blend) && w.Destination=="output";}),"Final blend wire missing");
            m_AcceptedPoseDraft = panel.m_Preview;
            if (create(PoseOp::Reach)) next();
        }
        else if (run.Stage == 48)
        {
            if (panel.m_Draft.Reach->Joints[0].empty())
                Check(!panel.m_Error.empty() && panel.m_Preview==m_AcceptedPoseDraft,"Incomplete IK replaced the last valid graph");
            const char* fields[]{"Root joint","Middle","End joint"};
            const char* keys[]{"node:49","node:48","node:47"};
            for (unsigned i=0;i<3;++i)
                if (panel.m_Draft.Reach->Joints[i] != keys[i])
                {
                    const auto combo = ImHashStr("##Joint",0,rail->GetID(fields[i]));
                    menu(rail,combo,panel.RootLabel(keys[i]).c_str());
                    return;
                }
            if (panel.m_Error.empty())
            {
                Check(panel.m_Preview!=m_AcceptedPoseDraft,"Completed IK did not replace the accepted candidate");
                m_AcceptedPoseDraft.reset();
                next();
            }
        }
        else if (run.Stage == 49)
        {
            if (editor.m_SceneState == EditorLayer::SceneState::Play) { next(); return; }
            if (std::getenv("HAZEL_TEST_FOOT_AUTHORING"))
            {
                if (opID(PoseOp::Feet).empty()) { create(PoseOp::Feet); return; }
                if (panel.m_Draft.Feet && panel.m_Draft.Feet->Pelvis.empty())
                {
                    act(rail, panel.m_Mapping ? "Apply mapping" : "Map humanoid joints");
                    return;
                }
                Check(panel.m_Draft.Feet && mesh->Geometry.Skeleton->ResolveReachChain(panel.m_Draft.Feet->Legs[0]) &&
                      mesh->Geometry.Skeleton->ResolveReachChain(panel.m_Draft.Feet->Legs[1]),"Automatic humanoid mapping failed");
            }
            if (run.Gesture==0) { ++run.Gesture; graphButton("Arrange"); return; }
            if (run.Gesture++ < 10) return;
            if (panel.Dirty()) { act(doc,"Save"); return; }
            auto second = editor.m_EditorScene->GetEntityByUUID(124);
            if (second.GetComponent<MeshRendererComponent>().SkeletalGraph != panel.Reference())
            {
                if (rig.GetUUID() != second.GetUUID()) hierarchy.SetSelectedEntity(second);
                else act(doc,"Bind to actor");
                return;
            }
            if (uint64_t(rig.GetUUID()) != 123) { hierarchy.SetSelectedEntity(editor.m_EditorScene->GetEntityByUUID(123)); return; }
            if (!panel.m_StateMachine) { openNode(opID(PoseOp::Machine),"Open states"); return; }
            Check(editor.SaveScene(),"Cannot save the two graph bindings");
            authoring.InvokeRuntime(AuthoringPanel::RuntimeAction::Play);
        }
        else if (run.Stage == 50)
        {
            auto* live = editor.m_ActiveScene->AnimationGraph(rig,mesh->Geometry);
            if (live && live->Inspect().Transitioning && live->Inspect().Weight>0 && live->Inspect().Weight<1)
            {
                Check(live->Inspect().TransitionID==panel.m_Draft.Transitions.front().ID,"Active curve identity differs");
                run.Link = 1;
#ifdef HZ_PLATFORM_MACOS
                if (MetalEditorTest() && std::getenv("HAZEL_EDITOR_RECORD") && !m_BrowserCaptures["active-transition"])
                {
                    if (m_PendingPoseFrame) m_BrowserCaptures["active-transition"] = m_PendingPoseFrame;
                }
#endif
            }
            if (run.Gesture++ < 24) return;
            Check(run.Link!=0,"Active state-machine fade was not observed");
            Check(live && live->InspectNode({},opID(PoseOp::Machine)) && live->InspectNode({},opID(PoseOp::Directional)) &&
                  live->InspectReach().HasLimb,"Final composite failed in scene");
            if (std::getenv("HAZEL_TEST_FOOT_AUTHORING"))
            {
                Check(live->Graph().PostContact==std::vector<PoseOp>{PoseOp::Reach,PoseOp::Feet},
                      "Authoring reordered post-contact operations");
                std::cout << "PASS native Foot Placement insertion, humanoid mapping, save and ordered hand/feet playback\n";
            }
            auto other = editor.m_ActiveScene->GetEntityByUUID(124);
            Check(hierarchy.SetSelectedEntity(other) && editor.m_ActiveScene->SetAnimationGraphFloat(other,"Side",.75f),"Select and drive second actor");
            auto* second = editor.m_ActiveScene->AnimationGraph(other,mesh->Geometry);
            Check(second != live && &second->Graph()==&live->Graph() && live->ParameterValue("Side")==0 && second->ParameterValue("Side")==.75,
                  "Two authored bindings failed instance isolation");
            std::cout << "PASS native composed machine, edited state subgraph, transition condition, two independent bindings and post-contact IK\n";
            next();
        }
        else if (run.Stage == 51)
        {
            if (panel.m_StateMachine) { act(doc,"###root-path"); return; }
            const auto trace = FileSystem::GetEnvironmentPath("HAZEL_POSE_ROOT_PROFILE");
            if (!trace.empty() && run.Gesture==24) Instrumentor::Get().BeginSession("Live pose canvas",trace.string());
            if (run.Gesture++ < (trace.empty() ? 36u : 104u)) return;
            if (!trace.empty()) Instrumentor::Get().EndSession();
            auto* live = editor.m_ActiveScene->AnimationGraph(rig,mesh->Geometry);
            Check(live && live->InspectReach().HasLimb && uint64_t(rig.GetUUID())==124 && !panel.Dirty(),"Second actor inspection changed saved graph");
            authoring.InvokeRuntime(AuthoringPanel::RuntimeAction::Stop);
            if (!std::getenv("HAZEL_POSE_EXPORT")) { m_Done = true; Application::Get().GetWindow().RequestClose(); return; }
            panel.Close();
            authoring.SelectAsset(editor.m_EditorScene->GetAssets()->Root()/"Animation.hskgraph");
            authoring.ShowSetupOperation(SetupOperation::Export);
            authoring.m_ExportPath = (m_Directory.parent_path()/"export").generic_u8string();
            authoring.m_PackageName = "GraphCourse";
            next();
        }
        else if (run.Stage == 52)
        {
            Check(panel.m_Draft.Reach && panel.m_Preview && panel.m_Error.empty(),"Final saved composite failed to reopen");
            if (!ReviewFixtureForExport()) return;
            if (auto* form = ImGui::FindWindowByName("Build Settings"); form && form->Active)
                if (ActivateWorkflowItem(form,form->GetID("Export"))) next();
        }
        else if (run.Stage == 53)
        {
            if (const auto* report=authoring.SetupReport(SetupOperation::Export);report && report->Operation && !authoring.m_Tools.Busy())
            {
                Check(report->Success && std::filesystem::is_regular_file(report->Request.Artifact),"Native Export Game failed: "+report->Output);
                std::cout << "PASS native Export Game " << report->Request.Artifact << "\n";
                m_Done=true; Application::Get().GetWindow().RequestClose();
            }
        }
    }
}
