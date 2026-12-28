// Script the real graph toolbar and modals. Supply a chooser result directly so
// the native file panel never opens in an unattended test.
struct AnimationCase
{
    std::string Mode;
    std::filesystem::path Conflict;
    std::string External, Original, Clip;
    uint64_t Identity = 0;
    int Continued = 0;
    bool Graph = false, Layout = false, Markers = false;
    bool Guarded() const { return Mode == "save-all" || Mode == "switch"; }
} m_Animation;

void PrepareAnimationConflict()
{
    auto& run = m_Animation;
    const auto mode = ReadTestSelector("HAZEL_TEST_ANIMATION");
    Check(mode && !mode->empty(), "Choose an animation recovery case");
    run.Mode = *mode;
    const bool partial = run.Mode == "partial";
    run.Graph = run.Mode.find("graph") != std::string::npos || partial;
    run.Layout = run.Mode.find("layout") != std::string::npos || partial;
    run.Markers = run.Mode.find("marker") != std::string::npos || partial || run.Guarded() || run.Mode == "continuation";
    auto& editor = *m_Editor.m_Authoring;
    auto& graph = editor.m_SkeletalGraph;
    const auto assets = Project::GetActive()->GetAssets();
    const auto rig = std::filesystem::path("Athlete/meshes/ad6fbf8f5654e7af.hmesh");
    const auto marker = assets->Root() / ClipMarkerPath(rig);
    const auto layout = Project::GetProjectDirectory() / "Editor/AnimationLayouts/Runner.hskgraph.layout";
    std::filesystem::create_directories(layout.parent_path());
    if (run.Mode != "new-layout") FileSystem::WriteNewFile(layout, "4\n\"run\" 11 22\n");
    graph.Open(assets, "Runner.hskgraph");
    run.Identity = graph.Identity();
    graph.m_IsolatedRig = rig;
    const auto mesh = graph.IsolatedRig();
    Check(mesh && !mesh->Geometry.Clips.empty(), "Missing runner rig");
    graph.Compile(*mesh);
    const auto& take = mesh->Geometry.Clips.front();
    SkeletalGraphState state;
    state.Clip = run.Clip = take.ID;
    if (run.Mode != "new-marker")
        FileSystem::WriteNewFile(marker, WriteClipMarkers({{take.ID, {{"Saved", 0}}}}));
    graph.OpenClip(take.Animation, state, rig);
    if (run.Mode == "inline-marker")
    {
        graph.m_ShortRail = graph.m_Sources = graph.m_Details = true;
        graph.m_Tool = SkeletalGraphPanel::Tool::Preview;
    }
    if (run.Graph)
    {
        graph.m_Draft.States.front().Name = "Local motion";
        graph.m_EditPending = graph.m_Dirty = true;
        graph.FinishEdit();
    }
    if (run.Layout)
    {
        graph.m_StatePositions["run"] = {91, 72};
        graph.m_EditPending = graph.m_LayoutEdit = graph.m_LayoutDirty = true;
        graph.FinishEdit();
    }
    if (run.Markers)
    {
        graph.m_ClipMarkers[take.ID] = {{"Local marker", 0}};
        graph.m_MarkersDirty = true;
    }
    if (partial)
    {
        run.Conflict = layout.string() + ".hazel-recovery";
        std::filesystem::create_directory(run.Conflict);
    }
    else
    {
        run.Conflict = run.Markers ? marker : run.Layout ? layout : graph.m_File.Path();
        if (std::filesystem::exists(run.Conflict)) run.Original = Read(run.Conflict);
        run.External = run.Markers ? WriteClipMarkers({{take.ID, {{"External marker", 0}}}}) :
            run.Layout ? "4\n\"run\" 33 44\n" : graph.m_File.Original() + "\n# external graph";
        FileSystem::WriteFileAtomically(run.Conflict, [&](auto& out) { out << run.External; });
    }
    editor.m_DocumentFocus = editor.m_ActiveDocument = EditorDocument::SkeletalGraph;
    Check(graph.Dirty() && graph.m_InspectedClip, "Missing animation draft");
}

void CheckAnimationCopies()
{
    using Member = SkeletalGraphPanel::Member;
    auto& run = m_Animation;
    auto& editor = *m_Editor.m_Authoring;
    auto& graph = editor.m_SkeletalGraph;
    auto* popup = ImGui::FindWindowByName("Document changed externally");
    Check(popup && popup->WasActive && editor.m_ShowSaveConflict &&
          editor.m_ConflictDocument == EditorDocument::SkeletalGraph && graph.Dirty(),
          "No conflict after Save. " + m_Editor.m_ActionError);
    const bool partial = run.Mode == "partial";
    Check(graph.Dirty(Member::Graph) == (run.Graph && !partial) && graph.Dirty(Member::Layout) == run.Layout &&
          graph.Dirty(Member::Markers) == (run.Markers && !partial), "Wrong members pending");
    Check(editor.m_AnimationConflict.find("Still unsaved:") != std::string::npos, "Missing outstanding files");
    if (partial)
        Check(editor.m_AnimationConflict.find("Saved markers, graph.") != std::string::npos &&
              Read(graph.m_File.Path()).find("Local motion") != std::string::npos &&
              Read(graph.m_MarkerPath).find("Local marker") != std::string::npos, "Missing partial save details");
    std::cout << "ANIMATION " << run.Mode << " conflict rendered " << editor.m_AnimationConflict << std::endl;

    const auto assets = Project::GetActive()->GetAssets();
    const auto history = graph.m_Undo.size();
    for (auto member : {Member::Graph, Member::Layout, Member::Markers})
    {
        const auto source = graph.MemberPath(member);
        const auto copy = assets->Root() / ("Copy" + source.extension().string());
        const auto refused = [&](const auto& target) {
            try { editor.SaveAnimationCopy(member, target); }
            catch (const std::exception&) { return; }
            throw std::runtime_error("Unexpected recovery copy " + target.string());
        };
        if (!graph.Dirty(member))
        {
            refused(copy);
            Check(!std::filesystem::exists(copy), "Clean member was copied");
            continue;
        }
        refused(source);
        refused(assets->Root() / "invalid.txt");
        refused(assets->Root() / "Missing" / copy.filename());
        ++editor.m_ConflictIdentity;
        refused(copy);
        --editor.m_ConflictIdentity;
        editor.SaveAnimationCopy(member, copy);
        const auto bytes = Read(copy);
        Check(editor.m_AnimationCopyStatus.find(copy.generic_u8string()) != std::string::npos &&
              editor.m_AnimationCopyStatus.find(SkeletalGraphPanel::MemberName(member)) != std::string::npos,
              "Copy did not name its scope and output");
        refused(copy);
        Check(Read(copy) == bytes && !std::filesystem::exists(copy.string()+".hazel-recovery"),
              "Existing copy replaced or staging leaked");
        SkeletalGraphPanel reopened;
        if (member == Member::Graph)
        {
            reopened.Open(assets, copy);
            Check(reopened.m_Draft.States.front().Name == "Local motion", "Graph copy omitted draft");
        }
        else if (member == Member::Layout)
        {
            FileSystem::WriteNewFile(assets->Root() / "LayoutTest.hskgraph", graph.CopyDraftText());
            FileSystem::WriteNewFile(source.parent_path() / "LayoutTest.hskgraph.layout", bytes);
            reopened.Open(assets, "LayoutTest.hskgraph");
            Check(reopened.m_StatePositions.at("run") == glm::vec2(91,72), "Layout copy omitted draft");
        }
        else
            Check(ReadClipMarkers(copy).at(run.Clip).front().Name == "Local marker", "Marker copy omitted draft");
        reopened.Close();
        Check(graph.Dirty(member) && editor.m_ShowSaveConflict, "Copy authorized a discard");
        std::cout << "ANIMATION reopened " << SkeletalGraphPanel::MemberName(member) << " " << bytes.size() << " bytes" << std::endl;
    }
    Check(graph.Identity() == run.Identity && graph.m_Undo.size() == history && !run.Continued &&
          (partial ? std::filesystem::is_directory(run.Conflict) : Read(run.Conflict)==run.External),
          "Conflict changed the original, history, identity or transition");
    if (run.Mode == "marker")
        Check(ActivateWorkflowItem(popup, popup->GetID("Reopen")), "Reopen unavailable");
    else if (run.Guarded())
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
    else
        Check(ActivateWorkflowItem(popup, popup->GetID("Cancel")), "Cancel unavailable");
}

void ResolveAnimationConflict()
{
    auto& run = m_Animation;
    auto& editor = *m_Editor.m_Authoring;
    auto& graph = editor.m_SkeletalGraph;
    Check(!editor.m_ShowSaveConflict && graph.Dirty() && graph.Identity() == run.Identity &&
          !run.Continued, "Lost active draft or continued after copy");
    if (run.Mode == "marker")
    {
        auto* guard = ImGui::FindWindowByName("Unsaved changes");
        Check(editor.m_Documents.Pending() && editor.m_Documents.Intent() == OperationIntent::OpenSkeletalGraph &&
              guard && guard->WasActive && ActivateWorkflowItem(guard, guard->GetID("Discard")),
              "Reopen skipped the discard decision");
        return;
    }

    // Resolve only the competing file. Already-saved members must not publish again.
    if (run.Mode == "partial" || run.Original.empty()) std::filesystem::remove(run.Conflict);
    else FileSystem::WriteFileAtomically(run.Conflict, [&](auto& out) { out << run.Original; });
    if (run.Graph || run.Layout)
    {
        Check(graph.UndoRedo(false) && graph.UndoRedo(true), "Copy lost Undo or Redo");
        Check(graph.m_Dirty == (run.Graph && run.Mode != "partial") && graph.m_LayoutDirty == run.Layout,
              "Undo and Redo confused layout and graph revisions");
    }
    int writes = 0;
    {
        OperationProgress::Scope count([&](const std::string& stage, size_t, size_t) {
            if (stage == "Checking staged document") ++writes;
        });
        if (run.Guarded())
            Check(editor.m_Documents.Pending() && ResolveSaveAndContinue(), "Guarded retry failed");
        else
            Check(editor.m_ActiveDocument == EditorDocument::SkeletalGraph && editor.SaveActive(),
                  "Save retry failed. " + m_Editor.m_ActionError);
    }
    Check(writes == (run.Mode == "partial" ? 1 : int(run.Graph)+int(run.Layout)+int(run.Markers)) &&
          !graph.Dirty() && run.Continued == (run.Mode == "switch" ? 1 : 0), "Retry repeated a write or continuation");
}

void CheckAnimationContinuation()
{
    auto& run = m_Animation;
    auto& editor = *m_Editor.m_Authoring;
    auto& graph = editor.m_SkeletalGraph;
    auto& guard = editor.m_Documents;
    FileSystem::WriteFileAtomically(run.Conflict, [&](auto& out) { out << run.Original; });
    editor.Guard(OperationIntent::CloseEditor, [this] { ++m_Animation.Continued; return true; });
    bool continued;
    {
        OperationProgress::Scope edit([&](const std::string& stage, size_t, size_t) {
            if (stage != "Verifying published document") return;
            graph.m_ClipMarkers.at(run.Clip).front().Name = "Later marker";
            graph.m_MarkersDirty = true;
        });
        continued = ResolveSaveAndContinue();
    }
    std::cout << "ANIMATION during publication continued=" << continued << " calls=" << run.Continued
              << " dirty=" << graph.Dirty() << " saved=" << ReadClipMarkers(run.Conflict).at(run.Clip).front().Name
              << " live=" << graph.m_ClipMarkers.at(run.Clip).front().Name << std::endl;
    const bool protectedMarker = !continued && !run.Continued && guard.Pending() && graph.m_MarkersDirty &&
        ReadClipMarkers(run.Conflict).at(run.Clip).front().Name == "Local marker";
    if (protectedMarker)
        Check(ResolveSaveAndContinue() && run.Continued == 1 &&
              ReadClipMarkers(run.Conflict).at(run.Clip).front().Name == "Later marker", "Marker retry failed");

    graph.m_Draft.States.front().Name = "Typing";
    graph.m_EditPending = graph.m_Dirty = true;
    editor.SaveAll();
    std::cout << "ANIMATION active field pending=" << guard.Pending() << " live="
              << graph.m_Draft.States.front().Name << std::endl;
    const bool protectedField = guard.Pending() && graph.m_Dirty && graph.m_Draft.States.front().Name == "Typing";
    if (guard.Pending()) guard.Resolve(GuardChoice::Cancel);
    Check(protectedMarker && protectedField && graph.CanUndo(), "Transition lost marker or pending Inspector edit");
    graph.m_Draft.States.front().Name = "Uncommitted drag";
    graph.m_Moving = true;
    editor.SaveAll();
    Check(guard.Pending() && graph.m_Draft.States.front().Name == "Typing" && ResolveSaveAndContinue(),
          "Held gesture replaced the completed Inspector value");
    graph.BeginTransition(0, 1);
    Check(graph.HasRuleDraft(), "Expected pending transition");
    editor.SaveAll();
    Check(guard.Pending() && !ResolveSaveAndContinue() && graph.HasRuleDraft(), "Abandoned a transition draft");
    guard.Resolve(GuardChoice::Cancel);
    graph.Close();
    std::cout << "PASS animation continuation kept late marker, pending field and transition" << std::endl;
    m_Done = true;
    Application::Get().GetWindow().RequestClose();
}

void AnimationRecoveryWorkflow()
{
    auto& run = m_Animation;
    auto& editor = *m_Editor.m_Authoring;
    auto& graph = editor.m_SkeletalGraph;
    Check(++m_Frame < 90 && EditorGraphicsValid(), "Animation modal stalled");
    if (m_Frame == 4) PrepareAnimationConflict();
    if (m_Frame == 4 && run.Mode == "continuation") return CheckAnimationContinuation();
    if (m_Frame == 8 && run.Guarded())
    {
        if (run.Mode == "save-all") editor.SaveAll();
        else editor.Guard(OperationIntent::OpenProject, [this] { ++m_Animation.Continued; return true; });
    }
    if (m_Frame == 10)
    {
        auto* window = ImGui::FindWindowByName(run.Guarded() ? "Unsaved changes" : "Animation Graph");
        const char* label = !run.Guarded() ? "Save" : run.Mode == "save-all" ? "Save Listed Documents" : "Save and Continue";
        if (run.Mode == "inline-marker")
        {
            auto* document = window;
            window = nullptr;
            for (auto* child : ImGui::GetCurrentContext()->Windows)
                if (child->WasActive && child->ParentWindow == document && std::strstr(child->Name,"Inspector"))
                    window = child;
            label = "Save Markers";
        }
        Check(window && window->WasActive && ActivateWorkflowItem(window, window->GetID(label)), std::string("Save control unavailable: ") + label);
    }
    if (m_Frame == 15) CheckAnimationCopies();
    if (m_Frame == 16 && run.Guarded()) ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
    if (m_Frame == 20) ResolveAnimationConflict();
    if (m_Frame != 25) return;
    Check(!graph.Dirty() && !editor.m_Documents.Pending(), "Unresolved recovery");
    if (run.Mode == "marker")
        Check(graph.Identity() != run.Identity && Read(run.Conflict) == run.External, "Discard ignored the new revision");
    SkeletalGraphPanel fresh;
    fresh.Open(Project::GetActive()->GetAssets(), graph.Reference());
    if (run.Graph) Check(fresh.m_Draft.States.front().Name == "Local motion", "Lost graph on reopen");
    if (run.Layout) Check(fresh.m_StatePositions.at("run") == glm::vec2(91,72), "Lost layout on reopen");
    if (run.Markers)
    {
        auto markers = ReadClipMarkers(Project::GetAssetDirectory() / "Athlete/meshes/ad6fbf8f5654e7af.hmesh.hmarkers");
        Check(markers.at(run.Clip).front().Name == (run.Mode=="marker" ? "External marker" : "Local marker"),
              "Wrong marker revision after recovery");
    }
    fresh.Close();
    graph.Close();
    std::cout << "PASS animation " << run.Mode << " verified copies and fresh reopen" << std::endl;
    m_Done = true;
    Application::Get().GetWindow().RequestClose();
}
