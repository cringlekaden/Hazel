#include "EditorCharacterContactChecks.h"

void CharacterCourseWorkflow()
{
    if (m_CharacterCourseQueued) return;
    m_CharacterCourseQueued = true;
    Application::Get().SubmitToMainThread([this] {
        auto& editor = m_Editor;
        const bool relaunch = std::getenv("HAZEL_TEST_CHARACTER_RELAUNCH");
        if (!relaunch)
            Check(editor.OpenProject(m_Directory / "CharacterCourse.hproj"), "Cannot open Character Course");
        Check(bool(editor.m_EditorScene), "Character Course relaunch did not open its scene");
        auto actor = editor.m_EditorScene->GetEntityByUUID(120);
        Check(actor && actor.HasComponent<CharacterControllerComponent>(), "Character Course has no player");
        Check(editor.m_SceneHierarchyPanel.SetSelectedEntity(actor), "Cannot select the player");
        if (!relaunch)
        {
            Check(editor.SaveScene(), "Cannot save Character Course");
            editor.m_Authoring->FlushWorkspace();
        }

        const auto mesh = editor.m_EditorScene->GetAssets()->Mesh(editor.m_EditorScene->GetEntityByUUID(123).GetComponent<MeshRendererComponent>().Mesh).Accepted;
        Check(bool(mesh), "Course has no accepted character mesh");
        auto& session = editor.m_RuntimeSession;
        const auto* outputName = std::getenv("HAZEL_TEST_CHARACTER_RECORD");
        const std::filesystem::path output = outputName ? outputName : "";
        const bool fullCourse = outputName || std::getenv("HAZEL_TEST_CHARACTER_FULL_COURSE");
        std::ofstream trace;
        if (outputName)
        {
            Check(MetalEditorTest(), "Character Course recording requires Metal readback");
            std::filesystem::create_directories(output);
            trace.open(output / "frames.tsv");
            trace << "frame\tcheckpoint\tx\ty\tz\tspeed\tground\tstate\tdestination\tweight\tjump\tland\tceiling\n";
        }

        FramebufferSpecification spec;
        spec.Width = outputName ? 960 : 640;
        spec.Height = outputName ? 540 : 360;
        spec.Attachments = {FramebufferTextureFormat::RGBA16F, FramebufferTextureFormat::RED_INTEGER,
                            MetalEditorTest() ? FramebufferTextureFormat::DEPTH32F : FramebufferTextureFormat::Depth};
        const auto target = EditorTestTarget(spec);
        unsigned frame = 0;
        std::vector<char> rgb(size_t(spec.Width) * spec.Height * 3);
        auto draw = [&](Scene& scene, float seconds = 1.f / 24) {
            target->Bind();
            target->ClearEditor(scene.Presentation().Background);
            target->ClearAttachment(1, -1);
            session.Update(Timestep(seconds));
            target->Unbind();
            if (!outputName) CompleteEditorTarget(target);
        };
        auto record = [&](Scene& scene, Entity player, const char* label) {
            if (!outputName) return;
            Ref<const FramebufferReadback> image;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!image || !image->Completed)
            {
                target->Poll();
                if (!image) image = target->Submit();
                Check(std::chrono::steady_clock::now() < deadline, "Character Course readback timed out");
                std::this_thread::yield();
            }
            Check(image->Error.empty() && image->Color.size() * 3 == rgb.size(), "Character Course lost rendered color");
            for (size_t y = 0; y < spec.Height; ++y)
                for (size_t x = 0; x < spec.Width; ++x)
                {
                    const auto& pixel = image->Color[(spec.Height - y - 1) * spec.Width + x];
                    for (int channel = 0; channel < 3; ++channel)
                    {
                        const auto linear = std::clamp(pixel[channel], 0.f, 1.f);
                        const auto srgb = linear <= .0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.f / 2.4f) - .055f;
                        rgb[(y * spec.Width + x) * 3 + size_t(channel)] = char(std::lround(srgb * 255));
                    }
                }
            const auto& capsule = *scene.GetPhysics3D()->Capsule(player.GetUUID());
            Scene::CharacterMotion motion;
            Check(scene.GetCharacterMotion(player, motion), "Missing course motion");
            const auto* graph = scene.AnimationGraph(scene.GetEntityByUUID(123), mesh->Geometry);
            Check(graph && graph->Graph().Definition.HasAirborne(), "Course graph failed to compile");
            const auto sample = graph->Inspect();
            const auto& states = graph->Graph().Definition.States;
            trace << frame << '\t' << label << '\t' << capsule.Feet.x << '\t' << capsule.Feet.y << '\t' << capsule.Feet.z
                  << '\t' << sample.Speed << '\t' << int(capsule.Ground) << '\t' << states[sample.Active].Name << '\t'
                  << (sample.Transitioning ? states[sample.Destination].Name : "-") << '\t'
                  << sample.Weight << '\t' << motion.JumpTick << '\t' << motion.LandTick << '\t'
                  << unsigned(capsule.RecentCeilingTicks) << '\n';
            std::ofstream file(output / ("frame-" + std::to_string(1000 + frame++) + ".ppm"), std::ios::binary);
            file << "P6\n" << spec.Width << ' ' << spec.Height << "\n255\n";
            file.write(rgb.data(), rgb.size());
            Check(bool(file), "Could not write native Character Course frame");
        };

        if (std::getenv("HAZEL_TEST_MANAGED_LOCOMOTION"))
        {
            Check(editor.OnScenePlay(true),editor.m_ActionError);
            auto live=session.GetScene();
            auto primary=live->GetEntityByUUID(120), secondary=live->GetEntityByUUID(121);
            auto* first=live->AnimationGraph(live->GetEntityByUUID(123),mesh->Geometry);
            auto* second=live->AnimationGraph(live->GetEntityByUUID(124),mesh->Geometry);
            Check(first && second && first!=second,"Managed course has no independent graph pair");
            auto* window=static_cast<GLFWwindow*>(Input::NativeWindow());
            glfwFocusWindow(window);
            glfwPollEvents();
            session.Resize(spec.Width,spec.Height);
            session.ResizeFramebuffer(spec.Width,spec.Height);
            session.SetRenderTarget(target);
            session.SetInput({320,180},true);
            auto key=[&](int code,bool held) {
                _glfwInputKey(window,code,glfwGetKeyScancode(code),held ? GLFW_PRESS : GLFW_RELEASE,0);
            };
            auto tap=[&](KeyCode code) { KeyPressedEvent event(code,false); session.SubmitUIEvent(event,{320,180},true); };
            if (const char* path=std::getenv("HAZEL_MANAGED_STANCE"))
            {
                auto rig=live->GetEntityByUUID(123);
                std::ofstream out(path);
                out.precision(12);
                out<<"case,frame,tick,x,y,z,requestX,requestZ,resolvedX,resolvedZ,meshX,meshZ,socketX,socketY,socketZ,handError,reach,correction,state,cut,cameraX,cameraZ\n";
                for (int test=0;test<4;++test)
                {
                    if (test!=3) live->RequestCharacterTeleport(primary,test==2 ? glm::vec3(0,.02f,2.6f) :
                        glm::vec3(test==0 ? -3.67f : -3.39f,.25f,1.3f),0);
                    draw(*live);
                    if (test==1 || test==2) { tap(Key::I); draw(*live); }
                    if (test!=3) tap(Key::I);
                    if (test!=3) tap(Key::T);
                    if (test==2) key(GLFW_KEY_W,true);
                    if (test==3) key(GLFW_KEY_W,false);
                    for (unsigned frame=0;frame<1920;++frame)
                    {
                        draw(*live);
                        const auto* physics=live->GetPhysics3D();
                        auto pos=physics->Capsule(primary.GetUUID())->Position;
                        const auto display=live->GetRenderWorldTransform(rig)[3];
                        const auto socket=live->GetRenderWorldTransform(live->GetEntityByUUID(9901))[3];
                        const auto camera=live->GetRenderWorldTransform(live->GetPrimaryCameraEntity())[3];
                        const auto& reach=first->InspectReach();
                        float correction=0;
                        live->InspectFeet(rig.GetUUID(),correction);
                        Scene::CharacterMotion m;
                        live->GetCharacterMotion(primary,m);
                        if (frame>75)
                        {
                            Check(reach.HasTarget && reach.Status=="Reached" && reach.Residual<.00002f,
                                  "Managed reach changed during a sustained stance");
                            if (test==1) Check(std::abs(pos.x+3.39)<.002,"Managed idle character drifted off supported edge");
                            if (test>=2) Check(std::abs(pos.z-1.28)<.003,"Managed character moved through or away from the wall");
                        }
                        out<<test<<','<<frame<<','<<physics->Clock().Ticks<<','<<pos.x<<','<<pos.y<<','<<pos.z
                           <<','<<m.RequestedPlanar.x<<','<<m.RequestedPlanar.z<<','<<m.ResolvedPlanar.x<<','<<m.ResolvedPlanar.z
                           <<','<<display.x<<','<<display.z<<','<<socket.x<<','<<socket.y<<','<<socket.z
                           <<','<<reach.Residual<<','<<reach.Status<<','<<correction<<','<<first->Inspect().Active
                           <<','<<live->AnimationTransport(rig).Discontinuity<<','<<camera.x<<','<<camera.z<<'\n';
                    }
                }
                editor.OnSceneStop();
                m_Done=true;
                Application::Get().Close();
                return;
            }
            Check(live->RequestCharacterTeleport(primary,{0,.01f,22},0),"Cannot place actor on sprint runway");
            std::set<std::string> states;
            double fastest=0, side=0;
            for (unsigned frame=0;frame<220;++frame)
            {
                switch (frame)
                {
                    case 8: key(GLFW_KEY_W,true); break;
                    case 39: key(GLFW_KEY_LEFT_SHIFT,true); break;
                    case 93: tap(Key::Space); break;
                    case 137: key(GLFW_KEY_LEFT_SHIFT,false); break;
                    case 150: key(GLFW_KEY_W,false); break;
                    case 159: tap(Key::F); break;
                    case 165: key(GLFW_KEY_RIGHT,true); break;
                    case 197: key(GLFW_KEY_RIGHT,false); break;
                }
                draw(*live,1.f/60);
                states.insert(first->Graph().Definition.States[first->Inspect().Active].ID);
                fastest=std::max(fastest,first->ParameterValue("ResolvedSpeed"));
                side=std::max(side,second->ParameterValue("Side"));
            }
            Scene::CharacterMotion a,b;
            Check(live->GetCharacterMotion(primary,a) && live->GetCharacterMotion(secondary,b),"Missing managed motion");
            std::cout << "Managed course fastest " << fastest << " m/s secondary side " << side
                << " jump/land " << a.JumpTick << "/" << a.LandTick << " states";
            for (const auto& state : states) std::cout << " " << state;
            std::cout << std::endl;
            for (auto state : {"idle","locomotion","run","sprint","takeoff","airborne","land"})
                Check(states.count(state)!=0,"Managed keyboard drive missed a state");
            Check(fastest>5.5 && side>.9 && !a.RootDriven && b.RootDriven && a.JumpTick && a.LandTick>a.JumpTick,
                  "Managed movement policy or cadence failed");
            Check(first->FootInfluence()==0 && second->FootInfluence()==1,"Per-actor foot comparison key failed");
            editor.OnSceneStop();
            GraphGraphicsValid("Managed character Play");
            std::cout << "PASS keyboard, public C# script, two controller policies and per-instance Foot Placement\n";
            m_Done=true;
            Application::Get().Close();
            return;
        }

        if (std::getenv("HAZEL_TEST_DIRECTIONAL_EDITOR"))
        {
            const auto authored = editor.m_EditorScene;
            auto rig = authored->GetEntityByUUID(123);
            // A bad sibling must leave real, pickable geometry in the open editor view.
            auto &rigPath = rig.GetComponent<MeshRendererComponent>().Mesh;
            const auto acceptedPath = rigPath;
            rigPath.clear();
            auto hand = authored->GetEntityByUUID(9901);
            auto missing = authored->CreateEntity("Recovery control");
            missing.AddComponent<MeshRendererComponent>().Mesh = "Missing/Recovery.hmesh";
            NavigationCamera camera(45, float(spec.Width) / spec.Height, .1f, 1000);
            camera.SetNavigation(EditorNavigation::Orbit);
            camera.RestoreOrbit(glm::vec3(authored->GetRenderWorldTransform(rig)[3]) + glm::vec3(0, 1, 0),
                                .2f, .2f, 5);
            camera.SetViewportSize(float(spec.Width), float(spec.Height));
            SceneRenderView recoveryView;
            target->Bind();
            target->ClearEditor(authored->Presentation().Background);
            target->ClearAttachment(1, -1);
            authored->OnUpdateEditor(0, camera, &recoveryView, target);
            if (MetalEditorTest()) { target->Unbind(); CompleteEditorTarget(target); }
            size_t picked = 0;
            for (int y = 12; y < int(spec.Height); y += 24)
                for (int x = 12; x < int(spec.Width); x += 24)
                {
                    const int id = target->ReadPixel(1, x, y);
                    if (id < 0) continue;
                    Entity hit(static_cast<entt::entity>(id), authored.get());
                    if (hit.HasComponent<MeshRendererComponent>()) ++picked;
                }
            if (!MetalEditorTest()) target->Unbind();
            Check(picked && authored->RenderError().find("Missing/Recovery.hmesh") != std::string::npos,
                  "Missing binding erased native 3D picking or its repair diagnostic");
            Check(!authored->JointAttachmentError(hand).empty(), "Unassigned rig lost its socket diagnostic");
            rig.GetComponent<MeshRendererComponent>().Mesh = acceptedPath;
            authored->DestroyEntity(missing);
            std::cout << "PASS: open editor retained " << picked << " mesh ID samples with a missing sibling\n";
            auto socket = authored->GetEntityByUUID(9901);
            Check(socket && editor.m_SceneHierarchyPanel.SetSelectedEntity(socket), "Cannot inspect hand socket");
            auto& panel = editor.m_Authoring->m_SkeletalGraph;
            panel.Open(authored->GetAssets(), rig.GetComponent<MeshRendererComponent>().SkeletalGraph);
            const auto definition = panel.CopyDraftText();
            panel.Save(mesh);
            Check(panel.m_Preview && panel.m_Draft.Reach && panel.CopyDraftText() == definition,
                  "Editor changed directional graph or reach during save");
            Check(panel.m_Preview->SetFloat("Side", .5f) && panel.m_Preview->SetFloat("Forward", -.25f),
                  "Preview rejected directional inputs");
            panel.m_Playing = true;
            panel.Tick(1. / 30);
            panel.m_Playing = false;
            if (const auto* replacement = std::getenv("HAZEL_TEST_CHARACTER_REIMPORT_GLB"))
            {
                const auto assets = authored->GetAssets();
                const auto manifest = ReadImport(assets->Root() / mesh->Definition.Import);
                const auto binding = rig.GetComponent<MeshRendererComponent>().Mesh;
                const auto snapshot = SceneSerializer(authored).CaptureAuthoredState();
                panel.RefreshCharacter(mesh);
                const auto oldPreview = panel.m_Preview;
                std::filesystem::copy_file(replacement, assets->Root() / manifest.Source,
                                           std::filesystem::copy_options::overwrite_existing);
                auto& owner = *editor.m_Authoring;
                Check(owner.StartImport(true, mesh->Definition.Import), owner.m_ImportError);
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(40);
                while (owner.m_Tools.Busy())
                {
                    owner.PollTools();
                    Check(std::chrono::steady_clock::now() < deadline, "Timed out replacing course generation");
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                Check(owner.m_Report.Success, owner.m_Report.Output);
                const auto next = assets->Mesh(binding).Accepted;
                Check(next && next->Generation != mesh->Generation, "Compatible reimport retained old generation");
                panel.RefreshCharacter(next);
                Check(panel.m_Preview != oldPreview && panel.m_PreviewRig == next->Geometry.Skeleton &&
                      panel.m_Preview->Graph().ReachChain && panel.CopyDraftText() == definition &&
                      SceneSerializer(authored).CaptureAuthoredState() == snapshot,
                      "Open graph, IK or authored bindings failed during compatible generation replacement: " + panel.m_Error);
                const std::filesystem::path external = "Replacement.hclips";
                const auto writeLibrary = [&](const MeshAsset& source) {
                    const auto& bytes = source.Geometry.SkeletalBytes;
                    FileSystem::WriteFileAtomically(assets->Root() / external, [&](auto& out) {
                        out << "HZCLIP01" << AssetHash(bytes) << bytes;
                    });
                    assets->Reload(external);
                };
                writeLibrary(*mesh);
                auto& state = panel.m_Draft.States.front();
                state.Name += " draft";
                state.ClipMesh = external;
                panel.m_Dirty = true;
                const auto draft = panel.CopyDraftText();
                panel.Compile(*next);
                panel.OpenClip(panel.m_Preview->Graph().Clips.front(), state, external);
                panel.m_ClipPreview->Seek(.1);
                const auto oldClip = panel.m_InspectedClip;
                panel.m_MarkersDirty = true;
                writeLibrary(*next);
                panel.RefreshCharacter(next);
                Check(panel.m_InspectedClip != oldClip && panel.m_Preview->Graph().Clips.front() == panel.m_InspectedClip &&
                      panel.CopyDraftText() == draft && panel.m_Dirty && panel.m_MarkersDirty &&
                      std::abs(panel.m_ClipPreview->Time() - .1) < 1e-8,
                      "External clip replacement lost a draft, stale playback or timeline position: " + panel.m_Error);
                const auto goodClip = panel.m_InspectedClip;
                FileSystem::WriteFileAtomically(assets->Root() / external, [&](auto& out) { out << "invalid"; });
                assets->Reload(external);
                panel.RefreshCharacter(next);
                Check(!panel.m_Error.empty() && panel.m_InspectedClip == goodClip &&
                      panel.m_Preview->Graph().Clips.front() == goodClip && panel.CopyDraftText() == draft &&
                      panel.m_MarkersDirty, "Rejected clip library destroyed an accepted preview or draft");
                writeLibrary(*next);
                panel.RefreshCharacter(next);
                Check(panel.m_Error.empty(), "Repaired clip library did not recover: " + panel.m_Error);
                panel.Open(assets, rig.GetComponent<MeshRendererComponent>().SkeletalGraph);
                std::cout << "PASS: open graph and clip preview followed external clip replacement, rejection and retry with draft and timeline intact\n";
                std::cout << "PASS: compatible skinned geometry and clip reimport refreshed the open graph and IK preview\n";
            }
            const auto saved = SceneSerializer(authored).SerializeText();
            for (unsigned play = 0; play < 2; ++play)
            {
                Check(editor.OnScenePlay(true), editor.m_ActionError);
                session.SetRenderTarget(target);
                const auto playing = session.GetScene();
                for (unsigned tick = 0; tick < 12; ++tick) draw(*playing, 1.f / 60);
                glm::vec3 hand;
                Check(playing->JointAttachmentPosition(playing->GetEntityByUUID(9901), hand),
                      "Editor Play did not publish hand socket");
                editor.OnSceneStop();
                Check(editor.m_ActiveScene == authored && SceneSerializer(authored).SerializeText() == saved,
                      "Play/Stop modified authored directional scene");
            }
            std::cout << "PASS: directional graph save, preview inputs, socket selection and repeated Play/Stop\n";
            m_Done = true;
            Application::Get().Close();
            return;
        }
        if (std::getenv("HAZEL_TEST_COURSE_BODIES"))
        {
            auto authored = editor.m_EditorScene;
            auto cargo = authored->GetEntityByUUID(904);
            Check(cargo && editor.m_SceneHierarchyPanel.SetSelectedEntity(cargo), "Cannot inspect authored cargo");
            const auto saved = SceneSerializer(authored).SerializeText();
            for (unsigned play = 0; play < 2; ++play)
            {
                Check(editor.OnScenePlay(true), editor.m_ActionError);
                session.SetRenderTarget(target);
                for (unsigned tick = 0; tick < 45; ++tick) draw(*session.GetScene(), 1.f / 60);
                const auto script = ScriptEngine::GetEntityScriptInstance(904);
                Check(script && script->GetFieldValue<int>("Queries") == 3 &&
                      script->GetFieldValue<int>("Contacts") == 1, "Editor cargo failed to launch or land");
                editor.OnSceneStop();
                Check(editor.m_ActiveScene == authored && SceneSerializer(authored).SerializeText() == saved,
                      "Play/Stop changed authored cargo");
            }
            std::cout << "PASS: cargo inspector selection, save, two Play/Stop cycles and managed landing\n";
            m_Done = true;
            Application::Get().Close();
            return;
        }
        if (const auto* contacts = std::getenv("HAZEL_TEST_CHARACTER_CONTACTS"))
        {
            RecordCharacterContacts(contacts, target, draw, record, bool(outputName));
            m_Done = true;
            Application::Get().Close();
            return;
        }

        if (std::getenv("HAZEL_TEST_CHARACTER_ROOT"))
        {
            const bool extract = !std::getenv("HAZEL_TEST_CHARACTER_IN_PLACE");
            if (!relaunch)
            {
                auto& panel = editor.m_Authoring->m_SkeletalGraph;
                const auto path = m_Directory / "Assets/CharacterCourse.hskgraph";
                panel.Open(editor.m_EditorScene->GetAssets(), path);
                const auto expected = panel.CopyDraftText();
                panel.Save(mesh);
                panel.Open(editor.m_EditorScene->GetAssets(), path);
                Check(panel.CopyDraftText() == expected, "Native authoring lost clip root policies on save");
            }
            const bool gait = std::getenv("HAZEL_TEST_CHARACTER_GAIT");
            const auto authoredFeet = actor.GetComponent<TransformComponent>().Translation;
            auto camera = editor.m_EditorScene->GetPrimaryCameraEntity();
            const auto authoredCamera = camera.GetComponent<TransformComponent>().Translation;
            if (gait)
            {
                actor.GetComponent<TransformComponent>().Translation.x += 4.8f;
                camera.GetComponent<TransformComponent>().Translation.x += 4.8f;
            }
            Check(editor.OnScenePlay(true), editor.m_ActionError);
            actor.GetComponent<TransformComponent>().Translation = authoredFeet;
            camera.GetComponent<TransformComponent>().Translation = authoredCamera;
            auto live = session.GetScene();
            const auto player = live->GetEntityByUUID(120);
            const auto rig = live->GetEntityByUUID(123);
            auto* playback = live->AnimationGraph(rig, mesh->Geometry);
            Check(playback && playback->Graph().Definition.HasTurns(), "Root Motion graph is unavailable");
            live->SetCharacterRootMotion(player, extract);
            auto* window = static_cast<GLFWwindow*>(Input::NativeWindow());
            glfwFocusWindow(window);
            glfwPollEvents();
            Check(Input::IsFocused(), "Could not focus Root Motion course");
            session.Resize(spec.Width, spec.Height);
            session.ResizeFramebuffer(spec.Width, spec.Height);
            session.SetRenderTarget(target);
            session.SetInput({320, 180}, true);
            auto key = [&](int code, bool down) {
                _glfwInputKey(window, code, glfwGetKeyScancode(code), down ? GLFW_PRESS : GLFW_RELEASE, 0);
            };
            const auto getMotion = [&] {
                Scene::CharacterMotion motion;
                Check(live->GetCharacterMotion(player, motion), "Missing root-motion character");
                return motion;
            };
            if (gait)
            {
                for (unsigned i = 0; i < 101; ++i)
                {
                    if (i == 8) key(GLFW_KEY_A, true);
                    if (i == 45) key(GLFW_KEY_LEFT_SHIFT, true);
                    if (i == 96)
                    {
                        key(GLFW_KEY_A, false);
                        key(GLFW_KEY_LEFT_SHIFT, false);
                    }
                    draw(*live);
                    record(*live, player, i < 45 ? "Open deck walk" : "Open deck run");
                    if (i == 37 || i == 80)
                    {
                        const auto motion = getMotion();
                        Check(!motion.Blocked && std::abs(motion.Velocity.x + (i == 37 ? 1.35f : 3.5f)) < .02f,
                              "Open deck gait did not maintain its speed");
                    }
                }
                editor.OnSceneStop();
                GraphGraphicsValid("Root Motion Character Course gait");
                std::cout << "PASS: Open deck walk/run and " << frame << " GPU-completed frames\n";
                m_Done = true;
                Application::Get().Close();
                return;
            }
            glm::vec3 blockedFeet{}, turnedFacing{};
            float walk = 0, run = 0;
            for (unsigned i = 0; i < 226; ++i)
            {
                switch (i)
                {
                    case 8: key(GLFW_KEY_W, true); break;
                    case 43: key(GLFW_KEY_LEFT_SHIFT, true); break;
                    case 89: key(GLFW_KEY_W, false); key(GLFW_KEY_LEFT_SHIFT, false); break;
                    case 97: key(GLFW_KEY_R, true); break;
                    case 98: key(GLFW_KEY_R, false); break;
                    case 105: ScriptEngine::ReloadAssembly(); break;
                    case 113: key(GLFW_KEY_Q, true); break;
                    case 114: key(GLFW_KEY_Q, false); break;
                    case 165: key(GLFW_KEY_E, true); break;
                    case 166: key(GLFW_KEY_E, false); break;
                    case 210: key(GLFW_KEY_M, true); break;
                    case 211: key(GLFW_KEY_M, false); break;
                }
                draw(*live);
                const char* section = i < 43 ? "Walk" : i < 71 ? "Walk to Run" : i < 89 ? "Blocked" :
                    i < 113 ? "Restart" : i < 165 ? "Turn Left" : i < 210 ? "Turn Right" : "Compare Policy";
                record(*live, player, section);
                auto motion = getMotion();
                if (i == 35) walk = -motion.Velocity.z;
                if (i == 60) run = -motion.RequestedPlanar.z * 60.f;
                if (i == 85)
                {
                    blockedFeet = glm::vec3(live->GetWorldTransform(player)[3]);
                    Check(motion.RootDriven == extract && motion.Blocked &&
                          std::abs(motion.ResolvedPlanar.z) < .001f && motion.RequestedPlanar.z < -.055f,
                          "Native wall did not distinguish requested and realized displacement");
                }
                if (i == 104)
                    Check(glm::distance(glm::vec3(live->GetWorldTransform(player)[3]), glm::vec3(0, 0, 3.24f)) < .002f,
                          "Native restart carried motion from the wall");
                if (i == 106)
                    Check(motion.RootDriven == extract && glm::length(motion.RequestedPlanar) == 0 &&
                          glm::length(motion.ResolvedPlanar) < .001f, "Managed reload replayed a trajectory step");
                if (i == 161) turnedFacing = motion.Facing;
            }
            Check(std::abs(walk - 1.35f) < .02f && std::abs(run - 3.5f) < .02f,
                  "Native walk or run missed its matched speed");
            Check(extract ? turnedFacing.x < -.995f : turnedFacing.z < -.995f, "Native turn resolved the wrong yaw");
            Check(getMotion().RootDriven == !extract && getMotion().Facing.z < -.995f,
                  "Native mode toggle or opposite turn failed");
            editor.OnSceneStop();
            GraphGraphicsValid("Root Motion Character Course Play");
            std::cout << "PASS: Native " << (extract ? "Extract XZ + Yaw" : "In Place") << ", walk " << walk
                      << " run " << run << " wall Z " << blockedFeet.z << " left turn X " << turnedFacing.x
                      << ", restart, policy toggle and " << frame << " GPU-completed frames\n";
            m_Done = true;
            Application::Get().Close();
            return;
        }

        if (const auto* lateral = std::getenv("HAZEL_TEST_CHARACTER_LATERAL"))
        {
            RecordCharacterDirections(lateral, target, draw, record);
            m_Done = true;
            Application::Get().Close();
            return;
        }

        struct Passage { const char* Name; glm::vec3 Spawn; unsigned Frames; };
        const Passage passages[] = {
            {"Walk, run, wall and slide", {0, 0, 3.24f}, 103},
            {"Allowed step", {-3.82f, 0, .1f}, 35},
            {"Blocked step", {-1.16f, 0, .1f}, 35},
            {"Allowed ramp", {1.6f, 0, -2.9f}, 39},
            {"Blocked ramp", {4.2f, 0, -2.9f}, 35},
            {"Jump and landing", {0, 0, -2.7f}, 68},
            {"Low ceiling", {-4.7f, 0, -4.49f}, 53},
            {"Ledge, landing and restart", {0, 0, -5.6f}, 77}
        };
        const auto authoredSpawn = actor.GetComponent<TransformComponent>().Translation;
        auto authoredCamera = editor.m_EditorScene->GetPrimaryCameraEntity();
        const auto cameraSpawn = authoredCamera.GetComponent<TransformComponent>().Translation;
        for (unsigned index = 0; index < (fullCourse ? std::size(passages) : 1); ++index)
        {
            const auto& pass = passages[index];
            actor.GetComponent<TransformComponent>().Translation = pass.Spawn;
            authoredCamera.GetComponent<TransformComponent>().Translation = cameraSpawn + (pass.Spawn - authoredSpawn);
            Check(editor.OnScenePlay(true), editor.m_ActionError);
            actor.GetComponent<TransformComponent>().Translation = authoredSpawn;
            authoredCamera.GetComponent<TransformComponent>().Translation = cameraSpawn;
            auto live = session.GetScene();
            auto player = live->GetEntityByUUID(120);
            auto second = live->GetEntityByUUID(121);
            auto camera = live->GetPrimaryCameraEntity();
            Check(ScriptEngine::GetEntityScriptInstance(120) && ScriptEngine::GetEntityScriptInstance(121),
                  "Play did not start both managed drivers");
            session.Resize(spec.Width, spec.Height);
            session.ResizeFramebuffer(spec.Width, spec.Height);
            session.SetRenderTarget(target);
            const unsigned frames = fullCourse ? pass.Frames : 18;
            float highestFeet = pass.Spawn.y, lowestFeet = pass.Spawn.y;
            bool headContact = false, landed = false;
            for (unsigned i = 0; i < frames; ++i)
            {
                const bool wall = index == 0;
                const glm::vec3 direction = wall && i >= 80 ? glm::vec3(1, 0, -2) : glm::vec3(0, 0, -1);
                const bool moving = i >= 6 && (wall || index < 5 || index == 7) && (index != 7 || i < 37);
                const float speed = wall && i < 21 ? 1.35f : wall && i < 80 ? 3.5f : 2.5f;
                live->SetCharacterMove(player, moving ? direction : glm::vec3(0), speed);
                if (moving) live->SetCharacterFacing(player, direction);
                if (i == 7 && (index == 5 || index == 6)) live->RequestCharacterJump(player);
                if (index == 7 && i == 57) live->RequestCharacterRestart(player);
                if (wall && i == 13) live->SetCharacterMove(second, {-1, 0, 0}, 1.35f);
                if (wall && i == 22) live->SetCharacterMove(second, {}, 0);
                draw(*live);
                const auto& capsule = *live->GetPhysics3D()->Capsule(player.GetUUID());
                highestFeet = std::max(highestFeet, capsule.Feet.y);
                lowestFeet = std::min(lowestFeet, capsule.Feet.y);
                headContact |= capsule.RecentCeilingTicks != 0;
                Scene::CharacterMotion motion;
                Check(live->GetCharacterMotion(player, motion), "Missing live motion");
                landed |= motion.LandTick != 0;
                record(*live, player, pass.Name);
            }
            if (fullCourse)
            {
                if (index == 1) Check(highestFeet > .18f, "Native course missed the low step");
                if (index == 2 || index == 4) Check(highestFeet < .09f, "Native course climbed a blocked obstacle");
                if (index == 3) Check(highestFeet > .8f, "Native course missed the walkable ramp");
                if (index == 5) Check(highestFeet > 1 && landed, "Native course missed the open jump or landing");
                if (index == 6) Check(highestFeet < .3f && headContact && landed, "Native course missed the ceiling contact");
                if (index == 7)
                {
                    const auto* capsule = live->GetPhysics3D()->Capsule(player.GetUUID());
                    Check(lowestFeet < -.95f && landed && std::abs(capsule->Feet.z - pass.Spawn.z) < .002f,
                          "Native course missed the drop, landing or restart");
                }
                std::cout << "PASS: native " << pass.Name << ", highest feet " << highestFeet << " m, lowest "
                          << lowestFeet << " m\n";
            }
            if (index == 0)
            {
                auto& world = *live->GetPhysics3D();
                const auto cameraPosition = camera.GetComponent<TransformComponent>().Translation;
                Check(glm::distance(cameraPosition, cameraSpawn) > .12f, "Follow camera did not move with resolved feet");
                const auto tick = world.Clock().Ticks;
                live->RequestCharacterJump(player);
                ScriptEngine::ReloadAssembly();
                Check(live->GetPhysics3D() == &world && world.Clock().Ticks == tick &&
                      ScriptEngine::GetEntityScriptInstance(120) && world.Capsule(120),
                      "Script reload retired compatible native character state");
                draw(*live);
                if (outputName) CompleteEditorTarget(target);
                Scene::CharacterMotion motion;
                Check(live->GetCharacterMotion(player, motion) && motion.JumpTick == 0 &&
                      glm::length(motion.Velocity) < .025f, "Script reload retained a pending edge or move");
                Check(session.RequestSceneLoad("CharacterCourse.hazel"), "Could not queue course replacement");
                draw(*live);
                if (outputName) CompleteEditorTarget(target);
                Check(!live->GetPhysics3D() && session.GetScene()->GetPhysics3D() &&
                      session.GetScene()->GetPhysics3D()->Clock().Ticks <= 3, "Scene replacement retained old runtime");
            }
            auto current = session.GetScene();
            editor.OnSceneStop();
            Check(!current->GetPhysics3D() && !editor.m_EditorScene->GetPhysics3D(), "Stop retained character state");
        }
        Check(editor.OnScenePlay(true), editor.m_ActionError);
        auto live = session.GetScene();
        auto player = live->GetEntityByUUID(120);
        auto second = live->GetEntityByUUID(121);
        auto* window = static_cast<GLFWwindow*>(Input::NativeWindow());
        glfwFocusWindow(window);
        glfwPollEvents();
        Check(Input::IsFocused(), "GLFW keyboard test could not focus the native editor window");
        session.Resize(spec.Width, spec.Height);
        session.ResizeFramebuffer(spec.Width, spec.Height);
        session.SetRenderTarget(target);
        const glm::vec2 pointer{320, 180};
        session.SetInput(pointer, true);
        auto key = [&](int code, bool down) {
            _glfwInputKey(window, code, glfwGetKeyScancode(code), down ? GLFW_PRESS : GLFW_RELEASE, 0);
        };
        auto frames = [&](unsigned count) {
            for (unsigned i = 0; i < count; ++i)
            {
                draw(*live);
                if (outputName) CompleteEditorTarget(target);
            }
        };
        auto motion = [&](Entity entity) {
            Scene::CharacterMotion result;
            Check(live->GetCharacterMotion(entity, result), "Missing managed-input character");
            return result;
        };
        frames(6);
        key(GLFW_KEY_W, true);
        frames(11);
        Check(std::abs(motion(player).Velocity.z + 1.35f) < .01f &&
              glm::length(motion(second).Velocity) < .02f, "WASD did not reach the intended C# driver");
        key(GLFW_KEY_LEFT_SHIFT, true);
        frames(5);
        Check(std::abs(motion(player).Velocity.z + 3.5f) < .01f, "Shift did not select run speed");
        key(GLFW_KEY_LEFT_SHIFT, false);
        key(GLFW_KEY_W, false);
        key(GLFW_KEY_SPACE, true);
        frames(2);
        const auto jump = motion(player).JumpTick;
        frames(38);
        Check(jump && motion(player).JumpTick == jump && motion(player).LandTick > jump,
              "Held Space did not yield one accepted jump followed by landing");
        key(GLFW_KEY_SPACE, false);
        key(GLFW_KEY_W, true);
        frames(3);
        session.SetInput(pointer, false); // The same cancellation path as a native focus loss.
        frames(2);
        session.SetInput(pointer, true);
        frames(2);
        Check(glm::length(motion(player).Velocity) < .02f, "Held input resumed before neutral after focus loss");
        key(GLFW_KEY_W, false);
        frames(2);
        key(GLFW_KEY_UP, true);
        frames(5);
        Check(std::abs(motion(second).Velocity.z + 1.35f) < .01f &&
              glm::length(motion(player).Velocity) < .02f, "Secondary input crossed character instances");
        key(GLFW_KEY_UP, false);
        const auto tickBeforeTap = live->GetPhysics3D()->Clock().Ticks;
        KeyPressedEvent restartTap(Key::R, false);
        session.SubmitUIEvent(restartTap, pointer, true);
        draw(*live, 0);
        if (outputName) CompleteEditorTarget(target);
        Check(live->GetPhysics3D()->Clock().Ticks == tickBeforeTap, "Zero-tick input frame advanced the controller");
        frames(3);
        const auto feet = glm::vec3(live->GetWorldTransform(player)[3]);
        Check(std::abs(feet.z - authoredSpawn.z) < .002f && motion(player).JumpTick == 0,
              "Managed R did not restore the course spawn and reset signals");
        editor.OnSceneStop();
        if (outputName) Check(bool(trace), "Could not write course frame trace");
        GraphGraphicsValid("Character Course authoring and Play");
        std::cout << "PASS: Hazelnut Character Course " << (relaunch ? "relaunch" : "save")
                  << ", GLFW keyboard input, focus cancellation, two managed instances, follow camera, reload, replacement, Stop and " << frame
                  << " GPU-completed recording frames\n";
        m_Done = true;
        Application::Get().GetWindow().RequestClose();
    });
}

void CharacterRootPreviewWorkflow()
{
    auto& editor = m_Editor;
    auto& authoring = *editor.m_Authoring;
    auto& panel = authoring.m_SkeletalGraph;
    auto& run = m_SkeletalJourney;
    Check(std::chrono::steady_clock::now() < run.Deadline,
          "Native root trajectory preview timed out at " + std::to_string(run.Stage));
    if (run.Stage == 0)
    {
        Check(editor.OpenProject(m_Directory / "CharacterCourse.hproj"), "Cannot open root trajectory fixture");
        ++run.Stage;
        return;
    }
    if (run.Stage == 1)
    {
        auto scene = editor.m_EditorScene;
        Check(editor.m_SceneHierarchyPanel.SetSelectedEntity(scene->GetEntityByUUID(123)), "Cannot select Player rig");
        authoring.SelectAsset(scene->GetAssets()->Root() / "CharacterCourse.hskgraph");
        ++run.Stage;
        return;
    }
    auto* window = ImGui::FindWindowByName("Animation Graph");
    if (!window || !window->Active) return;
    if (run.Stage == 2)
    {
        panel.m_SelectedState = panel.m_Draft.States.at(SkeletalGraph::Walk).ID;
        ++run.Stage;
        return;
    }
    if (run.Stage == 3)
    {
        if (!panel.m_ClipPreview)
        {
            const auto table = window->GetID("GraphWorkspace");
            ActivateWorkflowItem(window, ImHashStr("Open Clip Document", 0, table));
            return;
        }
        Check(panel.m_InspectedRoot.Node == "node:55" && panel.m_InspectedRoot.Policy == RootPolicy::Extract &&
              panel.RootLabel("node:55").find("Locomotion trajectory") != std::string::npos,
              "Native clip preview lost the selected root or its imported name: " +
                  panel.m_InspectedRoot.Node + " / " + panel.RootLabel("node:55"));
        panel.m_ClipPreview->Seek(.710245);
        panel.m_View.Reset();
        ++run.Stage;
        return;
    }
    Check(panel.m_TrajectoryPoints.size() == 65 && panel.m_TrajectoryError.empty() &&
          panel.m_TrajectoryPoints.back().Translation.y < -1.45,
          "Native clip editor did not render the actor-space trajectory");
#ifdef HZ_PLATFORM_MACOS
    if (MetalEditorTest() && std::getenv("HAZEL_EDITOR_CAPTURE"))
    {
        if (!m_NativeCapture)
            m_NativeCapture = static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting();
        if (!m_NativeCapture->Completed) return;
    }
#endif
    std::cout << "PASS: Native clip panel root identity, trajectory, preview activation and discontinuous seek\n";
    m_Done = true;
    Application::Get().GetWindow().RequestClose();
}

bool m_CharacterCourseQueued = false;

template<class Draw, class Record>
void RecordCharacterDirections(const std::filesystem::path& path, const Ref<Framebuffer>& target,
                               Draw draw, Record record)
{
    auto& editor = m_Editor;
    auto& session = editor.m_RuntimeSession;
    auto authored = editor.m_EditorScene;
    auto player = authored->GetEntityByUUID(120);
    auto camera = authored->GetPrimaryCameraEntity();
    const auto originalPlayer = player.GetComponent<TransformComponent>();
    const auto originalCamera = camera.GetComponent<TransformComponent>();
    const auto originalController = player.GetComponent<CharacterControllerComponent>();
    std::ofstream trace(path);
    trace << "camera\tkey\trun\tframe\tdt\tticks\tfeetX\tfeetZ\tyaw\tmeshX\tmeshZ\tcamX\tcamZ"
             "\tpixelX\tpixelY\tvertexX\tvertexY\tclipTime\ttaa\n";
    trace << std::setprecision(9);
    unsigned frame = 0;
    const auto& spec = target->GetSpecification();
    for (bool follow : {true, false})
        for (bool run : {false, true})
            for (int code : {GLFW_KEY_A, GLFW_KEY_D, GLFW_KEY_W, GLFW_KEY_S})
            {
                const glm::vec3 spawn(2.9f, 0, code == GLFW_KEY_W || code == GLFW_KEY_S ? .35f : 0.f);
                player.GetComponent<TransformComponent>().Translation = spawn;
                player.GetComponent<CharacterControllerComponent>().FollowWithPrimaryCamera = follow;
                camera.GetComponent<TransformComponent>().Translation = spawn + glm::vec3(0, 4.12f, 5.3f);
                Check(editor.OnScenePlay(true), editor.m_ActionError);
                player.GetComponent<TransformComponent>() = originalPlayer;
                player.GetComponent<CharacterControllerComponent>() = originalController;
                camera.GetComponent<TransformComponent>() = originalCamera;
                auto live = session.GetScene();
                session.Resize(spec.Width, spec.Height);
                session.ResizeFramebuffer(spec.Width, spec.Height);
                session.SetRenderTarget(target);
                session.SetInput({320, 180}, true);
                auto* window = static_cast<GLFWwindow*>(Input::NativeWindow());
                glfwFocusWindow(window);
                glfwPollEvents();
                Check(Input::IsFocused(), "Could not focus course");
                const float cadence[]{.5f, 1.f, .5f, 2.f};
                const auto label = std::string(follow ? "Follow " : "Fixed ") +
                    (run ? "Run " : "Walk ") + char(code);
                auto livePlayer = live->GetEntityByUUID(120);
                if (std::getenv("HAZEL_TEST_CHARACTER_IN_PLACE"))
                    live->SetCharacterRootMotion(livePlayer, false);
                auto rig = live->GetEntityByUUID(123);
                auto liveCamera = live->GetPrimaryCameraEntity();
                auto& physics = *live->GetPhysics3D();
                const auto mesh = live->GetAssets()->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted;
                for (unsigned i = 0; i < 60; ++i, ++frame)
                {
                    if (i == 8)
                    {
                        if (run) _glfwInputKey(window, GLFW_KEY_LEFT_SHIFT, 0, GLFW_PRESS, GLFW_MOD_SHIFT);
                        _glfwInputKey(window, code, 0, GLFW_PRESS, run ? GLFW_MOD_SHIFT : 0);
                    }
                    const auto dt = cadence[i % 4] / 60.f;
                    const auto prior = physics.Clock().Ticks;
                    draw(*live, dt);
                    record(*live, livePlayer, label.c_str());
                    const auto world = live->GetRenderWorldTransform(liveCamera);
                    const auto view = glm::inverse(world);
                    const auto projection = liveCamera.GetComponent<CameraComponent>().Camera.GetProjection();
                    const SceneCameraView cameraView{projection * view, glm::vec3(world[3]), glm::vec3(world[2]), false};
                    const auto submission = SceneRenderer::Collect(*live, cameraView, {spec.Width, spec.Height});
                    const auto item = std::find_if(submission.Meshes.begin(), submission.Meshes.end(),
                        [](const auto& draw) { return draw.Identity == 123; });
                    Check(item != submission.Meshes.end() && item->Posed, "Course rig missing from submission");
                    const auto project = [&](glm::vec3 local) {
                        const auto clip = cameraView.ViewProjection * item->World * glm::vec4(local, 1);
                        return (glm::vec2(clip) / clip.w * .5f + .5f) * glm::vec2(spec.Width, spec.Height);
                    };
                    const auto pixel = project({0, .84f, 0});
                    const auto vertex = project(item->GeometryForDraw().Vertices.front().Position);
                    const auto& feet = physics.Capsule(120)->Feet;
                    Scene::CharacterMotion motion;
                    Check(live->GetCharacterMotion(livePlayer, motion), "Course motion missing");
                    trace << (follow ? "follow" : "fixed") << '\t' << char(code) << '\t' << run << '\t' << frame
                          << '\t' << dt << '\t' << physics.Clock().Ticks - prior
                          << '\t' << feet.x << '\t' << feet.z << '\t' << std::atan2(-motion.Facing.x, -motion.Facing.z)
                          << '\t' << item->World[3].x << '\t' << item->World[3].z << '\t' << world[3].x << '\t' << world[3].z
                          << '\t' << pixel.x << '\t' << pixel.y << '\t' << vertex.x << '\t' << vertex.y
                          << '\t' << live->AnimationGraph(rig, mesh->Geometry)->Inspect().SourceTime
                          << '\t' << submission.Presentation.TemporalAA << '\n';
                }
                _glfwInputKey(window, code, 0, GLFW_RELEASE, 0);
                if (run) _glfwInputKey(window, GLFW_KEY_LEFT_SHIFT, 0, GLFW_RELEASE, 0);
                editor.OnSceneStop();
            }
    Check(bool(trace), "Course lateral trace could not be written");
}
