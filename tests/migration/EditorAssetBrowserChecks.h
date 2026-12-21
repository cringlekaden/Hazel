// The runner copies the complete project before this workflow edits a scene.
void AssetBrowserWorkflow()
{
    auto &a = *m_Editor.m_Authoring;
    auto &browser = *m_Editor.m_ContentBrowserPanel;
    auto &panel = a.m_Environments;
    const auto assets = Project::GetActive()->GetAssets();
    auto source = FileSystem::GetEnvironmentPath("HAZEL_TEST_HDR_REFERENCE");
    if (source.empty()) source = "Environments/Review.hdr";
    AssetPath(source,".hdr");
    auto result = source;
    result.replace_extension(".henv");
    auto capture = [&](const char* name) {
#ifdef HZ_PLATFORM_MACOS
        if (MetalEditorTest() && std::getenv("HAZEL_EDITOR_RECORD") && !m_BrowserCaptures.count(name))
        {
            if (std::string(name)=="review")
            {
                auto popup=ImGui::FindWindowByName("Create environment");
                if (!popup || !popup->Active) return;
                m_BrowserCaptureViewports[name]=popup->Viewport->ID;
            }
            m_BrowserCaptures[name] = static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting();
        }
#else
        (void)name;
#endif
    };
    auto find = [&](const auto& reference) {
        return std::find_if(browser.m_Entries.begin(),browser.m_Entries.end(),
            [&](const auto& entry){return entry.Relative == reference.generic_u8string();});
    };
    if (m_CloseRelaunch)
    {
        Check(m_Editor.m_EditorScene->Presentation().Environment.Asset == result &&
              bool(assets->Environment(result).Accepted),"Environment assignment failed to reload");
        Check(find(source)==browser.m_Entries.end(),"Published source reappeared on relaunch");
        m_Done=true;
        Application::Get().GetWindow().RequestClose();
        return;
    }
    if (std::getenv("HAZEL_TEST_MIXED_LIBRARY") && m_PerfFrame < 150)
    {
        using Clock=std::chrono::steady_clock;
        auto now=Clock::now();
        if (++m_PerfFrame==1)
        {
            Check(browser.Restore(".",".",0,80),"Mixed browser search unavailable");
            std::cout<<"Mixed asset catalog entries "<<browser.m_Entries.size()<<'\n';
        }
        if (m_PerfFrame==15 || m_PerfFrame==80) m_PerfSamples.clear();
        if ((m_PerfFrame>=16 && m_PerfFrame<=75) || (m_PerfFrame>=81 && m_PerfFrame<=140))
            m_PerfSamples.push_back(std::chrono::duration<double,std::milli>(now-m_PerfPrevious).count());
        if (m_PerfFrame>=78 && m_PerfFrame<=140)
        {
            auto parent=ImGui::FindWindowByName("Content Browser");
            for (auto window:ImGui::GetCurrentContext()->Windows)
                if (window->ParentWindow==parent && window->ScrollMax.y>0)
                    ImGui::SetScrollY(window,window->ScrollMax.y*float(m_PerfFrame-78)/62.f);
        }
        if (m_PerfFrame==75 || m_PerfFrame==140)
        {
            std::sort(m_PerfSamples.begin(),m_PerfSamples.end());
            std::cout<<"Mixed library "<<(m_PerfFrame==75?"stationary":"scroll")<<" p50/p95 ms "
                     <<m_PerfSamples[29]<<"/"<<m_PerfSamples[56]<<" retained preview payload "
                     <<MaterialPreview::ResidentImageBytes()<<'\n';
            Check(MaterialPreview::ResidentImageBytes()<=MaterialPreview::PayloadBudget,"Preview payload limit exceeded");
        }
        if (m_PerfFrame==150) browser.Restore(".","",0,80);
        m_PerfPrevious=now;
        return;
    }
    if (!m_GalleryFrames++) m_ImportStarted=std::chrono::steady_clock::now();
    Check(std::chrono::steady_clock::now()-m_ImportStarted<std::chrono::minutes(2),
          "Asset Browser timed out at "+std::to_string(m_GalleryStep));
    if (m_ImportWait) { --m_ImportWait; return; }
    if (m_GalleryStep==0)
    {
        const auto path=assets->Root()/source;
        if (!std::filesystem::exists(path))
        {
            std::filesystem::create_directories(path.parent_path());
            std::filesystem::copy_file(Resources::Resolve("Templates/Native/Environment_v1/Neutral.hdr"),path);
        }
        if (m_GalleryFrames < 8) return;
        capture("default-browser");
        browser.Reveal(path);
        auto entry=find(source);
        Check(entry!=browser.m_Entries.end() && entry->NeedsImport,"HDR source not discoverable");
        ++m_GalleryStep;
        m_ImportWait=12;
    }
    else if (m_GalleryStep==1)
    {
        auto view=MaterialPreview::Request(assets,source,3);
        if (!view.Image.Handle) { Check(view.Status=="Loading",view.Status); return; }
        capture("needs-import");
        // Reveal focuses the real result item; Enter must work from that focus.
        auto* window=ImGui::GetCurrentContext()->NavWindow;
        if (!window || !window->ParentWindow ||
            std::string_view(window->ParentWindow->Name) != "Content Browser") return;
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter,true);
        ++m_GalleryStep;
        m_ImportWait=8;
    }
    else if (m_GalleryStep==2)
    {
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter,false);
        if (!panel.m_Importing) return;
        Check(panel.m_Destination==result.generic_u8string(),"HDR review suggested a nonportable destination: "+panel.m_Destination);
        capture("review");
        Check(panel.m_CreateValues.Profile==EnvironmentProfile::Preview(),"Unexpected HDR profile");
        auto popup=ImGui::FindWindowByName("Create environment");
        if (popup && popup->Active && ActivateWorkflowItem(popup,popup->GetID("Import environment")))
            ++m_GalleryStep;
    }
    else if (m_GalleryStep==3)
    {
        if (panel.HasDocument() && a.m_Tools.Busy() && panel.OperationStatus &&
            panel.OperationStatus().find("GGX")!=std::string::npos) capture("preparing");
        if (!panel.HasDocument() || a.m_Tools.Busy() || !a.m_Report.Operation) return;
        Check(a.m_Report.Success,a.m_Report.Output);
        Check(browser.m_Selected==assets->Root()/result && find(source)==browser.m_Entries.end() &&
              find(result)!=browser.m_Entries.end(),"Published environment did not replace its source");
        Check(bool(assets->Environment(result).Accepted),"Missing prepared lighting");
        ++m_GalleryStep;
        m_ImportWait=8;
    }
    else if (m_GalleryStep==4)
    {
        capture("published");
        auto window=ImGui::FindWindowByName("###Environment");
        if (window && window->Active && ActivateWorkflowItem(window,window->GetID("Apply to scene")))
            ++m_GalleryStep;
    }
    else if (m_GalleryStep==5 && m_Editor.m_EditorScene->Presentation().Environment.Asset==result)
    {
        Check(m_Editor.SaveScene(),"Scene save with imported environment failed");
        m_NativeEnvironmentAcceptance = Read(assets->Root()/EnvironmentAcceptance(result));
        panel.m_Open=false;
        browser.Reveal(assets->Root()/result);
        m_GalleryStep=50;
        m_ImportWait=10;
    }
    else if (m_GalleryStep==50)
    {
        capture("result-in-browser");
        panel.Show();
        std::filesystem::rename(assets->Root()/source,m_Directory/"offline.hdr");
        a.PrepareEnvironment(result);
        m_GalleryStep=6;
    }
    else if (m_GalleryStep==6 && !a.m_Tools.Busy())
    {
        Check(!a.m_Report.Success && Read(assets->Root()/EnvironmentAcceptance(result))==m_NativeEnvironmentAcceptance,
              "Missing HDR replaced accepted lighting");
        Check(browser.m_ImportStatus.count(assets->Root()/result),"No failure status on accepted environment");
        browser.Reveal(assets->Root()/result);
        ++m_GalleryStep;
        m_ImportWait=10;
    }
    else if (m_GalleryStep==7)
    {
        capture("failed-reimport");
        std::filesystem::rename(m_Directory/"offline.hdr",assets->Root()/source);
        a.PrepareEnvironment(result);
        ++m_GalleryStep;
    }
    else if (m_GalleryStep==8 && !a.m_Tools.Busy())
    {
        Check(a.m_Report.Success && !browser.m_ImportStatus.count(assets->Root()/result),
              "Environment retry did not clear failure");
        std::cout<<"PASS: native HDR preview, prepare, publish, reveal, failed preparation, retry, scene assignment and save\n";
        unsigned char pixels[18+16]{};
        pixels[2]=2;
        pixels[12]=pixels[14]=2;
        pixels[16]=32;
        pixels[17]=0x20;
        for (size_t i=18; i<sizeof(pixels); i+=4)
        {
            pixels[i+(i<26 ? 2 : 0)]=255;
            pixels[i+3]=255;
        }
        auto input=m_Directory/"Phase2Image.tga";
        FileSystem::WriteFileAtomically(input,[&](auto& out){out.write(reinterpret_cast<const char*>(pixels),sizeof(pixels));});
        a.m_Sprites.BeginImport("Textures",false,{},input);
        ++m_GalleryStep;
    }
    else if (m_GalleryStep==9 || m_GalleryStep==11)
    {
        auto window=ImGui::FindWindowByName("Import project texture");
        if (window && window->Active &&
            ActivateWorkflowItem(window,window->GetID(m_GalleryStep==9 ? "Import and Open" : "Reimport image")))
            ++m_GalleryStep;
    }
    else if (m_GalleryStep==10 || m_GalleryStep==12)
    {
        const std::filesystem::path image="Textures/Phase2Image.tga";
        if (a.m_Tools.Busy() || a.m_Sprites.m_Import) return;
        Check(a.m_Report.Success && browser.m_Selected==assets->Root()/image,"Image publication failed to reveal result");
        auto view=MaterialPreview::Request(assets,image,3);
        if (!view.Image.Handle) { Check(view.Status=="Loading",view.Status); return; }
        if (m_GalleryStep==10)
        {
            m_BrowserImage=view.Image;
            auto input=m_Directory/"Phase2Image.tga";
            auto bytes=Read(input);
            for (size_t i=18;i<bytes.size();i+=4) std::swap(bytes[i],bytes[i+2]);
            FileSystem::WriteFileAtomically(input,[&](auto& out){out.write(bytes.data(),bytes.size());});
            a.m_Sprites.BeginImport({},false,image,input);
            ++m_GalleryStep;
            return;
        }
        if (view.Image.Handle==m_BrowserImage.Handle) return;
        Check(Read(assets->Root()/image)==Read(m_Directory/"Phase2Image.tga"),"Reimport produced unexpected bytes");
        std::cout<<"PASS: native image import and reimport refreshed illustrated selection\n";
        SpriteSheetDefinition sheet;
        sheet.Texture=image;
        sheet.Sampling.Width=sheet.Sampling.Height=2;
        sheet.Regions={{1,"Top",{0,0,2,1}},{2,"Bottom",{0,1,2,1}}};
        auto text=WriteSpriteSheetText(sheet);
        FileSystem::WriteNewFile(assets->Root()/"Textures/Phase2Regions.hsprites",text);
        m_BrowserImage={};
        ++m_GalleryStep;
    }
    else if (m_GalleryStep==13)
    {
        auto first=MaterialPreview::Request(assets,"Textures/Phase2Regions.hsprites",3,nullptr,1);
        auto second=MaterialPreview::Request(assets,"Textures/Phase2Regions.hsprites",3,nullptr,2);
        if (!first.Image.Handle || !second.Image.Handle)
        {
            Check(first.Image.Handle || first.Status=="Loading",first.Status);
            Check(second.Image.Handle || second.Status=="Loading",second.Status);
            return;
        }
        Check(first.Image.Handle!=second.Image.Handle && first.Width==160 && first.Height==80,
              "Sprite region thumbnails lost identity or crop aspect");
        std::cout<<"Mixed library ready-image payload after publication and two region requests: "
                 <<MaterialPreview::ResidentImageBytes()<<" bytes\n";
        m_RetiredPreview=second.Image.Owner;
        MaterialPreview::Bind(nullptr);
        Check(MaterialPreview::ResidentImageBytes()==0,"Preview service retained images after project retirement");
        ++m_GalleryStep;
        m_ImportWait=16;
    }
    else if (m_GalleryStep==14)
    {
        Check(m_RetiredPreview.expired(),"GPU-completion pins retained a retired sprite thumbnail");
        std::cout<<"PASS: distinct native sprite crops and preview retirement\n";
        m_Done=true;
        Application::Get().GetWindow().RequestClose();
    }
}
