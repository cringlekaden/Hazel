// Single-event, raw scene-linear controls. A miss after reflection reaches
// the sky, while entry sees only the internal emitter. Exit starts in glass.
static void BulkFilmChecks(MetalRendererAPI& api,const std::filesystem::path& folder)
{
    namespace fs=std::filesystem;
    const fs::path source="examples/RenderingReference", scratch=fs::absolute(folder/"film");
    fs::create_directories(scratch/"Assets/Scenes");
    for (auto dir:{"Reference/Optics_v1","Native/Direct_v1"}) {
        fs::create_directories(scratch/"Assets"/dir);
        fs::copy(source/"Assets"/dir,scratch/"Assets"/dir,fs::copy_options::recursive);
    }
    for (auto file:{"RenderingReference-SmoothGlass.hproj","Assets/Scenes/SmoothGlass_v1.hazel"})
        fs::copy_file(source/file,scratch/file);
    OpticalFixture slab("SmoothGlass",scratch);
    slab.Place(2,{0,0,0},{-4,4,.4},"Solid");
    slab.Place(4,{0,0,0},{2,2,1},"Light");
    auto sky=CreateRef<PreparedEnvironment>();
    sky->Background.Side=8;
    sky->Background.Mips.emplace_back(6*64*3,1.f);
    auto run=[&](std::string label,int side,float angle,float rough,float nm=395,float strength=1) {
        MaterialDefinition m;
        m.Name="Test film";
        m.Roughness=rough;
        m.TransmissionFactor=1;
        m.ThicknessFactor=.4f;
        m.IndexOfRefraction=label=="lamp" ? 1.6f : 1.5f;
        m.IridescenceIOR=2;
        m.IridescenceFactor=strength;
        m.IridescenceThicknessMinimum=m.IridescenceThicknessMaximum=nm;
        if (label=="absorb") {
            m.AttenuationDistance=.4f;
            m.AttenuationColor={.25f,.64f,.81f};
            m.BaseColor={.8f,.6f,1,1};
        }
        auto assets=slab.Owner->GetAssets();
        const char* file="Reference/Optics_v1/Solid.hmat";
        FileSystem::WriteFileAtomically(assets->Root()/file,[&](auto& out){out<<WriteMaterialText(m);});
        assets->Reload(file);
        auto root=side==1 ? slab.Select({2,4}) : slab.Select({2});
        if (side!=1) root->Environment=sky;
        auto eye=glm::vec3(0,0,side==2 ? 0 : 1);
        auto cfg=Camera(eye,1.e-6f,96);
        cfg.View=glm::lookAt(eye,eye+glm::vec3(std::sin(angle),0,-std::cos(angle)),glm::vec3(0,1,0));
        cfg.Depth=1;
        cfg.RouletteStart=label=="roulette" ? 1 : 17;
        for (bool hitOnly:{true,false}) for (unsigned seed=0;seed<8;++seed) {
            cfg.BSDFOnly=hitOnly;
            cfg.Seed=313+7919*seed;
            PathView view;
            unsigned count=!hitOnly && (label=="roughR" || label=="roughT" || label=="roughExit") ? 16 : 1;
            for (unsigned i=1;i<=count;++i) {
                view.Update(api,root,cfg,false,count,true);
                auto batch=view.Pending;
                Wait(api,batch);
                view.Update(api,root,cfg,true,count);
                if (i!=1 && i!=count) continue;
                glm::dvec3 sum{},square{};
                unsigned r=0,t=0;
                for (unsigned k=0;k<9216;++k) {
                    auto v=view.Completed->Sums()[k];
                    auto value=glm::dvec3(v)/double(i);
                    sum+=value; square+=value*value;
                    r+=(unsigned(v.w)>>13)&31;
                    t+=(unsigned(v.w)>>18)&31;
                }
                std::cout<<"BULK "<<label<<" "<<hitOnly<<" "<<seed<<" "<<i;
                for (auto rgb:{sum,square}) for (unsigned k=0;k<3;++k) std::cout<<" "<<rgb[k]/9216;
                std::cout<<" "<<r/9216.<<" "<<t/9216.<<" "<<batch->Metrics.QueryUS<<std::endl;
            }
        }
    };
    run("mirror",0,.6f,0);
    run("lamp",0,.6f,0);
    run("smoothT",1,.6f,0);
    run("smoothExit",2,std::asin(std::sin(.6f)/1.5f),0);
    run("critical",2,std::asin(2.f/3)-.0001f,0);
    run("tir",2,std::asin(2.f/3)+.0001f,0);
    run("zero",0,.6f,0,0);
    run("off",0,.6f,0,395,0);
    run("partial",0,.6f,0,23,.5f);
    run("thick",0,.6f,0,6000);
    run("roughR",0,.6f,.6f);
    run("roughT",1,0,.6f);
    run("roughExit",2,.65f,.6f);
    run("roulette",1,0,.6f);
    run("absorb",1,0,.6f);
    run("plain",1,0,.6f,395,0);
    run("limit",1,0,.6f,0);
}

// Same camera for the isolated lamp and the complete eligible population.
static void FilmStudy(MetalRendererAPI& api,const std::filesystem::path& folder,const char* path)
{
    auto project=Project::LoadCandidate(std::filesystem::absolute(path));
    Check(bool(project),"Missing film project");
    auto scene=project->LoadScene(project->GetConfig().StartScene);
    auto root=scene->SealRenderScene();
    auto cfg=Camera({-5.94f,1.055f,5.28f},.76f,256);
    cfg.Extent={512,288};
    cfg.Projection=glm::perspective(.76f,16.f/9,.005f,20.f);
    cfg.Depth=8;
    cfg.Seed=811;
    PathView view;
    for (unsigned i=0;i<128;++i) {
        view.Update(api,root,cfg,false,128,true);
        auto batch=view.Pending;
        Wait(api,batch);
        view.Update(api,root,cfg,true,128);
        const auto& m=batch->Metrics;
        if (!i) std::cout<<"FILM instances="<<m.Instances<<" images="<<m.ImageBytes<<" geometry="<<m.GeometryBytes
            <<" BLAS="<<m.PrimitiveBytes<<" TLAS="<<m.InstanceBytes<<" scratch="<<m.ScratchBytes
            <<" build_us="<<m.PrimitiveUS<<","<<m.InstanceUS<<std::endl;
        else Check(!m.BuiltPrimitives && !m.BuiltInstances,"Rebuilt film AS");
        unsigned recovered=0,t=0,r=0;
        for (unsigned j=0;j<512*288;++j) {
            unsigned data=unsigned(view.Completed->Sums()[j].w);
            recovered+=data>>23; t+=(data>>18)&31; r+=(data>>13)&31;
        }
        std::cout<<"STUDY "<<i<<" "<<m.PrepareUS<<" "<<m.QueryUS<<" "<<recovered<<" "<<t<<" "<<r<<std::endl;
        Check(t && r,"Missing film transport");
    }
    Save(folder/"film-reference.pfm",*view.Completed);
    cfg.Seed=1;
    cfg.Output=cfg.Extent;
    cfg.SamplesPerFrame=4;
    view.Reset();
    for (unsigned i=0;i<12;++i) {
        auto batch=FrameFX(api,view,root,cfg,true);
        std::cout<<"GUIDED "<<i<<" "<<batch->Metrics.QueryUS<<" "<<batch->Metrics.ReconstructionUS<<std::endl;
    }
    SaveFX(*view.Completed,folder/"film");
    std::cout<<"PASS film reference and MetalFX"<<std::endl;
}
