struct SkeletalJourney
{
    unsigned Stage = 0;
    std::string Ninth, Transition;
    glm::vec2 NinthPosition{}, Pointer{};
    unsigned Gesture = 0;
    std::vector<double> Frames;
    size_t Allocations = 0;
    unsigned Scan = 0, Link = 0;
    int DragFrame = 0;
    double HiddenTime = 0;
    std::chrono::steady_clock::time_point DragStart{};
    std::array<std::string,3> HitEdges{};
    glm::vec2 GroupStart[2]{};
    std::chrono::steady_clock::time_point Previous{};
    std::chrono::steady_clock::time_point Deadline = std::chrono::steady_clock::now() + std::chrono::minutes(3);
} m_SkeletalJourney;

void RecordSkeletalPlay(const std::filesystem::path &output, UUID first)
{
    Check(MetalEditorTest(), "The skeletal recording lane requires native Metal readback");
    auto &session = m_Editor.m_RuntimeSession;
    auto &scene = *session.GetScene();
    auto script = ScriptEngine::GetEntityScriptInstance(first);
    Check(bool(script), "Managed locomotion script unavailable for recording");
    std::filesystem::create_directories(output);
    std::ofstream times(output / "frames.tsv");
    times << "frame\tseconds\tspeed\tstate\tclip_seconds\tdestination\tblend\n";
    FramebufferSpecification spec;
    spec.Width = 640;
    spec.Height = 360;
    spec.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
                        FramebufferTextureFormat::DEPTH32F};
    const auto target = Framebuffer::Create(spec);
    session.Resize(spec.Width, spec.Height);
    session.ResizeFramebuffer(spec.Width, spec.Height);
    session.SetRenderTarget(target);
    auto actor = scene.GetEntityByUUID(first);
    const auto &binding = actor.GetComponent<MeshRendererComponent>();
    const auto mesh = scene.GetAssets()->Mesh(binding.Mesh).Accepted;
    auto *graph = scene.AnimationGraph(actor, mesh->Geometry);
    const auto posed = DeformGeometry(mesh->Geometry, graph->Sample());
    constexpr unsigned uploadTrials = 128;
    const auto clock = std::chrono::steady_clock::now;
    const auto uploadStart = clock();
    for (unsigned i = 0; i < uploadTrials; ++i)
    {
        const MeshGeometry staging(posed, nullptr, true);
        Check(bool(staging.Vertices()), "Could not allocate posed vertex and index buffers");
    }
    const auto uploadTime = std::chrono::duration<double, std::micro>(clock() - uploadStart).count() / uploadTrials;
    std::cout << "Skeletal native staging: " << uploadTime << " us per dynamic buffer pair, "
              << posed.Vertices.size() * MeshGeometry::VertexStride + posed.Indices.size() * sizeof(uint32_t)
              << " bytes per pass\n";
    const auto encode = [](float channel) {
        const auto c = std::clamp(channel, 0.f, 1.f);
        const auto srgb = c <= .0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.f / 2.4f) - .055f;
        return char(std::lround(srgb * 255.f));
    };
    std::vector<char> rgb(size_t(spec.Width) * spec.Height * 3);
    constexpr unsigned fps = 24;
    bool ran = false, walked = false;
    std::vector<double> frameLatency;
    for (unsigned frame = 0; frame < 6 * fps; ++frame)
    {
        const float speed = frame < fps || frame >= 5 * fps ? 0 : frame < 3 * fps ? 1.3f : 3.5f;
        script->SetFieldValue<float>("SpeedOverride", speed);
        const auto frameStart = clock();
        target->Bind();
        target->Clear(scene.Presentation().Background);
        target->ClearAttachment(1, -1);
        session.Update(Timestep(frame ? 1.f / fps : 0.f));
        target->Unbind();
        Ref<const FramebufferReadback> image;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!image || !image->Completed)
        {
            target->Poll();
            if (!image) image = target->Submit();
            Check(std::chrono::steady_clock::now() < deadline, "Locomotion recording readback timed out");
            std::this_thread::yield();
        }
        Check(image->Error.empty() && image->Color.size() * 3 == rgb.size(), "Locomotion recording lost color data");
        if (frame >= fps)
            frameLatency.push_back(std::chrono::duration<double, std::milli>(clock() - frameStart).count());
        const int id = static_cast<int>(static_cast<uint32_t>(actor));
        Check(std::count(image->Entity.begin(), image->Entity.end(), id) > 100,
              "Managed actor did not appear in the rendered capture");
        for (size_t y = 0; y < spec.Height; ++y)
            for (size_t x = 0; x < spec.Width; ++x)
            {
                const auto &pixel = image->Color[(spec.Height - y - 1) * spec.Width + x];
                for (int c = 0; c < 3; ++c) rgb[(y * spec.Width + x) * 3 + c] = encode(pixel[c]);
            }
        std::ofstream file(output / ("frame-" + std::to_string(1000 + frame) + ".ppm"), std::ios::binary);
        file << "P6\n" << spec.Width << ' ' << spec.Height << "\n255\n";
        file.write(rgb.data(), rgb.size());
        Check(bool(file), "Could not write the native locomotion capture");
        const auto pose = graph->Inspect();
        const auto &states = graph->Graph().Definition.States;
        times << frame << '\t' << double(frame) / fps << '\t' << pose.Speed << '\t' << states[pose.Active].Name
              << '\t' << pose.SourceTime << '\t' << (pose.Transitioning ? states[pose.Destination].Name : "")
              << '\t' << pose.Weight << '\n';
        walked |= pose.Active == 1;
        ran |= pose.Active == 2;
    }
    Check(bool(times) && walked && ran && graph->Inspect().Active == 0,
          "Native recording missed a managed locomotion state or Idle return");
    std::sort(frameLatency.begin(), frameLatency.end());
    std::cout << "Skeletal 640x360 Metal render and synchronous readback: p50=" << frameLatency[frameLatency.size() / 2]
              << " ms, p95=" << frameLatency[95 * frameLatency.size() / 100] << " ms, 2 actors\n";
    std::cout << "PASS: recorded 144 native Metal Play frames with managed state and clip-time labels\n";
}

void CheckSkeletalPlay(Entity authored, SkeletalGraphPanel &panel)
{
    auto &editor = m_Editor;
    const auto actor = authored.GetUUID();
    const auto mesh = editor.m_EditorScene->GetAssets()->Mesh(authored.GetComponent<MeshRendererComponent>().Mesh).Accepted;
    panel.Compile(*mesh);
    Check(editor.OnScenePlay(true), editor.m_ActionError);
    auto &scene = *editor.m_ActiveScene;
    const auto first = scene.GetEntityByUUID(actor);
    auto *live = scene.AnimationGraph(first, mesh->Geometry);
    Check(live && live->Inspect().Active == 0 && live->Inspect().SourceTime == 0, "Play lost the graph entry");
    auto script = ScriptEngine::GetEntityScriptInstance(actor);
    Check(bool(script), "Play did not load the locomotion script");
    script->SetFieldValue<float>("SpeedOverride", 1.3f);
    panel.m_Preview->Reset();
    panel.m_Preview->SetFloat("Speed", 1.3f);
    FramebufferSpecification spec;
    spec.Width = spec.Height = 256;
    spec.Attachments = {FramebufferTextureFormat::RGBA16F, FramebufferTextureFormat::RED_INTEGER,
                        FramebufferTextureFormat::Depth};
    auto target = Framebuffer::CreateEditor(spec);
    editor.m_RuntimeSession.ResizeFramebuffer(spec.Width, spec.Height);
    editor.m_RuntimeSession.SetRenderTarget(target);
    for (const float dt : {1.f / 60, .125f})
    {
        target->Bind();
        target->ClearEditor(scene.Presentation().Background);
        target->ClearAttachment(1, -1);
        editor.m_RuntimeSession.Update(Timestep(dt));
        target->Unbind();
        CompleteEditorTarget(target);
        panel.m_Preview->Advance(dt);
    }
    const auto actual = live->Inspect(), expected = panel.m_Preview->Inspect();
    Check(actual.Managed && actual.Transitioning && actual.Active == expected.Active &&
        actual.Weight == expected.Weight && actual.SourceTime == expected.SourceTime &&
        actual.DestinationTime == expected.DestinationTime, "Fixed-time graph Preview and managed Play diverged");
    const auto &livePose = live->Sample();
    const auto &previewPose = panel.m_Preview->Sample();
    Check(livePose == previewPose, "Preview and Play produced different model matrices");
    for (auto handle : scene.GetAllEntitiesWith<MeshRendererComponent>())
    {
        Entity entity(handle, &scene);
        if (entity == first) continue;
        auto *control = scene.AnimationGraph(entity, mesh->Geometry);
        Check(control && control != live && control->Inspect().Speed == 0 && !control->Inspect().Transitioning,
              "A second actor inherited the first actor's managed transition");
    }
    Check(editor.ReloadScripts(), "Could not reload the locomotion assembly in Play");
    Check(ScriptEngine::GetEntityScriptInstance(actor)->GetFieldValue<float>("SpeedOverride") == 1.3f,
          "Script reload dropped the live speed feed");
    const auto root = scene.GetAssets()->Root();
    const auto graphPath = root / panel.Reference();
    const auto graphText = Read(graphPath);
    auto broken = ReadSkeletalGraph(graphPath);
    broken.States[2].Clip = std::string(64, '0');
    const auto write = [&](std::string_view data) {
        FileSystem::WriteFileAtomically(graphPath, [&](auto &out) { out << data; });
        scene.GetAssets()->Refresh();
    };
    write(WriteSkeletalGraph(broken));
    const bool kept = scene.AnimationGraph(first, mesh->Geometry) == live &&
        scene.AnimationGraphError(actor).find("Clip Player Run") != std::string::npos;
    write(graphText);
    Check(kept, "Incompatible graph reload replaced the working generation or omitted its failing node");
    editor.OnSceneStop();
    Check(editor.OnScenePlay(true), "Could not restart managed locomotion");
    auto &restarted = *editor.m_ActiveScene;
    const auto reset = restarted.AnimationGraph(restarted.GetEntityByUUID(actor), mesh->Geometry)->Inspect();
    Check(reset.Speed == 0 && reset.SourceTime == 0 && reset.Active == 0 && !reset.Transitioning,
          "New Play inherited the previous character's animation state");
    if (const auto output = FileSystem::GetEnvironmentPath("HAZEL_TEST_SKELETAL_RECORD"); !output.empty())
        RecordSkeletalPlay(output, actor);
    editor.OnSceneStop();
    GraphGraphicsValid("skeletal preview and managed Play");
    std::cout << "PASS: matching Preview and C# Play matrices, separate actor state, script reload, bad graph retention and Play reset\n";
}

// Exercise both native canvases without touching a host project or desktop input.
static void EditorBlendChecks()
{
    struct IsolatedUI
    {
        ImGuiContext* Host = ImGui::GetCurrentContext();
        ImGuiContext* Test = ImGui::CreateContext();
        ~IsolatedUI() { ImGui::DestroyContext(Test); ImGui::SetCurrentContext(Host); }
    } ui;
    ImGui::SetCurrentContext(ui.Test);
    auto& io = ImGui::GetIO();
    io.IniFilename = io.LogFilename = nullptr;
    io.ConfigInputTrickleEventQueue = false;
    io.DisplaySize = {1160,800};
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    PropertyUI::ApplyEditorStyle();

    SkeletalGraphPanel panel;
    auto& graph = panel.m_Draft;
    graph.ID = "blend-check";
    graph.Parameters = {{"Speed",GraphParameterType::Float}, {"Side",GraphParameterType::Float}};
    graph.States.resize(2);
    graph.States[0].ID = panel.m_SelectedState = "movement";
    graph.States[1].ID = "running";
    graph.States[0].Blend = GraphBlend1D{"Speed",1.35,{{3.5,"running"}}};
    panel.m_Reference = "BlendCheck.hskgraph";
    panel.m_EditingBlend = true;
    panel.m_Baseline = panel.Snapshot();
    auto frame = [&](glm::vec2 mouse,bool pressed) {
        io.AddMousePosEvent(mouse.x,mouse.y);
        io.AddMouseButtonEvent(0,pressed);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({12,12});
        ImGui::SetNextWindowSize({1040,740});
        ImGui::Begin("Sample drag");
        if (panel.DrawBlendSpace(graph.States[0],nullptr,true,nullptr,nullptr))
        {
            panel.m_EditPending = panel.m_Dirty = true;
            panel.FinishEdit();
        }
        ImGui::End();
        ImGui::EndFrame();
    };
    frame({},false);
    Check(panel.m_AxisLow==0 && panel.m_AxisHigh==4 && panel.m_BlendScale>150,
          "Expected a calibrated full-width speed axis");
    const auto target=panel.m_BlendCenter+glm::vec2(3.5f*panel.m_BlendScale,0);
    const auto moved=target-glm::vec2(40,0);
    auto position=[&] { return graph.States[0].Blend->Points.front().Position; };
    frame(target,false);
    frame(target,true);
    frame(moved,true);
    Check(position()<3.5 && panel.m_Undo.empty(),"Sample did not move locally during the drag");
    panel.CancelGesture();
    frame(moved,false);
    panel.m_WaitForRelease=false;
    Check(position()==3.5 && panel.m_Undo.empty() && !panel.Dirty(),"Cancelled sample changed history");
    frame(target,false);
    frame(target,true);
    frame(moved,true);
    frame(moved,false);
    const double edited=position();
    Check(edited<3.5 && edited>1.35 && panel.m_Undo.size()==1 && panel.UndoRedo(false) &&
          position()==3.5 && panel.UndoRedo(true) && position()==edited &&
          graph.States[0].Blend->Points.front().ClipState=="running","1D one-drag history or clip identity failed");
    auto& blend=*graph.States[0].Blend;
    Check(!BlendAuthoring::Move(blend,1,blend.Position) && !BlendAuthoring::Move(blend,0,edited+1) &&
          !BlendAuthoring::Move(blend,1,std::numeric_limits<double>::infinity()) && position()==edited &&
          blend.Position==1.35,"A numeric edit crossed a neighbour or displaced the primary clip");

    graph.States[0].Blend.reset();
    graph.States[0].Directional=GraphBlend2D{"Side","Speed",{
        {"outer","running",{.5f,.5f}}, {"left","running",{-.5f,.5f}},
        {"back","running",{-.5f,-.5f}}, {"right","running",{.5f,-.5f}}}};
    panel.m_Baseline=panel.Snapshot();
    frame({},false);
    const auto outer=panel.m_BlendCenter+glm::vec2(.5f,-.5f)*panel.m_BlendScale;
    frame(outer,false);
    frame(outer,true);
    frame(outer+glm::vec2(20,20),true);
    frame(outer+glm::vec2(20,20),false);
    const auto& fan=*graph.States[0].Directional;
    Check(fan.Points[0].ID=="outer" && fan.Points[0].Position.x>.5f && fan.Points[0].Position.y<.5f &&
          fan.ParameterX=="Side" && fan.ParameterY=="Speed" && panel.m_Undo.size()==2 &&
          panel.UndoRedo(false) && graph.States[0].Directional->Points.front().Position==glm::vec2(.5f,.5f),
          "Independent 2D axes, identity or one-drag history failed");
    std::cout<<"PASS: calibrated blend axis, cancel, ordered samples, 2D drag and one-step history\n";
}

void BlendSpaceWorkflow()
{
    auto& run = m_SkeletalJourney;
    auto& editor = m_Editor;
    auto& panel = editor.m_Authoring->m_SkeletalGraph;
    Check(std::chrono::steady_clock::now() < run.Deadline, "Blend-space test timed out at "+std::to_string(run.Stage));
    if (run.Stage == 0)
    {
        Check(editor.OpenProject(m_Directory/"CharacterCourse.hproj"), "Private blend fixture failed to open");
        const auto scene = editor.m_EditorScene;
        Check(editor.m_SceneHierarchyPanel.SetSelectedEntity(scene->GetEntityByUUID(123)), "Cannot select course rig");
        editor.m_Authoring->SelectAsset(scene->GetAssets()->Root()/"Directional.hskgraph");
        ++run.Stage;
        return;
    }
    auto* window = ImGui::FindWindowByName("Animation Graph");
    if (!window || !window->Active) return;
    const auto scene = editor.m_EditorScene;
    auto rig = scene->GetEntityByUUID(123);
    const auto mesh = scene->GetAssets()->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted;
    const auto table = window->GetID("GraphWorkspace");
#ifdef HZ_PLATFORM_MACOS
    if (run.Stage == 17)
    {
        const unsigned frame = run.Gesture++;
        if (frame == 0)
        {
            editor.OnSceneStop();
            editor.m_SceneHierarchyPanel.SetSelectedEntity(rig);
            panel.Compile(*mesh);
            panel.m_SelectedState = panel.m_Draft.States[1].ID;
            panel.m_ShowAttachments = panel.m_ShowSkeleton = panel.m_ShowReachOverlay = true;
            panel.m_Preview->SetBool("Moving",true);
            panel.m_Preview->SetFloat("Forward",.7f);
            panel.m_Playing = true;
        }
        const auto profile = FileSystem::GetEnvironmentPath("HAZEL_GRAPH_PREVIEW_PROFILE");
        if (!profile.empty() && frame == 8) Instrumentor::Get().BeginSession("Moving rig preview",profile.string());
        if (!profile.empty() && frame == 88)
        {
            Instrumentor::Get().EndSession();
            m_Done = true;
            Application::Get().GetWindow().RequestClose();
            return;
        }
        if (frame == 90) panel.m_SelectedEdge = panel.m_Draft.Transitions.front().ID;
        if (frame == 165)
        {
            panel.m_SelectedEdge.clear();
            panel.m_SelectedState = panel.m_Draft.States[1].ID;
            panel.m_EditingBlend = true;
            window->StateStorage.SetInt(ImHashStr("Timeline",0,table),1);
        }
        if (frame >= 185 && frame <= 265)
        {
            panel.m_Preview->SetFloat("Side",float(frame-185)/100.f);
            panel.SeekPreview(int(frame-180));
        }
        if (frame == 275)
        {
            const auto pos = panel.m_Draft.States[1].Directional->Points.front().Position;
            run.Pointer = panel.m_BlendCenter + glm::vec2(pos.x,-pos.y)*panel.m_BlendScale;
            QueueWorkflowPointer(window,run.Pointer);
        }
        if (frame == 277) QueueWorkflowPointer(window,run.Pointer,1);
        if (frame >= 280 && frame <= 300)
            QueueWorkflowPointer(window,run.Pointer+glm::vec2(float(frame-280),float(frame-280)*.5f),1);
        if (frame == 301) QueueWorkflowPointer(window,run.Pointer+glm::vec2(20,10),0);
        if (frame == 340) Check(panel.UndoRedo(false),"Walkthrough sample drag had no undo");
        if (frame == 385) Check(panel.UndoRedo(true),"Walkthrough sample drag had no redo");
        if (frame == 430)
        {
            panel.Save(mesh);
            panel.Close();
            panel.Open(scene->GetAssets(),"Directional.hskgraph");
            panel.Compile(*mesh);
            panel.m_Grounded = false;
        }
        if (frame == 525)
        {
            panel.m_Grounded = true;
            Check(editor.OnScenePlay(true),editor.m_ActionError);
            editor.m_SceneHierarchyPanel.SetSelectedEntity(editor.m_ActiveScene->GetEntityByUUID(123));
        }
        if (std::getenv("HAZEL_EDITOR_RECORD") && frame % 6 == 2 && frame < 614 && (m_CloseCaptures.empty() || m_CloseCaptures.back()->Completed))
            m_CloseCaptures.push_back(static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting());
        if (frame >= 620)
        {
            m_Done = true;
            Application::Get().GetWindow().RequestClose();
        }
        return;
    }
#endif
    if (run.Stage == 1)
    {
        if (!panel.m_Grounded) { ActivateWorkflowItem(window,ImHashStr("State machine",0,table)); return; }
        panel.Compile(*mesh);
        panel.m_SelectedState = panel.m_Draft.States.at(1).ID;
        panel.m_Preview->SetBool("Moving", true);
        panel.m_Preview->SetFloat("Side", .25f);
        panel.m_Preview->SetFloat("Forward", .5f);
        panel.SeekPreview(40);
        Check(panel.m_Preview->Inspect().Active == 1, "Locomotion preview did not enter blend state");
        ++run.Stage;
        return;
    }
    if (!panel.m_EditingBlend && run.Stage < 9)
    {
        ActivateWorkflowItem(window, ImHashStr("Blend space",0,table));
        return;
    }
    auto& point = panel.m_Draft.States[1].Directional->Points.front();
    switch (run.Stage)
    {
        case 2:
            run.NinthPosition = point.Position;
            run.Transition = point.ID;
            run.Pointer = panel.m_BlendCenter + glm::vec2(point.Position.x,-point.Position.y)*panel.m_BlendScale;
            QueueWorkflowPointer(window,run.Pointer);
            break;
        case 3: QueueWorkflowPointer(window,run.Pointer,1); break;
        case 4: case 5: QueueWorkflowPointer(window,run.Pointer+glm::vec2(8,12),1); break;
        case 6: QueueWorkflowPointer(window,run.Pointer+glm::vec2(8,12),0); break;
        case 7: break;
        case 8:
        {
            const auto moved = point.Position;
            const auto& points = panel.m_Preview->Graph().Definition.States[1].Directional->Points;
            Check(moved != run.NinthPosition && std::any_of(points.begin(), points.end(), [&](const auto& p) {
                      return p.ID == run.Transition && p.Position == moved;
                  }) &&
                  panel.m_Preview->Inspect().Active == 1, "Sample drag did not update the compiled preview at the current tick");
            Check(panel.UndoRedo(false), "Sample drag did not commit");
            Check(panel.m_Draft.States[1].Directional->Points.front().Position == run.NinthPosition && panel.UndoRedo(true),
                  "Undo did not restore sample coordinates in one gesture");
            panel.Save(mesh);
            panel.Open(scene->GetAssets(), "Directional.hskgraph");
            const auto& saved = panel.m_Draft.States[1].Directional->Points.front();
            Check(saved.ID == run.Transition && saved.Position == moved, "Directional sample lost identity or coordinates");
            panel.Compile(*mesh);
            panel.m_Preview->SetBool("Moving",true);
            panel.m_Preview->SetFloat("Forward",.5f);
            panel.SeekPreview(60);
            const auto first = panel.m_Preview->Sample();
            panel.SeekPreview(60);
            Check(first == panel.m_Preview->Sample() && panel.m_Preview->MarkerHits().empty(),
                  "Fixed-tick timeline replay did not reproduce the same pose without marker delivery");
            panel.m_SelectedState = panel.m_Draft.States.at(1).ID;
            panel.m_Grounded = panel.m_EditingBlend = panel.m_ShowSkeleton = panel.m_ShowAttachments = true;
            break;
        }
        case 9:
            if (std::getenv("HAZEL_ED01_CAPTURE_GRAPH")) panel.m_EditingBlend = false;
            break;
        case 10:
            Check(std::any_of(panel.m_RenderedAttachments.begin(), panel.m_RenderedAttachments.end(),
                              [](const SubmittedMesh& prop) { return prop.Identity == 9902; }),
                  "Hand baton was absent from the isolated preview");
            break;
        case 12:
#ifdef HZ_PLATFORM_MACOS
            if (MetalEditorTest() && std::getenv("HAZEL_EDITOR_CAPTURE"))
                m_NativeCapture = static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting();
#endif
            break;
        case 15:
            panel.m_EditingBlend = false;
            panel.m_SelectedState = panel.m_Draft.States.front().ID;
            panel.m_SelectedEdge.clear();
            break;
        case 16:
            if (panel.m_Draft.States.size() < 25)
            {
                ActivateWorkflowItem(window, ImHashStr("Add clip state",0,table));
                return;
            }
            if (run.Scan < 2)
            {
                auto& linear = panel.m_Draft.States.back();
                auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
                const bool axis = !linear.Blend;
                if (!axis && !linear.Blend->Points.empty()) { run.Scan = 2; return; }
                if (popups.empty()) ActivateWorkflowItem(window,ImHashStr(axis ? "Blend input" : "Add sample",0,table));
                else if (auto* popup = popups.back().Window; popup && !popup->Hidden)
                {
                    const char* item = axis ? "Forward" : "forward";
                    ActivateWorkflowItem(popup,popup->GetID(item));
                }
                return;
            }
            if (run.Scan == 2)
            {
                panel.m_SelectedState = panel.m_Draft.States.back().ID;
                if (panel.m_Draft.Entry != panel.StateIndex()) { ActivateWorkflowItem(window,ImHashStr("Set Entry",0,table)); return; }
                panel.Compile(*mesh);
                panel.m_Preview->SetFloat("Forward",.4f);
                panel.SeekPreview(15);
                const auto value = panel.m_Preview->InspectLinear(panel.StateIndex());
                Check(std::abs(value.UpperWeight-.4f)<1.e-5f, "Native 1D sample did not resolve to the evaluated weight");
                panel.m_EditingBlend = true;
                ++run.Scan;
                return;
            }
            if (run.Scan < 11)
            {
                auto& sample = panel.m_Draft.States.back().Blend->Points.front();
                if (run.Scan == 3) run.Pointer = panel.m_BlendCenter+glm::vec2(float(sample.Position)*panel.m_BlendScale,0);
                if (run.Scan == 3) QueueWorkflowPointer(window,run.Pointer);
                if (run.Scan == 4) QueueWorkflowPointer(window,run.Pointer,1);
                if (run.Scan == 5 || run.Scan == 6) QueueWorkflowPointer(window,run.Pointer-glm::vec2(18,0),1);
                if (run.Scan == 7) QueueWorkflowPointer(window,run.Pointer-glm::vec2(18,0),0);
                if (run.Scan == 10)
                {
                    Check(sample.Position < 1 && panel.UndoRedo(false) &&
                          panel.m_Draft.States.back().Blend->Points.front().Position == 1 && panel.UndoRedo(true),
                          "1D sample drag or one-step history failed");
                    panel.m_SelectedState = panel.m_Draft.States.front().ID;
                    panel.m_EditingBlend = false;
                }
                ++run.Scan;
                return;
            }
            if (panel.m_Draft.Entry != 0) { ActivateWorkflowItem(window, ImHashStr("Set Entry",0,table)); return; }
            panel.Save(mesh);
            panel.Close();
            panel.Open(scene->GetAssets(),"Directional.hskgraph");
            Check(panel.m_Draft.States.back().Blend && panel.m_Draft.States.back().Blend->Points.size() == 1,
                  "1D state lost its authored sample across reopen");
            Check(panel.m_Draft.States.size() == 25 && panel.m_Draft.Reach &&
                  panel.m_Draft.States[1].Directional, "Expanded course lost its blend or IK configuration");
            Check(editor.OnScenePlay(true), editor.m_ActionError);
            {
                const auto active = editor.m_ActiveScene;
                auto first = active->AnimationGraph(active->GetEntityByUUID(123), mesh->Geometry);
                auto second = active->AnimationGraph(active->GetEntityByUUID(124), mesh->Geometry);
                Check(first && second && first != second && first->Graph().Definition.States.size() == 25,
                      "Expanded course did not bind independent graph instances");
                panel.Compile(*mesh);
                FramebufferSpecification spec;
                spec.Width = spec.Height = 128;
                spec.Attachments = {FramebufferTextureFormat::RGBA16F, FramebufferTextureFormat::RED_INTEGER,
                                    FramebufferTextureFormat::Depth};
                auto target = EditorTestTarget(spec);
                auto& session = editor.m_RuntimeSession;
                session.ResizeFramebuffer(spec.Width,spec.Height);
                session.SetRenderTarget(target);
                session.SetInput({},false);
                unsigned directionalTicks = 0;
                for (unsigned tick = 0; tick < 36; ++tick)
                {
                    const float side = tick < 18 ? .25f : -.5f;
                    for (auto* playback : {first,panel.m_Preview.get()})
                    {
                        playback->SetBool("Moving",true);
                        playback->SetFloat("Side",side);
                        playback->SetFloat("Forward",.7f);
                    }
                    const auto before = active->GetPhysics3D()->Clock().Ticks;
                    target->Bind();
                    target->ClearEditor(active->Presentation().Background);
                    target->ClearAttachment(1,-1);
                    session.Update(Timestep(float(PhysicsClock3D::Interval)));
                    target->Unbind();
                    CompleteEditorTarget(target);
                    for (auto i = before; i < active->GetPhysics3D()->Clock().Ticks; ++i)
                        panel.m_Preview->Advance(PhysicsClock3D::Interval,panel.m_Preview->ExtractsRootMotion(),false);
                    const auto live = first->InspectDirectional(1), preview = panel.m_Preview->InspectDirectional(1);
                    Check(bool(live) == bool(preview) && first->Sample() == panel.m_Preview->Sample(),
                          "Live 25-state graph and preview poses diverged at tick "+std::to_string(tick));
                    if (live)
                    {
                        ++directionalTicks;
                        Check(live->Phase == preview->Phase && live->SampleA == preview->SampleA &&
                              live->SampleB == preview->SampleB && live->WeightA == preview->WeightA &&
                              live->WeightB == preview->WeightB, "Live weights or phase diverged at tick "+std::to_string(tick));
                    }
                }
                Check(directionalTicks && second->Inspect().Active == 0 && panel.m_Preview->MarkerHits().empty(),
                      "Directional parity did not exercise independent actor and preview inputs");
                std::cout << "PASS: 25-state preview and scene Play poses, blend weights and phase at " << directionalTicks
                          << " directional ticks\n";
            }
            std::cout << "PASS: native blend-space sample drag, one-step undo, redo, save/reopen and deterministic timeline\n";
#ifdef HZ_PLATFORM_MACOS
            if (MetalEditorTest() && (std::getenv("HAZEL_EDITOR_RECORD") || std::getenv("HAZEL_GRAPH_PREVIEW_PROFILE")))
            { run.Gesture = 0; break; }
#endif
            m_Done = true;
            Application::Get().GetWindow().RequestClose();
            break;
    }
    ++run.Stage;
}

void SkeletalGraphWorkflow()
{
    auto &run = m_SkeletalJourney;
    auto &editor = m_Editor;
    auto &authoring = *editor.m_Authoring;
    auto &panel = authoring.m_SkeletalGraph;
    const bool relaunch = std::getenv("HAZEL_TEST_SKELETAL_RELAUNCH");
    Check(std::chrono::steady_clock::now() < run.Deadline, "Skeletal graph authoring timed out at " + std::to_string(run.Stage));
    if (run.Stage == 0)
    {
        if (!relaunch)
            Check(editor.OpenProject(m_Directory / "Locomotion.hproj"), "Cannot open the disposable locomotion project");
        Check(bool(editor.m_EditorScene), "Relaunch did not restore the locomotion scene");
        ++run.Stage;
        return;
    }
    const auto scene = editor.m_EditorScene;
    const auto &meshes = scene->GetAllEntitiesWith<MeshRendererComponent>();
    Check(meshes.size() == 2, "Expected two bound mannequin meshes");
    Entity actor{*meshes.begin(), scene.get()};
    if (run.Stage == 1)
    {
        Check(editor.m_SceneHierarchyPanel.SetSelectedEntity(actor), "Cannot select the mannequin mesh");
        if (!relaunch) authoring.SelectAsset(scene->GetAssets()->Root() / "Locomotion.hskgraph");
        ++run.Stage;
        return;
    }
    if (std::getenv("HAZEL_TEST_GRAPH_CANVAS"))
    {
        auto* window = ImGui::FindWindowByName("Animation Graph");
        if (!window || (!window->Active && run.Stage != 16)) return;
        const auto mesh = scene->GetAssets()->Mesh(actor.GetComponent<MeshRendererComponent>().Mesh).Accepted;
        auto activate = [&](const char* label) {
            return ActivateWorkflowItem(window, ImHashStr(label, 0, window->GetID("GraphWorkspace")));
        };
        switch (run.Stage)
        {
            case 2:
            {
                panel.Create(scene->GetAssets(), "Starter.hskgraph", *mesh);
                Check(panel.m_Draft.States.size() == 3 && panel.m_Draft.LocomotionRoles.empty(),"Editable template failed");
                const auto local = Resources::Get().UserData/"skeletal-graph-layouts"/
                    AssetHash(scene->GetAssets()->Root().generic_u8string()+"\nStarter.hskgraph");
                std::filesystem::create_directories(local.parent_path());
                FileSystem::WriteFileAtomically(local,[](auto& out){out << "1\n0.25 0.5\n0.5 0.5\n0.75 0.5\n";});
                panel.Open(scene->GetAssets(),"Starter.hskgraph");
                Check(panel.m_StatePositions.at(panel.m_Draft.States.front().ID) == glm::vec2(200,275),
                      "Legacy position did not migrate to its stable state ID");
                const auto shared = panel.LayoutPath();
                std::filesystem::create_directories(shared.parent_path());
                FileSystem::WriteFileAtomically(shared,[](auto& out){out << "99\n";});
                const auto before = panel.Identity();
                bool rejected = false;
                try { panel.Open(scene->GetAssets(),"Starter.hskgraph"); }
                catch (const std::exception&) { rejected = true; }
                Check(rejected && panel.Identity() == before && Read(shared) == "99\n",
                      "Future layout replaced the open document or lost its bytes");
                std::filesystem::copy_file(scene->GetAssets()->Root()/"Locomotion.hskgraph",scene->GetAssets()->Root()/"Canvas.hskgraph");
                panel.Open(scene->GetAssets(),"Canvas.hskgraph");
                Check(!panel.m_Draft.LocomotionRoles.empty(),"Missing legacy controller role bindings");
                run.Stage = 91;
                break;
            }
            case 91:
                if (auto& popups = ImGui::GetCurrentContext()->OpenPopupStack; popups.empty())
                    activate("Edit as authored states");
                else if (auto* popup = popups.back().Window; popup && !popup->Hidden)
                {
                    if (ActivateWorkflowItem(popup,popup->GetID("Use authored transitions"))) run.Stage = 92;
                }
                break;
            case 92:
                if (!panel.m_Draft.LocomotionRoles.empty()) return;
                Check(panel.UndoRedo(false) && !panel.m_Draft.LocomotionRoles.empty() && panel.UndoRedo(true),
                      "Controller role conversion lost undo");
                run.Stage = 3;
                break;
            case 3:
                if (!panel.m_Grounded) activate("State machine");
                else ++run.Stage;
                break;
            case 4:
                if (panel.m_Draft.States.size() < 9) activate("Add clip state");
                else { run.Ninth = panel.m_Draft.States.back().ID; ++run.Stage; }
                break;
            case 5:
                if (panel.EdgeIndex() < 0) activate("Add Transition");
                else
                {
                    run.Transition = panel.m_Draft.Transitions.at(panel.EdgeIndex()).ID;
                    Check(panel.UndoRedo(false) && panel.UndoRedo(false) && panel.m_Draft.States.size() == 8,
                          "Undo did not retire connection and ninth state");
                    Check(panel.UndoRedo(true) && panel.UndoRedo(true) && panel.m_Draft.States.back().ID == run.Ninth &&
                          panel.m_Draft.Transitions.back().ID == run.Transition, "Redo changed stable identities");
                    run.Stage = 50;
                }
                break;
            case 50:
                if (!panel.m_Draft.Transitions.back().ExitTime) activate("Minimum exit phase");
                else
                {
                    if (activate("Fade (s)"))
                    {
                        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
                        ++run.Stage;
                    }
                }
                break;
            case 51:
                ImGui::GetIO().AddInputCharactersUTF8("0.375");
                ++run.Stage;
                break;
            case 52:
                ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter,true);
                ++run.Stage;
                break;
            case 53:
                ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter,false);
                Check(panel.m_Draft.Transitions.back().Fade == .375, "Transition timing widget lost edit");
                if (ActivateWorkflowItem(window,ImHashStr("Value",0,ImHashData(&run.Scan,sizeof(int),window->GetID("GraphWorkspace")))))
                    ++run.Stage;
                break;
            case 54:
                ImGui::GetIO().AddInputCharactersUTF8("0.75");
                ++run.Stage;
                break;
            case 55:
                ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter,true);
                ++run.Stage;
                break;
            case 56:
                ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter,false);
                Check(panel.m_Draft.Transitions.back().Conditions.front().Value == .75, "Transition condition widget lost edit");
                panel.m_SelectedEdge.clear();
                panel.m_SelectedState = panel.m_Draft.States.at(8).ID;
                run.Stage = 6;
                break;
            case 6:
                if (panel.m_Draft.States.size() == 9) activate("Delete state");
                else
                {
                    Check(panel.m_Draft.Transitions.size() == 4 && panel.UndoRedo(false), "State deletion left a transition");
                    ++run.Stage;
                }
                break;
            case 7:
                if (panel.m_Draft.States[8].Clip != mesh->Geometry.Clips[1].ID)
                {
                    const auto& clip = mesh->Geometry.Clips[1];
                    auto scope = ImHashStr(clip.ID.c_str(), 0, window->GetID("GraphWorkspace"));
                    ActivateWorkflowItem(window, ImHashStr(clip.Animation->Info().Name.c_str(), 0, scope));
                    break;
                }
                if (run.Gesture < 9)
                {
                    namespace ed = ax::NodeEditor;
                    ed::SetCurrentEditor(panel.m_Canvas.get());
                    const ed::NodeId node(panel.CanvasID('n', run.Ninth));
                    if (run.Gesture == 0)
                    {
                        run.NinthPosition = panel.m_StatePositions.at(run.Ninth);
                        ed::SelectNode(node);
                        ed::NavigateToSelection(false, 0);
                    }
                    if (run.Gesture == 3)
                    {
                        auto pos = ed::GetNodePosition(node);
                        auto screen = ed::CanvasToScreen({pos.x+48, pos.y+20});
                        run.Pointer = {screen.x,screen.y};
                        QueueWorkflowPointer(window, run.Pointer);
                    }
                    if (run.Gesture == 4) QueueWorkflowPointer(window, run.Pointer, 1);
                    if (run.Gesture == 5 || run.Gesture == 6) QueueWorkflowPointer(window, run.Pointer + glm::vec2(44,18), 1);
                    if (run.Gesture == 7) QueueWorkflowPointer(window, run.Pointer + glm::vec2(44,18), 0);
                    ed::SetCurrentEditor(nullptr);
                    ++run.Gesture;
                    break;
                }
                Check(run.NinthPosition != panel.m_StatePositions.at(run.Ninth), "Dragging ninth node did not move it");
                if (panel.m_Draft.Entry != 8) activate("Set Entry");
                else
                {
                    panel.Save(mesh);
                    auto accepted = panel.m_Preview;
                    const auto clip = panel.m_Draft.States.back().Clip;
                    panel.m_Draft.States.back().Clip.clear();
                    try { panel.Save(mesh); } catch (const std::exception&) {}
                    Check(panel.m_Preview == accepted && panel.m_Draft.States.back().Clip.empty(),
                          "Invalid compile replaced accepted preview or discarded the draft");
                    panel.m_Draft.States.back().Clip = clip;
                    run.NinthPosition = panel.m_StatePositions.at(run.Ninth);
                    panel.Close();
                    panel.Open(scene->GetAssets(), "Canvas.hskgraph");
                    panel.Compile(*mesh);
                    Check(panel.m_Draft.States.at(8).ID == run.Ninth && panel.m_Draft.Transitions.back().ID == run.Transition &&
                          panel.m_StatePositions.at(run.Ninth) == run.NinthPosition && panel.m_Preview->Inspect().Active == 8,
                          "Reopened ninth state lost identity, position or evaluator behavior");
                    panel.m_Preview->SetFloat("Speed", 2);
                    for (int tick = 0; tick < 600 && !panel.m_Preview->Inspect().Transitioning; ++tick)
                        panel.m_Preview->Advance(1.0 / 60);
                    Check(panel.m_Preview->Inspect().Transitioning, "Ninth state did not execute its transition");
                    std::cout << "PASS: ninth-state canvas creation, connection, deletion, history, invalid draft and reopen\n";
                    run.Stage = 70;
                }
                break;
            case 70:
                if (!panel.m_Grounded) activate("State machine");
                else
                {
                    panel.m_SelectedState = panel.m_Draft.States[0].ID;
                    panel.m_SelectedEdge.clear();
                    run.Stage = 71;
                }
                break;
            case 71:
                if (panel.m_Draft.Transitions.size() == 5)
                {
                    // Set up a second parallel path for the pointer scan.
                    panel.BeginTransition(0,1);
                    panel.m_RuleAlways = true;
                    Check(panel.CommitRule(),"Cannot add the parallel lane");
                    panel.m_EditPending = panel.m_Dirty = true;
                    panel.FinishEdit();
                }
                else
                {
                    run.HitEdges = {panel.m_Draft.Transitions[0].ID, panel.m_Draft.Transitions[1].ID,
                                    panel.m_Draft.Transitions.back().ID};
                    namespace ed = ax::NodeEditor;
                    ed::SetCurrentEditor(panel.m_Canvas.get());
                    ed::SelectNode(panel.CanvasID('n',panel.m_Draft.States[0].ID));
                    ed::SelectNode(panel.CanvasID('n',panel.m_Draft.States[1].ID),true);
                    ed::NavigateToSelection(false,0);
                    ed::SetCurrentEditor(nullptr);
                    run.Stage = 72;
                }
                break;
            case 72:
            {
                namespace ed = ax::NodeEditor;
                ed::SetCurrentEditor(panel.m_Canvas.get());
                const auto& edges = panel.m_Draft.Transitions;
                const auto target = std::find_if(edges.begin(),edges.end(),[&](const auto& edge){
                    return edge.ID==run.HitEdges[run.Link];
                });
                Check(target!=edges.end(),"Requested transition disappeared");
                const auto index = int(target-edges.begin());
                const auto& points = panel.m_StateMap.Paths.at(index).Points;
                Check(points.size()>=2,"Requested transition has no visible path");
                const auto segment = (run.Scan/6)%(points.size()-1);
                const auto a = points[segment], b = points[segment+1];
                const float fraction = .25f + .25f*float((run.Scan/2)%3);
                const auto at = ed::CanvasToScreen({a.x+(b.x-a.x)*fraction,a.y+(b.y-a.y)*fraction});
                ed::SetCurrentEditor(nullptr);
                if (run.Scan && panel.m_HoveredTransition==index)
                {
                    QueueWorkflowPointer(window,run.Pointer,1);
                    ++run.Stage;
                }
                else
                {
                    Check(run.Scan < 54,"No hittable lane for "+run.HitEdges[run.Link]);
                    run.Pointer = {at.x,at.y};
                    QueueWorkflowPointer(window,run.Pointer);
                    ++run.Scan;
                }
                break;
            }
            case 73: QueueWorkflowPointer(window,run.Pointer,0); ++run.Stage; break;
            case 74: ++run.Stage; break;
            case 75:
                Check(panel.m_SelectedEdge == run.HitEdges[run.Link],"Link hit selected a different inspector");
                run.Scan = 0;
                if (++run.Link < 3) run.Stage = 72;
                else { run.Stage = 76; run.Gesture = 0; }
                break;
            case 76:
            {
                namespace ed = ax::NodeEditor;
                ed::SetCurrentEditor(panel.m_Canvas.get());
                const auto& a = panel.m_Draft.States[0].ID;
                const auto& b = panel.m_Draft.States[1].ID;
                if (run.Gesture == 0)
                {
                    run.GroupStart[0] = panel.m_StatePositions.at(a);
                    run.GroupStart[1] = panel.m_StatePositions.at(b);
                    ed::SelectNode(panel.CanvasID('n',a));
                    ed::SelectNode(panel.CanvasID('n',b),true);
                }
                auto at = ed::CanvasToScreen({run.GroupStart[0].x+45,run.GroupStart[0].y+14});
                ed::SetCurrentEditor(nullptr);
                if (run.Gesture == 2) QueueWorkflowPointer(window,{at.x,at.y});
                if (run.Gesture == 3) QueueWorkflowPointer(window,{at.x,at.y},1);
                if (run.Gesture == 4)
                {
                    run.DragFrame = ImGui::GetFrameCount();
                    run.DragStart = std::chrono::steady_clock::now();
                }
                if (run.DragFrame && panel.m_StatePositions.at(a) != run.GroupStart[0])
                {
                    std::cout << "Pointer motion to first group position update: " << ImGui::GetFrameCount()-run.DragFrame
                              << " frames, " << std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-run.DragStart).count() << " ms\n";
                    run.DragFrame = 0;
                }
                if (run.Gesture == 4 || run.Gesture == 5) QueueWorkflowPointer(window,{at.x+25,at.y+20},1);
                if (run.Gesture == 6) QueueWorkflowPointer(window,{at.x+25,at.y+20},0);
                if (run.Gesture++ > 7)
                {
                    const auto delta = panel.m_StatePositions.at(a)-run.GroupStart[0];
                    Check(delta != glm::vec2(0) && delta == panel.m_StatePositions.at(b)-run.GroupStart[1],
                          "Group drag did not move both selected states together");
                    Check(panel.UndoRedo(false) && panel.m_StatePositions.at(a)==run.GroupStart[0] &&
                          panel.m_StatePositions.at(b)==run.GroupStart[1] && panel.UndoRedo(true),
                          "Group move was not a single history transaction");
                    std::cout << "PASS: pointer hits for forward, reverse and parallel edges, group drag and history\n";
                    run.Stage = 77;
                }
                break;
            }
            case 77:
                if (panel.m_Grounded) activate("Parameters and rig");
                else if (activate("Parameter ID")) ++run.Stage;
                break;
            case 78:
                ImGui::GetIO().AddInputCharactersUTF8("UseAlternate");
                ++run.Stage;
                break;
            case 79:
                if (panel.m_ParameterID == "UseAlternate" && activate("Add parameter")) ++run.Stage;
                break;
            case 80:
            {
                const auto scope = ImHashStr("UseAlternate",0,window->GetID("GraphWorkspace"));
                if (panel.m_Draft.Parameters.back().ID != "UseAlternate") return;
                if (panel.m_Draft.Parameters.back().Default == 0) ActivateWorkflowItem(window,ImHashStr("Default",0,scope));
                else run.Stage = 8;
                break;
            }
            case 8:
                if (!panel.m_Grounded) activate("State machine");
                else if (panel.m_Draft.States.size() > 9 && panel.m_Draft.Transitions.back().To != panel.m_Draft.States.size()-1)
                {
                    const auto last = unsigned(panel.m_Draft.States.size()-1);
                    panel.m_SelectedState = panel.m_Draft.States[last-1].ID;
                    panel.m_SelectedEdge.clear();
                    panel.BeginTransition(last-1,last);
                    panel.m_RuleAlways = true;
                    Check(panel.CommitRule(),"Cannot add the scale fixture lane");
                    panel.m_EditPending = panel.m_Dirty = true;
                    panel.FinishEdit();
                }
                else if (panel.m_Draft.States.size() < 25) activate("Add clip state");
                else
                {
                    using clock = std::chrono::steady_clock;
                    const auto start = clock::now();
                    panel.Save(mesh);
                    const auto saved = clock::now();
                    panel.Close();
                    panel.Open(scene->GetAssets(), "Canvas.hskgraph");
                    const auto opened = clock::now();
                    panel.Compile(*mesh);
                    const auto compiled = clock::now();
                    using ms = std::chrono::duration<double,std::milli>;
                    std::cout << "25 states: validated save " << ms(saved-start).count() << " ms, open "
                              << ms(opened-saved).count() << " ms, compile " << ms(compiled-opened).count() << " ms\n";
                    Check(panel.m_Draft.States.size() == 25 && panel.m_Draft.States[8].ID == run.Ninth,
                          "25-state graph lost authored identities on reopen");
                    actor.GetComponent<MeshRendererComponent>().SkeletalGraph = "Canvas.hskgraph";
                    Check(editor.SaveScene(), "Failed to save bound graph");
                    panel.m_Grounded = true;
                    if (auto trace = FileSystem::GetEnvironmentPath("HAZEL_GRAPH_PROFILE"); !trace.empty())
                        Instrumentor::Get().BeginSession("Canvas25",trace.string()+".25");
                    ++run.Stage;
                }
                break;
            case 9:
            case 10:
            {
                const auto now = std::chrono::steady_clock::now();
                if (run.Previous.time_since_epoch().count())
                    run.Frames.push_back(std::chrono::duration<double,std::milli>(now-run.Previous).count());
                run.Previous = now;
#ifdef HZ_PLATFORM_MACOS
                if (run.Stage == 9 && run.Frames.size() == 12 && MetalEditorTest() && std::getenv("HAZEL_EDITOR_CAPTURE"))
                    m_NativeCapture = static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting();
#endif
                if (run.Frames.size() == 10) run.Allocations = GraphImGuiAllocations;
                if (run.Frames.size() < 90) break;
                std::cout << "ImGui allocations / frame (" << panel.m_Draft.States.size() << " states): "
                          << double(GraphImGuiAllocations-run.Allocations)/80 << "\n";
                if (auto trace = FileSystem::GetEnvironmentPath("HAZEL_GRAPH_PROFILE"); !trace.empty())
                {
                    Instrumentor::Get().EndSession();
                    if (run.Stage == 9) Instrumentor::Get().BeginSession("Canvas96",trace.string()+".96");
                }
                std::sort(run.Frames.begin(), run.Frames.end());
                std::cout << panel.m_Draft.States.size() << " states: native presented-loop interval median "
                          << run.Frames[45] << " ms, p95 " << run.Frames[85] << " ms\n";
                run.Frames.clear();
                run.Previous = {};
                if (run.Stage == 9)
                {
                    while (panel.m_Draft.States.size() < 96)
                    {
                        panel.InsertState(false);
                        panel.BeginTransition(panel.StateIndex() - 1, panel.StateIndex());
                        panel.m_RuleAlways = true;
                        Check(panel.CommitRule(),"Cannot add the scale fixture lane");
                        panel.m_SelectedEdge.clear();
                    }
                    ++run.Stage;
                }
                else
                {
                    panel.Open(scene->GetAssets(), "Canvas.hskgraph");
                    Check(editor.OnScenePlay(true), editor.m_ActionError);
                    auto instance = editor.m_ActiveScene->GetEntityByUUID(actor.GetUUID());
                    auto* graph = editor.m_ActiveScene->AnimationGraph(instance, mesh->Geometry);
                    Check(graph && graph->Graph().Definition.States.size() == 25 && graph->Inspect().Active == 8,
                          "Play did not bind the authored 25-state graph");
                    std::cout << "PASS: 25-state save/reopen/Play and 96-state canvas control\n";
                    Check(editor.m_SceneHierarchyPanel.SetSelectedEntity(instance),"Cannot inspect the Play actor");
                    run.Stage = 11;
                }
                break;
            }
            case 11:
                editor.OnSceneStop();
                Check(editor.m_SceneHierarchyPanel.SetSelectedEntity(actor),"Cannot restore the edit rig");
                Check(!panel.Dirty(), "Live inspection changed the graph document");
                ++run.Stage;
                break;
            case 12:
            {
                int x,y,w,h;
                glfwGetMonitorWorkarea(glfwGetPrimaryMonitor(),&x,&y,&w,&h);
                auto* main = static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow());
                glfwSetWindowPos(main,x+4,y+32);
                glfwSetWindowSize(main,w/2-12,std::min(h-64,720));
                ImGui::SetWindowSize(window,{float(w/2-24),float(std::min(h-64,650))});
                ImGui::SetWindowPos(window,{float(x+w/2+8),float(y+32)});
                ++run.Stage;
                break;
            }
            case 13:
                if (window->Viewport->ID == ImGui::GetMainViewport()->ID || !window->Viewport->PlatformHandle) return;
                Check(window->Viewport->DpiScale > 0, "Detached graph has invalid primary display scale");
                if (ActivateWorkflowItem(window,window->GetID("Compile preview")))
                {
                    std::cout << "Detached graph DPI scale " << window->Viewport->DpiScale << "\n";
                    ++run.Stage;
                }
                break;
            case 14:
            {
                if (!panel.m_Preview || !panel.Focused()) return;
                const auto* sceneView = ImGui::FindWindowByName("Viewport");
                Check(sceneView && sceneView->DockId,"Scene dock is unavailable");
                ImGui::DockBuilderDockWindow(window->Name, sceneView->DockId);
                ++run.Stage;
                break;
            }
            case 15:
                if (!window->DockId || window->Viewport->ID != ImGui::GetMainViewport()->ID) return;
                std::cout << "PASS: detached graph focus, preview compile and primary-display redock\n";
                ImGui::SetWindowFocus("Viewport");
                run.Gesture = 0;
                ++run.Stage;
                break;
            case 16:
                if (panel.m_Visible)
                {
                    ImGui::SetWindowFocus("Viewport");
                    return;
                }
                if (run.Gesture++ == 0)
                {
                    panel.m_Playing = true;
                    run.HiddenTime = panel.m_PreviewSeconds;
                    if (auto trace = FileSystem::GetEnvironmentPath("HAZEL_GRAPH_PROFILE"); !trace.empty())
                        Instrumentor::Get().BeginSession("Hidden graph",trace.string()+".hidden");
                }
                if (run.Gesture < 30) break;
                if (!FileSystem::GetEnvironmentPath("HAZEL_GRAPH_PROFILE").empty()) Instrumentor::Get().EndSession();
                Check(panel.m_PreviewSeconds == run.HiddenTime, "Hidden tab continued preview simulation");
                std::cout << "PASS: hidden dock tab suspended preview for 30 frames\n";
                m_Done = true;
                Application::Get().GetWindow().RequestClose();
                break;
        }
        return;
    }
    if (run.Stage == 2)
    {
        auto *window = ImGui::FindWindowByName("Animation Graph");
        if (!window || !window->Active) return;
        Check(panel.HasDocument() && panel.Reference() == "Locomotion.hskgraph" &&
            actor.GetComponent<MeshRendererComponent>().SkeletalGraph == panel.Reference(), "Graph document or binding was lost");
        if (ActivateWorkflowItem(window, window->GetID("Compile preview"))) ++run.Stage;
        return;
    }
    if (run.Stage == 3 && panel.m_Preview)
    {
        ++run.Stage;
        Application::Get().SubmitToMainThread([&, actor, relaunch] {
            if (relaunch)
            {
                Check(panel.m_StatePositions[panel.m_Draft.States[1].ID].y == 146.f && panel.m_Draft.Transitions.front().Fade == .375,
                      "Relaunch lost the saved layout or fade edit");
                CheckSkeletalPlay(actor, panel);
            }
            else
            {
                panel.m_Draft.Transitions.front().Fade = .375;
                panel.m_StatePositions[panel.m_Draft.States[1].ID].y = 146.f;
                panel.m_Dirty = panel.m_LayoutDirty = true;
                Check(authoring.SaveActive(), "Graph draft and layout save failed");
                Check(editor.SaveScene(), "Locomotion scene save failed");
                authoring.m_ActiveDocument = EditorDocument::SkeletalGraph;
                authoring.FlushWorkspace();
            }
            std::cout << "PASS: native skeletal graph workspace " << (relaunch ? "relaunch" : "save") << '\n';
            m_Done = true;
            Application::Get().GetWindow().RequestClose();
        });
    }
}
