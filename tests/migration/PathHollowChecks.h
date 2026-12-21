// Included by PathChecks. FP64 Möller-Trumbore, parity and measured chords
// are independent of both the CPU winding classifier and native traversal.
static std::vector<double> Crossings(const RenderRevision& root,glm::dvec3 p,glm::dvec3 direction)
{
    std::vector<double> hits;
    auto d=glm::normalize(direction);
    CoverageGeometry::Triangles(root,{},false,[&](const CoverageGeometry::Triangle& t) {
        auto a=t.V[1]-t.V[0],b=t.V[2]-t.V[0],q=p-t.V[0];
        auto r=glm::cross(d,b),s=glm::cross(q,a);
        double det=glm::dot(a,r);
        if (std::abs(det)<1e-16) return;
        double u=glm::dot(q,r)/det,v=glm::dot(d,s)/det,x=glm::dot(b,s)/det;
        if (u>=-1e-10 && v>=-1e-10 && u+v<=1+1e-10 && x>0) hits.push_back(x);
    });
    std::sort(hits.begin(),hits.end());
    hits.erase(std::unique(hits.begin(),hits.end(),[](double a,double b){return b-a<1e-9;}),hits.end());
    return hits;
}

static void HollowChecks(MetalRendererAPI& api)
{
    OpticalFixture fixture("HollowGlass");
    auto sky=CreateRef<PreparedEnvironment>();
    sky->Background.Side=8;
    sky->Background.Mips.emplace_back(6*64*3,1.f);
    auto cfg=Camera({},.000001f,32);
    cfg.Depth=8;
    cfg.RouletteStart=17;
    auto shoot=[&](Ref<RenderRevision> root,glm::vec3 p,glm::vec3 d,unsigned expected,const char* name,bool tir=false) {
        root->Environment=sky;
        cfg.View=glm::lookAt(p,p+d,d.y==1 ? glm::vec3(0,0,1) : glm::vec3(0,1,0));
        auto distances=Crossings(*root,p,d);
        auto shell=ValidateOptics(*root,{},false).at(0);
        bool inside=distances.size()%2;
        Check(!shell.Convex() && shell.Contains(p)==inside,"Winding vs parity");
        Check(distances.size()==expected,"FP64 interval count");
        double glass=0,last=0;
        for (double t:distances) {
            if (inside) glass+=t-last;
            last=t;
            inside=!inside;
        }
        PathView view;
        view.Update(api,root,cfg,false,1,true);
        Wait(api,view.Pending);
        auto sums=view.Pending->Image->Sums();
        double green=0,r=0,t=0;
        for (unsigned i=0;i<1024;++i) {
            unsigned data=unsigned(sums[i].w);
            r+=((data>>13)&31)/1024.;
            t+=((data>>18)&31)/1024.;
            green+=sums[i].g/1024.;
        }
        std::cout<<"HOLLOW "<<name<<" crossings="<<distances.size()<<" straight_m="<<glass
                 <<" T="<<t<<" R="<<r<<" G="<<green<<" expect_G="<<(tir ? 0 : std::pow(.25,glass/.4))<<std::endl;
        if (tir) Check(r==8 && t==0,"Expected eight internal reflections");
        else Check(t==expected && r==0 && std::abs(green-std::pow(.25,glass/.4))<.001,"Wrong medium or travel");
    };
    OpticalFixture ring("RingGlass");
    ring.Place(2,{0,0,0},{1,1,1},"Filter",true);
    auto torus=ring.Select({2});
    shoot(torus,{0,0,1},{0,0,-1},4,"ring-exterior");
    shoot(torus,{0,0,0},{0,1,0},0,"through-hole");
    shoot(torus,{0,0,0},{0,0,-1},2,"hole-radial");
    shoot(torus,{0,0,.45},{0,0,-1},3,"ring-material");
    shoot(torus,{-1,0,.402},{1,0,-.002},4,"ring-grazing");
    bool onRing=false;
    try { ValidateOptics(*torus,{},false).at(0).Contains({0,0,.4}); }
    catch (const std::invalid_argument&) { onRing=true; }
    Check(onRing,"Ambiguous ring camera admitted");
    ring.Place(2,{0,0,0},{-2,1,.7},"Filter",true);
    shoot(ring.Select({2}),{.1,0,1},{0,0,-1},4,"ring-mirrored");
    ring.Place(2,{0,0,0},{4,1,1},"Absorber",true);
    shoot(ring.Select({2}),{0,0,.45},{1,0,-.85},3,"ring-TIR",true);
    fixture.Place(2,{0,0,0},{1,1,1},"Filter",true);
    auto square=fixture.Select({2});
    shoot(square,{0,0,1},{0,0,-1},4,"two-walls");
    shoot(square,{0,0,0},{0,0,-1},2,"air-cavity");
    shoot(square,{0,0,.45},{0,0,-1},3,"in-wall");
    shoot(square,{0,-.45,1},{0,0,-1},2,"base");
    shoot(square,{-1,0,.402},{1,0,-.002},4,"grazing-exit");
    shoot(square,{1,0,.398},{-1,0,.002},4,"grazing-entry");
    shoot(square,{0,.49999,1},{0,0,-1},4,"near-lip");
    shoot(square,{0,0,1},{0,-.1,-1},4,"inner-diagonal");
    cfg.Projection=glm::perspective(1.e-12f,1.f,.01f,100.f);
    shoot(square,{0,0,1},{0,0,-1},4,"shared-diagonal");
    // Bottom center fans have a shared vertex on both surfaces.
    shoot(square,{0,-1,0},{0,1,0},2,"bottom-poles");
    cfg.Projection=glm::perspective(1.e-6f,1.f,.01f,100.f);
    bool ambiguous=false;
    try { ValidateOptics(*square,{},false).at(0).Contains({0,0,.4}); }
    catch (const std::invalid_argument&) { ambiguous=true; }
    Check(ambiguous,"Boundary camera accepted");
    auto bad=[&](const char* label,auto mutate) {
        auto draw=square->Instances[0]->Draw;
        auto g=CreateRef<GeometryData>(draw.GeometryForDraw());
        mutate(*g);
        auto asset=CreateRef<MeshAsset>(*draw.Geometry);
        asset->Geometry=*g;
        draw.Geometry=asset;
        try { ValidateShell(draw,0,1,{}); }
        catch (const std::invalid_argument& e) { std::cout<<"REJECT "<<label<<" "<<e.what()<<std::endl; return; }
        throw std::runtime_error(label);
    };
    bad("open",[](auto& g){g.Primitives[0].IndexCount-=3;});
    bad("inverted",[](auto& g){std::reverse(g.Indices.begin(),g.Indices.end());});
    bad("winding",[](auto& g){std::swap(g.Indices[0],g.Indices[1]);});
    bad("degenerate",[](auto& g){g.Indices[0]=g.Indices[1];});
    bad("disconnected",[](auto& g){
        auto other=g;
        for (auto& v:other.Vertices) v.Position.x+=2;
        for (auto i:other.Indices) g.Indices.push_back(i+uint32_t(g.Vertices.size()));
        g.Vertices.insert(g.Vertices.end(),other.Vertices.begin(),other.Vertices.end());
        g.Primitives[0].IndexCount*=2;
    });
    bad("self-intersecting",[](auto& g){
        for (auto& v:g.Vertices) if (v.Position==glm::vec3(.4,-.4,.4)) v.Position.z=.6f;
    });
    bad("coplanar overlap",[](auto& g){
        for (auto& v:g.Vertices) if (v.Position.y==-.4f) v.Position.y=-.5f;
    });
    for (float shift:{0.f,.45f}) {
        fixture.Place(3,{shift,0,0},{.3,.3,.3},"Filter",true);
        auto root=fixture.Select({2,3});
        PathView view;
        auto before=api.Observe()->Snapshot().Submitted;
        bool failed=false;
        try { view.Update(api,root,cfg,false,1); }
        catch (const std::invalid_argument& e) { failed=std::string(e.what()).find("nested")!=std::string::npos; }
        Check(failed && !view.Pending && before==api.Observe()->Snapshot().Submitted,"Ambiguous medium dispatched");
    }
    fixture.Place(2,{0,0,0},{-2,1,.7},"Filter",true);
    shoot(fixture.Select({2}),{.1,0,1},{0,0,-1},4,"mirror-scale-retry");
    fixture.Place(2,{0,0,0},{4,1,1},"Absorber",true);
    shoot(fixture.Select({2}),{0,0,.45},{1,0,-.85},3,"TIR",true);
    // Unfold two internal reflections from z=.45 at the z=.4 and .5
    // interfaces. Stop on a narrow emitter back at z=.45.
    fixture.Place(4,{.2f/.85f,0,.45},{.01,.1,1},"Light");
    auto target=fixture.Select({2,4});
    cfg.Depth=2;
    PathView view;
    view.Update(api,target,cfg,false,1);
    Wait(api,view.Pending);
    double chord=.2*std::hypot(1.,.85)/.85;
    double expectedGreen=std::pow(.64,chord/.4);
    auto sums=view.Pending->Image->Sums();
    for (unsigned i=0;i<1024;++i)
        Check(((unsigned(sums[i].w)>>13)&1023)==2 && std::abs(sums[i].g-expectedGreen)<2.e-5,
              "Reflected segment absorption");
    std::cout<<"HOLLOW reflected_m="<<chord<<" G="<<sums[0].g<<" expect_G="<<expectedGreen<<std::endl;
    std::cout<<"PASS hollow controls"<<std::endl;
}

// A single wall and a slab with identical interfaces along every tested
// direction. Match material, transformed width, chord and scattering count.
static void WallCost(MetalRendererAPI& api)
{
    OpticalFixture wall("HollowGlass"),slab("SmoothGlass");
    wall.Place(2,{0,0,0},{4,1,1},"Absorber",true);
    slab.Place(2,{0,0,.45},{4,1,.1},"Absorber",true);
    auto a=slab.Select({2}),b=wall.Select({2});
    for (auto root:{a,b,b,a,b,a,a,b}) {
        auto cfg=Camera({0,0,.45},.01f,256);
        cfg.View=glm::lookAt(glm::vec3(0,0,.45),glm::vec3(1,0,-.4),glm::vec3(0,1,0));
        cfg.Depth=8;
        cfg.RouletteStart=17;
        PathView view;
        std::vector<double> gpu;
        for (unsigned i=0;i<36;++i) {
            view.Update(api,root,cfg,false,36,true);
            auto batch=view.Pending;
            Wait(api,batch);
            if (i>=4) gpu.push_back(batch->Metrics.QueryUS);
            view.Update(api,root,cfg,true,36);
            auto sums=view.Completed->Sums();
            for (unsigned k=0;k<65536;++k)
                Check(((unsigned(sums[k].w)>>13)&1023)==8,"Wall cost changed TIR events");
        }
        std::sort(gpu.begin(),gpu.end());
        std::cout<<"TIR8 "<<(root==a?"convex":"wall")<<" p50_us="<<gpu[15]<<" p95_us="<<gpu[30]<<std::endl;
    }
}

static void WallStudy(MetalRendererAPI& api,const std::filesystem::path& folder,const std::filesystem::path& path)
{
    auto project=Project::LoadCandidate(std::filesystem::absolute(path));
    Check(bool(project),"Missing wall project");
    auto scene=project->LoadScene(project->GetConfig().StartScene);
    auto root=scene->SealRenderScene();
    auto cfg=Camera({-3.915f,2.093f,-2.4f},.76f,256);
    cfg.Extent={512,288};
    cfg.Projection=glm::perspective(.76f,16.f/9,.005f,20.f);
    cfg.Depth=8;
    PathView view;
    for (unsigned j=0;j<128;++j) {
        view.Update(api,root,cfg,false,128);
        Wait(api,view.Pending);
        view.Update(api,root,cfg,true,128);
    }
    Save(folder/"wall-reference.pfm",*view.Completed);
    cfg.Output=cfg.Extent;
    cfg.SamplesPerFrame=4;
    view.Reset();
    for (unsigned j=0;j<12;++j) FrameFX(api,view,root,cfg,true);
    SaveFX(*view.Completed,folder/"wall");
    std::cout<<"PASS wall reference and MetalFX"<<std::endl;
}
