// Included inside EditorWorkflowSmoke. Imported keys differ from the displayed labels.
void FootAuthoringChecks()
{
    const FootMapping::Keys expected{"p", "hl", "kl", "al", "hr", "kr", "ar"};
    const FootMapping::Keys generic{"Hips", "LeftUpLeg", "LeftLeg", "LeftFoot", "RightUpLeg", "RightLeg", "RightFoot"};
    std::vector<FootMapping::Joint> rig{
        {"p","DEF-hips",-1}, {"hl","DEF-thigh.L",0}, {"kl","DEF-shin.L",1}, {"al","DEF-foot.L",2},
        {"hr","DEF-thigh.R",0}, {"kr","DEF-shin.R",4}, {"ar","DEF-foot.R",5}};
    unsigned former = 0;
    for (const auto& joint : rig)
        for (const auto& name : generic)
            if (joint.Label == name || joint.Label == "mixamorig:" + name) ++former;
    auto suggestion = FootMapping::Propose(rig, {});
    Check(!former && suggestion.Choice == expected && suggestion.Error().empty(), "DEF mapping did not recover 0/7");
    for (const auto prefix : {"", "mixamorig:"})
    {
        auto other = rig;
        for (size_t i = 0; i < other.size(); ++i) other[i].Label = prefix + generic[i];
        auto match = FootMapping::Propose(other, {});
        Check(match.Choice == expected && match.Error().empty(), "Standard humanoid labels regressed");
    }
    auto wrong = rig;
    wrong.push_back({"other","DEF-foot.L",2});
    auto duplicate = FootMapping::Propose(wrong, {});
    Check(duplicate.Choice[3].empty() && std::string(duplicate.Status(3)) == "Ambiguous",
          "Duplicate labels silently chose a joint");
    duplicate.Choice[3] = "other";
    duplicate.Manual[3] = true;
    Check(duplicate.Error().empty(), "Cannot manually resolve a duplicate");
    SkeletalGraph::FootSettings prior;
    prior.Legs[0].Joints[2] = "other";
    wrong.back().Label = "manual";
    auto preserved = FootMapping::Propose(wrong, prior);
    Check(preserved.Choice == duplicate.Choice && std::string(preserved.Status(3)) == "Preserved",
          "Partial mapping replaced an existing choice");
    wrong[6].Label = "missing";
    auto missing = FootMapping::Propose(wrong, {});
    Check(!missing.Error().empty() && std::string(missing.Status(6)) == "Missing", "Missing ankle accepted");
    wrong = rig;
    wrong.push_back({"twist","twist",1});
    wrong[2].Parent = 7;
    Check(!FootMapping::Propose(wrong, {}).Error().empty(), "Twist chain accepted by name");
    wrong = rig;
    wrong[4].Parent = -1;
    Check(!FootMapping::Propose(wrong, {}).Error().empty(), "Wrong pelvis accepted");
    wrong = rig;
    std::swap(wrong[4].Label, wrong[1].Label);
    Check(!FootMapping::Propose(wrong, {}).Error().empty(), "Misleading names accepted");
    wrong = rig;
    wrong.push_back({"toe","toe",3});
    SkeletalGraph::FootSettings overlap;
    overlap.Legs[1].Joints = {"kl","al","toe"};
    Check(!FootMapping::Propose(wrong, overlap).Error().empty(), "Two direct chains sharing joints accepted");
    prior = {};
    prior.Legs[1].Joints[0] = "hl";
    Check(!FootMapping::Propose(rig, prior).Error().empty(), "Same leg accepted twice");

    SkeletalGraphPanel panel;
    panel.m_Reference = "FootHistory.hskgraph";
    auto& draft = panel.m_Draft;
    draft.ID = "FootHistory";
    draft.States.clear();
    draft.Poses.emplace().Root = EmptyPoseSubgraph();
    auto& root = draft.Poses->Root;
    root.Nodes.push_back({"machine", PoseOp::Machine, {}, PoseType::Pose, {}});
    Check(panel.ConnectPose(root, "machine", "output", "Pose") &&
          !panel.ConnectPose(root, "machine", "output", "Pose") &&
          !panel.ConnectPose(root, "machine", "output", "Weight"), "Pin connection or no-op failed");
    const auto before = panel.CopyDraftText();
    panel.m_Baseline = panel.Snapshot();
    panel.m_StateMachine = true;
    Check(panel.AddOrRevealFeet() && !panel.m_StateMachine && draft.Feet &&
          root.Wires.size() == 2 && root.Wires[0].Source == panel.m_InspectNode &&
          root.Wires[1].Source == "machine" && root.Wires[1].Destination == panel.m_InspectNode &&
          !panel.AddOrRevealFeet() && root.Nodes.size() == 3, "Wrong-scope insertion lost or duplicated the chain");
    const auto finish = [&]() { panel.m_EditPending = panel.m_Dirty = true; panel.FinishEdit(); };
    finish();
    Check(panel.UndoRedo(false) && !panel.CanUndo() && panel.CopyDraftText() == before &&
          panel.UndoRedo(true) && draft.Feet, "Foot insertion needs one undo");
    const auto empty = panel.CopyDraftText();
    panel.m_Mapping = suggestion;
    panel.CancelFootMapping();
    Check(panel.CopyDraftText() == empty && panel.m_Undo.size() == 1, "Cancel wrote to the graph");
    suggestion.Write(*draft.Feet);
    finish();
    Check(panel.UndoRedo(false) && panel.CopyDraftText() == empty && panel.UndoRedo(true) &&
          FootMapping::Read(*draft.Feet) == expected, "Mapping history lost keys");
    draft.Parameters.push_back({"Speed",GraphParameterType::Float,.25});
    const auto path = m_Directory / panel.m_Reference;
    FileSystem::WriteNewFile(path, panel.CopyDraftText());
    const auto restored = ReadAnimationPoseGraph(path, panel.m_Reference);
    Check(restored.Feet && FootMapping::Read(*restored.Feet) == expected &&
          restored.Parameters.back().Default == .25, "Saved mapping changed after another edit");
    std::cout << "PASS: DEF 0/7 to 7/7, humanoid and Mixamo, ambiguous and invalid joints, scope, history, reload\n";
}
