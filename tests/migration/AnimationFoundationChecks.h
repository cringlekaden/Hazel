#pragma once
#include "Hazel/Assets/ImportedAsset.h"
#include "Hazel/Renderer/Scene/RenderRevision.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Core/Resources.h"
#ifdef HZ_PLATFORM_MACOS
#include <dlfcn.h>
#endif

// The managed fixture drives both actors through exactly the same inputs at each render cadence.
static void AnimationFoundationChecks(const std::filesystem::path& directory, bool platform, bool responding = false)
{
    using namespace Hazel;
    constexpr auto dt = PhysicsClock3D::Interval;
    Resources::Configure(Resources::Defaults("M2Course", {FileSystem::GetEnvironmentPath("HAZEL_RESOURCES"),
        FileSystem::GetEnvironmentPath("HAZEL_DOTNET"), FileSystem::GetEnvironmentPath("HAZEL_DATA")}));
    const auto project = Project::Load(directory / "CharacterCourse.hproj");
    Check(bool(project), "Missing M2 course project");
    const auto assets = project->GetAssetRoot();
    const auto definition = ReadSkeletalGraph(assets / "CharacterCourse.hskgraph");
    const auto assetLibrary = CreateRef<ProjectAssets>(assets);
    const auto course = ReadImport(assets / "Characters/Course/Import.himport");
    Check(course.Meshes.size() == 1, "Expected one imported Character Course mesh");
    const auto accepted = assetLibrary->Mesh(course.Meshes.front().Output).Accepted;
    Check(bool(accepted), "Missing Character Course mesh");
    const auto& mesh = *accepted;
    auto compile = [&](const SkeletalGraph& graph) { return CompileSkeletalGraph(graph, mesh.Geometry.Clips); };
    // Reverse declaration order after migration. Every serialized reference, including the
    // airborne and turn bindings, must still target the same state.
    const auto legacy = ReadSkeletalGraph(directory / "LegacyControl.hskgraph", "CharacterCourse.hskgraph");
    auto document = YAML::Load(WriteSkeletalGraph(legacy));
    Check(document["Version"].as<unsigned>() == 5, "Legacy graph did not migrate to v5");
    YAML::Node reordered(YAML::NodeType::Sequence);
    for (size_t i = legacy.States.size(); i > 0; --i) reordered.push_back(document["States"][i-1]);
    document["States"] = reordered;
    const auto controlPath = Resources::Get().UserData / "Reordered.hskgraph";
    FileSystem::WriteFileAtomically(controlPath, [&](auto& stream){ stream << document; });
    const auto reopened = ReadSkeletalGraph(controlPath);
    Check(reopened.ID == legacy.ID && reopened.HasTurns(), "Graph identity or role map lost on save");
    auto track = [&](const std::filesystem::path&) {
        ClipMarkerLibrary markers;
        for (const auto& clip : mesh.Geometry.Clips) markers[clip.ID] = {{"Entry",0},{"Beat",.1}};
        return markers;
    };
    auto migratedRoles = ReadAnimationPoseGraph(controlPath);
    SkeletalGraphPlayback original(CompileSkeletalGraph(legacy,mesh.Geometry.Clips,{},track));
    SkeletalGraphPlayback moved(CompileSkeletalGraph(migratedRoles,mesh.Geometry.Clips,{},track));
    size_t comparedEvents = 0;
    for (unsigned tick = 0; tick < 160; ++tick)
    {
        for (auto* playback : {&original,&moved})
        {
            playback->SetCharacterMotion(tick < 60 ? 1.3f : 0, 0, tick < 25 || tick > 42,
                                         tick < 33, tick == 25, tick == 43);
            if (tick == 72) playback->RequestTurn(1);
            playback->Advance(dt, true,true);
        }
        const auto a = original.Inspect(), b = moved.Inspect();
        Check(legacy.States[a.Active].ID == reopened.States[b.Active].ID && a.SourceTime == b.SourceTime &&
              a.Transitioning == b.Transitioning && a.Weight == b.Weight &&
              (!a.Transitioning || (legacy.States[a.Destination].ID == reopened.States[b.Destination].ID &&
                                     a.DestinationTime == b.DestinationTime)) &&
              original.RootDelta().Translation == moved.RootDelta().Translation && original.RootDelta().Yaw == moved.RootDelta().Yaw &&
              original.Sample() == moved.Sample(), "Reordering migrated states changed evaluation");
        Check(original.MarkerHits().size()==moved.MarkerHits().size(),"Converted marker count");
        for (size_t i=0;i<original.MarkerHits().size();++i)
        {
            const auto from = original.MarkerHits()[i], to = moved.MarkerHits()[i];
            Check(legacy.States[from.State].ID==reopened.States[to.State].ID && from.Marker==to.Marker,"Converted marker order");
            ++comparedEvents;
        }
        if (tick%31 == 0)
        {
            const auto before = DeformGeometry(mesh.Geometry,original.Sample());
            const auto after = DeformGeometry(mesh.Geometry,moved.Sample());
            Check(before.Vertices.size()==after.Vertices.size(),"Conversion changed vertex count");
            for (size_t i=0;i<before.Vertices.size();++i)
                Check(before.Vertices[i].Position==after.Vertices[i].Position && before.Vertices[i].Normal==after.Vertices[i].Normal,
                      "Converted presentation differs from V5");
        }
    }
    Check(comparedEvents>0,"V5 marker comparison was empty");
    std::cout << "PASS: migrated role machine clocks, transitions, " << comparedEvents << " ordered markers and posed vertices\n";
    auto invalid = [&](auto change) {
        auto broken = definition;
        change(broken);
        try { compile(broken); } catch (const std::exception&) { return; }
        throw std::runtime_error("Invalid graph passed validation");
    };
    invalid([](auto& g){ g.States[1].ID = g.States[0].ID; });
    invalid([](auto& g){ g.Transitions.front().To = 300; });
    invalid([](auto& g){ g.Transitions.back().Priority = g.Transitions.front().Priority; });
    invalid([](auto& g){ g.Transitions.front().Conditions.front().Parameter = "missing"; });
    invalid([](auto& g){ g.Parameters[1].Default = .5; });
    invalid([](auto& g){ g.Transitions.front().ExitTime = NAN; });
    invalid([](auto& g){ g.States[1].Blend->Points.front().ClipState = "stride"; });

    const auto shared = std::make_shared<const CompiledSkeletalGraph>(compile(definition));
    SkeletalGraphPlayback a(shared), b(shared);
    Check(!a.SetFloat("Route", 2) && !a.SetBool("Start", true) && !a.SetFloat("Pace", NAN),
          "Setter accepted incorrect type or nonfinite value");
    using Decision = SkeletalGraphPlayback::RuleObservation;
    Check(a.InspectRule(0).State==Decision::Unknown,"Unevaluated transition reported a decision");
    a.SetTrigger("Start");
    a.Advance(dt);
    Check(a.ParameterValue("Start") == 1 && !a.Inspect().Transitioning, "Unselected trigger was lost");
    Check(a.InspectRule(0).State==Decision::Rejected && a.InspectRule(0).Condition==0 &&
          a.InspectRule(1).State==Decision::Rejected && a.ParameterValue("Start")==1 &&
          b.InspectRule(0).State==Decision::Unknown,"Reading a failed condition consumed or leaked a trigger");
    a.SetBool("Armed", true);
    a.SetInteger("Route", 2);
    a.Advance(dt);
    Check(a.Inspect().Destination == 2 && a.ParameterValue("Start") == 0 && b.Inspect().SourceTime == 0,
          "Priority, trigger consumption or isolation failed");
    Check(a.InspectRule(0).State==Decision::Chosen && a.InspectRule(1).State==Decision::Preempted &&
          a.InspectRule(1).Winner==a.Inspect().TransitionID && a.ParameterValue("Start")==0,
          "Rule observation disagreed with priority winner or consumed trigger");
    a.SetInteger("Route", 1);
    a.Advance(dt);
    Check(a.Inspect().Destination == 2 && a.InspectRule(0).State==Decision::Unknown,
          "Fade was interrupted or falsely reported another rule evaluation");
    a.Reset();
    Check(!a.Inspect().Transitioning && a.ParameterValue("Route") == 0, "Reset retained transient state");

    auto blend = definition;
    blend.Entry = 1;
    SkeletalGraphPlayback mixer(compile(blend));
    mixer.SetFloat("Pace", .25f);
    mixer.Advance(dt, true);
    const auto latched = mixer.Sample();
    mixer.SetFloat("Pace", 1);
    Check(mixer.Sample() == latched, "Staged blend parameter changed an already completed pose");
    auto base = SkeletalPlayback(shared->Clips[1]), upper = SkeletalPlayback(shared->Clips[2]);
    base.SetRootMotion(blend.States[1].Root);
    upper.SetRootMotion(blend.States[2].Root);
    const auto seconds = dt * blend.States[1].Rate;
    const auto low = base.AdvanceRoot(seconds);
    const auto high = upper.AdvanceRoot(seconds * upper.Info().Duration / base.Info().Duration);
    const auto delta = mixer.ConsumeRootMotion();
    Check(glm::distance(delta.Translation, .75 * low.Translation + .25 * high.Translation) < 1e-7 &&
          std::abs(delta.Yaw - .75 * low.Yaw - .25 * high.Yaw) < 1e-7 &&
          glm::length(mixer.ConsumeRootMotion().Translation) == 0, "Blend trajectory or double consumption differs");
    Check(base.SampleBlend(upper, .25f) == mixer.Sample(), "Blend sample differs from reference clip clocks");

    // Analytic diamond. Idle occupies neutral and south, the walk and sprint supply distinct trajectories.
    auto directional = definition;
    directional.Transitions.clear();
    directional.States[1].Blend.reset();
    auto& center = directional.States[0];
    auto still = center;
    still.ID = "stand-sample";
    still.Name = "Stand sample";
    center.Directional = GraphBlend2D{"Side", "Pace", {
        {"north","stride",{0,1}}, {"west","sprint",{-1,0}},
        {"south",still.ID,{0,-1}}, {"east","sprint",{1,0}}}};
    directional.States.push_back(still);
    directional.Parameters.push_back({"Side",GraphParameterType::Float,0});
    const auto directionalPath = Resources::Get().UserData / "Directional.hskgraph";
    FileSystem::WriteFileAtomically(directionalPath, [&](auto& stream){stream << WriteSkeletalGraph(directional);});
    const auto directionalAsset = std::make_shared<const CompiledSkeletalGraph>(compile(ReadSkeletalGraph(directionalPath)));
    auto converted = ReadAnimationPoseGraph(directionalPath);
    const auto v6File = Resources::Get().UserData / "PoseGraph.hskgraph";
    FileSystem::WriteFileAtomically(v6File,[&](auto& out){out << WriteSkeletalGraph(converted);});
    SkeletalGraphPlayback migrated(compile(ReadAnimationPoseGraph(v6File)));
    {
        auto direct = converted;
        auto& root = direct.Poses->Root;
        root = EmptyPoseSubgraph();
        root.Nodes.push_back({"clip",PoseOp::Player,"stride",PoseType::Pose,{}});
        root.Nodes.push_back({"mix",PoseOp::Blend,{},PoseType::Pose,{}});
        root.Nodes.push_back({"pace",PoseOp::Input,"Pace",PoseType::Float,{}});
        root.Wires = {{"a","clip","mix","A"},{"b","clip","mix","B"},{"weight","pace","mix","Weight"},{"out","mix","output","Pose"}};
        auto markers = [&](const auto&){return ClipMarkerLibrary{{direct.States[1].Clip,{{"entry",0},{"step",.1}}}};};
        auto sharedProgram = std::make_shared<const CompiledSkeletalGraph>(CompileSkeletalGraph(direct,mesh.Geometry.Clips,{},markers));
        SkeletalGraphPlayback one(sharedProgram), two(sharedProgram);
        SkeletalPlayback oracle(sharedProgram->Clips[1]);
        oracle.SetRootMotion(direct.States[1].Root);
        one.SetFloat("Pace",.4f);
        size_t hits = 0;
        for (unsigned tick = 0; tick < 12; ++tick)
        {
            one.Advance(dt,true,true);
            hits += one.MarkerHits().size();
            const auto delta = oracle.AdvanceRoot(dt*direct.States[1].Rate);
            const auto node = one.InspectNode({},"clip");
            Check(node && node->Time == oracle.Time() && node->Weight == 1 && two.InspectNode({},"clip")->Time == 0,
                  "Shared pose advanced twice or leaked actor state");
            Check(glm::distance(delta.Translation,one.ConsumeRootMotion().Translation) < 1e-8, "Shared pose root was counted twice");
            const auto& reference = oracle.Sample();
            const auto& actual = one.Sample();
            for (size_t joint = 0; joint < actual.size(); ++joint)
                for (int c = 0; c < 4; ++c)
                    Check(glm::length(reference[joint][c]-actual[joint][c]) < 1e-4f,"Fan-out changed local pose");
        }
        Check(hits == 2,"Shared player lost or duplicated a marker");
        auto rejects = [&](auto edit) {
            auto invalid = direct;
            edit(invalid.Poses->Root);
            try { compile(invalid); } catch (const std::exception&) { return; }
            throw std::runtime_error("Invalid pose wire admitted");
        };
        rejects([](auto& g){g.Wires[0].Source = "pace";});
        rejects([](auto& g){g.Wires[0].Source = "mix";});
        rejects([](auto& g){g.Wires.pop_back();});
        rejects([](auto& g){g.Wires[0].ID = g.Wires[1].ID;});
        // A conditional activates only its chosen branch. Its true branch is a real wired 2D space.
        root.Nodes[2].Op = PoseOp::Conditional;
        root.Nodes[3] = {"armed",PoseOp::Input,"Armed",PoseType::Boolean,{}};
        root.Nodes.push_back({"fan",PoseOp::Directional,direct.States[0].ID,PoseType::Pose,{}});
        root.Nodes.push_back({"side",PoseOp::Constant,{},PoseType::Float,{{"Value",.25}}});
        root.Nodes.push_back({"forward",PoseOp::Input,"Pace",PoseType::Float,{}});
        root.Wires = {{"a","clip","mix","False"},{"b","fan","mix","True"},{"c","armed","mix","Condition"},
                      {"x","side","fan","X"},{"y","forward","fan","Y"},{"out","mix","output","Pose"}};
        SkeletalGraphPlayback conditional(compile(direct));
        conditional.Advance(dt,true);
        Check(conditional.InspectNode({},"clip") && !conditional.InspectNode({},"fan"),"Inactive conditional branch advanced");
        conditional.SetBool("Armed",true);
        conditional.SetFloat("Pace",.5f);
        conditional.Advance(dt,true);
        const auto sample = conditional.InspectDirectional(0);
        Check(!conditional.InspectNode({},"clip") && sample && sample->Input == glm::vec2(.25f,.5f) &&
              std::abs(sample->Neutral-.25) < 1e-8 && !conditional.Sample().empty(),"Wired directional fan ignored an operand");
        conditional.SetBool("Armed",false);
        conditional.Advance(dt,true);
        Check(!conditional.InspectDirectional(0) && conditional.InspectNode({},"clip")->Time == dt*direct.States[1].Rate,
              "Inactive fan leaked or reactivated player failed to restart");
        auto composite = definition;
        composite.Poses = MigratePoseGraph(composite);
        auto& body = composite.Poses->States.at(composite.States[composite.Entry].ID);
        body.Nodes.push_back({"extra",PoseOp::Player,"sprint",PoseType::Pose,{}});
        body.Nodes.push_back({"blend",PoseOp::Blend,{},PoseType::Pose,{{"Weight",.25}}});
        body.Wires = {{"from","motion","blend","A"},{"to","extra","blend","B"},{"finish","blend","output","Pose"}};
        SkeletalGraphPlayback nested(compile(composite));
        nested.Advance(dt,true);
        Check(nested.InspectNode(composite.States[composite.Entry].ID,"extra")->Weight == .25 && !nested.Sample().empty(),
              "Composed state did not evaluate both poses");
        auto linear = definition;
        linear.Poses = MigratePoseGraph(linear);
        linear.Poses->Root = linear.Poses->States.at("stride");
        SkeletalGraphPlayback linearRoot(compile(linear));
        SkeletalGraphPlayback linearReference(compile(blend));
        linearRoot.SetFloat("Pace",.25f);
        linearReference.SetFloat("Pace",.25f);
        linearRoot.Advance(dt,true);
        linearReference.Advance(dt,true);
        Check(linearRoot.Sample() == linearReference.Sample() && linearRoot.RootDelta().Translation == linearReference.RootDelta().Translation,
              "Wired root 1D space differs from V5");
        std::shared_ptr<SkeletalLocalPose> storage;
        one.CaptureLocalPose(storage);
        const auto* warm = storage.get();
#ifdef HZ_PLATFORM_MACOS
        auto meter = reinterpret_cast<size_t(*)(int)>(dlsym(RTLD_DEFAULT,"hazel_pose_measure"));
        Check(!std::getenv("HAZEL_POSE_ALLOCATOR") || meter,"Native allocation meter unavailable");
        if (meter) meter(1);
#endif
        const auto start = std::chrono::steady_clock::now();
        for (int tick=0;tick<600;++tick) { one.Advance(dt,true,true); one.CaptureLocalPose(storage); }
        const auto micros = std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count()/600;
#ifdef HZ_PLATFORM_MACOS
        if (meter)
        {
            const auto calls = meter(0);
            std::cout << "600 warm compiled ticks: " << calls << " allocator calls, "
                      << sharedProgram->Poses->Root.BufferCount << " scratch poses\n";
            Check(!calls,"Compiled fan-out allocated during warm evaluation");
        }
#endif
        Check(warm == storage.get() && sharedProgram->Poses->Root.BufferCount == 2,"Warm pose storage or shared producer lifetime changed");
        std::cout << "PASS: conditional activation, wired root 1D/2D, composed machine state. Fan-out advance and capture "
                  << micros << " us/tick, reused published pose storage\n";
        std::cout << "PASS: V6 shared clock, actor isolation, root motion, two markers and invalid connections\n";
    }
    SkeletalGraphPlayback driver(directionalAsset), observer(directionalAsset);
    double maxRootError = 0;
    for (const auto& input : std::array<glm::vec2,9>{{{0,0},{0,1},{1,0},{-1,0},{0,-1},{.25f,.5f},{2,2},{-.5f,.5f},{.25f,-.5f}}})
    {
        migrated.Reset();
        migrated.SetFloat("Side",input.x);
        migrated.SetFloat("Pace",input.y);
        driver.Reset();
        driver.SetFloat("Side", input.x);
        driver.SetFloat("Pace", input.y);
        const double norm = std::max(1., double(std::abs(input.x) + std::abs(input.y)));
        const double walkWeight = std::max(0.f,input.y) / norm, sprintWeight = std::abs(input.x) / norm;
        SkeletalPlayback walk(shared->Clips[1]), run(shared->Clips[2]);
        walk.SetRootMotion(directional.States[1].Root);
        run.SetRootMotion(directional.States[2].Root);
        const double duration = shared->Clips[0]->Info().Duration;
        double referenceTime = 0;
        const auto cycle = [](SkeletalPlayback& playback) {
            playback.Seek(playback.Info().Duration);
            const auto result = playback.InspectTrajectory();
            playback.Reset();
            return result;
        };
        const auto walkCycle = cycle(walk), runCycle = cycle(run);
        for (unsigned tick = 0; tick < 240; ++tick)
        {
            driver.Advance(dt,true);
            migrated.Advance(dt,true);
            Check(migrated.Inspect().SourceTime == driver.Inspect().SourceTime &&
                  migrated.RootDelta().Translation == driver.RootDelta().Translation &&
                  migrated.RootDelta().Yaw == driver.RootDelta().Yaw && migrated.Sample() == driver.Sample(),
                  "Migrated directional state differs from V5");

            const auto weights = driver.InspectDirectional(0), convertedWeights = migrated.InspectDirectional(0);
            Check(weights && convertedWeights && weights->SampleA == convertedWeights->SampleA && weights->SampleB == convertedWeights->SampleB &&
                  weights->WeightA == convertedWeights->WeightA && weights->WeightB == convertedWeights->WeightB && weights->Phase == convertedWeights->Phase,
                  "Converted fan weight or clock differs");
            Check(weights && glm::length(glm::dvec2(weights->Clamped) - glm::dvec2(input)/norm) < 1e-6 &&
                  std::abs(weights->Neutral + weights->WeightA + weights->WeightB - 1) < 1e-9 &&
                  std::abs(weights->Phase - driver.Inspect().SourceTime / duration) < 1e-9,
                  "Directional inspection diverged from the diamond or clip clock");
            const double through = referenceTime + dt;
            referenceTime = std::fmod(through, duration);
            const auto interval = [&](SkeletalPlayback& clip, const PlanarMotion& loop) {
                const auto before = clip.InspectTrajectory();
                clip.Seek(referenceTime / duration * clip.Info().Duration);
                auto after = clip.InspectTrajectory();
                if (through >= duration) after = loop.Compose(after);
                return before.Inverse().Compose(after);
            };
            const auto w = interval(walk,walkCycle), r = interval(run,runCycle);
            const auto actual = driver.ConsumeRootMotion();
            const auto expected = walkWeight * w.Translation + sprintWeight * r.Translation;
            maxRootError = std::max(maxRootError,glm::distance(actual.Translation,expected));
            if (std::abs(actual.Yaw - walkWeight*w.Yaw - sprintWeight*r.Yaw) >= 1e-5)
                std::cerr << "Directional yaw input " << input.x << "," << input.y << " tick " << tick
                          << " actual " << actual.Yaw << " expected " << walkWeight*w.Yaw + sprintWeight*r.Yaw
                          << " translation error " << glm::distance(actual.Translation,expected) << "\n";
            Check(std::abs(actual.Yaw - walkWeight*w.Yaw - sprintWeight*r.Yaw) < 1e-5 &&
                  driver.ConsumeRootMotion().Translation == glm::dvec2(0), "Directional yaw or consumption");
            const auto& skin = driver.Sample();
            if (walkWeight == 1 || sprintWeight == 1)
            {
                const auto& reference = walkWeight == 1 ? walk.Sample() : run.Sample();
                for (size_t joint = 0; joint < skin.size(); ++joint)
                    for (int column = 0; column < 4; ++column)
                        Check(glm::length(skin[joint][column] - reference[joint][column]) < 1e-4f, "Directional corner pose");
            }
        }
    }
    Check(maxRootError < 1e-5 && observer.Inspect().SourceTime == 0, "Directional trajectory or clock isolation");
    std::cout << "Directional diamond 2160 ticks, max translation error " << maxRootError << " m\n";
    auto rejectLayout = [&](auto change) {
        auto broken = directional;
        change(*broken.States[0].Directional);
        try { compile(broken); } catch (const std::exception&) { return; }
        throw std::runtime_error("Invalid directional layout passed");
    };
    rejectLayout([](auto& d){d.ParameterX = d.ParameterY;});
    rejectLayout([](auto& d){d.Points[0].ID = d.Points[1].ID;});
    rejectLayout([](auto& d){d.Points[0].Position = d.Points[1].Position;});
    rejectLayout([](auto& d){d.Points[0].Position.y = NAN;});
    rejectLayout([](auto& d){d.Points.resize(2);});
    rejectLayout([](auto& d){d.Points[0].ClipState = "absent";});

    blend.States[0].Loop = false;
    blend.States[0].Terminal = true;
    blend.Transitions.clear();
    SkeletalGraphTransition exit;
    exit.ID = "finish"; exit.From = 1; exit.To = 0; exit.ExitTime = 1; exit.Fade = 0;
    blend.Transitions.push_back(exit);
    SkeletalGraphPlayback terminal(compile(blend));
    terminal.Advance(shared->Clips[1]->Info().Duration / blend.States[1].Rate + 1e-6);
    Check(terminal.InspectRule(0).State==Decision::Exit, "Waiting for exit was not observed");
    Check(terminal.Inspect().Active == 1 && terminal.Advance(dt), "Loop boundary did not latch exit time");
    Check(terminal.InspectRule(0).State==Decision::Chosen, "Instant transition selection not observed");
    terminal.Advance(30);
    Check(terminal.InspectRule(0).State==Decision::Inactive, "Inactive source reported a test result");
    Check(terminal.Inspect().Active == 0 && terminal.Inspect().SourceTime == shared->Clips[0]->Info().Duration,
          "Terminal failed to hold endpoint");

    using Clock = std::chrono::steady_clock;
    for (const int count : {1,4,16})
    {
        std::vector<std::unique_ptr<SkeletalGraphPlayback>> actors;
        std::vector<std::shared_ptr<SkeletalLocalPose>> poses(count);
        for (int i = 0; i < count; ++i)
        {
            actors.emplace_back(std::make_unique<SkeletalGraphPlayback>(shared));
            actors.back()->SetBool("Armed",true);
            actors.back()->SetTrigger("Start");
            actors.back()->SetFloat("Pace",.25f);
        }
        double evaluation = 0, pose = 0;
        constexpr int ticks = 240;
        for (int i = 0; i <= ticks; ++i)
        {
            const auto start = Clock::now();
            for (const auto& actor : actors) actor->Advance(dt,true);
            const auto sampled = Clock::now();
            for (int j = 0; j < count; ++j) actors[j]->CaptureLocalPose(poses[j]);
            const auto done = Clock::now();
            if (i) {
                evaluation += std::chrono::duration<double,std::micro>(sampled-start).count();
                pose += std::chrono::duration<double,std::micro>(done-sampled).count();
            }
        }
        PhysicsWorld3D world;
        StaticCollider3DComponent floor;
        floor.HalfExtents = {30,.5f,30};
        Check(world.AddStatic(1000, floor, glm::translate(glm::mat4(1),{0,-.5f,0})).empty(), "Scale fixture floor failed");
        for (int i = 0; i < count; ++i)
        {
            Check(world.AddCapsule(i+1,{float(i),0,0}).empty(), "Scale fixture capsule failed");
            world.SetIntent(i+1,{0,0,-1},false);
        }
        const auto physicsStart = Clock::now();
        for (int i = 0; i < ticks; ++i)
        {
            world.TickWorld();
            for (int actor = 0; actor < count; ++actor) world.TickCapsule(actor+1);
        }
        const double physics = std::chrono::duration<double,std::micro>(Clock::now()-physicsStart).count()/ticks;
        double fk = 0, skin = 0;
        constexpr int frames = 12;
        for (int i = 0; i < frames; ++i)
            for (int j = 0; j < count; ++j)
            {
                const auto start = Clock::now();
                const auto& models = actors[j]->SampleLocalPose(*poses[j],nullptr,1);
                const auto modeled = Clock::now();
                const auto geometry = DeformGeometry(mesh.Geometry,models);
                const auto deformed = Clock::now();
                Check(!geometry.Vertices.empty(), "Skinning produced empty geometry");
                fk += std::chrono::duration<double,std::micro>(modeled-start).count()/frames;
                skin += std::chrono::duration<double,std::micro>(deformed-modeled).count()/frames;
            }
        std::cout << "actors=" << count << " graph+trajectory_us/tick=" << evaluation/ticks
                  << " local_pose_us/tick=" << pose/ticks << " Jolt_us/tick=" << physics << " FK_us/frame=" << fk
                  << " deformation_us/frame=" << skin << '\n';
    }

    auto authored = CreateRef<Scene>();
    authored->SetAssets(assetLibrary);
    Check(SceneSerializer(authored).DeserializeText(FileDocument::Read(assets / "CharacterCourse.hazel"), false,
          ResourceLoading::MetadataOnly), "Failed to read two-character sensor fixture");
    if (platform)
    {
        auto roundTrip = CreateRef<Scene>();
        roundTrip->SetAssets(assetLibrary);
        Check(SceneSerializer(roundTrip).DeserializeText(SceneSerializer(authored).SerializeText(), false,
              ResourceLoading::MetadataOnly), "Platform scene round trip failed");
        const auto root = FileSystem::GetEnvironmentPath("HAZEL_DATA");
        std::filesystem::create_directories(root);
        Prefab::Save(root, "Platform.hprefab", roundTrip, roundTrip->GetEntityByUUID(902));
        auto prefab = Prefab::Load(root, "Platform.hprefab", false, ResourceLoading::MetadataOnly);
        const auto& deck = Prefab::GetEntity(prefab).GetComponent<StaticCollider3DComponent>();
        Check(deck.Translation.Offset == glm::vec3(1,0,0) && deck.Translation.TravelTicks == 60 &&
              deck.Mask == CategoryBit(BodyCategory3D::Character), "Platform prefab lost motion or filtering");
    }
    if (responding)
    {
        auto roundTrip = CreateRef<Scene>();
        roundTrip->SetAssets(assetLibrary);
        Check(roundTrip->IsRunning() == false && SceneSerializer(roundTrip).DeserializeText(SceneSerializer(authored).SerializeText(), false,
              ResourceLoading::MetadataOnly), "Cargo scene round trip");
        const auto cargo = roundTrip->GetEntityByUUID(904);
        Prefab::Save(assets, "Cargo.hprefab", roundTrip, cargo);
        const auto prefab = Prefab::Load(assets, "Cargo.hprefab", false, ResourceLoading::MetadataOnly);
        const auto& body = Prefab::GetEntity(prefab).GetComponent<StaticCollider3DComponent>();
        Check(body.Motion==BodyMotion3D::Dynamic && body.Mass==2 && body.LinearDamping==.03f &&
              body.Friction==.6f && !body.StartAwake && body.Category==project->GetConfig().CollisionBit("Cargo") &&
              body.Mask==160, "Cargo prefab lost authored settings");
    }
    authored->DestroyEntity(authored->GetPrimaryCameraEntity());
    ScriptEngine::Init(assets / "Scripts/CharacterCourse.dll");
    std::vector<uint64_t> reference;
    for (const unsigned hz : {60, 30, 120})
    {
        RuntimeSession session;
        session.Start(project,authored);
        const auto scene = session.GetScene();
        scene->Presentation().SceneReferred = false;
        auto player = scene->GetEntityByUUID(120);
        bool different = false;
        for (unsigned frame = 0; frame < 2*hz; ++frame)
        {
            session.Update(1.f / float(hz));
            const auto* primary = scene->AnimationGraph(scene->GetEntityByUUID(123), mesh.Geometry);
            const auto* secondary = scene->AnimationGraph(scene->GetEntityByUUID(124), mesh.Geometry);
            if (primary && secondary)
            {
                const auto first = primary->Inspect(), second = secondary->Inspect();
                Check(&primary->Graph() == &secondary->Graph(), "Actors recompiled the same asset");
                different |= first.Transitioning && second.Transitioning && first.Destination != second.Destination &&
                             first.DestinationTime != second.DestinationTime;
            }
        }
        session.Update(0.f); // Deliver the final completed tick without advancing.
        const auto checkpoint = ScriptEngine::GetEntityScriptInstance(901);
        const auto first = ScriptEngine::GetEntityScriptInstance(120), second = ScriptEngine::GetEntityScriptInstance(121);
        const auto enter = checkpoint->GetFieldValue<uint64_t>("EnterTick"), leave = checkpoint->GetFieldValue<uint64_t>("ExitTick");
        Scene::CharacterMotion motion;
        Check(different, "Actors did not independently crossfade to distinct destinations");
        Check(scene->GetCharacterMotion(player,motion) && motion.RootDriven && motion.Blocked,
              "Primary actor did not retain collision-constrained root motion");
        if (responding)
        {
            Scene::CharacterMotion secondary;
            Check(scene->GetCharacterMotion(scene->GetEntityByUUID(121),secondary) && !secondary.RootDriven,
                  "Secondary actor did not use in-place locomotion");
        }
        Check(checkpoint->GetFieldValue<int>("Entries")==1 && checkpoint->GetFieldValue<int>("Exits")==1 && enter && leave>enter,
              "Checkpoint enter/exit failed");
        const std::vector<uint64_t> actual{enter, leave, uint64_t(first->GetFieldValue<int>("Markers")),
            uint64_t(second->GetFieldValue<int>("Markers")), first->GetFieldValue<uint64_t>("LastMarkerTick"),
            second->GetFieldValue<uint64_t>("LastMarkerTick"), first->GetFieldValue<uint64_t>("MarkerHash"),
            second->GetFieldValue<uint64_t>("MarkerHash"), scene->GetPhysics3D()->Clock().Ticks};
        Check(actual[2] && actual[3] && actual.back()==120 && (reference.empty() || actual==reference),
              "Marker/sensor stream changed with render cadence");
        reference = actual;
        std::cout << hz << " Hz: sensor ticks " << enter << '/' << leave << ", markers " << actual[2] << '/'
                  << actual[3] << ", wall Z " << scene->GetPhysics3D()->Capsule(120)->Feet.z << '\n';
        Check(scene->RequestCharacterTeleport(player,{0,.05f,4},.5f), "Teleport rejected");
        session.Update(float(dt/2));
        Check(scene->GetPhysics3D()->Capsule(120)->Feet.z < 2, "Zero-tick teleport moved capsule");
        session.Update(float(dt/2));
        Check(std::abs(scene->GetRenderWorldTransform(player)[3].z - 4.f) < .001f &&
              std::abs(scene->GetPhysics3D()->Capsule(120)->Feet.z - 4.f) < .001f, "Teleport smeared transform");
        if (platform)
        {
            Check(scene->IsEntityValid(902), "Authored platform missing");
            auto* world = scene->GetPhysics3D();
            const auto* body = world->MovingBody(902);
            Check(body && std::abs(body->Current.x - (9.f + 1.f/60)) < .0001f, "Platform missed absolute target");
            for (const auto actor : {120, 121})
                Check(scene->RequestCharacterTeleport(scene->GetEntityByUUID(actor),
                    {body->Current.x, .77f, actor == 120 ? 1.f : -1.f}, 0), "Could not board platform");
            std::optional<float> attachmentX[2];
            for (unsigned frame = 0; frame < hz; ++frame)
            {
                const auto before = world->Clock().Ticks;
                const auto x = body->Current.x;
                session.Update(1.f / float(hz));
                const auto tick = world->Clock().Ticks;
                Check(tick != before || x == body->Current.x, "Platform moved on zero-tick frame");
                const auto phase = tick % 120;
                const float expected = 9.f + float(std::min(phase, 120 - phase)) / 60.f;
                Check(std::abs(body->Current.x - expected) < .0001f, "Kinematic target drift");
                const float presented = scene->GetRenderWorldTransform(scene->GetEntityByUUID(903))[3].x;
                Check(std::abs(presented - glm::mix(body->Previous.x, body->Current.x,
                      world->Clock().PresentationAlpha())) < .0001f, "Platform visual missed interpolated snapshot");
                if (tick > 130)
                    for (const auto actor : {120, 121})
                    {
                        const auto* rider = world->Capsule(actor);
                        auto& attachment = attachmentX[actor - 120];
                        const float relativeX = rider->Feet.x - body->Current.x;
                        if (!attachment) attachment = relativeX;
                        Check(std::abs(relativeX - *attachment) < .0002f, "Accumulated platform drift");
                        Check(rider->GroundEntity == 902 && std::abs(rider->Feet.x - body->Current.x) < .07f &&
                            std::abs(rider->SupportDisplacement.x - (body->Current.x-body->Previous.x)) < .00001f,
                            "Platform support or inherited motion changed");
                    }
            }
            Check(scene->RequestCharacterJump(player), "Rider jump rejected");
            session.Update(float(dt));
            Check(world->Capsule(120)->Jumped && world->Capsule(120)->SupportDisplacement == glm::vec3(0),
                "Jump inherited stale support motion");
            const auto beforeCut = body->Current;
            Check(world->RequestPlatformTeleport(902, {20,0,0}), "Platform teleport rejected");
            session.Update(float(dt/2));
            Check(body->Current == beforeCut, "Platform teleport consumed on a zero-tick frame");
            session.Update(float(dt/2));
            Check(body->Previous == body->Current && body->Current == glm::vec3(20,0,0) &&
                  world->Capsule(121)->SupportDisplacement == glm::vec3(0) && world->Capsule(121)->Feet.x < 12,
                  "Platform teleport carried a rider or smeared presentation");
            Check(world->RequestPlatformReset(902), "Platform reset rejected");
            session.Update(float(dt));
            Check(body->Previous == body->Current && body->Current == glm::vec3(9,.5f,0), "Reset lost authored origin");
            scene->DestroyEntity(scene->GetEntityByUUID(902));
            session.Update(float(dt));
            Check(!world->MovingBody(902) && world->Capsule(121)->GroundEntity != 902 &&
                world->Capsule(121)->SupportDisplacement == glm::vec3(0), "Destroyed platform carried rider");
        }
        if (responding)
        {
            const auto cargo = ScriptEngine::GetEntityScriptInstance(904);
            const auto zone = ScriptEngine::GetEntityScriptInstance(907);
            Check(cargo && cargo->GetFieldValue<int>("Queries")==3 && cargo->GetFieldValue<int>("Contacts")>=1 &&
                  zone && zone->GetFieldValue<int>("Entries")==1, "Managed cargo commands, contact or sensor");
            const auto pad = ScriptEngine::GetEntityScriptInstance(906);
            Check(pad && pad->GetFieldValue<int>("Contacts") == cargo->GetFieldValue<int>("Contacts") &&
                  pad->GetFieldValue<int>("Ends") == cargo->GetFieldValue<int>("Ends") &&
                  cargo->GetFieldValue<uint64_t>("FirstContactTick") == 31, "Asymmetric body-pair callbacks");
            auto* world = scene->GetPhysics3D();
            Check(world->MovingBody(904) && std::abs(world->MovingBody(904)->Current.y-.3f)<.03f, "Cargo missed pad");
            TransformComponent placement;
            placement.Translation = {-5,2,2};
            // Headless updates omit the host view. Validate placement with the authored presentation.
            scene->Presentation() = authored->Presentation();
            auto duplicate = Prefab::Instantiate(assets, "Cargo.hprefab", *scene, placement);
            scene->Presentation().SceneReferred = false;
            const auto copy = duplicate.GetUUID();
            session.Update(float(dt));
            Check(copy!=904 && scene->GetChildren(copy).size()==1 && world->MovingBody(copy), "Prefab body/child not registered");
            const auto spawned = ScriptEngine::GetEntityScriptInstance(copy);
            Check(spawned && spawned->GetFieldValue<int>("Queries")==3, "Spawned cargo script");
            scene->DestroyEntity(duplicate);
            session.Update(float(dt));
            Check(!world->MovingBody(copy) && world->MovingBody(904), "Body teardown crossed prefab identities");
            Check(world->CommandBody(904,BodyCommand3D::Reset), "Authored reset");
            session.Update(float(dt));
            Check(world->MovingBody(904)->Current == glm::vec3(-2,1.5f,3), "Reset missed spawn");
            session.Update(0.f);
            Check(zone->GetFieldValue<int>("Exits")==1, "Reset sensor exit was not delivered");
            std::cout << "PASS: cargo save/reload, runtime prefab lifecycle, paired callbacks, reset and sensor exit at " << hz << " Hz\n";
        }
        scene->DestroyEntity(scene->GetEntityByUUID(901));
        scene->DestroyEntity(player);
        session.Update(float(2*dt));
        Check(!scene->GetPhysics3D()->Capsule(120) && scene->GetPhysics3D()->Capsule(121), "Actor retirement crossed instances");
        session.Stop();
    }
    RuntimeSession destruction;
    destruction.Start(project, authored);
    const auto scene = destruction.GetScene();
    scene->Presentation().SceneReferred = false;
    const auto checkpoint = ScriptEngine::GetEntityScriptInstance(901);
    checkpoint->SetFieldValue<bool>("RetireOnEnter", true);
    for (int frame = 0; frame < 30; ++frame) destruction.Update(float(2*dt));
    Check(!scene->IsEntityValid(120) && !scene->IsEntityValid(123) && scene->GetPhysics3D()->Capsule(121) &&
          checkpoint->GetFieldValue<int>("Entries") == 1 && checkpoint->GetFieldValue<int>("Exits") == 0,
          "Sensor callback destruction retained an actor, rig, or stale exit");
    destruction.Stop();
    ScriptEngine::Shutdown();
    std::cout << "PASS: typed v5 graph, 1D blend, terminal, triggers, managed markers and two-character sensor course\n";
}

// Equivalent held inputs change on even 60 Hz ticks so each cadence can latch them before the same tick.
static void DirectionalCourseChecks(const std::filesystem::path& directory, bool prefabPair = false)
{
    using namespace Hazel;
    Resources::Configure(Resources::Defaults("DirectionalCourse", {FileSystem::GetEnvironmentPath("HAZEL_RESOURCES"),
        FileSystem::GetEnvironmentPath("HAZEL_DOTNET"), FileSystem::GetEnvironmentPath("HAZEL_DATA")}));
    const auto project = Project::Load(directory / "CharacterCourse.hproj");
    Check(bool(project), "Missing directional project");
    const auto assets = project->GetAssetRoot();
    auto library = CreateRef<ProjectAssets>(assets);
    auto authored = CreateRef<Scene>();
    authored->SetAssets(library);
    Check(SceneSerializer(authored).DeserializeText(FileDocument::Read(assets / "CharacterCourse.hazel"),false,
          ResourceLoading::MetadataOnly),"Directional course failed to open");
    authored->DestroyEntity(authored->GetPrimaryCameraEntity());
    for (auto id : {120,121}) authored->GetEntityByUUID(id).RemoveComponent<ScriptComponent>();
    ScriptEngine::Init(assets / "Scripts/CharacterCourse.dll");
    if (prefabPair)
    {
        constexpr auto prefab = "ControllerRigHand.hprefab";
        Prefab::Save(assets, prefab, authored, authored->GetEntityByUUID(120), false, WriteMode::CreateNew);
        auto level = CreateRef<Scene>();
        level->SetAssets(library);
        level->Presentation().SceneReferred = true;
        auto floor = level->CreateEntity("Floor");
        floor.GetComponent<TransformComponent>().Translation.y = -.5f;
        floor.AddComponent<StaticCollider3DComponent>().HalfExtents = {12,.5f,12};
        RuntimeSession session;
        session.Start(project, level);
        const auto scene = session.GetScene();
        TransformComponent place;
        place.Translation = {-2, .02f, 0};
        auto a = Prefab::Instantiate(assets, prefab, *scene, place);
        place.Translation.x = 2;
        auto b = Prefab::Instantiate(assets, prefab, *scene, place);
        const auto subtreeA = scene->GetSubtree(a), subtreeB = scene->GetSubtree(b);
        Check(subtreeA.size() == 4 && subtreeB.size() == 4, "Prefab lost controller, rig, socket or prop");
        for (auto id : subtreeA)
            Check(std::find(subtreeB.begin(),subtreeB.end(),id) == subtreeB.end(), "Prefab instances share an entity UUID");
        auto ra = scene->GetEntityByUUID(subtreeA[1]), rb = scene->GetEntityByUUID(subtreeB[1]);
        auto handA = scene->GetEntityByUUID(subtreeA[2]), handB = scene->GetEntityByUUID(subtreeB[2]);
        const auto mesh = library->Mesh(ra.GetComponent<MeshRendererComponent>().Mesh).Accepted;
        Check(bool(mesh), "Missing prefab mesh");
        scene->Presentation().SceneReferred = false;
        constexpr float dt = 1.f / 60;
        session.Update(dt);
        const auto* physics = scene->GetPhysics3D();
        Check(physics && physics->Capsule(a.GetUUID()) && physics->Capsule(b.GetUUID()), "Missing prefab capsule");
        const auto startA = physics->Capsule(a.GetUUID())->Feet, startB = physics->Capsule(b.GetUUID())->Feet;
        Check(scene->SetCharacterRootMotion(a,false) && scene->SetCharacterRootMotion(b,false), "Prefab root motion policies unavailable");
        session.Update(dt); // A policy cut resets graph inputs on its owning fixed tick.
        Check(scene->SetCharacterMove(a,{1,0,0},1.0f) && scene->SetAnimationGraphFloat(ra,"Side",.75f) &&
              scene->SetAnimationGraphFloat(rb,"Side",-.25f), "Independent prefab inputs unavailable");
        for (unsigned frame = 0; frame < 30; ++frame) session.Update(dt);
        auto* first = scene->AnimationGraph(ra,mesh->Geometry);
        auto* second = scene->AnimationGraph(rb,mesh->Geometry);
        glm::vec3 handPositionA, handPositionB;
        Check(first && second && first != second && &first->Graph() == &second->Graph(), "Prefab graph owner or immutable graph sharing failed");
        Check(first->ParameterValue("Side") == .75 && second->ParameterValue("Side") == -.25, "Prefab graph inputs aliased");
        const auto moved = physics->Capsule(a.GetUUID())->Feet.x - startA.x;
        const auto stationary = physics->Capsule(b.GetUUID())->Feet.x - startB.x;
        std::cout << "Prefab capsule displacement X " << moved << " / " << stationary << " m\n";
        Check(moved > .15 && std::abs(stationary) < .001, "Prefab capsule motion aliased");
        Check(scene->JointAttachmentPosition(handA,handPositionA) && scene->JointAttachmentPosition(handB,handPositionB) &&
              glm::distance(handPositionA,handPositionB) > 2, "Prefab socket frame aliased");
        const auto retired = ScriptEngine::GetEntityScriptInstance(handA.GetUUID());
        const auto retained = ScriptEngine::GetEntityScriptInstance(handB.GetUUID());
        Check(retired && retained && retired != retained, "Prefab socket scripts alias one instance");
        const auto idA = a.GetUUID();
        scene->DestroyEntity(a);
        session.Update(dt);
        Check(!retired->IsValid() && retained->IsValid() && !physics->Capsule(idA) &&
              physics->Capsule(b.GetUUID()) && scene->AnimationGraph(rb,mesh->Geometry) == second &&
              scene->JointAttachmentPosition(handB,handPositionB), "Destroying one prefab retired its sibling");
        ScriptEngine::ReloadAssembly();
        session.Update(dt);
        Check(!retained->IsValid() && ScriptEngine::GetEntityScriptInstance(handB.GetUUID()) &&
              scene->AnimationGraph(rb,mesh->Geometry) == second && second->ParameterValue("Side") == -.25 &&
              physics->Capsule(b.GetUUID()), "Reload retired surviving prefab graph or capsule");
        session.Stop();
        Check(!scene->GetPhysics3D() && !ScriptEngine::GetEntityScriptInstance(subtreeB[2]), "Stop retained prefab runtime owners");
        ScriptEngine::Shutdown();
        std::cout << "PASS: two detached controller/rig/socket prefabs, independent graph inputs and physics, subtree destruction, script reload and Stop\n";
        return;
    }
    struct Result { glm::dvec3 A,B; double Phase; uint64_t Tick; };
    std::vector<Result> reference;
    for (const unsigned hz : {60,30,120})
    {
        RuntimeSession session;
        session.Start(project,authored);
        const auto scene = session.GetScene();
        scene->Presentation().SceneReferred = false;
        const auto a = scene->GetEntityByUUID(120), b = scene->GetEntityByUUID(121);
        auto ra = scene->GetEntityByUUID(123), rb = scene->GetEntityByUUID(124);
        Check(scene->SetCharacterRootMotion(a,true) && scene->SetCharacterRootMotion(b,false),"Policy selection failed");
        const auto mesh = library->Mesh(ra.GetComponent<MeshRendererComponent>().Mesh).Accepted;
        Check(bool(mesh),"Missing Y Bot");
        const std::array<glm::vec2,8> inputs{{{0,1},{1,1},{1,0},{.25f,-.75f},{0,-1},{-1,0},{-1,.5f},{0,0}}};
        auto socket = scene->GetEntityByUUID(9901);
        std::vector<size_t> probes;
        glm::mat4 inverseBind(1);
        double maximumSocketError = 0;
        if (socket)
        {
            const auto& geometry = mesh->Geometry;
            const auto keys = geometry.Skeleton->NodeKeys();
            const auto& binding = socket.GetComponent<JointAttachmentComponent>();
            const auto& joints = geometry.Skeleton->Info().Joints;
            const auto found = std::find(keys.begin(),keys.end(),binding.Joint);
            const auto joint = std::find_if(joints.begin(),joints.end(),[&](const auto& j){return j.Track == size_t(found-keys.begin());});
            Check(found != keys.end() && joint != joints.end(),"Fixture socket needs a weighted hand joint");
            inverseBind = joint->InverseBind;
            for (size_t i = 0; i < geometry.Vertices.size(); ++i)
            {
                const auto& v = geometry.Vertices[i];
                if (v.Weights.x == 1 && v.Joints.x == size_t(joint-joints.begin())) probes.push_back(i);
            }
            Check(probes.size() >= 3,"Hand needs independent single-weight vertex controls");
        }
        const bool ik = bool(ReadSkeletalGraph(assets / "Directional.hskgraph").Reach);
        double maxEndpointError = 0, maxLengthError = 0;
        for (unsigned step = 0; step < inputs.size(); ++step)
        {
            const auto q = inputs[step];
            Check(scene->SetCharacterMove(a,{q.x,0,-q.y},glm::length(q)) &&
                  scene->SetCharacterMove(b,{-q.x,0,-q.y},glm::length(q)), "Directional intent failed");
            for (auto rig : {ra,rb})
            {
                Check(scene->SetAnimationGraphFloat(rig,"Side",rig == ra ? q.x : -q.x) &&
                      scene->SetAnimationGraphFloat(rig,"Forward",q.y) &&
                      scene->SetAnimationGraphParameter(rig,"Moving",GraphParameterType::Boolean,q != glm::vec2(0)),
                      "Directional bindings failed");
            }
            const glm::vec3 overrideTarget(-.35f,1.28f,.18f), overridePole(-.7f,1.1f,-.1f);
            if (ik)
            {
                Check(scene->SetModelReach(ra,overrideTarget,overridePole,step != 2) &&
                      scene->SetAnimationGraphFloat(rb,"ReachWeight",0),"Instance IK controls failed");
            }
            for (unsigned frame = 0; frame < hz; ++frame)
            {
                session.Update(1.f / hz);
                if (!socket || frame % 7) continue;
                glm::vec3 position;
                Check(scene->JointAttachmentPosition(socket,position),("Socket failed: " + scene->JointAttachmentError(socket)).c_str());
                const auto world = scene->GetRenderWorldTransform(socket);
                const auto palette = world * glm::inverse(socket.GetComponent<TransformComponent>().GetTransform()) * inverseBind;
                const auto rigWorld = scene->GetRenderWorldTransform(ra);
                auto posed = scene->PosedGeometry(ra,mesh->Geometry);
                if (!frame) {
                    // The headless course normally disables presentation. Seal
                    // its lit meshes at the same settled pose as the oracle.
                    scene->Presentation().SceneReferred = true;
                    const auto revision = scene->SealRenderScene();
                    scene->Presentation().SceneReferred = false;
                    bool rigPublished = false, propPublished = false;
                    for (const auto &record : revision->Instances) {
                        const auto &draw = record->Draw;
                        if (draw.Identity == 123)
                            rigPublished = &draw.GeometryForDraw() == posed.get() && draw.World == rigWorld;
                        if (draw.Identity == 9902)
                            propPublished = draw.World == scene->GetRenderWorldTransform(scene->GetEntityByUUID(9902));
                    }
                    Check(rigPublished && propPublished, "Revision lost completed rig or attached baton");
                }
                for (auto i : probes)
                {
                    const auto predicted = palette * glm::vec4(mesh->Geometry.Vertices[i].Position,1);
                    const auto rendered = rigWorld * glm::vec4(posed->Vertices[i].Position,1);
                    maximumSocketError = std::max(maximumSocketError,double(glm::length(predicted-rendered)));
                }
            }
            auto* first = scene->AnimationGraph(ra,mesh->Geometry);
            auto* second = scene->AnimationGraph(rb,mesh->Geometry);
            Check(first && second && first != second && &first->Graph() == &second->Graph() &&
                  first->ParameterValue("Side") == -second->ParameterValue("Side"),"Shared graph or input isolation");
            if (ik)
            {
                const auto& reach = first->InspectReach();
                Check(reach.HasTarget && reach.HasLimb,"Y Bot reach failed");
                if (step == 2) Check(reach.Target == overrideTarget,"Per-instance target was lost");
                if (step > 0) Check(second->InspectReach().Solved == second->InspectReach().Original,"Weight zero changed second rig");
                maxEndpointError = std::max(maxEndpointError,double(reach.Residual));
                for (unsigned i = 1; i < 3; ++i)
                    maxLengthError = std::max(maxLengthError,double(std::abs(glm::distance(reach.Original[i-1],reach.Original[i]) -
                        glm::distance(reach.Solved[i-1],reach.Solved[i]))));
                Check(maxEndpointError < .002 && maxLengthError < .00025,"Y Bot reach endpoint or segment length");
            }
            const auto* world = scene->GetPhysics3D();
            const Result result{world->Capsule(120)->Feet, world->Capsule(121)->Feet,first->Inspect().SourceTime,world->Clock().Ticks};
            Check(result.Tick == 60*(step+1),"Directional fixed-tick count");
            if (hz == 60) reference.push_back(result);
            else
            {
                const auto& ref = reference[step];
                Check(glm::length(result.A-ref.A) < 1e-5 && glm::length(result.B-ref.B) < 1e-5 &&
                      std::abs(result.Phase-ref.Phase) < 1e-8, "Directional settlement or phase changed with cadence");
            }
            auto posed = scene->PosedGeometry(ra,mesh->Geometry);
            Check(posed && !posed->Vertices.empty(), "Directional presentation failed");
            std::cout << "Directional " << hz << " Hz tick " << result.Tick << " feet " << result.A.x << "," << result.A.z << '\n';
        }
        if (ik) std::cout << "IK " << hz << " Hz endpoint " << maxEndpointError << " length " << maxLengthError << " m\n";
        if (socket)
        {
            Check(maximumSocketError < 1e-5,"Socket differs from presented hand geometry");
            std::cout << "Socket " << hz << " Hz " << probes.size() << " vertices max error " << maximumSocketError << " m\n";
            Prefab::Save(assets,"HandRig.hprefab",authored,authored->GetEntityByUUID(123));
            TransformComponent placement;
            placement.Translation = {3,0,0};
            scene->Presentation() = authored->Presentation();
            auto copy = Prefab::Instantiate(assets,"HandRig.hprefab",*scene,placement);
            scene->Presentation().SceneReferred = false;
            session.Update(1.f/hz);
            const auto children = scene->GetChildren(copy.GetUUID());
            glm::vec3 copiedPosition;
            Check(children.size() == 1 && children[0] != 9901 &&
                  scene->JointAttachmentPosition(scene->GetEntityByUUID(children[0]),copiedPosition),
                  "Instantiated socket did not follow the remapped rig");
            scene->DestroyEntity(copy);
            auto& binding = socket.GetComponent<JointAttachmentComponent>();
            auto original = binding;
            binding.Joint = "missing";
            session.Update(1.f/hz);
            Check(scene->JointAttachmentError(socket).find("Missing") != std::string::npos,"Missing joint diagnostic");
            binding = original;
            binding.Rig = std::string(64,'0');
            session.Update(1.f/hz);
            Check(scene->JointAttachmentError(socket).find("Incompatible") != std::string::npos,"Incompatible rig diagnostic");
            Check(scene->BindJointAttachment(socket,original.Joint),"Rebinding after rig change");
            scene->DestroyEntity(ra);
            session.Update(1.f/hz);
            Check(!scene->IsEntityValid(9901) && !scene->IsEntityValid(9902),"Socket survived hierarchy retirement");
        }
        session.Stop();
    }
    auto wired = ReadAnimationPoseGraph(assets/"Directional.hskgraph");
    if (wired.Reach)
    {
        auto& graph = wired.Poses->Root;
        const auto reach = std::find_if(graph.Nodes.begin(),graph.Nodes.end(),[](const auto& node){return node.Op==PoseOp::Reach;});
        Check(reach!=graph.Nodes.end(),"Missing migrated IK operation");
        const std::string ikNode = reach->ID;
        const glm::vec3 aim(-.35f,1.28f,.18f), pole(-.7f,1.1f,-.1f);
        for (const char* pin : {"Target","Pole"})
        {
            wired.Parameters.push_back({pin,GraphParameterType::Target,0,{},{}});
            graph.Nodes.push_back({pin,PoseOp::Input,pin,PoseType::Target,{}});
            graph.Wires.push_back({std::string("wire-")+pin,pin,ikNode,pin});
        }
        wired.Reach->Space = ReachSpace::World;
        wired.Reach->TargetEntity = 91919;
        FileSystem::WriteFileAtomically(assets/"WiredIK.hskgraph",[&](auto& out){out << WriteSkeletalGraph(wired);});
        authored->GetEntityByUUID(123).GetComponent<MeshRendererComponent>().SkeletalGraph = "WiredIK.hskgraph";
        RuntimeSession playback;
        playback.Start(project,authored);
        auto scene = playback.GetScene();
        scene->Presentation().SceneReferred = false;
        auto rig = scene->GetEntityByUUID(123);
        playback.Update(1.f/60);
        Check(scene->SetAnimationGraphTarget(rig,"Target",aim) && scene->SetAnimationGraphTarget(rig,"Pole",pole),"Wired target writes");
        playback.Update(1.f/60);
        auto* evaluated = scene->AnimationGraph(rig,library->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted->Geometry);
        Check(evaluated && evaluated->InspectReach().HasLimb && evaluated->InspectReach().Target==aim &&
              evaluated->InspectReach().Pole==pole,"Post-contact IK failed to consume latched model-space parameters");
        const auto path = assets/"WiredIK.hskgraph";
        const auto accepted = WriteSkeletalGraph(wired);
        auto invalid = wired;
        invalid.Poses->Root.Wires.front().Source = "missing-producer";
        FileSystem::WriteFileAtomically(path,[&](auto& out){out << WriteSkeletalGraph(invalid);});
        library->Reload("WiredIK.hskgraph");
        playback.Update(1.f/60);
        auto& geometry = library->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted->Geometry;
        Check(scene->AnimationGraph(rig,geometry)==evaluated && !scene->AnimationGraphError(rig.GetUUID()).empty() &&
              evaluated->InspectReach().Target==aim,"Failed replacement retired the accepted typed instance");
        FileSystem::WriteFileAtomically(path,[&](auto& out){out << accepted;});
        library->Reload("WiredIK.hskgraph");
        playback.Update(1.f/60);
        Check(scene->AnimationGraph(rig,geometry)!=evaluated && scene->AnimationGraphError(rig.GetUUID()).empty(),
              "A repaired typed generation was not installed");
        playback.Stop();
        std::cout << "PASS: invalid typed reload retained instance and repair replaced it atomically\n";
        std::cout << "PASS: target and pole wires override a missing scene target at the post-contact boundary\n";
    }
    ScriptEngine::Shutdown();
}

static void CharacterStanceChecks(Hazel::RuntimeSession& session, const Hazel::Ref<Hazel::Scene>& scene,
                                 Hazel::Entity actor, Hazel::Entity rig, Hazel::SkeletalGraphPlayback* graph, unsigned hz)
{
    using namespace Hazel;
    const auto* physics=scene->GetPhysics3D();
    const auto socket=scene->GetEntityByUUID(9901);
    const glm::vec3 target(-.35f,1.28f,.18f);
    Ref<SkeletalLocalPose> raw;
    std::ofstream trace;
    if (const auto* directory=std::getenv("HAZEL_STANCE_TRACE"))
        trace.open(std::filesystem::path(directory)/("stance-"+std::to_string(hz)+".csv"));
    trace.precision(12);
    trace<<"scenario,frame,tick,capsule,requested,resolved,rootDelta,rootDriven,rawRoot,rawPelvis,postPelvis,pelvisOffset,mesh,leftTarget,leftAnchor,leftSupport,leftWeight,leftLengthError,rightTarget,rightAnchor,rightSupport,rightWeight,rightLengthError,handTarget,handInput,handOutput,socket,state,transition,cut,reachStatus\n";
    auto xyz=[&](auto v){trace<<v.x<<' '<<v.y<<' '<<v.z;};
    auto matrix=[&](const glm::mat4& m){
        for (int c=0;c<4;++c) for (int r=0;r<4;++r) trace<<(c || r ? " " : "")<<m[c][r];
    };
    for (int scenario=0;scenario<4;++scenario)
    {
        if (scenario!=3)
            scene->RequestCharacterTeleport(actor,scenario==2 ? glm::vec3(0,.02f,1.65f) :
                glm::vec3(-3.39f,.25f,1.3f),scenario==1 ? glm::pi<float>() : 0);
        scene->SetCharacterMove(actor,{0,0,-1},0);
        session.Update(1.f/30);
        if (scenario!=3) Check(scene->SetModelReach(rig,target,{-.7f,1.1f,-.1f},false) &&
              scene->SetAnimationGraphFloat(rig,"ReachWeight",1),"Set persistent hand target");
        if (scenario==2) scene->SetCharacterMove(actor,{0,0,-1},1.6f);
        glm::dvec3 settled{};
        std::array<glm::vec3,2> anchors{};
        uint64_t history=0;
        double maximumDrift=0, handError=0;
        for (unsigned frame=0;frame<32*hz;++frame)
        {
            session.Update(1.f/hz);
            auto pose=graph->Inspect();
            const auto& hand=graph->InspectReach();
            float offset=0;
            const auto& feet=*scene->InspectFeet(rig.GetUUID(),offset);
            const auto capsule=physics->Capsule(120);
            Scene::CharacterMotion motion;
            scene->GetCharacterMotion(actor,motion);
            if (scenario==2)
            {
                const float speed=glm::length(motion.ResolvedPlanar);
                scene->SetAnimationGraphParameter(rig,"Moving",GraphParameterType::Boolean,speed>.001f);
                scene->SetAnimationGraphFloat(rig,"Forward",glm::clamp(speed*60/1.6f,0.f,1.f));
            }
            if (frame==hz) {
                settled=capsule->Position;
                if (scenario<2) Check(std::abs(settled.x+3.39)<.002,"Gravity drove a supported capsule off the tread edge");
                anchors={feet[0].Anchor,feet[1].Anchor};
                history=scene->AnimationTransport(rig).Discontinuity;
            }
            if (frame>=hz)
            {
                maximumDrift=std::max(maximumDrift,glm::distance(settled,capsule->Position));
                handError=std::max(handError,double(glm::distance(hand.Solved[2],target)));
                Check(hand.HasTarget && hand.Target==target && hand.Status=="Reached","Obstruction interrupted model-space reach");
                Check(scene->AnimationTransport(rig).Discontinuity==history && !motion.RootDriven,
                      "Stationary hold invalidated the graph or changed root ownership");
                Check(std::abs(offset)<=graph->Graph().Definition.Feet->PelvisLimit,"Pelvis correction exceeded its rig bound");
                for (size_t side=0;side<2;++side) {
                    const auto& foot=feet[side];
                    Check(foot.Planted && foot.Anchor==anchors[side] && foot.LengthError<1e-5f,
                          "Stationary foot lost anchor or segment length");
                }
                const auto displayedCapsule=glm::mix(capsule->PreviousPosition,capsule->Position,double(physics->Clock().PresentationAlpha()));
                Check(glm::distance(glm::vec3(scene->GetRenderWorldTransform(rig)[3]),glm::vec3(displayedCapsule))<.0001f,
                      "Presented mesh separated from capsule");
                const auto socketModel=glm::inverse(scene->GetRenderWorldTransform(rig))*scene->GetRenderWorldTransform(socket)[3];
                Check(std::abs(glm::distance(glm::vec3(socketModel),target)-.045f)<.0001f,"Hand attachment detached");
            }
            graph->CaptureLocalPose(raw);
            const auto& models=graph->SampleLocalPose(*raw,nullptr,1);
            const auto track=graph->Graph().Feet->Pelvis;
            const auto rawRoot=models[0], rawPelvis=models[track];
            const auto* completed=scene->InspectCompletedPose(rig.GetUUID());
            Check(completed,"Character tick did not publish its pose");
            const auto postPelvis=graph->SampleLocalPose(*completed,nullptr,1)[track];
            const auto world=scene->GetWorldTransform(rig);
            const glm::vec3 correction=world*(postPelvis[3]-rawPelvis[3]);
            Check(glm::length(correction-glm::vec3(0,offset,0))<.00001f,
                  "Published pelvis accumulated or rotated the world-vertical correction");
            if (!trace.is_open()) continue;
            trace<<scenario<<','<<frame<<','<<physics->Clock().Ticks<<','; xyz(capsule->Position);
            trace<<','; xyz(motion.RequestedPlanar); trace<<','; xyz(motion.ResolvedPlanar);
            const auto delta=graph->RootDelta();
            trace<<','<<delta.Translation.x<<' '<<delta.Translation.y<<' '<<delta.Yaw<<','<<motion.RootDriven<<',';
            matrix(rawRoot); trace<<','; matrix(rawPelvis); trace<<','; matrix(postPelvis);
            trace<<','<<offset<<','; matrix(scene->GetRenderWorldTransform(rig));
            for (const auto& foot:feet) {trace<<',';xyz(foot.Target);trace<<',';xyz(foot.Anchor);trace<<','<<uint64_t(foot.Support)<<','<<foot.Influence<<','<<foot.LengthError;}
            trace<<',';xyz(hand.Target);trace<<',';xyz(hand.Original[2]);trace<<',';xyz(hand.Solved[2]);
            trace<<',';matrix(scene->GetRenderWorldTransform(socket));
            trace<<','<<pose.Active<<','<<pose.TransitionID<<','<<scene->AnimationTransport(rig).Discontinuity<<','<<hand.Status<<'\n';
        }
        const double lateral=std::abs(physics->Capsule(120)->Position.x+3.39);
        std::cout<<"Stance "<<scenario<<" at "<<hz<<" FPS: settled drift "<<maximumDrift
                 <<" m, hand error "<<handError<<" m, tread landing travel "<<(scenario<2 ? lateral : 0)<<" m"<<std::endl;
        Check(maximumDrift<.0001 && handError<.00002,"Sustained stationary contact drift");
        if (scenario<2) Check(lateral<.002,"Gravity drove a supported capsule off the tread edge");
    }
    const auto wall=physics->Capsule(120)->Position;
    scene->SetCharacterMove(actor,{0,0,1},1.6f);
    for (unsigned frame=0;frame<hz;++frame) session.Update(1.f/hz);
    Check(physics->Capsule(120)->Position.z>wall.z+1.5 && graph->InspectReach().Target==target,
          "Character did not resume unobstructed movement with its hand target");
}

static void CharacterFootPlacementChecks(const std::filesystem::path& folder, bool longHolds=false)
{
    using namespace Hazel;
    Resources::Configure(Resources::Defaults("CharacterFeet",{FileSystem::GetEnvironmentPath("HAZEL_RESOURCES"),
        FileSystem::GetEnvironmentPath("HAZEL_DOTNET"),FileSystem::GetEnvironmentPath("HAZEL_DATA")}));
    const auto project=Project::Load(folder/"CharacterCourse.hproj");
    Check(bool(project),"Private locomotion course missing");
    const auto assets=project->GetAssetRoot();
    auto library=CreateRef<ProjectAssets>(assets);
    auto authored=CreateRef<Scene>();
    authored->SetAssets(library);
    Check(SceneSerializer(authored).DeserializeText(FileDocument::Read(assets/"CharacterCourse.hazel"),false,
          ResourceLoading::MetadataOnly),"Locomotion course deserialize");
    authored->DestroyEntity(authored->GetPrimaryCameraEntity());
    if (auto hud=authored->GetEntityByUUID(9500)) authored->DestroyEntity(hud);
    authored->GetEntityByUUID(120).GetComponent<TransformComponent>().Translation={0,0,3.24f};
    for (auto id : {120,121}) authored->GetEntityByUUID(id).RemoveComponent<ScriptComponent>();
    ScriptEngine::Init(assets/"Scripts/CharacterCourse.dll");
    glm::dvec3 referencePosition(0);
    for (const unsigned hz : {60,30,120})
    {
        RuntimeSession session;
        session.Start(project,authored);
        auto scene=session.GetScene();
        scene->Presentation().SceneReferred=false;
        auto actor=scene->GetEntityByUUID(120), rig=scene->GetEntityByUUID(123);
        auto other=scene->GetEntityByUUID(124);
        auto mesh=library->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted;
        auto* graph=scene->AnimationGraph(rig,mesh->Geometry);
        Check(graph && graph->Graph().PostContact==std::vector<PoseOp>{PoseOp::Feet,PoseOp::Reach},
              "Course must compile ordered foot and hand operations");
        Check(scene->SetAnimationGraphFloat(other,"FootPlacementWeight",0),"Independent foot weight");
        scene->SetCharacterRootMotion(actor,false);
        if (longHolds)
        {
            CharacterStanceChecks(session,scene,actor,rig,graph,hz);
            session.Stop();
            continue;
        }
        unsigned plants=0, swings=0, air=0;
        float lengthError=0, contactError=0, maxPelvis=0, maxDrift=0;
        std::array<glm::vec3,2> lastOffset{};
        std::array<uint64_t,2> lastSupport{};
        std::set<std::string> states;
        Ref<const GeometryData> previousGeometry;
        float largestPoseStep=0,phaseError=0;
        std::string lastEdge;
        for (unsigned frame=0;frame<8*hz;++frame)
        {
            const unsigned second=frame/hz;
            if (frame%hz==0)
            {
                const bool moving=second>=1 && second<=5;
                scene->SetCharacterMove(actor,{1,0,0},moving ? 1.6f : 0);
                scene->SetAnimationGraphFloat(rig,"Side",moving && second==1 ? 1 : 0);
                scene->SetAnimationGraphFloat(rig,"Forward",moving && second>1 ? 1 : 0);
                scene->SetAnimationGraphParameter(rig,"Moving",GraphParameterType::Boolean,moving);
                scene->SetAnimationGraphParameter(rig,"Run",GraphParameterType::Boolean,second>=2 && second<=4);
                scene->SetAnimationGraphParameter(rig,"Sprint",GraphParameterType::Boolean,second==3);
                if (second==4) Check(scene->RequestCharacterJump(actor),"Queue jump");
                if (second==6) scene->RequestCharacterTeleport(actor,{0,.05f,3},0);
            }
            session.Update(1.f/hz);
            const auto sample=graph->Inspect();
            const auto& definition=graph->Graph().Definition;
            states.insert(definition.States.at(sample.Active).ID);
            if (hz==60)
            {
                auto geometry=scene->PosedGeometry(rig,mesh->Geometry);
                if (previousGeometry && frame!=6*hz && frame!=6*hz+1)
                    for (size_t v=0;v<geometry->Vertices.size();++v)
                        largestPoseStep=std::max(largestPoseStep,glm::distance(geometry->Vertices[v].Position,
                                                             previousGeometry->Vertices[v].Position));
                previousGeometry=geometry;
            }
            if (sample.Transitioning && sample.TransitionID!=lastEdge)
            {
                const auto edge=std::find_if(definition.Transitions.begin(),definition.Transitions.end(),
                    [&](const auto& e){return e.ID==sample.TransitionID;});
                if (edge!=definition.Transitions.end() && edge->MatchPhase)
                {
                    const auto phase=[&](unsigned state,double seconds) {
                        return (seconds-definition.States[state].Start)/graph->Graph().Clips[state]->Info().Duration;
                    };
                    phaseError=std::max(phaseError,float(std::abs(std::remainder(
                        phase(edge->From,sample.SourceTime)-phase(edge->To,sample.DestinationTime),1.))));
                }
            }
            lastEdge=sample.TransitionID;
            float pelvis=0;
            const auto* feet=scene->InspectFeet(rig.GetUUID(),pelvis);
            Check(feet,"Missing Foot Placement diagnostics");
            maxPelvis=std::max(maxPelvis,std::abs(pelvis));
            Scene::CharacterMotion motion;
            scene->GetCharacterMotion(actor,motion);
            for (size_t i=0;i<2;++i)
            {
                const auto& foot=(*feet)[i];
                if (motion.Ground!=CapsuleState3D::Support::Grounded)
                {
                    Check(!foot.Support && foot.Influence==0,"Airborne foot anchor persisted");
                    ++air;
                }
                if (!foot.Planted && foot.Sampled) ++swings;
                if (!foot.Planted || foot.Influence<.999f) { lastSupport[i]=0; continue; }
                ++plants;
                const glm::vec3 offset=foot.Solved[2]-glm::vec3(scene->GetWorldTransform(scene->GetEntityByUUID(foot.Support))[3]);
                if (lastSupport[i]==uint64_t(foot.Support))
                    maxDrift=std::max(maxDrift,glm::distance(lastOffset[i],offset));
                lastOffset[i]=offset; lastSupport[i]=foot.Support;
                lengthError=std::max(lengthError,foot.LengthError);
                contactError=std::max(contactError,foot.ContactError);
            }
        }
        const auto* physics=scene->GetPhysics3D();
        Check(physics->Clock().Ticks==480,"Foot placement altered fixed timing");
        const auto position=physics->Capsule(actor.GetUUID())->Position;
        if (hz==60) referencePosition=position;
        Check(glm::distance(position,referencePosition)<.0001,"Cadence changed final settlement");
        std::cout << "Feet " << hz << " Hz planted " << plants << " swing " << swings << " airborne " << air
            << " endpoint_m " << contactError << " length_m " << lengthError << " pelvis_m " << maxPelvis
            << " surface_step_m " << maxDrift << " states";
        for (const auto& state : states) std::cout << " " << state;
        std::cout << std::endl;
        std::cout << "Gait entry " << hz << " Hz max normalized difference " << phaseError
            << " maximum presented vertex step_m " << largestPoseStep << std::endl;
        Check(phaseError<.08f,"Gait entry lost the source cycle phase");
        Check(plants && air && swings && lengthError<.0003f && maxPelvis<=.141f,"Foot placement contact or reach envelope");
        for (auto required : {"idle","locomotion","run","sprint","takeoff","airborne","land"})
            Check(states.count(required)!=0,"Course missed a required locomotion state");
        // The translating support carries a stationary capsule through a full cycle.
        const auto platform=physics->MovingBody(902);
        Check(platform && scene->RequestCharacterTeleport(actor,platform->Current+glm::vec3(0,.27f,0),0),"Platform fixture");
        scene->SetCharacterMove(actor,{0,0,0},0);
        std::array<glm::vec3,2> anchors{}, solvedOffsets{};
        std::array<bool,2> anchored{};
        float platformDrift=0, platformCarry=0, idleSpeed=0;
        unsigned lockedSamples=0;
        for (unsigned frame=0;frame<2*hz;++frame)
        {
            session.Update(1.f/hz);
            Scene::CharacterMotion motion;
            scene->GetCharacterMotion(actor,motion);
            platformCarry+=glm::length(motion.SupportDisplacement);
            float pelvis=0;
            const auto& feet=*scene->InspectFeet(rig.GetUUID(),pelvis);
            for (size_t i=0;i<2;++i)
            {
                if (feet[i].Support!=902 || feet[i].Influence<.999f || !feet[i].Planted) { anchored[i]=false; continue; }
                const auto offset=feet[i].Solved[2]-platform->Current;
                if (anchored[i] && anchors[i]==feet[i].Anchor)
                    platformDrift=std::max(platformDrift,glm::distance(offset,solvedOffsets[i]));
                else { anchors[i]=feet[i].Anchor; solvedOffsets[i]=offset; }
                idleSpeed=std::max(idleSpeed,float(graph->ParameterValue("ResolvedSpeed")));
                anchored[i]=true;
                ++lockedSamples;
            }
        }
        std::cout << "Platform " << hz << " Hz locks " << lockedSamples << " drift_m " << platformDrift
            << " resolved_mps " << idleSpeed << " sampled_carry_m " << platformCarry << std::endl;
        Check(lockedSamples>hz && platformCarry>.3f && platformDrift<.025f && idleSpeed<.025f,
              "Translating support changed the idle gait or lost its foot anchors");
        // Place the capsule above the baked course surfaces, then let Jolt settle it.
        struct SurfaceCase { const char* Name; glm::vec3 Start; bool Inclined; };
        const std::array<SurfaceCase,3> terrain{{
            {"stairs",{6.5f,.36f,0},false},{"split",{-3.67f,.25f,1.3f},false},
            {"slope",{1.6f,1.08f,-4.65f},true}
        }};
        for (const auto& surface : terrain)
        {
            Check(scene->RequestCharacterTeleport(actor,surface.Start,0),"Terrain teleport");
            const auto beforeTeleport=physics->Clock().Ticks;
            unsigned contacts=0;
            float normalError=0,heightError=0;
            for (unsigned frame=0;frame<hz;++frame)
            {
                session.Update(1.f/hz);
                if (physics->Clock().Ticks==beforeTeleport) continue;
                float offset=0;
                for (const auto& foot : *scene->InspectFeet(rig.GetUUID(),offset))
                {
                    if (!foot.Planted || foot.Influence<.999f) continue;
                    const auto normal=surface.Inclined ? glm::normalize(glm::vec3(0,1,1.2495f/2.35f)) : glm::vec3(0,1,0);
                    normalError=std::max(normalError,glm::length(foot.Normal-normal));
                    const auto hit=physics->RayCast(foot.Target+glm::vec3(0,.25f,0),{0,-.8f,0},{CollisionSolid3D,actor.GetUUID()});
                    Check(bool(hit),"Lost the contact surface beneath a planted target");
                    heightError=std::max(heightError,std::abs(glm::dot(foot.Solved[2]-hit->Position,hit->Normal)-graph->Graph().Definition.Feet->Sole));
                    ++contacts;
                }
            }
            std::cout << surface.Name << " " << hz << " Hz contacts " << contacts << " normal_vector_error "
                << normalError << " sole_height_error_m " << heightError << std::endl;
            Check(contacts && normalError<.06f && heightError<.065f,"Terrain contact height or normal disagrees");
        }
        Check(scene->RequestCharacterRestart(actor),"Reset after moving contact");
        for (unsigned j=0;j<3;++j) session.Update(1.f/hz);
        float pelvis=0;
        for (const auto& foot : *scene->InspectFeet(rig.GetUUID(),pelvis))
            Check(foot.Support!=902,"Reset kept the old platform anchor");
        Check(scene->SetAnimationGraphFloat(rig,"FootPlacementWeight",0),"Foot weight override");
        for (unsigned j=0;j<3;++j) session.Update(1.f/hz);
        for (const auto& foot : *scene->InspectFeet(rig.GetUUID(),pelvis))
            Check(!foot.Support && foot.Influence==0,"Zero influence retained a foot lock");
        // Block a persistent intent on the known slide wall; carry and recovery
        // have their own channels and cannot make the graph report a walking speed.
        Check(scene->RequestCharacterTeleport(actor,{0,.02f,1.6f},0),"Wall placement");
        for (unsigned j=0;j<hz/4;++j) session.Update(1.f/hz);
        scene->SetCharacterMove(actor,{0,0,-1},2);
        for (unsigned j=0;j<hz;++j) session.Update(1.f/hz);
        Scene::CharacterMotion blocked;
        scene->GetCharacterMotion(actor,blocked);
        Check(blocked.Blocked && glm::length(blocked.RequestedPlanar)>.02f &&
              graph->ParameterValue("ResolvedSpeed")<.02,"Blocked motion drove gait speed");
        Check(scene->RequestCharacterTeleport(actor,{0,.02f,-6.15f},0),"Ledge placement");
        for (unsigned j=0;j<hz/4;++j) session.Update(1.f/hz);
        Scene::CharacterMotion beforeDrop;
        scene->GetCharacterMotion(actor,beforeDrop);
        scene->SetCharacterMove(actor,{0,0,-1},1.5f);
        scene->SetAnimationGraphParameter(rig,"Moving",GraphParameterType::Boolean,1);
        bool fell=false,landed=false;
        for (unsigned j=0;j<2*hz;++j)
        {
            session.Update(1.f/hz);
            const auto& name=graph->Graph().Definition.States[graph->Inspect().Active].ID;
            fell |= name=="airborne";
            landed |= fell && name=="land";
        }
        Scene::CharacterMotion afterDrop;
        scene->GetCharacterMotion(actor,afterDrop);
        Check(fell && landed && afterDrop.JumpTick==beforeDrop.JumpTick && afterDrop.LandTick>beforeDrop.LandTick,
              "Walk-off ledge did not fall and land independently of jump");
        scene->RequestCharacterRestart(actor);
        scene->SetAnimationGraphParameter(rig,"Moving",GraphParameterType::Boolean,0);
        if (hz==60)
        {
            for (float weight : {0.f,1.f,1.f,0.f})
            {
                scene->SetAnimationGraphFloat(rig,"FootPlacementWeight",weight);
                std::vector<double> times;
                for (unsigned frame=0;frame<240;++frame)
                {
                    auto start=std::chrono::steady_clock::now();
                    session.Update(1.f/hz);
                    const auto us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
                    if (frame>=40) times.push_back(us);
                }
                std::sort(times.begin(),times.end());
                std::cout << "Course tick foot weight " << weight << " median_us " << times[100] << " p95_us " << times[190] << std::endl;
            }
        }
        session.Stop();
    }
    ScriptEngine::Shutdown();
}
