// Paired native buffers, identical camera and scene. Probe color, ID and depth
// across both empty floor and fixture geometry; far-world pose excludes the legacy patch.
bool GalleryGridChecks()
{
    if(m_CloseRelaunch || !std::getenv("HAZEL_GALLERY_GRID") || m_GridFrames>=30) return false;
    auto& editor=m_Editor;
    auto& camera=editor.m_NavigationCamera;
    unsigned step=m_GridFrames++ % 10;
    unsigned pose=(m_GridFrames-1)/10;
    if(!step)
    {
        camera.SetNavigation(EditorNavigation::Orbit);
        camera.RestoreOrbit(pose==2 ? glm::vec3(800,0,-400) : glm::vec3(0),pose==1?.035f:.45f,.3f,10);
        editor.m_ShowGrid=false;
    }
    if(step==4 || step==8)
    {
        FramebufferSpecification spec;
        spec.Width=320; spec.Height=180;
        spec.Attachments={FramebufferTextureFormat::RGBA16F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::Depth};
        auto target=EditorTestTarget(spec);
        target->Bind();target->ClearEditor(editor.m_EditorScene->Presentation().Background);
        target->ClearAttachment(1,-1);
        camera.SetViewportSize(float(spec.Width),float(spec.Height));
        SceneRenderView view;
        editor.m_EditorScene->OnUpdateEditor(0,camera,&view,target);
        editor.OnOverlayRender();
        if(MetalEditorTest()) {target->Unbind();CompleteEditorTarget(target);}

        std::vector<glm::vec4> colors;
        std::vector<int> ids;
        std::vector<float> depth;
        for(int y=5;y<int(spec.Height);y+=17) for(int x=5;x<int(spec.Width);x+=19)
        {
            colors.push_back(target->ReadColorPixel(0,x,y));
            ids.push_back(target->ReadPixel(1,x,y));
            float z=1.f;
            if(MetalEditorTest()) z=target->ReadDepthPixel(x,y);
            else glReadPixels(x,y,1,1,GL_DEPTH_COMPONENT,GL_FLOAT,&z);
            depth.push_back(z);
        }
        if(!MetalEditorTest()) target->Unbind();
        if(step==4)
        {
            m_GridColors=std::move(colors);m_GridIDs=std::move(ids);m_GridDepth=std::move(depth);
            editor.m_ShowGrid=true;
        }
        else
        {
            Check(ids==m_GridIDs && depth==m_GridDepth,"Ground grid changed picking or scene depth");
            size_t changed=0;
            for(size_t i=0;i<colors.size();++i) changed+=glm::length(glm::vec3(colors[i]-m_GridColors[i]))>.0005f;
            Check(changed>0,"Ground grid disappeared at pose "+std::to_string(pose));
            std::cout<<"PASS: Gallery floor pose "<<pose<<", "<<changed<<" changed color probes / "<<colors.size()<<" unchanged depth and ID probes\n";
        }
    }
    if(m_GridFrames==30) camera.SetNavigation(EditorNavigation::Planar);
    return true;
}
