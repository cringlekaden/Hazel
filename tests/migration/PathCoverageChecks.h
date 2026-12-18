// Included inside PathChecks. Isolated accepted revisions, no permanent asset edits.
static void CoverageChecks(MetalRendererAPI& api,const std::filesystem::path& folder,bool fx)
{
    ShaderEval::Fixture fixture(folder/"coverage","examples/RenderingReference/Assets/Native/Direct_v1",
        [](GeometryData& g) {
            g.Primitives[0].Attributes|=MeshColor0;
            for (auto& v:g.Vertices) v.Color.a=.8f;
        });
    auto& scene=*fixture.SceneData;
    scene.Presentation().Background={0,0,0,1};
    auto publish=[&](bool rear,const MaterialDefinition& m) {
        const std::filesystem::path file=rear?"back.hmat":"front.hmat";
        FileSystem::WriteFileAtomically(fixture.Assets->Root()/file,[&](auto& out){out<<WriteMaterialText(m);});
        fixture.Assets->Reload(file);
    };
    auto front=ReadMaterial(fixture.Assets->Root()/"front.hmat");
    front.Alpha=MaterialAlpha::Blend;
    front.BaseColor.a=.75f;
    front.EmissiveStrength=1;
    auto rear=ReadMaterial(fixture.Assets->Root()/"back.hmat");
    rear.Emissive={0,1,0};
    rear.EmissiveStrength=1;
    if (fx) {
        // Opposite MASK step on the mirrored rear at triple the distance.
        // The two edges separate during the pan and cross after the cut.
        rear.Textures[0]=front.Textures[0];
        publish(false,front);
        publish(true,rear);
        auto root=scene.SealRenderScene();
        auto cfg=Camera({0,-.6f,.5f},.45f,128);
        cfg.Output=cfg.Extent;
        cfg.SamplesPerFrame=4;
        cfg.Depth=0;
        PathView fused,split;
        for (int i=0;i<24;++i) {
            cfg.View[3].x=i<8 ? 0 : i<20 ? .003f*(i-7) : -.025f;
            cfg.CameraID=i>=20 ? 2 : 1;
            cfg.SeparateGuides=false;
            auto a=FrameFX(api,fused,root,cfg,true)->Image;
            cfg.SeparateGuides=true;
            auto b=FrameFX(api,split,root,cfg,true)->Image;
            Check(a->Samples==unsigned(i<20 ? i+1 : i-19),"Unexpected fractional history");
            const auto& planes=a->Inspection->Planes;
            for (unsigned k=0;k<7;++k)
                Check(planes[k]==b->Inspection->Planes[k],"Split guides altered transport or guides");
            const auto& depth=planes[1];
            Check(depth[64*128+20]>depth[64*128+110],"Representative coverage did not select stable surfaces");
            double sum=0,squares=0;
            for (unsigned y=32;y<96;++y) for (unsigned x=100;x<120;++x) {
                auto v=planes[0][4*(128*y+x)];
                sum+=v; squares+=v*v;
            }
            double mean=sum/1280,variance=squares/1280-mean*mean;
            Check(std::abs(mean-.6)<.04 && std::abs(variance-.06)<.018,"Shared or biased fractional samples");
            SaveFX(*a,folder/("edge-"+std::to_string(i)),i==0 || i==8 || i==20);
            if (std::getenv("HAZEL_TEST_COVERAGE_REFERENCE") && (i==7 || i==12 || i==19 || i==20)) {
                auto raw=cfg;
                raw.Output={};
                raw.SamplesPerFrame=1;
                raw.SeparateGuides=false;
                for (auto seed:{47111u,62017u}) {
                    raw.Seed=seed;
                    Render(api,root,raw,256,folder,"edge-"+std::to_string(i)+"-ref"+std::to_string(seed));
                }
            }
        }
        std::cout<<"PASS fractional guide replay and 4 spp variance"<<std::endl;
        return;
    }
    // UV0.x=.3125, UV1.x=.15625. At u=.5 linear filtering averages the
    // two central texels with alpha 0 and 1. Expected .75*.8*.5=.30.
    auto& image=front.Textures[0];
    image.Coordinates={1,{.1875f,0},{2,2},0};
    image.Min=TextureFilter::LinearMipmapLinear;
    image.Mag=TextureFilter::Linear;
    rear.Alpha=MaterialAlpha::Blend;
    rear.BaseColor.a=.5f;
    publish(false,front);
    publish(true,rear);
    RayRequest request;
    request.Revision=scene.SealRenderScene();
    request.Domain=RayDomain::Surface;
    request.Measure=true;
    constexpr unsigned count=32768;
    std::mt19937 random(811);
    for (unsigned i=0;i<count;++i)
        request.Rays.push_back({{-.375,-.75,.5},{0,0,-1},0,2,255,RayMode::Closest,{0,0,0},uint32_t(random())});
    auto submit=[&] {
        auto b=api.InspectRays(request);
        Wait(api,b);
        return b;
    };
    auto closest=submit();
    unsigned first=0,second=0;
    for (unsigned i=0;i<count;++i) if (closest->Results[i].Key.w) {
        auto& s=closest->Surfaces[i];
        if (s.Position.z==0) {
            ++first;
            Check(std::abs(s.BaseChart.x-.5)<1e-5 && std::abs(s.Base.a-.3)<.002,"Filtered coverage chart");
        } else ++second;
    }
    std::cout<<"COVERAGE front="<<double(first)/count<<" rear="<<double(second)/count
             <<" blocked="<<double(first+second)/count<<std::endl;
    Check(std::abs(double(first)/count-.3)<.013 && std::abs(double(second)/count-.28)<.013,"Layer probabilities");
    for (auto& r:request.Rays) r.Mode=RayMode::Visibility;
    std::reverse(request.Rays.begin(),request.Rays.end());
    auto shadow=submit();
    for (unsigned i=0;i<count;++i)
        Check(closest->Results[i].Key.w==shadow->Results[count-1-i].Key.w,"Order-dependent binary coverage");
    for (auto& r:request.Rays) r.CoverageKey=uint32_t(random());
    auto independent=submit();
    double joint=0;
    for (unsigned i=0;i<count;++i) joint+=independent->Results[i].Key.w*shadow->Results[i].Key.w;
    Check(std::abs(joint/count-.58*.58)<.014,"Correlated connections");
    std::cout<<"COVERAGE joint="<<joint/count<<std::endl;
    auto cfg=Camera({-.375f,-.75f,.5f},.00001f,96);
    cfg.Depth=0;
    double error[2]{};
    for (unsigned seed=1;seed<=4;++seed) {
        cfg.Seed=811+seed*313;
        PathView view;
        for (unsigned i=1;i<=32;++i) {
            view.Update(api,request.Revision,cfg,false,32);
            Wait(api,view.Pending);
            view.Update(api,request.Revision,cfg,true,32);
            Check(view.Completed && view.Completed->Samples==i,"Fractional history lost");
            if (i!=1 && i!=32) continue;
            double r=0,g=0;
            for (unsigned j=0;j<96*96;++j) {
                auto sum=view.Completed->Sums()[j]/float(i);
                r+=sum.r; g+=sum.g;
                error[i==32]+=std::pow(sum.r-.3,2)/(4*96*96);
            }
            Check(std::abs(r/9216-.3)<.025 && std::abs(g/9216-.28)<.025,"Primary coverage energy");
        }
    }
    std::cout<<"COVERAGE mse1="<<error[0]<<" mse32="<<error[1]<<std::endl;
    Check(std::abs(error[0]-.21)<.01 && std::abs(error[1]-.21/32)<.0005,"Independent-seed convergence");

    auto resume=api.GateQueueForTesting();
    struct Unblock { std::function<void()> Signal; ~Unblock(){Signal();} } guard{resume};
    PathView old,edited;
    old.Update(api,request.Revision,cfg,false,1);
    front.BaseColor.a=0;
    publish(false,front);
    auto replacement=scene.SealRenderScene();
    edited.Update(api,replacement,cfg,false,1);
    Check(old.Pending && edited.Pending && !old.Pending->Complete,"Expected concurrent coverage versions");
    resume();
    Wait(api,old.Pending); Wait(api,edited.Pending);
    double before=0,after=0;
    for (unsigned i=0;i<9216;++i) {
        before+=old.Pending->Image->Sums()[i].r;
        after+=edited.Pending->Image->Sums()[i].r;
    }
    Check(before>2400 && after==0 && !edited.Pending->Metrics.BuiltInstances,"Coverage replacement tore revision");
    old.Update(api,replacement,cfg,true,1);
    Check(!old.Completed,"Stale coverage published");
    // Coplanar and roundoff-scale overlap reject atomically. Separated
    // surfaces preserve closest depth, including the alpha-zero hole.
    auto& transform=scene.GetEntityByUUID(102).GetComponent<TransformComponent>();
    request.Rays.resize(1);
    request.Rays[0].Mode=RayMode::Closest;
    rear.Alpha=MaterialAlpha::Opaque;
    publish(true,rear);
    for (float z:{0.f,-1e-7f}) {
        transform.Translation.z=z;
        request.Revision=scene.SealRenderScene();
        const auto serial=api.Observe()->Snapshot().Submitted;
        bool rejected=false;
        try { submit(); } catch (const std::invalid_argument& e) {
            rejected=std::string(e.what()).find("Ambiguous fractional layer")!=std::string::npos;
        }
        Check(rejected && api.Observe()->Snapshot().Submitted==serial,"Tied layer reached traversal");
    }
    transform.Translation.z=-.0001f;
    request.Revision=scene.SealRenderScene();
    Check(std::abs(submit()->Surfaces[0].Position.z+.0001f)<1e-7,"Separated rear hit lost");

    RenderMesh draw=ShaderEval::Draw(request.Revision,0);
    MaterialDefinition glass;
    glass.TransmissionFactor=1;
    draw.Materials[0]=CreateRef<MaterialDefinition>(glass);
    Check(DescribeBoundary(draw,0,false).OnTransmission==OpticalBoundary::Crossing::None,"Thin medium entry");
    glass.ThicknessFactor=.01f;
    draw.Materials[0]=CreateRef<MaterialDefinition>(glass);
    bool refused=false;
    try { DescribeBoundary(draw,0,true); } catch (const std::invalid_argument&) { refused=true; }
    auto entry=DescribeBoundary(draw,0,true,1),exit=DescribeBoundary(draw,0,false,1);
    Check(refused && entry.Interior==exit.Interior && !(entry.Interior==DescribeBoundary(draw,0,true,2).Interior) &&
          entry.OnTransmission==OpticalBoundary::Crossing::Enter && exit.OnTransmission==OpticalBoundary::Crossing::Exit,
          "Shell ownership or crossing orientation");
    std::cout<<"PASS fractional revisions, overlap and boundary intent"<<std::endl;
}
// Isolate one visibility dispatch. Reuse geometry, identical rays and two
// potential intersections. Keep CPU preparation and readback out of GPU time.
static void CoverageCost(MetalRendererAPI& api,const std::filesystem::path& folder)
{
    ShaderEval::Fixture fixture(folder/"timing","examples/RenderingReference/Assets/Native/Direct_v1");
    RayRequest request;
    request.Domain=RayDomain::Surface;
    request.Measure=true;
    std::mt19937 random(313);
    for (unsigned i=0;i<262144;++i)
        request.Rays.push_back({{-.375,-.75,.5},{0,0,-1},0,2,255,RayMode::Visibility,{0,0,0},uint32_t(random())});
    std::array<std::vector<double>,3> times;
    for (unsigned mode:{0,1,2,2,1,0}) {
        MaterialDefinition m;
        m.Alpha=mode==0 ? MaterialAlpha::Opaque : mode==1 ? MaterialAlpha::Mask : MaterialAlpha::Blend;
        m.BaseColor.a=.5f;
        for (auto file:{"front.hmat","back.hmat"}) {
            FileSystem::WriteFileAtomically(fixture.Assets->Root()/file,[&](auto& out){out<<WriteMaterialText(m);});
            fixture.Assets->Reload(file);
        }
        request.Revision=fixture.SceneData->SealRenderScene();
        for (unsigned i=0;i<23;++i) {
            auto b=api.InspectRays(request);
            Wait(api,b);
            if (i>=3) times[mode].push_back(b->Metrics.QueryUS);
            if (!i) {
                double blocked=0;
                for (const auto& hit:b->Results) blocked+=hit.Key.w;
                Check(std::abs(blocked/request.Rays.size()-(mode==2?.75:1))<.005,"Timing coverage mismatch");
            }
        }
    }
    for (unsigned i=0;i<3;++i) {
        auto& t=times[i];
        std::sort(t.begin(),t.end());
        std::cout<<"VISIBILITY mode="<<i<<" rays="<<request.Rays.size()<<" p50_us="<<(t[19]+t[20])/2
                 <<" p95_us="<<t[37]<<std::endl;
    }
}
