// Runs only in the private Gallery project. Sample presentation cadence separately
// from request CPU time. Exclude readback recording from these measurements.
bool GalleryPerformance()
{
    if (!std::getenv("HAZEL_GALLERY_MEASURE") || m_CloseRelaunch || m_PerfFrame>=265) return false;
    using Clock = std::chrono::steady_clock;
    auto assets=m_Editor.m_EditorScene->GetAssets();
    const std::filesystem::path material="Imported/LiveBasis/materials/21265d1b04b81b51.hmat";
    const std::filesystem::path other="Gallery Amber.hmat";
    auto now=Clock::now();
    ++m_PerfFrame;
    if(m_PerfFrame==1)
    {
        Check(m_Editor.m_ContentBrowserPanel->Restore(".","",10,120),"Cannot configure benchmark drawer");
        MaterialPreview::Bind(nullptr);
    }
    if(m_PerfFrame==75)
    {
        MaterialPreview::Bind(assets);
        m_PreviewStart=now;
        MaterialPreview::Request(assets,material,3);
    }
    if(m_PerfFrame>=76 && !m_PreviewReady && MaterialPreview::Request(assets,material,3).Image.Handle)
    {
        m_PreviewReady=true;
        std::cout<<"Gallery cold request to first usable frame ms: "<<std::chrono::duration<double,std::milli>(now-m_PreviewStart).count()<<'\n';
    }
    const bool scrolling=m_PerfFrame>=170 && m_PerfFrame<235;
    if(scrolling)
    {
        auto* parent=ImGui::FindWindowByName("Content Browser");
        for(auto* window: ImGui::GetCurrentContext()->Windows)
            if(window->ParentWindow==parent && window->ScrollMax.y>0)
            {
                ImGui::SetScrollY(window,window->ScrollMax.y*float(m_PerfFrame%16)/15.f);
                ++m_ScrollSamples;
            }
    }
    const bool sample=(m_PerfFrame>=12 && m_PerfFrame<72) || (m_PerfFrame>=103 && m_PerfFrame<163) ||
                      (m_PerfFrame>=174 && m_PerfFrame<234);
    if(sample) m_PerfSamples.push_back(std::chrono::duration<double,std::milli>(now-m_PerfPrevious).count());
    m_PerfPrevious=now;
    if(m_PerfSamples.size()==60)
    {
        std::sort(m_PerfSamples.begin(),m_PerfSamples.end());
        std::cout<<"Gallery "<<(scrolling?"scroll":m_PerfFrame<75?"provider-off stationary":"warm stationary")
                 <<" frame ms p50="<<m_PerfSamples[29]<<" p95="<<m_PerfSamples[56]<<'\n';
        m_PerfSamples.clear();
    }
    if(m_PerfFrame==240)
    {
        Check(m_PreviewReady && m_ScrollSamples,"Gallery benchmark did not present or scroll");
        auto before=MaterialPreview::Request(assets,material,2);
        auto unrelated=MaterialPreview::Request(assets,other,2);
        Check(before.Image.Handle && unrelated.Image.Handle,"Benchmark images must be warm");
        auto dependency=assets->Root()/"ColorAlphaBasis/images/0.htex";
        // Re-publish the same valid color container with a new RGBA fallback
        // payload in the private copy. Preserve mtime to exercise content identity.
        auto stamp=std::filesystem::last_write_time(dependency);
        auto original=ReadAssetBytes(dependency,CookedTextureByteLimit);
        std::istringstream source(original);
        auto info=ReadCookedTextureInfo(source);
        auto updated=original;
        updated.at(size_t(info.Levels.front().RGBA8.Offset)) ^= 1;
        FileSystem::WriteFileAtomically(dependency,[&](auto& out){out.write(updated.data(),updated.size());});
        std::filesystem::last_write_time(dependency,stamp);
        assets->Refresh();
        Check(MaterialPreview::Request(assets,material,2).Status=="Loading" &&
              MaterialPreview::Request(assets,other,2).Image.Handle==unrelated.Image.Handle,
              "Dependency refresh must invalidate only consumers");
        FileSystem::WriteFileAtomically(dependency,[&](auto& out){out.write(original.data(),original.size());});
        assets->Refresh();
        std::cout<<"Gallery resident RGBA8 payload bytes: "<<MaterialPreview::ResidentImageBytes()<<'\n';
        m_RetiredPreview=unrelated.Image.Owner;
        MaterialPreview::Bind(CreateRef<ProjectAssets>(assets->Root()));
        Check(!MaterialPreview::Request(assets,other,3).Image.Handle,"Retired project published an image");
        MaterialPreview::RenderNext();
        Check(MaterialPreview::ResidentImageBytes()==0,"Previous generation survived the project switch");
        MaterialPreview::Bind(assets);
    }
    if(m_PerfFrame==264)
    {
        Check(m_RetiredPreview.expired(),"Preview owner retained after project replacement and GPU frames");
        std::cout<<"PASS: dependency refresh, unrelated cache hit, stale project rejection and retired image release\n";
        m_Editor.m_ContentBrowserPanel->Restore(".","",0,80);
    }
    return true;
}
