// Included by PathChecks. Use accepted assets and sealed placements, including
// for single-interface experiments. No alternate integrator or private assets.
struct OpticalFixture
{
    Ref<Project> Owner;
    Ref<Scene> World;
    explicit OpticalFixture(const std::string& name,
                            const std::filesystem::path& base="examples/RenderingReference") {
        Owner=Project::LoadCandidate(std::filesystem::absolute(base/("RenderingReference-"+name+".hproj")));
        Check(bool(Owner),"Missing optical project");
        World=Owner->LoadScene(Owner->GetConfig().StartScene);
    }
    void Place(unsigned id,glm::vec3 p,glm::vec3 size,const char* material=nullptr,bool v2=false) {
        auto entity=World->GetEntityByUUID(id);
        auto& t=entity.GetComponent<TransformComponent>();
        t.Translation=p; t.Scale=size; t.Rotation={};
        if (material) entity.GetComponent<MeshRendererComponent>().Materials.begin()->second=
            std::string(v2 ? "Reference/Optics_v2/" : "Reference/Optics_v1/")+material+".hmat";
    }
    Ref<RenderRevision> Select(std::initializer_list<unsigned> ids) {
        auto r=CreateRef<RenderRevision>(*World->SealRenderScene());
        r->Slots.clear();
        auto all=std::move(r->Instances);
        r->Instances.clear();
        for (auto id:ids) for (const auto& i:all) if (i->Draw.Identity==id) {
            r->Slots[i->Draw.Instance.Slot]=r->Instances.size();
            r->Instances.push_back(i);
        }
        Check(r->Instances.size()==ids.size(),"Missing optical placement");
        return r;
    }
};

static void OpticalChecks(MetalRendererAPI& api,const std::filesystem::path& folder,bool absorption)
{
    OpticalFixture sheets("ThinSheets"),glass("SmoothGlass");
    auto sky=CreateRef<PreparedEnvironment>();
    sky->Background.Side=8;
    auto& pixels=sky->Background.Mips.emplace_back(6*64*3,0.f);
    for (unsigned i=0;i<6*64;++i) pixels[3*i+(i/64==5 ? 1 : 0)]=1;
    auto cfg=Camera({0,0,1},.00001f,192);
    cfg.Depth=1;
    cfg.RouletteStart=17;
    struct Result { double R=0,T=0,Red=0,Green=0,Blue=0; };
    auto trace=[&](Ref<RenderRevision> r,bool useSky=true) {
        if (useSky) r->Environment=sky;
        PathView view;
        view.Update(api,r,cfg,false,1);
        Wait(api,view.Pending);
        auto* sums=view.Pending->Image->Sums();
        Result out;
        double w=1./(cfg.Extent.x*cfg.Extent.y);
        for (unsigned k=0;k<cfg.Extent.x*cfg.Extent.y;++k) {
            unsigned counts=unsigned(sums[k].w);
            out.R+=((counts>>13)&31)*w;
            out.T+=((counts>>18)&31)*w;
            out.Red+=sums[k].r*w; out.Green+=sums[k].g*w; out.Blue+=sums[k].b*w;
        }
        return out;
    };
    auto near=[](const char* label,double actual,double expected,double eps=.009) {
        std::cout<<"OPTICS "<<label<<" actual="<<actual<<" expected="<<expected<<std::endl;
        Check(std::abs(actual-expected)<eps,label);
    };
    auto reject=[&](Ref<RenderRevision> r,const std::string& reason) {
        bool failed=false;
        auto serial=api.Observe()->Snapshot().Submitted;
        try { trace(r); } catch (const std::invalid_argument& e) {
            std::cout<<"REJECT "<<e.what()<<std::endl;
            failed=std::string(e.what()).find(reason)!=std::string::npos;
        }
        Check(failed && api.Observe()->Snapshot().Submitted==serial,"Expected pre-dispatch rejection");
    };
    // Independent FP64 s and p amplitudes in angular form.
    auto fresnel=[](double a,double n) {
        if (a==0) return std::pow((1-n)/(1+n),2);
        if (std::sin(a)>=n) return 1.;
        double b=std::asin(std::sin(a)/n);
        return .5*(std::pow(std::sin(a-b)/std::sin(a+b),2)+std::pow(std::tan(a-b)/std::tan(a+b),2));
    };
    auto aim=[&](glm::vec3 position,double angle,bool rear=false) {
        cfg.View=glm::lookAt(position,position+glm::vec3(std::sin(angle),0,(rear?1:-1)*std::cos(angle)),glm::vec3(0,1,0));
    };
    if (absorption) {
        // The same authored thickness for every actual optical path.
        std::fill(pixels.begin(),pixels.end(),1.f);
        cfg.Depth=2;
        for (double scale:{.001,.5,1.,2.,1000.}) {
            glass.Place(2,{0,0,0},glm::vec3(-2,1,.4)*float(scale),"Filter",true);
            aim({0,0,scale},0);
            auto v=trace(glass.Select({2}));
            near("black",v.Red,0,2e-5);
            near("green",v.Green,std::pow(.25,scale),2e-5);
            near("blue",v.Blue,std::pow(.81,scale),2e-5);
        }
        aim({0,0,1},0);
        for (auto material:{"White","Infinite"}) {
            glass.Place(2,{0,0,0},{-2,1,.4},material,true);
            near(material,trace(glass.Select({2})).Red,1,2e-5);
        }
        glass.Place(2,{0,0,0},{-2,1,.4},"Filter",true);
        aim({0,0,0},0);
        near("inside",trace(glass.Select({2})).Green,.5,2e-5);
        glass.Place(4,{0,0,-.1},{1,1,1},"Light");
        near("emission",trace(glass.Select({2,4})).Blue,std::pow(.81,.25),2e-5);
        glass.Place(4,{0,0,-.1},{1,1,1},"Matte",true);
        auto direct=glass.Select({2,4});
        SubmittedLocalLight point;
        point.Position={0,0,.1}; point.Incident={1,1,1}; point.Range=10;
        direct->LocalLights.push_back(point);
        cfg.Depth=1;
        cfg.BSDFOnly=true;
        double falloff=std::pow(1-.0004*.0004,2)*.04*.04/std::pow(.0401,3);
        near("interior-light",trace(direct,false).Green,falloff/std::acos(-1.)*std::pow(.25,.75),2e-5);
        cfg.BSDFOnly=false;
        cfg.Depth=2;
        double a=.81;
        aim({0,0,0},a);
        glass.Place(2,{0,0,0},{-3,1,.4},"Absorber",true);
        glass.Place(4,{.8*std::tan(a)+.02,0,0},{.1,.1,1},"Light");
        auto internal=trace(glass.Select({2,4}));
        near("TIR-count",internal.R,2,2e-5);
        near("TIR-length",internal.Green,std::pow(.64,2/std::cos(a)),2e-5);
        glass.Place(4,{0,0,0},{1,1,1},"Light");
        aim({0,0,1},0);
        cfg.RouletteStart=1;
        near("eta-absorption",trace(glass.Select({2,4}),false).Green,.96*.8/2.25,.01);
        cfg.RouletteStart=17;
        cfg.Depth=4;
        glass.Place(2,{0,0,0},{-2,1,.4},"Filter",true);
        glass.World->GetEntityByUUID(3).GetComponent<MeshRendererComponent>()=
            glass.World->GetEntityByUUID(2).GetComponent<MeshRendererComponent>();
        glass.Place(3,{0,0,-.4001},{2,1,.4});
        near("separated",trace(glass.Select({2,3})).Green,.0625,2e-5);
        std::cout<<"PASS absorption"<<std::endl;
        return;
    }
    for (double n:{1.5,1.333}) {
        sheets.Place(2,{0,0,0},{50,50,1},n==1.5?"materials/e9036b4342dae1df":"Water");
        auto r=sheets.Select({2});
        for (bool paired:{false,true}) for (bool rear:{false,true}) for (double a:{0.,1.45}) {
            cfg.ParallelSheets=paired;
            aim({0,0,rear?-1:1},a,rear);
            auto v=trace(r);
            double f=fresnel(a,n);
            // Infinite series at the second interface.
            double expected=paired ? f+(1-f)*(1-f)*f/(1-f*f) : f;
            near("sheet-R",v.R,expected);
            near("sheet-T",v.T,1-expected);
            near("sheet-energy",v.Red+v.Green,1,1e-6);
            if (!a) near("straight",rear?v.Red:v.Green,1-expected);
        }
    }
    aim({0,0,1},0);
    const char* clear="materials/e9036b4342dae1df";
    sheets.Place(2,{0,0,0},{1,1,1},clear);
    sheets.Place(3,{0,0,-.0001},{1,1,1},clear);
    cfg.Depth=12;
    auto pair=trace(sheets.Select({2,3}));
    double f=1./13;
    near("two-paired",pair.Green,(1-f)/(1+f));
    sheets.Place(3,{0,0,0},{1,1,1});
    reject(sheets.Select({2,3}),"Ambiguous");
    cfg.ParallelSheets=false;
    sheets.Place(3,{0,0,-.5},{1,1,1},"Light");
    sheets.Place(4,{0,0,.5},{1,1,1},"Veil");
    cfg.Depth=1;
    near("delta-emitter",trace(sheets.Select({2,3})).Blue,.96);
    near("fractional-delta",trace(sheets.Select({2,3,4})).Blue,.6*.96);
    sheets.Place(2,{0,0,0},{1,1,1},"Blue");
    near("tinted",trace(sheets.Select({2,3})).Red,.96*.38+.04);
    sheets.Place(2,{0,0,0},{1,1,1},"Solid");
    reject(sheets.Select({2}),"invalid dielectric shell");

    glass.Place(2,{0,0,0},{-2,1,.4});
    glass.Place(4,{0,0,0},{1,1,1},"Light");
    auto slab=glass.Select({2});
    auto inside=glass.Select({2,4});
    auto shell=ValidateOptics(*slab,{},false).at(0);
    auto exit=DescribeBoundary(slab->Instances.front()->Draw,0,false,shell.Entry.Interior.Shell);
    Check(shell.Entry.Interior==exit.Interior && shell.Entry.Exterior==exit.Exterior &&
        shell.Entry.IncidentIOR()==1 && exit.IncidentIOR()==1.5f &&
        exit.TargetIOR()==1 && shell.Entry.TargetIOR()==1.5f,"Incorrect oriented medium identity");
    near("entry-radiance",trace(inside).Blue,.96/2.25);
    cfg.RouletteStart=1;
    near("entry-roulette",trace(inside).Blue,.96/2.25);
    cfg.Depth=12;
    near("reciprocal-roulette",trace(slab).Green,.96/1.04);
    cfg.RouletteStart=17;
    near("reciprocal",trace(slab).Green,.96/1.04);
    cfg.Depth=1;
    aim({0,0,.2f},0);
    reject(slab,"Camera on");
    for (double a:{0.,.4,std::asin(2./3)-.0001,std::asin(2./3)+.0001,.81}) {
        aim({0,0,0},a);
        auto v=trace(slab);
        double e=fresnel(a,1/1.5);
        near("inside-R",v.R,e);
        near("exit-radiance",v.Red+v.Green,(1-e)*2.25,.021);
    }
    cfg.Depth=3;
    near("internal-reflections",trace(slab).R,3,1e-6);
    // A narrow white target inside the slab discriminates Snell's direction
    // from straight-through and inverse-ratio implementations.
    double a=.6;
    aim({0,0,.3},a);
    double dx=.1*std::tan(a)+.2*std::tan(std::asin(std::sin(a)/1.5));
    glass.Place(4,{dx,0,0},{.0001,.1,1});
    cfg.Depth=1;
    near("Snell-hit",trace(glass.Select({2,4})).Blue,(1-fresnel(a,1.5))/2.25);
    glass.Place(4,{dx+.0002,0,0},{.0001,.1,1});
    near("Snell-miss",trace(glass.Select({2,4})).Blue,0);
    glass.Place(3,{0,0,0},{.1,.1,.1});
    reject(glass.Select({2,3}),"nested");
    cfg.Depth=2;
    for (float scale:{.001f,1.f,1000.f}) {
        aim({0,0,scale},0);
        glass.Place(2,{0,0,0},glm::vec3(-2,1,.4)*scale,"Equal");
        auto v=trace(glass.Select({2}));
        near("equal-ior",v.Green,1,1e-6);
        near("crossings",v.T,2,1e-6);
    }
    // A second validated placement must exit its own medium even with
    // the same material and a narrow air gap.
    glass.Place(2,{0,0,0},{-2,1,.4},"Solid");
    auto& mesh=glass.World->GetEntityByUUID(3).GetComponent<MeshRendererComponent>();
    mesh=glass.World->GetEntityByUUID(2).GetComponent<MeshRendererComponent>();
    glass.Place(3,{0,0,-.4001},{2,1,.4});
    aim({0,0,1},0);
    cfg.Depth=16;
    auto separated=glass.Select({2,3});
    auto shells=ValidateOptics(*separated,{},false);
    Check(shells.size()==2 && !(shells[0].Entry.Interior==shells[1].Entry.Interior),"Aliased glass placements");
    near("two-solids",trace(separated).Green,6./7.);
    glass.Place(3,{0,0,-.4000001},{2,1,.4});
    reject(glass.Select({2,3}),"Overlapping");

    MaterialDefinition m; m.TransmissionFactor=1; m.Roughness=0;
    for (int i=0;i<8;++i) {
        auto bad=m;
        switch (i) {
            case 0:bad.Roughness=.00001f; break;
            case 1:bad.ThicknessFactor=1; bad.Metallic=.01f; break;
            case 2:bad.IndexOfRefraction=0; break;
            case 3:bad.SpecularFactor=.9f; break;
            case 4:bad.AttenuationDistance=2; break;
            case 5:bad.ClearcoatFactor=.2f; bad.ThicknessFactor=1; break;
            case 6:bad.ThicknessFactor=.5f; bad.TransmissionFactor=.5f; break;
            case 7:bad.ThicknessFactor=1; bad.Textures[2].Image="normal.tga"; break;
        }
        Check(PathLighting::Unsupported(bad,i==0)!=nullptr,"Unsupported glass admitted");
    }
    // Red transmission texture (128/255, linear) on transformed UV1.
    // Uniform white illumination makes the mixed diffuse integral 1D.
    ShaderEval::Fixture fixture(folder/"mixture","examples/RenderingReference/Assets/Native/Direct_v1");
    auto publish=[&](const MaterialDefinition& material) {
        FileSystem::WriteFileAtomically(fixture.Assets->Root()/"front.hmat",
            [&](auto& out){out<<WriteMaterialText(material);});
        fixture.Assets->Reload("front.hmat");
        auto root=CreateRef<RenderRevision>(*fixture.SceneData->SealRenderScene());
        auto item=root->Instances.at(root->Instances[0]->Draw.Identity==101 ? 0 : 1);
        root->Instances={item};
        root->Slots={{item->Draw.Instance.Slot,0}};
        auto env=CreateRef<PreparedEnvironment>();
        env->Background.Side=8;
        env->Background.Mips.emplace_back(6*8*8*3,1.f);
        root->Environment=env;
        return root;
    };
    m.TransmissionFactor=.75f;
    m.BaseColor={.5,.5,.5,1};
    auto& map=m.Textures[unsigned(MaterialTexture::Transmission)];
    map.Image="back.tga";
    map.Coordinates={1,{.1875f,0},{2,2},0};
    auto mixed=publish(m);
    cfg=Camera({-.375,-.75,.5},.00001f,96);
    cfg.Depth=1;
    double integral=0;
    for (unsigned i=0;i<65536;++i) {
        double mu=(i+.5)/65536.;
        integral+=2*mu*(1-fresnel(std::acos(mu),1.5))/65536.;
    }
    double t=.75*128/255;
    double expected=.04+.96*.5*(t+(1-t)*integral);
    for (bool hitOnly:{true,false}) {
        cfg.BSDFOnly=hitOnly;
        double avg=0,transmission=0;
        for (unsigned i=0;i<8;++i) {
            cfg.Seed=313+7919*i;
            PathView v;
            v.Update(api,mixed,cfg,false,1);
            Wait(api,v.Pending);
            for (unsigned j=0;j<9216;++j) {
                auto sum=v.Pending->Image->Sums()[j];
                avg+=sum.r/(8.*9216);
                transmission+=((unsigned(sum.w)>>18)&31)/(8.*9216);
            }
        }
        near("mixed-transmission",transmission,.96*t);
        near(hitOnly ? "mixed-hit" : "mixed-MIS",avg,expected,.005);
    }
    m.TransmissionFactor=1;
    map={};
    m.Alpha=MaterialAlpha::Mask;
    m.BaseColor={1,1,1,.5f};
    auto masked=publish(m);
    cfg.BSDFOnly=false;
    near("mask-inclusive",trace(masked).T,.96);
    m.BaseColor.a=.49f;
    near("mask-hole",trace(publish(m)).T,0,1e-6);
    m.Roughness=.00001f;
    cfg.ParallelSheets=true;
    reject(publish(m),"rough parallel sheet");

    cfg=Camera({0,0,1},.00001f,96);
    cfg.Depth=1;
    sheets.Place(2,{0,0,0},{1,1,1},clear);
    auto pane=sheets.Select({2});
    pane->Environment=sky;
    double mse[2]{};
    std::vector<float> replay;
    for (unsigned k=0;k<=4;++k) {
        cfg.Seed=17+7919*(k%4);
        PathView v;
        for (unsigned i=1;i<=32;++i) {
            v.Update(api,pane,cfg,false,32);
            Wait(api,v.Pending);
            v.Update(api,pane,cfg,true,32);
            if (i!=1 && i!=32) continue;
            for (unsigned j=0;j<9216;++j) {
                float value=v.Completed->Sums()[j].r/i;
                if (k<4) mse[i==32]+=std::pow(value-.04,2)/(4*9216);
                if (!k) replay.push_back(value);
                if (k==4) Check(value==replay[j+(i==32 ? 9216 : 0)],"Optical replay changed");
            }
        }
    }
    near("mse1",mse[0],.04*.96,.003);
    near("mse32",mse[1],.04*.96/32,.00005);

    auto resume=api.GateQueueForTesting();
    struct Unblock { std::function<void()> Signal; ~Unblock(){Signal();} } guard{resume};
    PathView aView,bView;
    aView.Update(api,slab,cfg,false,1);
    auto old=aView.Pending;
    bView.Update(api,pane,cfg,false,1);
    Check(old && bView.Pending && !old->Complete,"Expected optical overlap");
    aView.Update(api,pane,cfg,true,1);
    resume();
    Wait(api,old);
    Wait(api,bView.Pending);
    Check(old->Cancelled && !old->Image && bView.Pending->Image,"Stale optical publication");
    std::cout<<"PASS optical admission, transport and orientation"<<std::endl;
}

static void OpticalStudy(MetalRendererAPI& api,const std::filesystem::path& folder,const std::string& mode)
{
    const bool rough=std::getenv("HAZEL_TEST_ROUGH_STUDY")!=nullptr;
    const char* gallery=std::getenv("HAZEL_TEST_GALLERY");
    std::vector<std::string> names={"SmoothGlass","ThinSheets","TIR","VolumeGlass","FrostedSheets"};
    if (gallery) names={gallery};
    for (std::string name:names) {
        if ((name=="VolumeGlass" || name=="FrostedSheets")!=rough) continue;
        bool internal=name=="TIR";
        if (internal && mode!="cost") continue;
        const bool vessel=name=="HollowGlass" || name=="RingGlass";
        OpticalFixture fixture(vessel ? name : gallery ? "MaterialGallery" : internal ? "SmoothGlass" : name);
        if (gallery && name!="MaterialGallery" && !vessel) {
            for (unsigned id:{2,3,4,5,12,13})
                fixture.World->GetEntityByUUID(id).GetComponent<MeshRendererComponent>().Materials.begin()->second=
                    "Reference/Transport_v1/"+(id<6 ? name : "Slate")+".hmat";
        }
        auto cfg=Camera({0,1,3.55f},.785398185f,256);
        cfg.Depth=8;
        Root root=fixture.World->SealRenderScene();
        if (internal) {
            fixture.Place(2,{0,0,0},{8,8,.4});
            root=fixture.Select({2});
            cfg=Camera({0,0,0},.01f,256);
            cfg.View=glm::lookAt(glm::vec3(0),glm::vec3(1,0,-.85),glm::vec3(0,1,0));
            cfg.Depth=8; cfg.RouletteStart=17;
        }
        if (mode=="detail") {
            // Isolate front cards and back bars without editing material data.
            for (bool front:{true,false}) {
                auto lights=CreateRef<RenderRevision>(*root);
                lights->Slots.clear();
                lights->Instances.clear();
                for (const auto& item:root->Instances) {
                    auto& draw=item->Draw;
                    if (!draw.Materials[0]->TransmissionFactor && (draw.World[3].z>3.55f)!=front) continue;
                    lights->Slots[draw.Instance.Slot]=lights->Instances.size();
                    lights->Instances.push_back(item);
                }
                auto tag=folder/(name+(front ? "-front" : "-back"));
                PathView raw,fx;
                auto reference=cfg;
                reference.Seed=811;
                for (unsigned j=0;j<256;++j) {
                    raw.Update(api,lights,reference,false,256);
                    Wait(api,raw.Pending);
                    raw.Update(api,lights,reference,true,256);
                }
                Save(tag.string()+"-reference.pfm",*raw.Completed);
                auto preview=cfg;
                preview.Output=preview.Extent;
                preview.SamplesPerFrame=4;
                preview.SpecularDistance=true;
                for (unsigned j=0;j<8;++j) FrameFX(api,fx,lights,preview,true);
                SaveFX(*fx.Completed,tag);
            }
            continue;
        }
        PathView view,split;
        if (mode=="cost") {
            std::vector<double> times;
            unsigned histogram[9]{};
            double depth=0,r=0,t=0,shadows=0,recovered=0;
            for (unsigned i=0;i<36;++i) {
                view.Update(api,root,cfg,false,36,true);
                auto batch=view.Pending;
                Wait(api,batch);
                view.Update(api,root,cfg,true,36);
                if (i<4) continue;
                times.push_back(batch->Metrics.QueryUS);
                auto sums=view.Completed->Sums();
                for (unsigned k=0;k<65536;++k) {
                    unsigned data=unsigned(sums[k].w);
                    ++histogram[data&255];
                    depth+=data&255; shadows+=(data>>8)&31;
                    r+=(data>>13)&31; t+=(data>>18)&31; recovered+=data>>23;
                }
            }
            std::cout<<"DEPTH "<<name;
            for (auto n:histogram) std::cout<<' '<<n;
            std::cout<<std::endl;
            std::sort(times.begin(),times.end());
            double n=65536.*times.size();
            std::cout<<"COST "<<name<<" p50_us="<<times[15]<<" p95_us="<<times[30]
                <<" samples_s="<<65536e6/times[15]<<" launches="<<depth/n<<" optical_depth="<<(r+t)/n<<" R="<<r/n
                <<" T="<<t/n<<" recovered="<<recovered<<" visibility="<<shadows/n<<" live="<<api.GraphStats().Live<<std::endl;
            continue;
        }
        for (unsigned i=0;i<24;++i) {
            cfg.View[3].x=i<8 ? 0 : i<20 ? .018f*(i-7) : -.15f;
            cfg.CameraID=i<20 ? 1 : 2;
            auto tag=folder/(name+"-"+std::to_string(i));
            if (mode=="fx" || mode=="fxcost") {
                cfg.Output=cfg.Extent;
                cfg.SamplesPerFrame=4;
                cfg.SpecularDistance=mode=="fx";
                cfg.SeparateGuides=false;
                auto batch=FrameFX(api,view,root,cfg,mode=="fx");
                Check(view.Completed->Samples==(i<20 ? i+1 : i-19),"Optical history cut");
                std::cout<<"RECON "<<name<<" frame="<<i<<" trace_us="<<batch->Metrics.QueryUS
                    <<" fx_us="<<batch->Metrics.ReconstructionUS<<std::endl;
                if (mode=="fxcost") continue;
                cfg.SeparateGuides=true;
                auto other=FrameFX(api,split,root,cfg,true);
                auto& planes=view.Completed->Inspection->Planes;
                for (unsigned j=0;j<8;++j)
                    Check(planes[j]==other->Image->Inspection->Planes[j],"Separate optical guides disagree");
                if (i==0 && name=="ThinSheets") {
                    unsigned k=128*256+128;
                    Check(planes[6][k]==0 && planes[4][4*k]==0 && std::abs(planes[5][4*k]-.04)<.001 &&
                        planes[3][4*k+2]>.99,"Unexpected primary pane guides");
                }
                if (i==0 && name=="FrostedSheets") {
                    unsigned k=128*256+128;
                    Check(std::abs(planes[6][k]-.6)<.003 && std::abs(planes[3][4*k])>.08 &&
                          std::abs(planes[4][4*k+1]-.94*(1-.75*128/255))<.004 &&
                          std::abs(planes[5][4*k]-.04)<.001,"Mapped thin guides");
                }
                SaveFX(*view.Completed,tag,i==0 || i==8 || i==20);
            } else {
                cfg.Seed=811;
                unsigned count=i==7 || i==19 || i==20 ? 128 : 16;
                view.Reset();
                for (unsigned j=0;j<count;++j) {
                    view.Update(api,root,cfg,false,count);
                    Wait(api,view.Pending);
                    view.Update(api,root,cfg,true,count);
                }
                Save(tag.string()+"-reference.pfm",*view.Completed);
            }
        }
        if (mode=="fx" && (name=="SmoothGlass" || name=="VolumeGlass")) {
            fixture.Place(2,{0,0,0},{2,1,.4});
            auto slab=fixture.Select({2,4});
            cfg.SeparateGuides=false;
            for (float z:{.21f,.19f,.18f,.21f}) {
                cfg.View=glm::translate(glm::mat4(1),glm::vec3(0,0,-z));
                auto image=FrameFX(api,view,slab,cfg,true)->Image;
                Check(image->ResetHistory==(z!=.18f),"Optical history transition");
            }
            Check(view.Completed->Samples==4,"Medium reset restarted sample sequence");
            std::cout<<"PASS exterior, interior, interior reuse and exit history"<<std::endl;
        }
        std::cout<<"PASS "<<name<<" "<<mode<<std::endl;
    }
}
