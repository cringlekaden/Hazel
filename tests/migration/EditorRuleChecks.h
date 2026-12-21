// Member of EditorWorkflowSmoke. Exercise controls in an isolated ImGui
// context. No host pointer injection or changes to the owner's graph.
static void EditorRuleChecks()
{
    struct RestoreUI
    {
        ImGuiContext* Host = ImGui::GetCurrentContext();
        ImGuiContext* Test = ImGui::CreateContext();
        ~RestoreUI() { ImGui::DestroyContext(Test); ImGui::SetCurrentContext(Host); }
    } ui;
    ImGui::SetCurrentContext(ui.Test);
    auto& io = ImGui::GetIO();
    io.IniFilename = io.LogFilename = nullptr;
    io.DisplaySize = {900,620};
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    PropertyUI::ApplyEditorStyle();
    SkeletalGraphPanel panel;
    auto& graph = panel.m_Draft;
    graph.ID = "rule-check";
    graph.States[0].ID = "idle";
    graph.States[1].ID = "movement";
    graph.States[2].ID = "airborne";
    graph.Parameters = {{"Speed",GraphParameterType::Float,0},
                        {"Grounded",GraphParameterType::Boolean,1},
                        {"Jumped",GraphParameterType::Trigger,0}};
    panel.m_SelectedState = "idle";
    panel.m_Baseline = panel.Snapshot();
    const char* window = "Transition rule checks";
    ImVec2 size{496,418};
    auto frame = [&](ImGuiID item=0) {
        if (item) ImGui::ActivateItem(item);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({12,12});
        ImGui::SetNextWindowSize(size);
        ImGui::Begin(window);
        if (panel.HasRule() && panel.DrawRulePanel(nullptr,true))
        {
            panel.m_Dirty = panel.m_EditPending = true;
            panel.FinishEdit();
        }
        ImGui::End();
        ImGui::EndFrame();
    };
    auto activate = [&](ImGuiID id){ frame(id); frame(); };
    auto header = [&](const char* button) {
        const auto& id = panel.EdgeIndex()>=0 ? panel.m_SelectedEdge : panel.m_RuleDraft->ID;
        return ImHashStr(button,0,ImHashStr(id.c_str(),0,ImHashStr(window)));
    };
    auto ruleBody = [&] {
        ImGuiWindow* body=nullptr;
        for (auto* w : ui.Test->Windows)
            if (w->Active && w->ChildId==header("##rule-body")) body=w;
        Check(body!=nullptr,"No rule body");
        return body;
    };
    auto input = [&](const char* name) {
        activate(ruleBody()->GetID("##add"));
        auto* popup = ImGui::FindWindowByName("##Combo_00");
        Check(popup && popup->Active,"Input chooser did not open");
        activate(ImHashStr("##input",0,ImHashStr(name,0,popup->ID)));
    };
    panel.BeginTransition(0,0);
    Check(!panel.HasRuleDraft(),"Self-edge created a draft");
    panel.BeginTransition(0,1);
    Check(panel.HasRuleDraft() && !panel.CommitRule() && graph.Transitions.empty(),
          "Empty draft published a rule");
    frame();
    input("Speed");
    Check(panel.m_RuleDraft && panel.m_RuleDraft->Conditions.size()==1 &&
          panel.m_RuleDraft->Conditions[0].Parameter=="Speed","Picker failed to stage the input");
    panel.m_RuleDraft->Conditions[0].Value=.2;
    activate(header("Create"));
    Check(graph.Transitions.size()==1 && panel.m_Undo.size()==1 && !panel.HasRuleDraft() &&
          panel.UndoRedo(false) && graph.Transitions.empty() && panel.UndoRedo(true) &&
          graph.Transitions.at(0).Conditions.at(0).Value==.2, "Create rule was not one undoable change");
    activate(header("Create reverse"));
    Check(panel.m_RuleDraft && panel.m_RuleDraft->From==1 && panel.m_RuleDraft->To==0 &&
          panel.m_RuleDraft->Conditions.empty(),"Reverse copied a condition or guessed an inverse");
    input("Jumped");
    panel.SelectTransition(0);
    frame();
    activate(header("Resume draft"));
    Check(panel.EdgeIndex()<0 && panel.m_RuleDraft && panel.m_RuleDraft->Conditions.at(0).Value==1 &&
          panel.m_RuleDraft->Conditions[0].Parameter=="Jumped","Adjacent selection lost a trigger draft");
    activate(header("Cancel"));
    Check(graph.Transitions.size()==1 && !panel.HasRuleDraft() && panel.m_Undo.size()==1,
          "Cancel changed history");
    // Feed the same positions used for hit testing to the isolated mouse.
    // No platform events are posted. Keep the published rule intact until Apply.
    size.x=840;
    frame();
    frame();
    using Socket=SkeletalGraphPanel::RuleSocket;
    const auto port=[&](Socket kind) {
        for (const auto& pin : panel.m_RulePorts)
            if (pin.Kind==kind) return pin.Position;
        throw std::runtime_error("Expected rule socket missing");
    };
    const auto drag=[&](Socket source,Socket target) {
        const auto start=port(source), end=port(target);
        io.AddMousePosEvent(start.x,start.y);
        frame();
        io.AddMouseButtonEvent(0,true);
        frame();
        Check(panel.RuleGesture(),"Rule wire did not start");
        io.AddMousePosEvent(end.x,end.y);
        frame();
        io.AddMouseButtonEvent(0,false);
        frame();
        Check(!panel.RuleGesture(),"Rule wire did not end");
    };
    const auto disconnect=[&](const char* action) {
        auto point=port(Socket::Result);
        io.AddMousePosEvent(point.x,point.y);
        frame();
        io.AddMouseButtonEvent(1,true);
        frame();
        io.AddMouseButtonEvent(1,false);
        frame();
        Check(!ui.Test->OpenPopupStack.empty(),"No wiring menu");
        auto* popup=ui.Test->OpenPopupStack.back().Window;
        Check(popup && popup->Active,"Wiring menu inactive");
        activate(popup->GetID(action));
        Check(panel.HasRuleDraft() && !panel.CommitRule(),"Incomplete wire allowed publication");
    };
    disconnect("Disconnect input");
    drag(Socket::Input,Socket::Transition);
    Check(!panel.CommitRule(),"Raw float incorrectly fed the transition");
    drag(Socket::Input,Socket::Left);
    Check(panel.m_LooseTests.empty(),"Dropped float did not reconnect to its comparator");
    disconnect("Disconnect result");
    drag(Socket::Result,Socket::Transition);
    Check(panel.m_LooseTests.empty(),"Comparison did not reconnect to output");
    activate(header("Cancel"));
    Check(panel.m_Undo.size()==1 && graph.Transitions.size()==1 && panel.EdgeIndex()==0,
          "Cancelled rewire changed history or selection");
    input("Grounded");
    Check(panel.HasRuleDraft() && panel.m_RuleDraft->Conditions.size()==2 &&
          graph.Transitions[0].Conditions.size()==1,"Adding to a live rule changed the published conjunction early");
    int second=1;
    activate(ImHashStr("##boolean",0,ImHashData(&second,sizeof(second),ruleBody()->ID)));
    activate(header("Apply"));
    Check(graph.Transitions[0].Conditions.size()==2 && graph.Transitions[0].Conditions[1].Value==0 &&
          panel.m_Undo.size()==2 && panel.UndoRedo(false) && graph.Transitions[0].Conditions.size()==1,
          "Adding a negated Boolean did not undo as one change");
    size.x=496;
    panel.BeginTransition(0,2);
    frame();
    activate(ruleBody()->GetID("Always"));
    Check(panel.m_RuleAlways && panel.HasRuleDraft(), "Always requires explicit creation");
    activate(header("Create"));
    Check(graph.Transitions.size()==2 && graph.Transitions.back().Conditions.empty() &&
          graph.Transitions.back().Priority==1 && panel.DeleteTransition(1),
          "Explicit Always, parallel priority or delete failed");
    {
        SkeletalGraphPanel history;
        auto& draft = history.m_Draft;
        draft.States.resize(1);
        draft.States[0].ID = "solo";
        draft.Poses.emplace().Root = EmptyPoseSubgraph();
        auto& poses = *draft.Poses;
        poses.Root.Nodes.push_back({"player",PoseOp::Player,"solo",PoseType::Pose,{}});
        history.m_SelectedState = "solo";
        history.m_Baseline = history.Snapshot();
        poses.Root.Nodes.push_back({"machine",PoseOp::Machine,{},PoseType::Pose,{}});
        poses.States["solo"] = EmptyPoseSubgraph();
        history.m_EditPending = true;
        history.FinishEdit();
        history.OpenMachine();
        Check(history.m_StateMachine && history.UndoRedo(false) && !history.m_StateMachine &&
              history.m_Scope.empty() && draft.States.size()==1 && draft.Poses->States.empty(),
              "Undoing the machine retained a non-state clip in the state inspector");
        Check(history.UndoRedo(true) && draft.Poses->States.count("solo"),"Redo lost the state body");
    }
    std::cout<<"PASS: private ImGui transition draft, adjacent selection, reverse, cancel and graph history\n";
}
