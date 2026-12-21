// Exercises the illustrated Gallery widgets in the real editor. The parent harness
// owns the disposable project and starts a second process with the same profile.
void GalleryWorkflow()
{
    if (GalleryGridChecks() || GalleryPerformance()) return;
    constexpr const char* amber = "Gallery Amber.hmat";
    const std::filesystem::path inherited = "Imported/LiveBasis/materials/21265d1b04b81b51.hmat";
    auto& a = *m_Editor.m_Authoring;
    auto scene = m_Editor.m_EditorScene;
    auto assets = scene->GetAssets();
    auto& hierarchy = m_Editor.m_SceneHierarchyPanel;
    if (std::getenv("HAZEL_GALLERY_COMPACT") && !m_GalleryFrames)
    {
        glfwSetWindowSize(static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow()),900,660);
        ImGui::GetIO().FontGlobalScale=1.25f;
    }
    if (++m_GalleryFrames > 240)
        throw std::runtime_error("Gallery timed out at step "+std::to_string(m_GalleryStep));
    if (m_GalleryFrames == 1 && !m_CloseRelaunch)
    {
        for (auto h : scene->GetAllEntitiesWith<MeshRendererComponent>())
        {
            Entity e(h,scene.get());
            if (e.GetName()=="Saved LiveBasis edit") hierarchy.SetSelectedEntity(e);
        }
        m_Editor.FrameSelection();
    }
    auto entity = hierarchy.GetSelectedEntity();
    Check(entity && entity.GetName()=="Saved LiveBasis edit","Gallery selection was lost");
    auto& mesh = entity.GetComponent<MeshRendererComponent>();
    const auto& slot = assets->Mesh(mesh.Mesh).Accepted->Definition.Slots.front();
    if (m_CloseRelaunch && !m_GalleryStep)
    {
        Check(mesh.Materials.at(slot.ID)==amber && a.m_Materials.HasDocument() &&
              a.m_Materials.m_Document->Reference()==amber &&
              std::abs(a.m_Materials.m_Document->Draft().Roughness-.22f)<.00001f,
              "Saved override or material did not survive relaunch");
        if(m_GalleryFrames<10) return;
        a.m_Materials.RequestClose();
        ImGui::SetWindowFocus("Properties");
        m_GalleryStep=8;
        return;
    }
    auto* properties = ImGui::FindWindowByName("Properties");
    if (!properties || !properties->Active) return;
    auto hash=[](const std::string& s,ImGuiID seed){return ImHashStr(s.c_str(),0,seed);};
    auto seed=hash(std::to_string(scene->GetIdentity()),properties->ID);
    seed=hash(std::to_string(uint64_t(entity.GetUUID())),seed);
    seed=hash("Mesh Renderer",seed);
    seed=hash("##component",seed);
    seed=hash(AssetKey(slot.ID),seed);
    if(m_GalleryStep==0)
    {
        auto mid=ImVec2((m_Editor.m_ViewportBounds[0].x+m_Editor.m_ViewportBounds[1].x)*.5f,m_Editor.m_ViewportBounds[0].y+12);
        Check(m_Editor.OverViewportControls(mid) && !m_Editor.OverViewportControls({mid.x,mid.y+80}),"Transport must exclude only its overlay input area");
        Check(mesh.Materials.empty() && slot.Material==inherited,"Gallery must start inherited");
        auto left=MaterialPreview::Request(assets,inherited,2);
        auto right=MaterialPreview::Request(assets,amber,2);
        if(!left.Image.Handle || !right.Image.Handle)
        {
            Check(left.Status.empty() || left.Status=="Loading",left.Status);
            Check(right.Status.empty() || right.Status=="Loading",right.Status);
            return;
        }
        Check(left.Image.Handle!=right.Image.Handle,"Gallery previews aliased");
        auto start=std::chrono::steady_clock::now();
        for(int i=0;i<1000;++i)
            Check(MaterialPreview::Request(assets,inherited,2).Image.Handle==left.Image.Handle,"Warm preview missed");
        std::cout<<"Gallery warm request us: "<<std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count()/1000<<'\n';
        auto table=hash("##property",hash("material",seed));
        auto* row=WorkflowPropertyRow(properties,table);
        if(!row || row->LastFrameActive!=ImGui::GetFrameCount() ||
           std::abs(ImGui::ScrollToRectEx(properties,row->OuterRect,ImGuiScrollFlags_KeepVisibleEdgeY).y)>1.f) return;
        if(ActivateWorkflowItem(properties,hash("###value",table))) ++m_GalleryStep;
    }
    else if(m_GalleryStep==1)
    {
        if(mesh.Materials.count(slot.ID)) { ++m_GalleryStep; return; }
        auto& stack=ImGui::GetCurrentContext()->OpenPopupStack;
        if(stack.empty() || !stack.back().Window) return;
        auto* popup=stack.back().Window;
        // Keep the final, orange choice in view on compact and scaled displays.
        ImGui::SetScrollY(popup,popup->ScrollMax.y);
        if(++m_GalleryPickerFrames < 12 || !FocusWorkflowWindow(popup))return;
        if(m_GalleryPickerFrames%3==0)
            ActivateWorkflowItem(popup,hash("##material-choice",hash(amber,popup->ID)));
    }
    else if(m_GalleryStep==2)
    {
        Check(mesh.Materials.count(slot.ID) && mesh.Materials.at(slot.ID)==amber,"Wrong illustrated choice");
        if(ActivateWorkflowItem(properties,hash("Edit shared",seed))) ++m_GalleryStep;
    }
    else if(m_GalleryStep==3 && a.m_Materials.HasDocument())
    {
        if(++m_GalleryMaterialFrames<12) return;
        Check(ImGui::FindWindowByName("###Material")->DockIsActive,"Fresh material document must dock");
        auto& doc=*a.m_Materials.m_Document;
        Check(doc.Reference()==amber,"Edit opened wrong material");
        auto draft=doc.Draft();draft.Roughness=.22f;
        doc.Begin();doc.Preview(draft);doc.Finish();
        Check(a.m_Materials.UndoRedo(false) && std::abs(doc.Draft().Roughness-.65f)<.00001f &&
              a.m_Materials.UndoRedo(true),"Gallery gesture undo/redo failed");
        a.m_Materials.RequestClose();
        ++m_GalleryStep;
    }
    else if(m_GalleryStep==4 && a.m_Documents.Pending())
    {
        auto& stack=ImGui::GetCurrentContext()->OpenPopupStack;
        if(!stack.empty() && stack.back().Window && ActivateWorkflowItem(stack.back().Window,stack.back().Window->GetID("Cancel"))) ++m_GalleryStep;
    }
    else if(m_GalleryStep==5 && !a.m_Documents.Pending())
    {
        Check(a.m_Materials.Dirty() && a.m_Materials.Save() && m_Editor.SaveScene(),"Independent saves failed");
        ++m_GalleryStep;
    }
    else if(m_GalleryStep==6)
    {
        auto saved=MaterialPreview::Request(assets,amber,3);
        if(!saved.Image.Handle || ++m_GallerySavedFrames<12) return;
        Check(std::abs(assets->Material(amber).Accepted->Roughness-.22f)<.00001f,"Saved override roughness lost");
        m_Done=true;Application::Get().GetWindow().RequestClose();++m_GalleryStep;
    }
    else if(m_GalleryStep==8)
    {
        ImGui::SetWindowFocus("Properties");
        if(a.m_Materials.HasDocument() || !properties->DockTabIsVisible) return;
        // Scrolling the adjacent picker row into view also exposes the reset action above it.
        auto* table=WorkflowPropertyRow(properties,hash("##property",hash("material",seed)));
        if(!table || table->LastFrameActive!=ImGui::GetFrameCount()) return;
        if(std::abs(ImGui::ScrollToRectEx(properties,table->OuterRect,ImGuiScrollFlags_KeepVisibleEdgeY).y)>1.f) return;
        if(ActivateWorkflowItem(properties,hash("Restore inheritance",seed))) ++m_GalleryStep;
    }
    else if(m_GalleryStep==9 && mesh.Materials.empty())
    {
        auto mat=assets->Material(slot.Material).Accepted;
        Check(mat && std::abs(mat->Roughness-.38f)<.00001f &&
              mat->Textures[0].Image=="ColorAlphaBasis/images/0.htex" && mat->Textures[0].S==TextureWrap::ClampToEdge &&
              m_Editor.SaveScene(),"Restored inherited state changed");
        m_Done=true;Application::Get().GetWindow().RequestClose();++m_GalleryStep;
        std::cout<<"PASS: Gallery illustrated assignment, independent save/relaunch and restore inheritance\n";
    }
}
