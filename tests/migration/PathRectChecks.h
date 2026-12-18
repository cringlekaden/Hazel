// Included by PathChecks.h. Use the shipped raw integrator and one scattering
// event so that the only paths are direct connections and BSDF emitter hits.
static void RectPaths(MetalRendererAPI& api,const std::filesystem::path& folder)
{
    ShaderEval::Fixture fixture(folder/"panels","examples/RenderingReference/Assets/Native/Direct_v1",
        [](GeometryData& g) {
            auto corner=g.Vertices.front();
            corner.Position={1,1,0};
            corner.UV={1,1};
            corner.UV1={.5,.5};
            g.Vertices.push_back(corner);
            g.Indices.insert(g.Indices.end(),{1,3,2});
            g.Primitives.front().IndexCount=6;
        });
    auto& scene=*fixture.SceneData;
    auto surface=[&](const char* name,float color) {
        MaterialDefinition m;
        m.SpecularFactor=0;
        m.BaseColor={color,color,color,1};
        m.DoubleSided=true;
        FileSystem::WriteFileAtomically(fixture.Assets->Root()/name,[&](auto& out){out<<WriteMaterialText(m);});
        fixture.Assets->Reload(name);
    };
    surface("front.hmat",.6f);
    surface("back.hmat",0);
    // EnTT's packed component vectors can reallocate on insertion. Create
    // every transform before borrowing any mutable pose across scene edits.
    auto panel=scene.CreateEntityWithUUID(103,"Key");
    auto bulb=scene.CreateEntityWithUUID(104,"Point");
    auto fill=scene.CreateEntityWithUUID(105,"Fill");
    scene.GetEntityByUUID(101).GetComponent<TransformComponent>().Translation={.5,.5,0};
    auto& blocker=scene.GetEntityByUUID(102).GetComponent<TransformComponent>();
    blocker.Translation={4,1,.5};
    blocker.Scale={2,2,1};
    auto camera=Camera({0,0,.25f},.0002f,96);
    camera.Depth=1;
    camera.Sampler=LightSampler::Uniform;
    auto render=[&](const Root& root,const PathSettings& cfg) {
        RayRequest r;
        r.Domain=RayDomain::Surface;
        r.Revision=root;
        r.Path=CreateRef<PathRequest>(PathRequest{cfg,{}});
        auto batch=api.InspectRays(r);
        Wait(api,batch);
        Check(batch->Image && batch->Image->Samples==1,"Missing raw panel sample");
        return batch->Image;
    };
    const double pi=std::acos(-1.);
    // Independent double-precision area quadrature. Receiver at the origin,
    // +Z normal, no Fresnel or environment. Sources in the z=1 plane.
    auto integrate=[&](double x0,double x1,double y0,double y1,double radiance) {
        constexpr int n=384;
        double sum=0;
        for (int i=0;i<n;++i) for (int j=0;j<n;++j) {
            double x=x0+(x1-x0)*(i+.5)/n,y=y0+(y1-y0)*(j+.5)/n;
            double r2=1+x*x+y*y;
            sum+=1/(r2*r2);
        }
        return .6/pi*radiance*sum*(x1-x0)*(y1-y0)/(n*n);
    };
    auto estimate=[&](const char* name,const Root& root,PathSettings cfg,double expected,unsigned runs=6) {
        double sum=0,squares=0;
        Ref<const PathImage> firstSample;
        for (unsigned i=0;i<runs;++i) {
            cfg.Seed=13219+7919*i;
            auto image=render(root,cfg);
            if (!i) firstSample=image;
            double mean=0;
            for (unsigned k=0;k<cfg.Extent.x*cfg.Extent.y;++k) {
                auto c=image->Sums()[k];
                Check(std::isfinite(c.r+c.g+c.b) && c.r>=0,"Nonfinite or negative panel response");
                mean+=c.r;
            }
            mean/=cfg.Extent.x*cfg.Extent.y;
            sum+=mean;
            squares+=mean*mean;
        }
        const double mean=sum/runs;
        const double sem=runs>1 ? std::sqrt(std::max(0.,squares-sum*mean)/(runs*(runs-1))) : 0.;
        std::cout<<"RECT "<<name<<" seeds="<<runs<<" mean="<<mean<<" sem="<<sem<<" cpu="<<expected<<std::endl;
        Check(std::abs(mean-expected)<=(expected==0 ? 1.e-6 : 5*sem+.001),name);
        return firstSample;
    };
    auto before=scene.SealRenderScene();
    auto baseline=render(before,camera);
    auto& pose=panel.GetComponent<TransformComponent>();
    pose.Translation={-.2f,.05f,1};
    pose.Scale={-1,1,1};
    auto& key=panel.AddComponent<RectLightComponent>();
    key.Width=1.5f;
    key.Height=1;
    key.Intensity=2;
    key.Color=glm::vec3(1);
    key.CastShadows=false; // Reference visibility is independent of raster maps.
    auto root=scene.SealRenderScene();
    auto table=PathLighting::Build(*root,{},false,LightSampler::Uniform,0);
    Check(root->RectLights.size()==1 && table.Count==1 && table.Words[0].x==2 &&
          table.First.at(table.Words[0].y)==PathLighting::RectSection,"Panel duplicated or lost in light table");
    auto accepted=root->Resolve(root->RectLights.front().Handle);
    Check(accepted && accepted->Draw.RectPanel && accepted->Draw.Identity==103,"Panel lost emitter identity");
    const double expected=integrate(-.95,.55,-.45,.55,2.);
    estimate("MIS",root,camera,expected);
    auto hits=camera;
    hits.BSDFOnly=true;
    estimate("BSDF-only",root,hits,expected);

    // Check the continuous densities lane by lane without a diagnostic shader.
    // Reconstruct the emitter hit's MIS weight from its cosine-sampled polar
    // angle. Remove that contribution from the matching combined GPU estimate,
    // then undo the light strategy weight to isolate the direct-only estimate.
    auto combined=render(root,camera);
    auto bsdf=render(root,hits);
    auto& draw=accepted->Draw;
    auto& g=draw.Geometry->Geometry;
    const unsigned lanes=camera.Extent.x*camera.Extent.y;
    unsigned first=0;
    double peak=0,direct=0;
    for (unsigned k=0;k<lanes;++k) {
        auto dimension=[&](unsigned d) {
            glm::uvec4 v=glm::uvec4(k,0,camera.Seed,d)*1664525u+1013904223u;
            auto mix=[&] { v.x+=v.y*v.w; v.y+=v.z*v.x; v.z+=v.x*v.y; v.w+=v.y*v.z; };
            mix();
            v=v^(v>>16u);
            mix();
            return (double(v.x>>9)+.5)/8388608.;
        };
        const double u=2*dimension(3),v=dimension(4);
        unsigned face=unsigned(u);
        first+=face==0;
        auto point=[&](unsigned j) {
            const auto& vertex=g.Vertices.at(g.Indices.at(face*3+j));
            return glm::dvec3(draw.World*glm::vec4(vertex.Position,1));
        };
        auto p=point(0)+std::sqrt(u-face)*((1-v)*(point(1)-point(0))+v*(point(2)-point(0)));
        double r2=glm::dot(p,p);
        // p_omega = (1/A) r^2 / cos(source), p_bsdf = cos(receiver)/pi.
        auto ratio=[&](double squared) { return pi*squared*squared/1.5; };
        double ratioHit=ratio(1/(1-dimension(7))),ratioDirect=ratio(r2);
        double hit=bsdf->Sums()[k].r/(1+ratioHit*ratioHit);
        double nee=(combined->Sums()[k].r-hit)*(1+1/(ratioDirect*ratioDirect));
        direct+=nee;
        peak=std::max(peak,std::abs(nee-1.2/ratioDirect));
    }
    std::cout<<"RECT isolated direct="<<direct/lanes<<" cpu="<<expected
             <<" max_lane_residual="<<peak<<" split="<<first<<"/"<<lanes<<std::endl;
    Check(peak<.0003 && std::abs(direct/lanes-expected)<.01 &&
          std::abs(double(first)/lanes-.5)<.025,"Single panel area density or hit weight");

    auto front=Camera({0,0,.75f},.02f,16);
    front.Depth=0;
    front.View=glm::lookAt(glm::vec3(0,0,.75f),glm::vec3(0,0,1),glm::vec3(0,1,0));
    estimate("front",root,front,2,1);
    auto back=Camera({0,0,1.5f},.02f,16);
    back.Depth=0;
    estimate("rear",root,back,0,1);
    blocker.Translation.x=2;
    auto partial=scene.SealRenderScene();
    Check(ShaderEval::Draw(partial,1).World[3].x==2 && ShaderEval::Draw(root,1).World[3].x==4,
          "Blocker movement did not retain separate transforms");
    estimate("half-plane",partial,camera,integrate(-.95,0,-.45,.55,2));
    // Cast from below the near-contact plane. Project the blocker from
    // the receiver onto the panel and integrate the clipped rectangle.
    auto probe=Camera({0,0,.02f},.0002f,96);
    probe.Depth=1;
    probe.Seed=13219;
    probe.Sampler=LightSampler::Uniform;
    auto profile=[&](const char* name,double x0,double x1,double y0,double y1,double z) {
        blocker.Translation={float(.5*(x0+x1)),float(.5*(y0+y1)),float(z)};
        blocker.Scale={float(.5*(x1-x0)),float(.5*(y1-y0)),1};
        double l=std::max(-.95,x0/z),r=std::min(.55,x1/z);
        double b=std::max(-.45,y0/z),t=std::min(.55,y1/z);
        double occluded=l<r && b<t ? integrate(l,r,b,t,2) : 0;
        key.CastShadows=true;
        auto on=estimate(name,scene.SealRenderScene(),probe,expected-occluded,4);
        key.CastShadows=false;
        auto off=render(scene.SealRenderScene(),probe);
        Check(!std::memcmp(on->Sums(),off->Sums(),lanes*sizeof(glm::vec4)),
              "Raster shadow toggle changed Reference visibility");
    };
    profile("clear",2,3,-1,1,.5);
    profile("wall",-1,1,-1,1,.5);
    profile("thin",-.125,-.075,-1,1,.5);
    profile("corner",0,1,0,1,.5);
    constexpr double edges[]={-.16,-.04,0,.02,.16};
    for (double z:{.5,.05}) for (unsigned i=0;i<5;++i) {
        auto name=std::string(z==.5 ? "far" : "near")+std::to_string(i);
        profile(name.c_str(),edges[i],1,-1,1,z);
    }
    std::cout<<"PASS Reference occlusion unchanged across raster shadow toggles"<<std::endl;
    blocker.Translation={4,1,.5};
    blocker.Scale={2,2,1};
    pose.Translation.x=.8f;
    auto moved=scene.SealRenderScene();
    estimate("moved",moved,camera,integrate(.05,1.55,-.45,.55,2));
    pose.Translation.x=-.2f;
    key.SetPowerMode(true,1.5f);
    key.Width=3;
    auto resized=scene.SealRenderScene();
    estimate("double width fixed power",resized,camera,integrate(-1.7,1.3,-.45,.55,1));
    key.Enabled=false;
    auto disabled=scene.SealRenderScene();
    Check(disabled->Instances.size()==before->Instances.size() && disabled->RectLights.empty() &&
          SameTransport(*disabled,*scene.SealRenderScene()) &&
          !std::memcmp(baseline->Sums(),render(disabled,camera)->Sums(),lanes*sizeof(glm::vec4)),
          "Disabled panel perturbed original transport");
    estimate("disabled",disabled,camera,0,1);
    PathView view;
    for (auto& revision:{root,moved,resized,disabled,root}) {
        view.Update(api,revision,camera,false,2);
        Check(!view.Completed && view.Pending,"A panel edit reused stale raw history");
        Wait(api,view.Pending);
        view.Update(api,revision,camera,true,2);
        Check(view.Completed && view.Completed->Samples==1,"Missing new history");
    }
    Check(!std::memcmp(view.Completed->Sums(),combined->Sums(),lanes*sizeof(glm::vec4)),
          "Old retained panel changed after edits");
    view.Reset();

    bulb.GetComponent<TransformComponent>().Translation={0,0,2};
    bulb.AddComponent<PointLightComponent>().Intensity=4;
    const double point=.6/pi*4*std::pow(1-.04*.04,2)*16/std::pow(4.0001,3);
    estimate("point unobstructed",scene.SealRenderScene(),camera,point,1);
    key.Width=1.5f;
    key.Enabled=true;
    pose.Scale.z=-1;
    estimate("rear blocks point",scene.SealRenderScene(),camera,0,1);
    pose.Scale.z=1;
    auto pointOnly=camera;
    pointOnly.Contributions=PathSettings::Point;
    estimate("front blocks point",scene.SealRenderScene(),pointOnly,0,1);
    fill.GetComponent<TransformComponent>().Translation={1.25,0,1};
    auto& weak=fill.AddComponent<RectLightComponent>();
    weak.Width=.75f;
    weak.Height=1;
    weak.Intensity=.5f;
    weak.Color=glm::vec3(1);
    weak.CastShadows=false;
    auto mixed=scene.SealRenderScene();
    const double both=expected+integrate(.875,1.625,-.5,.5,.5);
    for (auto mode:{LightSampler::Uniform,LightSampler::Power,LightSampler::Hierarchical,LightSampler::Spatial}) {
        auto proposals=PathLighting::Build(*mixed,{},false,mode,0);
        Check(proposals.Count==3,"Expected two panels and one point");
        auto masses=mode==LightSampler::Uniform ? std::vector<double>(3,1./3) : CheckLightTable(proposals);
        if (mode!=LightSampler::Uniform)
            Check(std::max(masses[1],masses[2])/std::min(masses[1],masses[2])>7.8,"Panel power weights disagree");
        auto cfg=camera;
        cfg.Sampler=mode;
        cfg.InspectLightDraw=true;
        std::array<unsigned,3> counts{};
        for (unsigned i=0;i<4;++i) {
            cfg.Seed=1111+5419*i;
            auto image=render(mixed,cfg);
            for (unsigned k=0;k<lanes;++k) {
                auto v=image->Sums()[k];
                unsigned id=unsigned(v.r);
                Check(id<3 && std::abs(v.g/masses[id]-1)<1.e-5 && std::abs(v.b/masses[id]-1)<1.e-5,
                      "Sampled and evaluated panel masses");
                ++counts[id];
            }
        }
        std::cout<<"RECT sampler="<<unsigned(mode)<<" frequency";
        for (size_t j=0;j<3;++j) {
            double p=masses[j];
            std::cout<<" "<<counts[j]<<"/"<<4*lanes<<" pmf="<<p;
            Check(std::abs(counts[j]-4*lanes*p)<6*std::sqrt(4*lanes*p*(1-p))+2,"Panel frequency");
        }
        std::cout<<std::endl;
        cfg.InspectLightDraw=false;
        estimate("mixed",mixed,cfg,both);
    }
    weak.Color={.71f,.33f,.9f};
    weak.Intensity=8.7f;
    auto colored=scene.SealRenderScene();
    Check(SameTransport(*colored,*scene.SealRenderScene()),"Unchanged colored panel reset history");
    std::cout<<"PASS single-leaf rectangle transport"<<std::endl;
}
