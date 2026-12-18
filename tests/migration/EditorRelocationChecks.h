// The launcher supplies a disposable, script-built copy and creates the output marker.
// The second invocation reads the first process's saved project and machine-local workspace.
void RelocationWorkflow()
{
    auto& editor = m_Editor;
    auto& authoring = *editor.m_Authoring;
    const bool reopen = std::getenv("HAZEL_TEST_RELOCATION_REOPEN") != nullptr;
    const auto root = m_Directory / "Assets";
    constexpr const char* oldBase = "Characters/Surveyor";
    constexpr const char* newBase = "Surveyor";
    constexpr const char* clip = "Characters/MeasuredStep.hclips";
    const auto base = std::filesystem::path(reopen ? newBase : oldBase);
    if (!m_GalleryFrames++)
    {
        Check(std::filesystem::is_regular_file(m_Directory.parent_path()/".relocation-fixture"),
              "Relocation regression requires a disposable fixture");
        Check(editor.OpenProject(m_Directory/"Surveyor.hproj"), editor.m_ActionError);
        m_SetupDeadline = std::chrono::steady_clock::now() + std::chrono::minutes(3);
        return;
    }
    Check(std::chrono::steady_clock::now() < m_SetupDeadline,
          "Relocation timed out at stage " + std::to_string(m_GalleryStep) + ": " + editor.m_ActionError +
          " / " + authoring.m_Report.Output);
    if (m_ImportWait) { --m_ImportWait; return; }
    auto& browser = *editor.m_ContentBrowserPanel;
    auto& nav = *ImGui::GetCurrentContext();
    auto* window = ImGui::FindWindowByName("Content Browser");
    auto* entries = SpriteChild(window, "/Asset entries");
    const auto next = [&](unsigned wait = 3) {
        std::cout << "Relocation stage " << m_GalleryStep << " complete\n" << std::flush;
        ++m_GalleryStep;
        m_ImportWait = wait;
    };
    const auto selectedPoint = [&] {
        Check(entries && nav.NavWindow == entries, "Browser selection lost keyboard focus");
        auto center = ImGui::WindowRectRelToAbs(entries,entries->NavRectRel[ImGuiNavLayer_Main]).GetCenter();
        return glm::vec2(center.x,center.y);
    };
    const auto popupAction = [&](const char* action) {
        if (nav.OpenPopupStack.empty()) return false;
        auto* popup = nav.OpenPopupStack.back().Window;
        return popup && popup->Active && ActivateWorkflowItem(popup,popup->GetID(action));
    };
    const auto contextMenu = [&] {
        nav.IO.AddKeyEvent(ImGuiMod_Shift,true);
        nav.IO.AddKeyEvent(ImGuiKey_F10,true);
        nav.IO.AddKeyEvent(ImGuiKey_F10,false);
        nav.IO.AddKeyEvent(ImGuiMod_Shift,false);
    };
    const auto inspect = [&](const std::filesystem::path& folder, bool changed) {
        const auto manifest = ReadImport(root/folder/"Import.himport");
        Check(manifest.ID == 0xc5e6261c867237e9ull && manifest.PrefabRoot == 0x89aee4e55c7adabcull &&
              manifest.Meshes.at(0).ID == 0x37da783870082315ull &&
              manifest.Materials.at(0).ID == 0xa1ccf115fe59aab9ull &&
              manifest.Materials.at(1).ID == 0xbcdd553194745873ull, "Surveyor accepted identity changed");
        Check((manifest.Generation != 0xfd1a5fac24d9af37ull) == changed, "Unexpected accepted generation");
        AuditImport(root,folder/"Import.himport");
        const auto& binding = editor.m_EditorScene->GetEntityByUUID(4).GetComponent<MeshRendererComponent>();
        Check(binding.Mesh == manifest.Meshes.at(0).Output && binding.SkeletalGraph == "Surveyor.hskgraph" &&
              binding.Materials.at(0xd6a6c490c1d92b8eull) == "Finish/Verdigris.hmat", "Scene lost Surveyor binding");
        AuditMeshBinding(root, binding);
        const auto& joint = editor.m_EditorScene->GetEntityByUUID(5).GetComponent<JointAttachmentComponent>();
        Check(joint.Joint == "node:36" && !joint.Rig.empty(), "Surveyor socket lost its binding");
        std::cout << "Surveyor " << AssetKey(manifest.ID) << " generation " << AssetKey(manifest.Generation)
                  << " mesh " << binding.Mesh << " prefab " << manifest.Prefab << '\n';
        return manifest;
    };
    if (!reopen)
    {
        if (m_RelocationPreparation < 4)
        {
            auto rig = editor.m_EditorScene->GetEntityByUUID(4);
            if (m_RelocationPreparation == 0)
            {
                editor.m_SceneHierarchyPanel.SetSelectedEntity(rig);
                authoring.SelectAsset(root/"Surveyor.hskgraph");
            }
            else if (m_RelocationPreparation == 1)
            {
                auto& graph = authoring.m_SkeletalGraph;
                Check(graph.HasDocument() && graph.m_Draft.Feet && graph.m_Error.empty(),
                      "Cannot inspect Surveyor graph and foot-placement joint mapping");
                rig.GetComponent<TagComponent>().Tag = "Field suit (draft)";
                authoring.RequestAssetRelocation(clip,"Characters/Unsubmitted.hclips");
            }
            else if (m_RelocationPreparation == 2)
            {
                if (!authoring.m_Documents.Pending() || !popupAction("Cancel")) return;
            }
            else
            {
                Check(!authoring.m_Documents.Pending() && rig.GetName() == "Field suit (draft)" &&
                      std::filesystem::exists(root/clip) && !std::filesystem::exists(root/"Characters/Unsubmitted.hclips"),
                      "Cancelled relocation changed the dirty scene or its files");
                rig.GetComponent<TagComponent>().Tag = "Field suit";
                std::cout << "PASS: inspected Surveyor graph and retained dirty scene after Cancel\n";
            }
            ++m_RelocationPreparation;
            m_ImportWait = 4;
            return;
        }
        switch (m_GalleryStep)
        {
        case 0:
            inspect(base,false);
            browser.Reveal(root/base, false);
            next();
            break;
        case 1:
            m_RelocationDrop = selectedPoint();
            browser.Reveal(root/clip, false);
            next();
            break;
        case 2:
            m_SpriteJourney.PressPoint = selectedPoint();
            QueueWorkflowPointer(entries,m_SpriteJourney.PressPoint,1);
            next(0);
            break;
        case 3:
            QueueWorkflowPointer(entries,m_SpriteJourney.PressPoint+glm::vec2(15,0));
            if (ImGui::GetDragDropPayload()) next(0);
            break;
        case 4:
            QueueWorkflowPointer(entries,m_RelocationDrop);
            next(0);
            break;
        case 5:
            QueueWorkflowPointer(entries,m_RelocationDrop,0);
            next();
            break;
        case 6:
            Check(authoring.m_SkeletalGraph.HasDocument() &&
                  std::any_of(authoring.m_SkeletalGraph.m_Draft.States.begin(),authoring.m_SkeletalGraph.m_Draft.States.end(),
                  [&](const auto& state) { return state.ClipMesh == base/"MeasuredStep.hclips"; }),
                  "Clean graph document did not reopen with its relocated clip");
            Check(std::filesystem::exists(root/base/"MeasuredStep.hclips") && !std::filesystem::exists(root/clip),
                  "Clip drag failed: "+editor.m_ActionError);
            browser.Reveal(root/base/"Model.hprefab", false);
            next();
            break;
        case 7: case 12:
            contextMenu();
            next();
            break;
        case 8: case 13:
            if (popupAction(m_GalleryStep==8 ? "Rename..." : "Move to folder...")) next();
            break;
        case 9: case 14:
            Check(nav.ActiveId != 0, "Relocation dialog has no text focus");
            nav.IO.AddInputCharactersUTF8(m_GalleryStep==9 ? "Field suit.hprefab" : ".");
            next();
            break;
        case 10: case 15:
            if (popupAction(m_GalleryStep==10 ? "Rename" : "Move")) next();
            break;
        case 11:
            Check(std::filesystem::exists(root/base/"Field suit.hprefab"), "Prefab rename failed: "+editor.m_ActionError);
            browser.Reveal(root/base, false);
            next();
            break;
        case 16:
        {
            const auto manifest = inspect(newBase,false);
            Check(manifest.Prefab == std::filesystem::path(newBase)/"Field suit.hprefab" &&
                !std::filesystem::exists(root/base) &&
                Read(root/"Surveyor.hskgraph").find("Surveyor/MeasuredStep.hclips") != std::string::npos,
                "Folder move left stale authored references");
            Check(editor.SaveScene(),editor.m_ActionError);
            std::cout << "PASS: native clip drag, referenced prefab rename, Surveyor folder move and save\n";
            m_Done = true;
            Application::Get().GetWindow().RequestClose();
            break;
        }
        }
        return;
    }
    switch (m_GalleryStep)
    {
    case 0:
    {
        const auto ledger = YAML::LoadFile((m_Directory.parent_path()/"accepted.json").string());
        size_t files = 0;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(m_Directory))
        {
            if (!entry.is_regular_file() || entry.path().filename() == ".hazel-relocation.lock") continue;
            const auto name = entry.path().lexically_relative(m_Directory).generic_u8string();
            Check(ledger[name] && AssetHash(Read(entry.path())) == ledger[name].as<std::string>(),
                  "Native restart recovery mismatch: " + name);
            ++files;
        }
        Check(files == ledger.size(), "Native restart recovery lost files");
        std::cout << "PASS: fresh-editor interrupted-move recovery matched " << files << " file digests\n";
        const auto manifest = inspect(base,false);
        const auto buffer = root/manifest.Source.parent_path()/"AnimationLibrary_Godot_Standard.bin";
        std::fstream file(buffer,std::ios::binary|std::ios::in|std::ios::out);
        float vertex = 0;
        file.seekg(12);
        file.read(reinterpret_cast<char*>(&vertex), sizeof(vertex));
        Check(bool(file) && std::isfinite(vertex),"Cannot read Surveyor source vertex");
        vertex += .0001f;
        file.seekp(12);
        file.write(reinterpret_cast<const char*>(&vertex),sizeof(vertex));
        file.close();
        Check(bool(file),"Fixture could not change Surveyor source geometry");
        authoring.SelectAsset(root/base/"Import.himport");
        next();
        break;
    }
    case 1:
        if (auto* form=ImGui::FindWindowByName("Mesh / Import metadata"); form && form->Active &&
            ActivateWorkflowItem(form,form->GetID("Reimport owned source"))) next();
        break;
    case 2:
        if (!authoring.m_Report.Operation || authoring.m_Tools.Busy()) return;
        Check(authoring.m_Report.Success,authoring.m_Report.Output);
        Check(inspect(base,true).Prefab == base/"Field suit.hprefab", "Reimport reverted the accepted prefab path");
        authoring.m_ShowMesh=false;
        editor.m_SceneHierarchyPanel.SetSelectedEntity(editor.m_EditorScene->GetEntityByUUID(4));
        authoring.SelectAsset(root/"Surveyor.hskgraph");
        next();
        break;
    case 3:
        Check(authoring.m_SkeletalGraph.HasDocument(),"Cannot inspect relocated Surveyor graph");
        Check(editor.OnScenePlay(true),editor.m_ActionError);
        next(4);
        break;
    case 4:
    {
        auto live=editor.m_ActiveScene;
        auto& session=editor.m_RuntimeSession;
        auto* viewport=ImGui::FindWindowByName("Viewport");
        ImGui::FocusWindow(viewport);
        QueueWorkflowPointer(viewport,editor.m_ViewportImageOrigin+editor.m_ViewportImageSize*.5f);
        // Restore the scene tab if the metadata or graph document took its dock.
        if (editor.m_ViewportSize.x < 100 || editor.m_ViewportSize.y < 100 || !editor.m_ViewportFocused || !editor.m_ViewportHovered)
            return;
        session.Resize(uint32_t(editor.m_ViewportSize.x),uint32_t(editor.m_ViewportSize.y));
        m_RelocationStart = glm::vec3(live->GetWorldTransform(live->GetEntityByUUID(3))[3]);
        GameUI::DeviceSample sample;
        session.SetInput({320,180},true);
        session.RouteUIInput(sample,.016f,true);
        if (!live->IsGameplayInputBlocked()) { next(); break; }
        Check(live->FocusUI(139),"No Play button; active scope="+
              std::to_string(live->GetUIDiagnostics().Scope)+" UI="+live->GetUIError());
        sample.Keys[Key::Enter]=true;
        session.RouteUIInput(sample,.016f,true);
        // The ordinary editor tick dispatches the button event and renders into its view target.
        next();
        break;
    }
    case 5:
    {
        auto live=editor.m_ActiveScene;
        Check(!live->IsGameplayInputBlocked(),"Binding menu did not yield gameplay");
        auto rig=live->GetEntityByUUID(4);
        auto mesh=live->GetAssets()->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted;
        auto* graph=live->AnimationGraph(rig,mesh->Geometry);
        Check(graph,"Relocated graph could not start: "+live->AnimationGraphError(4));
        auto* native=static_cast<GLFWwindow*>(Input::NativeWindow());
        if (glfwGetKey(native,GLFW_KEY_W)!=GLFW_PRESS)
            _glfwInputKey(native,GLFW_KEY_W,glfwGetKeyScancode(GLFW_KEY_W),GLFW_PRESS,0);
        auto* viewport=ImGui::FindWindowByName("Viewport");
        ImGui::FocusWindow(viewport);
        QueueWorkflowPointer(viewport,editor.m_ViewportImageOrigin+editor.m_ViewportImageSize*.5f);
        float pelvis=0;
        const auto* feet=live->InspectFeet(4,pelvis);
        glm::vec3 socket;
        Scene::CharacterMotion motion;
        const auto actor = live->GetEntityByUUID(3);
        const auto displacement = glm::distance(m_RelocationStart,glm::vec3(live->GetWorldTransform(actor)[3]));
        if (++m_RelocationFrames == 120)
            std::cout << "Live input=" << editor.m_RuntimeSession.IsGameplayInputEnabled()
                      << " focused=" << Input::IsFocused() << " forward=" << graph->ParameterValue("Forward")
                      << " feet=" << bool(feet) << " displacement=" << displacement << std::endl;
        if (graph->ParameterValue("Forward")<.9 || !feet || !(*feet)[0].Sampled || !(*feet)[1].Sampled ||
            !((*feet)[0].SampleSupport || (*feet)[1].SampleSupport) || !std::isfinite(pelvis) ||
            !live->JointAttachmentPosition(live->GetEntityByUUID(5),socket) ||
            !live->GetCharacterMotion(actor,motion) || glm::length(glm::vec2(motion.Velocity.x,motion.Velocity.z))<.5f || displacement<.15f)
            return;
        _glfwInputKey(native,GLFW_KEY_W,glfwGetKeyScancode(GLFW_KEY_W),GLFW_RELEASE,0);
        std::cout << "PASS: reimport, Play, live Forward=" << graph->ParameterValue("Forward") << " speed="
                  << glm::length(glm::vec2(motion.Velocity.x,motion.Velocity.z)) << " displacement=" << displacement << " foot samples=" << (*feet)[0].Sampled << "/" << (*feet)[1].Sampled
                  << " socket=(" << socket.x << "," << socket.y << "," << socket.z << ")\n";
        editor.OnSceneStop();
        authoring.ShowSetupOperation(SetupOperation::Export);
        authoring.m_ExportPath=(m_Directory.parent_path()/"export").generic_u8string();
        authoring.m_PackageName="Surveyor";
        next();
        break;
    }
    case 6:
        if (!ReviewFixtureForExport()) return;
        if (auto* form=ImGui::FindWindowByName("Build Settings"); form && form->Active &&
            ActivateWorkflowItem(form,form->GetID("Export"))) next();
        break;
    case 7:
        if (const auto* report=authoring.SetupReport(SetupOperation::Export); report && report->Operation && !authoring.m_Tools.Busy())
        {
            Check(report->Success && std::filesystem::is_regular_file(report->Request.Artifact),report->Output);
            std::cout << "PASS: native Export Game " << report->Request.Artifact << "\n";
            m_Done=true;
            Application::Get().GetWindow().RequestClose();
        }
    }
}
glm::vec2 m_RelocationDrop{0};
glm::vec3 m_RelocationStart{0};
unsigned m_RelocationFrames = 0, m_RelocationPreparation = 0;
