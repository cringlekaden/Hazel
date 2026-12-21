// Included inside PathChecks. Read counters only after retirement, outside
// both GPU timestamps and the submission-to-completion wall interval.
static void MeasurePaths(MetalRendererAPI& api,const Root& root,PathSettings cfg,
                         const std::filesystem::path& folder,const std::string& name,bool fixed=false,bool day=false)
{
    unsigned optical=0,advanced=0;
    for (const auto& item:root->Instances) for (const auto& m:item->Draw.Materials) {
        optical+=m->TransmissionFactor>0;
        advanced+=m->IridescenceFactor>0 || m->AnisotropyStrength>0 || m->HasSheen() || m->ClearcoatFactor>0;
    }
    std::cout<<"FEATURES "<<name<<" optical="<<optical<<" advanced="<<advanced<<std::endl;
    PathView view;
    const auto pixels=cfg.Extent.x*cfg.Extent.y;
    std::vector<double> times;
    uint64_t closest=0,visibility=0,recovered=0;
    double cpu=0,wall=0;
    constexpr unsigned warm=4,count=32;
    for (unsigned i=0;i<warm+count;++i) {
        auto start=Clock::now();
        view.Update(api,root,cfg,false,warm+count,true);
        auto batch=view.Pending;
        Wait(api,batch);
        view.Update(api,root,cfg,true,warm+count);
        double elapsed=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
        const auto& m=batch->Metrics;
        Check(view.Completed && view.Completed->Samples==i+1 && m.QueryUS>0,"Invalid timing sample");
        if (day)
            Check(m.Sections==86 && m.Instances==86 && m.Images==133,"Incomplete Day benchmark");
        if (!i) std::cout<<"SETUP "<<name<<" prepare="<<m.PrepareUS<<" pipeline="<<m.PipelineUS
            <<" blas="<<m.PrimitiveUS<<" tlas="<<m.InstanceUS<<" resident="<<m.ResidentBytes
            <<" images="<<m.ImageBytes<<" geometry="<<m.GeometryBytes<<" as="<<m.PrimitiveBytes+m.InstanceBytes
            <<" sections="<<m.Sections<<" textures="<<m.Images<<std::endl;
        else Check(!m.BuiltPrimitives && !m.BuiltInstances && !m.ImageUploads,"Unexpected benchmark rebuild");
        if (i<warm) continue;
        times.push_back(m.QueryUS);
        cpu+=m.PrepareUS+m.RegisterUS+m.CompileUS+m.EncodeUS;
        wall+=elapsed;
        const auto* sums=view.Completed->Sums();
        for (unsigned k=0;k<pixels;++k) {
            unsigned work=unsigned(sums[k].w);
            if (fixed) Check((work&255)==cfg.Depth && ((work>>13)&1023)==cfg.Depth &&
                             !(work&0x1f00),"Changed fixed reflection path");
            closest+=1+(work&255);
            visibility+=(work>>8)&31;
            recovered+=work>>23;
        }
    }
    std::sort(times.begin(),times.end());
    double gpu=0;
    for (double t:times) gpu+=t;
    std::cout<<"BENCH "<<name<<" p50="<<times[15]<<" p95="<<times[30]<<" avg="<<gpu/count
        <<" samples_s="<<pixels*count*1.e6/gpu<<" rays_s="<<(closest+visibility)*1.e6/gpu
        <<" closest="<<closest<<" visibility="<<visibility<<" recovered="<<recovered
        <<" cpu="<<cpu/count<<" wall="<<wall/count<<" live="<<api.GraphStats().Live<<std::endl;
    Save(folder/(name+".pfm"),*view.Completed);
}

static void PathPerformance(MetalRendererAPI& api,const Root& box,const std::filesystem::path& folder,
                            const std::string& group)
{
    auto cfg=Camera({0,1,3.55f},.785398185f,256);
    cfg.Depth=8;
    cfg.Sampler=ProductionLightSampler;
    if (group=="fixture" || group=="opaque") {
        MeasurePaths(api,box,cfg,folder,"Cornell");
        auto project=Project::LoadCandidate(std::filesystem::absolute(
            "examples/RenderingShowcase/RenderingShowcase-PathStudio.hproj"));
        Check(bool(project),"Missing Path Studio");
        auto scene=project->LoadScene(project->GetConfig().StartScene);
        auto studio=cfg;
        studio.Extent={320,180};
        studio.Projection=glm::perspective(.785398185f,16.f/9,.1f,100.f);
        studio.View=glm::lookAt(glm::vec3(3.8f,2.3f,5.5f),glm::vec3(.8f,.25f,-.4f),glm::vec3(0,1,0));
        MeasurePaths(api,scene->SealRenderScene(),studio,folder,"Studio");
        if (group=="opaque") return;
    }
    if (group=="fixture" || group=="dielectric") {
        for (std::string name:{"SmoothGlass","VolumeGlass","HollowGlass","RingGlass","MaterialGallery"}) {
            if (group=="dielectric" && (name=="MaterialGallery" || name=="RingGlass")) continue;
            OpticalFixture fixture(name);
            MeasurePaths(api,fixture.World->SealRenderScene(),cfg,folder,name);
        }
    } else if (group!="isolated") throw std::invalid_argument("Unknown benchmark group");
    // No lights or emissive geometry in the isolated subset. Earlier
    // libraries must never read the current packed light table.
    OpticalFixture glass("SmoothGlass");
    if (group=="isolated") {
        auto slab=glass.Select({2});
        Check(!slab->Light && slab->LocalLights.empty() && !slab->Environment &&
              !PathLighting::Build(*slab,{},false,LightSampler::Uniform,0).Count,"Expected unlit slab");
        cfg.Sampler=LightSampler::Uniform;
        cfg.Extent={512,512};
        MeasurePaths(api,slab,cfg,folder,"Slab");
    }
    glass.Place(2,{0,0,0},{8,8,.4});
    auto root=glass.Select({2});
    cfg.View=glm::lookAt(glm::vec3(0),glm::vec3(1,0,-.85),glm::vec3(0,1,0));
    cfg.Projection=glm::perspective(.01f,1.f,.01f,100.f);
    cfg.RouletteStart=17;
    for (unsigned depth:{1,2,4,8}) {
        cfg.Depth=depth;
        MeasurePaths(api,root,cfg,folder,"TIR"+std::to_string(depth),true);
    }
}
