// Uses only the lifecycle runner's disposable test directory.
void CheckPreviewPublication()
{
    FramebufferSpecification spec;
    spec.Width=spec.Height=32;
    spec.Attachments={FramebufferTextureFormat::RGBA16F,FramebufferTextureFormat::RED_INTEGER,
                      FramebufferTextureFormat::Depth};
    auto target=Framebuffer::CreateEditor(spec);
    spec.Attachments={FramebufferTextureFormat::RGBA8};
    auto output=Framebuffer::CreateEditor(spec);
    auto paint=[&] {
        target->ClearEditor({.1f,.2f,.3f,1});
        target->ClearAttachment(1,-1);
    };
    const auto before=RenderCommand::GetRasterState();
    auto outer=before;
    outer.Viewport={1,2,54,68};
    RenderCommand::SetRasterState(outer);
    bool rejected=false;
    try {
        RenderPreview(target,output,[&] {
            paint();
            Renderer2D::BeginScene(glm::mat4(1));
            throw std::invalid_argument("Bad draft");
        });
    } catch (const std::invalid_argument&) { rejected=true; }
    Check(rejected && !output->GetEditorTexture().Handle,"Rejected draft escaped");
    Check(RenderCommand::GetRasterState().Viewport==outer.Viewport,"Cancelled preview changed viewport");
    RenderPreview(target,output,paint);
    Check(RenderCommand::GetRasterState().Viewport==outer.Viewport,"Editor display changed outer viewport");
    RenderCommand::SetRasterState(before);
    Check(output->GetEditorTexture().Handle,"Preview did not recover after rejected draft");
    {
        auto studio = ReadPreparedEnvironment(Resources::Resolve("MaterialStudio/v1"), "Studio.henv");
        Check(studio.Identity == "a4bcbd72a607baa41770dbae25e7e885a6d942b5ee169287296b2ad2c8206432" &&
              studio.Specular.Side == 64 && studio.Specular.Mips.size() == 5 &&
              studio.Background.Side == 64 && studio.Irradiance.Side == 16 && studio.BRDF.Side == 128,
              "Missing or mismatched editor-only material lighting");
    }
    auto root=m_Directory/"PreviewAssets";
    std::filesystem::create_directory(root);
    auto assets=CreateRef<ProjectAssets>(root);
    MaterialPreview::Bind(assets);
    const std::filesystem::path name="sample.tga";
    auto write=[&](uint8_t red) {
        uint8_t data[26]={0,0,2,0,0,0,0,0,0,0,0,0,2,0,1,0,32,40,0,0,red,255,0,0,red,255};
        FileSystem::WriteFileAtomically(root/name,[&](auto& out){
            out.write(reinterpret_cast<const char*>(data),sizeof(data));
        });
        assets->Refresh();
    };
    auto request=[&]{return MaterialPreview::Request(assets,name,3);};
    auto wait=[&] {
        const auto start=std::chrono::steady_clock::now();
        for (;;) {
            auto result=request();
            if (result.Status!="Loading") return result;
            MaterialPreview::RenderNext();
            Check(std::chrono::steady_clock::now()-start<std::chrono::seconds(5),"Pending thumbnail timed out");
            std::this_thread::yield();
        }
    };
    write(18);
    auto first=wait();
    Check(first.Image.Handle && first.Image.Owner && first.Height==80,"Missing original thumbnail "+first.Status);
    auto stamp = std::filesystem::last_write_time(root/name);
    write(89);
    std::filesystem::last_write_time(root/name, stamp);
    Check(!MaterialPreview::Cached(assets,name).Image.Handle && !request().Image.Handle,
          "Retired texture still published after replacement");
    MaterialPreview::RenderNext();
    // Publish a third epoch before collecting the second decode.
    assets->Refresh();
    Check(!request().Image.Handle,"Incomplete replacement became visible");
    auto third=wait();
    Check(third.Image.Handle && third.Image.Handle!=first.Image.Handle &&
          MaterialPreview::Cached(assets,name).Height==80,"Lost replacement image or crop");
    std::filesystem::remove(root/name);
    assets->Refresh();
    auto missing=wait();
    Check(!missing.Image.Handle && !missing.Status.empty() && !MaterialPreview::Cached(assets,name).Image.Handle,
          "Failed decode resurrected a removed asset");
    write(200);
    Check(wait().Image.Handle,"No preview recovery");
    // Overflow a stable ordered scan with real bitmap uploads, including
    // cold demand arriving before a second panel's selected item.
    std::vector<std::filesystem::path> tiles;
    for (size_t i = 0; i <= MaterialPreview::Capacity; ++i)
    {
        tiles.emplace_back("icon-" + std::to_string(i) + ".tga");
        std::filesystem::copy_file(root/name, root/tiles.back());
    }
    MaterialPreview::Bind(assets);
    auto scan = [&](bool selectLast) {
        size_t ready = 0;
        for (const auto& tile : tiles)
        {
            auto preview = MaterialPreview::Request(assets,tile,1);
            if (preview.Image.Handle) ++ready;
            else Check(preview.Status == "Loading" || preview.Status == MaterialPreview::OnSelection,
                       "Unexpected thumbnail failure " + preview.Status);
        }
        if (selectLast) MaterialPreview::Request(assets,tiles.back(),2);
        MaterialPreview::RenderNext();
        Check(MaterialPreview::ResidentImageBytes() <= MaterialPreview::PayloadBudget, "Thumbnail budget exceeded");
        return ready;
    };
    auto fill = [&](bool selectLast) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (scan(selectLast) != MaterialPreview::Capacity ||
               bool(MaterialPreview::Cached(assets,tiles.back()).Image.Handle) != selectLast)
        {
            Check(std::chrono::steady_clock::now() < until, "Thumbnail admission stalled");
            std::this_thread::yield();
        }
    };
    fill(false);
    Check(MaterialPreview::Request(assets,tiles.back(),1).Status == MaterialPreview::OnSelection,
          "Unadmitted thumbnail did not explain promotion");
    auto held = MaterialPreview::Cached(assets,tiles.front()).Image;
    for (int i = 0; i < 300; ++i)
        Check(scan(false) == MaterialPreview::Capacity &&
              MaterialPreview::Cached(assets,tiles.front()).Image.Handle == held.Handle,
              "Steady overflow scan evicted admitted images");
    fill(true);
    Check(held.Owner && first.Image.Owner && third.Image.Owner, "Promotion invalidated retained readers");
    std::cout << "PASS: bounded overflow, 300 stable scans, cross-panel selection promotion" << std::endl;
    MaterialPreview::Bind(Project::GetActive()->GetAssets());
    Check(!request().Image.Handle && first.Image.Owner,"Project switch lost a lease or exposed a stale texture");
    std::cout<<"PASS: thumbnail epoch, delayed decode, removal, retry and held reader"<<std::endl;
}
