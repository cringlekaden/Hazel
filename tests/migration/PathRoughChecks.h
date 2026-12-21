// Included after PathOpticsChecks. Export raw first and second moments,
// not quantized pixels or reconstructed radiance. See rough.py.
static void RoughChecks(MetalRendererAPI& api)
{
    OpticalFixture sheets("FrostedSheets"),glass("SmoothGlass");
    auto sky=CreateRef<PreparedEnvironment>();
    sky->Background.Side=8;
    sky->Background.Mips.emplace_back(6*64*3,1.f);
    auto cfg=Camera({0,0,1},.00001f,96);
    cfg.Depth=1;
    cfg.RouletteStart=17;
    auto run=[&](std::string label,Ref<RenderRevision> root,bool lit=true,bool inside=false,double angle=0.) {
        if (lit) root->Environment=sky;
        glm::vec3 eye(0,0,inside ? 0 : 1);
        cfg.View=glm::lookAt(eye,eye+glm::vec3(std::sin(angle),0,-std::cos(angle)),glm::vec3(0,1,0));
        for (bool hitOnly:{true,false}) {
            cfg.BSDFOnly=hitOnly;
            unsigned count=label=="Haze" && !hitOnly ? 16 : 1;
            for (unsigned seed=0;seed<8;++seed) {
                cfg.Seed=313+7919*seed;
                PathView view;
                for (unsigned i=1;i<=count;++i) {
                    view.Update(api,root,cfg,false,count);
                    Wait(api,view.Pending);
                    view.Update(api,root,cfg,true,count);
                    if (i!=1 && i!=count) continue;
                    double mean=0,square=0,r=0,t=0,visible=0;
                    for (unsigned j=0;j<9216;++j) {
                        auto v=view.Completed->Sums()[j];
                        double value=double(v.g)/i;
                        mean+=value; square+=value*value;
                        r+=(unsigned(v.w)>>13)&31;
                        t+=(unsigned(v.w)>>18)&31;
                        visible+=(unsigned(v.w)>>8)&31;
                    }
                    std::cout<<"ROUGH "<<label<<' '<<hitOnly<<' '<<seed<<' '<<i<<' '<<mean/9216<<' '
                        <<square/9216<<' '<<r/9216<<' '<<t/9216<<' '<<visible/9216<<std::endl;
                }
            }
        }
    };
    for (auto m:{"Haze","Mixture","Mapped"}) {
        sheets.Place(2,{0,0,0},{12,10,1},m,true);
        run(m,sheets.Select({2}));
    }
    sheets.Place(2,{0,0,0},{12,10,1},"Haze",true);
    // Two angular bins per side of the thin wall. Count accepted draws
    // before multiplying by their random throughput (no roulette or NEE).
    auto bins=CreateRef<PreparedEnvironment>(*sky);
    auto& pixels=bins->Background.Mips[0];
    for (unsigned k=0;k<6*64;++k) {
        pixels[3*k]=k>=4*64 ? 1 : 0;
        pixels[3*k+2]=k>=4*64 && k%8>=2 && k%8<6 && k/8%8>=2 && k/8%8<6 ? 1 : 0;
    }
    auto angular=sheets.Select({2});
    angular->Environment=bins;
    cfg.BSDFOnly=true;
    unsigned counts[4]{};
    for (unsigned i=0;i<8;++i) {
        cfg.Seed=313+7919*i;
        PathView view;
        view.Update(api,angular,cfg,false,1);
        Wait(api,view.Pending);
        for (unsigned j=0;j<9216;++j) {
            auto v=view.Pending->Image->Sums()[j];
            unsigned base=(unsigned(v.w)>>18)&31 ? 2 : 0;
            counts[base]+=v.r>0;
            counts[base+1]+=v.b>0;
        }
    }
    std::cout<<"VNDF";
    for (auto n:counts) std::cout<<" "<<n;
    std::cout<<std::endl;
    sheets.Place(4,{0,0,.5},{2,2,1},"Veil");
    run("Coverage",sheets.Select({2,4}));
    run("grazing",sheets.Select({2}),true,false,1.32);
    glass.Place(2,{0,0,0},{-2,1,.4},"Frost",true);
    glass.Place(4,{0,0,0},{.5,.5,1},"Light");
    run("entry",glass.Select({2,4}),false);
    cfg.RouletteStart=1;
    run("roulette",glass.Select({2,4}),false);
    cfg.RouletteStart=17;
    run("exit",glass.Select({2}),true,true);
    run("critical",glass.Select({2}),true,true,std::asin(2./3)+.0001);
    run("TIR",glass.Select({2}),true,true,.88);
    glass.Place(2,{0,0,0},{-2,1,.4},"Polish",true);
    run("polish",glass.Select({2,4}),false);
    glass.Place(2,{0,0,0},{-2,1,.4},"EqualRough",true);
    run("equal",glass.Select({2,4}),false);
    glass.Place(2,{0,0,0},{-2,1,.4},"FrostBulk",true);
    run("bulk",glass.Select({2,4}),false);
    for (bool outside:{false,true}) {
        SubmittedLocalLight point;
        point.Position={0,0,outside ? -.4 : 0};
        point.Incident={.01,.01,.01};
        point.Range=10;
        auto root=glass.Select({2});
        root->LocalLights.push_back(point);
        run(outside ? "blocked" : "point",root,false);
    }
    // Existing narrow-gap and scale controls, now with continuous refraction.
    glass.World->GetEntityByUUID(3).GetComponent<MeshRendererComponent>()=
        glass.World->GetEntityByUUID(2).GetComponent<MeshRendererComponent>();
    cfg.Depth=8;
    for (float scale:{.001f,1.f,1000.f}) {
        glass.Place(2,{0,0,0},glm::vec3(-2,1,.4)*scale,"Frost",true);
        glass.Place(3,{0,0,-.4f*scale-std::max(4e-6f,.0001f*scale)},glm::vec3(2,1,.4)*scale,"Frost",true);
        cfg.View=glm::translate(glm::mat4(1),glm::vec3(0,0,-scale));
        auto root=glass.Select({2,3});
        root->Environment=sky;
        PathView v;
        v.Update(api,root,cfg,false,1);
        Wait(api,v.Pending);
        double avg=0;
        for (unsigned i=0;i<9216;++i) avg+=v.Pending->Image->Sums()[i].g/9216.;
        std::cout<<"GAP "<<scale<<' '<<avg<<std::endl;
        Check(avg>.45 && avg<1.1,"Rough separated glass");
    }
}
