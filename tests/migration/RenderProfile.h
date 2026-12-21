// Optional bounded UI pass profile. CPU intervals exclude native completion polling.
static void ProfileRendering(int maximum=2048)
{
    using Clock = std::chrono::steady_clock;
    auto ms = [](auto a, auto b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    auto summary = [](std::vector<double> v) {
        if (v.empty())
            return std::string("unavailable");
        std::sort(v.begin(), v.end());
        std::ostringstream o;
        o << std::fixed << std::setprecision(4) << v[v.size() / 2] << "/" << v[v.size() * 95 / 100];
        return o.str();
    };
    auto target=MakeNativeTestFramebuffer(1280,720);
    auto imageA = Texture2D::Create(TextureSpecification()),
         imageB = Texture2D::Create(TextureSpecification());
    uint32_t red = 0xff2030d0, blue = 0xffd03020;
    imageA->SetData(&red, 4);
    imageB->SetData(&blue, 4);
    for (bool mixed : {false, true})
        for (int count : {64, 512, 2048})
        {
            if(count>maximum)continue;
            std::ostringstream yaml;
            yaml << "SceneVersion: 3\nPresentation: {Mode: DisplayReferred, Background: [0, 0, 0, 1]}\nScene: Render profile\nEntities:\n- Entity: 1\n  "
                    "Relationship: {Parent: 0, Order: 0}\n  UICanvasComponent: {ReferenceSize: "
                    "[1280, 720], SafeInsets: [0, 0, 0, 0]}\n";
            for (int i = 0; i < count; ++i)
            {
                yaml << "- Entity: " << i + 2 << "\n  Relationship: {Parent: 1, Order: " << i
                     << "}\n  UIRectComponent: {LayoutVersion: 3, Offset: [" << (i % 32) * 40
                     << ", " << (i / 32) * 11
                     << "], FixedSize: [38, 10]}\n  SpriteRendererComponent: {Color: [0.2, 0.4, "
                        "0.6, 0.7]}\n";
                if (mixed && i % 2 == 0)
                    yaml << "  TextComponent: {TextString: 'Item', Color: [1, 1, 1, 0.9], Kerning: "
                            "0, LineSpacing: 0}\n  UITextStyleComponent: {Size: 8, Wrap: false}\n";
            }
            auto scene = CreateRef<Scene>();
            Check(SceneSerializer(scene).DeserializeText(yaml.str()),
                  "Render fixture import failed");
            scene->OnViewportResize(1280, 720);
            scene->PrepareSprites(true);
            RuntimeUI ui(*scene);
            auto first = scene->GetEntityByUUID(2);
            for (int mode = 0; mode < 3; ++mode)
            {
                std::vector<double> source, layout, prepare, submit, total;
                source.reserve(120);
                layout.reserve(120);
                prepare.reserve(120);
                submit.reserve(120);
                total.reserve(120);
                uint64_t allocations = 0;
                Renderer2D::Statistics stats;
                for (int frame = -20; frame < 120; ++frame)
                {
                    if (mode == 1)
                        first.GetComponent<UIRectComponent>().Offset.x = float((frame + 20) % 2);
                    if (mode == 2)
                    {
                        first.GetComponent<SpriteRendererComponent>().Source =
                            TextureSpriteSource{{}, 1, (frame + 20) % 2 ? imageA : imageB};
                        if (mixed)
                            first.GetComponent<TextComponent>().TextString =
                                (frame + 20) % 2 ? "Item" : "View";
                    }
                    target->Bind();
                    target->Clear({0,0,0,0});
                    s_Allocations = 0;
                    s_CountAllocations = true;
                    auto begin = Clock::now();
                    ui.Resolve({1280, 720});
                    auto resolved = Clock::now();
                    scene->PrepareSprites(true);
                    auto prepared = Clock::now();
                    Renderer2D::ResetStats();
                    ui.Draw();
                    auto end = Clock::now();
                    s_CountAllocations = false;
                    if (frame >= 0)
                    {
                        auto d = ui.Diagnostics();
                        source.push_back(d.LastSourceMilliseconds);
                        layout.push_back(d.LastLayoutMilliseconds);
                        prepare.push_back(ms(resolved, prepared) + d.LastPrepareMilliseconds);
                        submit.push_back(d.LastSubmitMilliseconds);
                        total.push_back(ms(begin, end));
                        allocations += s_Allocations;
                        stats = Renderer2D::GetStats();
                    }
                    FinishNativeTestFramebuffer(target);
                }
                std::cout << "RENDER_PROFILE " << (mixed ? "mixed" : "images") << " count=" << count
                          << " mode=" << mode << " source_ms=" << summary(source)
                          << " layout_ms=" << summary(layout) << " prepare_ms=" << summary(prepare)
                          << " submit_ms=" << summary(submit)
                          << " boundary+paint_ms=" << summary(total)
                          << " cpp_new=" << allocations
                          << " draws=" << stats.DrawCalls << " quads=" << stats.QuadCount
                          << " bytes=" << stats.UploadedBytes
                          << " prepared_reuse=" << ui.Diagnostics().PreparedReuses
                          << " prepared_rebuild=" << ui.Diagnostics().PreparedRebuilds
                          << " prepared_bytes=" << ui.Diagnostics().PreparedBytes << " flushes=";
                for (auto n : stats.Flushes)
                    std::cout << n << ",";
                std::cout << std::endl;
            }
        }
    std::cout << "PASS: 1280x720 UI-only render profile, 20 warm/120 measured frames, median/p95 "
                 "CPU intervals with completed native submissions\n";
}
