// Included in PathChecks. Same camera poses and transport for each reconstruction study.
static void ReconstructionStudy(MetalRendererAPI& api,const std::filesystem::path& folder,const std::string& mode)
{
    const bool tail=mode=="silk-reference";
    Check(mode=="reference" || mode=="motion-reference" || tail || mode=="guided" || mode=="distance" || mode=="split",
          "Unknown reconstruction study");
    if (tail) Check(std::getenv("HAZEL_TEST_ORDERED_DAY")!=nullptr,"Missing Day for Silk reference");
    auto replay=[&](const std::string& name,const Root& root,PathSettings cfg,float step) {
        if (tail && name!="day7") return;
        cfg.Sampler=ProductionLightSampler;
        cfg.Depth=8;
        cfg.Seed=811;
        const bool day=name.find("day")==0;
        cfg.Extent=day ? glm::uvec2(128,72) : name=="studio" ? glm::uvec2(224,126) : glm::uvec2(160);
        auto pose=cfg.View;
        PathView view;
        for (unsigned i=0;i<24;++i) {
            cfg.CameraID=i>=20 ? 2 : 1;
            const float travel=i<8 ? 0.f : i<20 ? float(i-7) : -7.f;
            cfg.View=glm::translate(glm::mat4(1),{travel*step,0,0})*pose;
            if (i>=14 && i<20) cfg.View=glm::rotate(glm::mat4(1),.005f*float(i-13),glm::vec3(0,1,0))*cfg.View;
            auto tag=name+"-"+std::to_string(i);
            if (tail) {
                if (i==19) for (auto seed:{49157u,53987u,67021u,71011u}) {
                    cfg.Seed=seed;
                    Render(api,root,cfg,2048,folder,tag+"-ref"+std::to_string(seed));
                }
                continue;
            }
            if (mode=="reference" || mode=="motion-reference") {
                const bool anchor=i==7 || i==12 || i==19 || i==20;
                if (i<7 || i>20 || anchor!=(mode=="reference")) continue;
                if (day && i==7) continue; // P1c2 held-out global 4 x 2048
                for (auto seed:{47111u,62017u}) {
                    cfg.Seed=seed;
                    Render(api,root,cfg,i==7 ? 256 : 64,folder,tag+"-ref"+std::to_string(seed));
                }
                continue;
            }
            cfg.Output=cfg.Extent;
            cfg.SpecularDistance=mode=="distance";
            cfg.SeparateGuides=mode=="split";
            auto batch=FrameFX(api,view,root,cfg,true);
            const auto& image=*batch->Image;
            if (image.ResetHistory) std::cout<<"RESET "<<tag<<std::endl;
            Check(image.Samples==(i<20 ? i+1 : i-19) && image.ResetHistory==(i==0 || i==20),
                  "Unexpected reconstruction discontinuity");
            if (day) Check(batch->Metrics.Sections==86 && batch->Metrics.Images==133,"Incomplete Day");
            const auto& scalar=image.Inspection->Planes[size_t(PathPlane::Auxiliary)];
            if (!cfg.SpecularDistance) {
                if (day) Check(scalar.empty(),"Mask allocated for ordered coverage");
                for (float value:scalar)
                    Check(value==0 || (!image.ResetHistory && value==1),"Invalid strength mask or reset");
                if (name=="SmoothGlass" && i==7 && !scalar.empty()) {
                    auto count=std::count(scalar.begin(),scalar.end(),1.f);
                    Check(count>0 && size_t(count)<scalar.size(),"Missing lamp or bypassed glass");
                }
            }
            SaveFX(image,folder/tag,i==7 || i==12 || i==19 || i==20);
            const auto& m=batch->Metrics;
            std::cout<<"REPLAY "<<name<<" "<<i<<" "<<m.QueryUS<<" "<<m.GuideUS<<" "
                     <<m.ReconstructionUS<<" "<<m.ResidentBytes<<std::endl;
        }
    };
    auto camera=Camera({0,1,3.55f},.785398185f,160);
    for (std::string name:{"SmoothGlass","Mirror","VolumeGlass","HollowGlass","RingGlass","MaterialGallery","Cornell"}) {
        OpticalFixture scene(name=="Mirror" ? "SmoothGlass" : name);
        if (name=="Mirror") for (unsigned id:{2,3})
            scene.World->GetEntityByUUID(id).GetComponent<MeshRendererComponent>().Materials.begin()->second=
                "Reference/IBLQuality_v2/Materials/M2R0.hmat";
        replay(name,scene.World->SealRenderScene(),camera,.018f);
    }
    auto studio=Project::LoadCandidate(std::filesystem::absolute("examples/RenderingShowcase/RenderingShowcase-PathStudio.hproj"));
    Check(bool(studio),"Missing Path Studio");
    auto surfaces=studio->LoadScene(studio->GetConfig().StartScene);
    camera.View=glm::lookAt(glm::vec3(3.8f,2.3f,5.5f),glm::vec3(.8f,.25f,-.4f),glm::vec3(0,1,0));
    camera.Projection=glm::perspective(.785398185f,16.f/9,.1f,100.f);
    replay("studio",surfaces->SealRenderScene(),camera,.04f);
    if (const auto* path=std::getenv("HAZEL_TEST_WALL_PROJECT")) {
        auto project=Project::LoadCandidate(std::filesystem::absolute(path));
        Check(bool(project),"Missing lamp study");
        auto lamp=project->LoadScene(project->GetConfig().StartScene);
        camera=Camera({-3.915f,2.093f,-2.4f},.76f,160);
        camera.Projection=glm::perspective(.76f,1.f,.005f,20.f);
        replay("lamp",lamp->SealRenderScene(),camera,.002f);
    }
    if (const auto* path=std::getenv("HAZEL_TEST_ORDERED_DAY")) {
        auto project=Project::LoadCandidate(std::filesystem::absolute(path));
        Check(bool(project),"Missing Day study");
        auto scene=project->LoadScene(project->GetConfig().StartScene);
        scene->OnViewportResize(512,288);
        camera.Projection=scene->GetPrimaryCameraEntity().GetComponent<CameraComponent>().Camera.GetProjection();
        auto root=scene->SealRenderScene();
        for (unsigned marker:{3,5,7}) {
            camera.View=glm::inverse(scene->GetWorldTransform(scene->GetEntityByUUID(marker)));
            replay("day"+std::to_string(marker),root,camera,-.04f);
        }
    }
}
