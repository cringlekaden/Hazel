// Included in PathChecks. Drive the real sealed Day revision without editing camera markers.
// Each whitespace-separated row is a bounded measurement on the same immutable input.
static void LightingStudy(MetalRendererAPI& api,const Root& root,const Ref<Scene>& scene,
                          PathSettings cfg,const std::filesystem::path& folder,const char* plan)
{
    std::ifstream input(plan);
    Check(input.good(),"Missing Day lighting plan");
    Check(root->Light.has_value(),"Day directional light");
    const auto l=root->Light->ToLight;
    std::cout<<"SUN to="<<l.x<<","<<l.y<<","<<l.z<<std::endl;
    const auto* limit=std::getenv("HAZEL_TEST_DAY_GPU_US");
    const double budget=limit ? std::stod(limit) : 0;
    Check(!limit || (std::isfinite(budget) && budget>0),"Invalid Day GPU budget");
    std::string name;
    unsigned marker,width,count,fx;
    while (input>>name) {
        Check(bool(input>>marker>>width>>cfg.Depth>>cfg.Seed>>count>>cfg.Contributions>>fx),
              "Incomplete lighting study row");
        Check((marker==3 || marker==5 || marker==7) && count && width%16==0 &&
              name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-")==std::string::npos &&
              cfg.Contributions<=PathSettings::All && fx<=10,"Bad lighting study row");
        cfg.Sampler=name[0]=='d' ? LightSampler::Spatial :
                    name[0]=='c' ? LightSampler::Hierarchical :
                    name[0]=='b' ? LightSampler::Power : LightSampler::Uniform;
        cfg.Extent={width,width*9/16};
        cfg.View=glm::inverse(scene->GetWorldTransform(scene->GetEntityByUUID(marker)));
        if (fx>=3) {
            cfg.View=glm::translate(glm::mat4(1),{-.04f*float(fx-2),0,0})*cfg.View;
            fx=0;
        }
        cfg.Output=fx ? cfg.Extent : glm::uvec2(0);
        cfg.SamplesPerFrame=fx ? 4 : 1;
        if (std::getenv("HAZEL_TEST_DAY_BENCH")) {
            Check(!fx && count==36,"Day benchmark requires 36 raw samples");
            MeasurePaths(api,root,cfg,folder,name,false,true);
            continue;
        }
        PathView view;
        auto start=Clock::now();
        uint64_t closest=0,visibility=0;
        double gpu=0,cpu=0;
        auto pose=cfg.View;
        for (unsigned i=1;i<=count;++i) {
            if (fx==2) cfg.View=glm::translate(glm::mat4(1),{-.04f*float(std::min(8u,i-1)),0,0})*pose;
            Batch batch;
            if (fx) batch=FrameFX(api,view,root,cfg,true);
            else {
                view.Update(api,root,cfg,false,count,true);
                batch=view.Pending;
                Wait(api,batch);
                view.Update(api,root,cfg,true,count);
            }
            const auto& m=batch->Metrics;
            Check(m.Sections==86 && m.Instances==86 && m.Images==133,"Missing Day resources");
            if (i>1) Check(!m.BuiltPrimitives && !m.BuiltInstances && !m.ImageUploads,"Warm Day rebuild");
            gpu+=m.QueryUS;
            cpu+=m.PrepareUS;
            if (fx) SaveFX(*view.Completed,folder/(name+"-"+std::to_string(i)),fx==2);
            else {
                auto* sums=view.Completed->Sums();
                for (unsigned k=0;k<cfg.Extent.x*cfg.Extent.y;++k) {
                    unsigned work=unsigned(sums[k].w);
                    closest+=1+(work&255);
                    visibility+=(work>>8)&31;
                }
            }
            // Report the complete sample that reached the common GPU budget.
            if (limit && !fx && gpu>=budget) count=i;
            if (i==count || (!fx && i>=4 && !(i&(i-1)))) {
                std::cout<<"STUDY "<<name<<" n="<<i<<" gpu_us="<<gpu/i<<" prep_us="<<cpu/i
                         <<" wall_ms="<<std::chrono::duration<double,std::milli>(Clock::now()-start).count()
                         <<" closest="<<closest<<" visibility="<<visibility<<" resident="<<m.ResidentBytes
                         <<" live="<<api.GraphStats().Live<<std::endl;
                if (!fx) Save(folder/(name+"-"+std::to_string(i)+".pfm"),*view.Completed);
            }
        }
    }
}

// Reconstruct the forward probabilities from integer acceptance intervals.
// This intentionally does not use the builder's reverse lookup or alias code.
static std::vector<double> CheckLightTable(const PathLighting::Table& t)
{
    std::vector<double> probability(t.Count);
    auto walk=[&](auto& recurse,unsigned base,unsigned n,double mass,unsigned level)->void {
        Check(level<3 && n && base+n<=t.Words.size(),"Invalid alias level");
        std::vector<double> p(n);
        for (unsigned i=0;i<n;++i) {
            auto b=t.Words.at(base+i);
            double cut=std::ldexp(double(b.x),-32);
            p[i]+=cut/n;
            p.at(b.y-base)+=(1-cut)/n;
        }
        for (unsigned i=0;i<n;++i) {
            auto b=t.Words.at(base+i);
            if (b.w) recurse(recurse,b.z,b.w,mass*p[i],level+1);
            else probability.at(b.z)+=mass*p[i];
        }
    };
    walk(walk,t.Count,t.RootSize,1,0);
    std::mt19937 engine(90210);
    std::vector<unsigned> hits(t.Count);
    const unsigned draws=262144;
    for (unsigned i=0;i<draws;++i) {
        unsigned start=t.Count,n=t.RootSize;
        while (n) {
            auto b=t.Words[start+std::uniform_int_distribution<unsigned>(0,n-1)(engine)];
            if (engine()>=b.x) b=t.Words.at(b.y);
            start=b.z;
            n=b.w;
        }
        ++hits.at(start);
    }
    double total=0;
    for (unsigned i=0;i<t.Count;++i) {
        double p=probability[i],reverse=glm::uintBitsToFloat(t.Words[i].w);
        Check(p>0 && std::abs(p-reverse)<=1.e-7*p,"Forward/reverse light mass");
        Check(std::abs(hits[i]-draws*p)<7*std::sqrt(draws*p*(1-p))+2,"Light frequency");
        total+=reverse;
    }
    Check(std::abs(total-1)<1.e-7,"Unnormalized light PMF");
    return probability;
}

static void LightLaws()
{
    using namespace PathLighting;
    RenderRevision root;
    auto mesh=CreateRef<MeshAsset>();
    auto material=CreateRef<MaterialDefinition>();
    auto item=CreateRef<RenderInstance>();
    item->Draw.Geometry=mesh;
    item->Draw.Materials.push_back(material);
    item->Draw.World=glm::scale(glm::mat4(1),glm::vec3(-2,3,1));
    root.Instances.push_back(item);
    root.LocalLights.resize(2);
    root.LocalLights[0].Incident=glm::vec3(1);
    material->Emissive=glm::vec3(1);
    material->Alpha=MaterialAlpha::Blend;
    material->BaseColor.a=.5f;
    auto& g=mesh->Geometry;
    g.Primitives.resize(1);
    auto grid=[&](unsigned n) {
        g.Vertices.clear(); g.Indices.clear();
        for (unsigned y=0;y<=n;++y) for (unsigned x=0;x<=n;++x) {
            MeshVertex v;
            v.Position={float(x)/n,float(y)/n,0};
            v.UV={v.Position.x,v.Position.y};
            g.Vertices.push_back(v);
        }
        for (unsigned y=0;y<n;++y) for (unsigned x=0;x<n;++x) {
            auto a=y*(n+1)+x,b=a+n+1;
            g.Indices.insert(g.Indices.end(),{a,a+1,b,b,b+1,a+1});
        }
        g.Primitives[0].IndexCount=uint32_t(g.Indices.size());
        g.UpdateBounds();
    };
    for (auto mode:{LightSampler::Power,LightSampler::Hierarchical}) {
        double prior=0;
        for (unsigned n:{1u,32u}) {
            grid(n);
            auto t=Build(root,{},false,mode,0);
            CheckLightTable(t);
            double p=0;
            for (unsigned i=2;i<t.Count;++i) p+=glm::uintBitsToFloat(t.Words[i].w);
            if (prior) Check(std::abs(p-prior)<.001,"Tessellation changed emitter mass");
            prior=p;
            std::cout<<"LIGHT grid="<<n<<" mode="<<unsigned(mode)<<" mass="<<p<<std::endl;
        }
        grid(1);
        g.Indices[2]=0;
        root.LocalLights[0].Incident=glm::vec3(1.e-30f);
        root.Light=SubmittedDirectional{{0,0,1},glm::vec3(1000)};
        CheckLightTable(Build(root,{},true,mode,1.e28));
        root.Light.reset();
        root.LocalLights[0].Incident=glm::vec3(1);
    }
    Proxy color(root,{}),alpha(root,{});
    color.Data={2,1,ImageFormat::RGBA8,{255,255,255,255,0,0,0,255}};
    alpha.Data={1,1,ImageFormat::RGBA8,{0,0,0,128}};
    auto flux=[&](double scale) {
        return TrianglePower(*material,color,alpha,g.Vertices[0],g.Vertices[1],g.Vertices[2],
                             glm::dmat3(item->Draw.World)*scale);
    };
    double expected=std::acos(-1.)*128./255;
    for (double scale:{.001,1.,1000.})
        Check(std::abs(flux(scale)/(scale*scale)-expected)<1.e-6,"World-space emission quadrature");
    material->DoubleSided=true;
    Check(std::abs(flux(1)-2*expected)<1.e-6,"Two-sided emission quadrature");
    material->Alpha=MaterialAlpha::Mask;
    Check(flux(1)==0,"Masked emission quadrature");
    root.LocalLights[0].Incident=glm::vec3(0);
    CheckLightTable(Build(root,{},false,LightSampler::Power,0));
    std::cout<<"PASS light laws"<<std::endl;
}

// Identify a point by G/R in the actual GPU estimate. R is a constant per
// emitter divided by its joint PMF. A zero sample denotes the black sun.
// This checks class x leaf frequencies without adding a diagnostic kernel.
static void CheckEmitterFrequencies(MetalRendererAPI& api,const Root& root,PathSettings cfg,
                                    SubmittedLocalLight light,double expected)
{
    constexpr unsigned seeds=16;
    for (unsigned n:{2u,7u,32u,37u}) {
        auto scene=CreateRef<RenderRevision>(*root);
        scene->Light=SubmittedDirectional{{0,0,1},glm::vec3(0)};
        scene->LocalLights.assign(n,light);
        std::vector<double> power(n);
        double total=0;
        for (unsigned i=0;i<n;++i) {
            auto& l=scene->LocalLights[i];
            float scale=i==0 ? 32.f : 1.f;
            l.Incident=glm::vec3(1,float(i+1)/n,.5f)*(4.f*scale/n);
            power[i]=glm::dot(glm::dvec3(l.Incident),glm::dvec3(.2126,.7152,.0722));
            total+=power[i];
        }
        cfg.Sampler=LightSampler::Hierarchical;
        std::vector<unsigned> hits(n);
        const unsigned lanes=cfg.Extent.x*cfg.Extent.y;
        const double draws=double(lanes)*seeds;
        // Equal range and cone cancel. Half uniform over two classes plus
        // half power gives the local class 3/4. Include conditional support.
        for (double& w:power) w=.75*((1.-1./1024)*w/total+1./(1024*n));
        double peak=0;
        for (unsigned order=0;order<4;++order) {
            auto ordered=CreateRef<RenderRevision>(*scene);
            auto& list=ordered->LocalLights;
            if (order==1) std::reverse(list.begin(),list.end());
            if (order>=2) std::shuffle(list.begin(),list.end(),std::mt19937(1234+order));
            // RGB identifies the original emitter even after reordering.
            hits.assign(n,0);
            for (unsigned seed=0;seed<seeds;++seed) {
                cfg.Seed=311+seed*3701;
                RayRequest request;
                request.Domain=RayDomain::Surface;
                request.Revision=ordered;
                request.Path=CreateRef<PathRequest>(PathRequest{cfg,{}});
                auto batch=api.InspectRays(request);
                Wait(api,batch);
                auto* rgb=batch->Image->Sums();
                for (unsigned j=0;j<lanes;++j) {
                    if (!rgb[j].r) continue;
                    const unsigned i=unsigned(std::lround(n*rgb[j].g/rgb[j].r))-1;
                    Check(i<n,"Unknown point in joint draw");
                    ++hits[i];
                    double estimated=expected*(i==0 ? 32 : 1)/n/rgb[j].r;
                    Check(std::abs(estimated/power[i]-1)<.0002,"Incorrect joint throughput divisor");
                }
            }
            peak=0;
            for (unsigned i=0;i<n;++i) {
                double p=power[i];
                peak=std::max(peak,std::abs(hits[i]-draws*p)/std::sqrt(draws*p*(1-p)));
            }
            std::cout<<"JOINT points="<<n<<" order="<<order<<" draws="<<draws<<" max_z="<<peak<<std::endl;
            Check(peak<6,"Conditional point frequency");
        }

        // Independently known ticket counts. Alternate saturated, near points
        // with equally powerful points outside the receiver's range.
        auto spatial=CreateRef<RenderRevision>(*scene);
        for (unsigned i=0;i<n;++i) {
            auto& l=spatial->LocalLights[i];
            l.Incident=glm::vec3(10000);
            if (i&1) l.Position.z=20;
        }
        auto diagnostic=cfg;
        diagnostic.Sampler=LightSampler::Spatial;
        diagnostic.InspectLightDraw=true;
        const double tickets=4097*((n+1)/2)+n/2;
        hits.assign(n,0);
        for (unsigned seed=0;seed<seeds;++seed) {
            diagnostic.Seed=311+seed*3701;
            RayRequest request;
            request.Domain=RayDomain::Surface;
            request.Revision=spatial;
            request.Path=CreateRef<PathRequest>(PathRequest{diagnostic,{}});
            auto batch=api.InspectRays(request);
            Wait(api,batch);
            auto* rgb=batch->Image->Sums();
            for (unsigned j=0;j<lanes;++j) {
                const unsigned id=unsigned(rgb[j].r);
                Check(id<=n,"Unknown conditioned point");
                double p=id==0 ? .25 : n>32 ? .75/n : .75*((id&1)?4097:1)/tickets;
                Check(std::abs(rgb[j].g/p-1)<.00001 && std::abs(rgb[j].b/p-1)<.00001,
                      "Conditioned sampled or evaluated PMF");
                if (id) ++hits[id-1];
            }
        }
        peak=0;
        for (unsigned i=0;i<n;++i) {
            double p=n>32 ? .75/n : .75*((i&1)?1:4097)/tickets;
            peak=std::max(peak,std::abs(hits[i]-draws*p)/std::sqrt(draws*p*(1-p)));
        }
        std::cout<<"SPATIAL points="<<n<<" draws="<<draws<<" max_z="<<peak<<std::endl;
        Check(peak<7,"Conditional spatial frequency");
    }
}

// Four classes, several transformed mesh sections and a nonuniform triangle
// conditional. Count the final IDs, not the marginals of independent tables.
static void CheckJointLights(MetalRendererAPI& api,const Root& box)
{
    auto root=CreateRef<RenderRevision>(*box);
    root->Light=SubmittedDirectional{{0,0,1},glm::vec3(1)};
    auto sky=CreateRef<PreparedEnvironment>();
    sky->Background.Side=8;
    sky->Background.Mips.emplace_back(6*64*3,1.f);
    std::fill_n(sky->Background.Mips[0].begin(),3,32.f);
    root->Environment=sky;
    root->Presentation.Environment.Lighting=true;
    root->Presentation.Environment.Gain=1;
    root->LocalLights.resize(7);
    for (unsigned i=0;i<7;++i) {
        auto& l=root->LocalLights[i];
        l.Position={float(i)-3,2,2};
        l.Range=10;
        l.Incident=glm::vec3(i==0 ? 64.f : i==1 ? 1.e-24f : float(i));
    }
    ++root->Serial;
    for (auto& entry:root->Materials) {
        auto& asset=entry.second;
        auto m=CreateRef<MaterialDefinition>(*asset.Value);
        m->Emissive=glm::vec3(1);
        m->EmissiveStrength=1.f+float(asset.Handle.Slot%7);
        asset.Value=m;
        asset.Content=root->Serial;
    }
    unsigned sections=0;
    for (auto& instance:root->Instances) {
        auto copy=CreateRef<RenderInstance>(*instance);
        auto& draw=copy->Draw;
        for (size_t j=0;j<draw.Materials.size();++j) {
            auto& binding=draw.Bindings[j];
            for (auto& entry:root->Materials) if (entry.second.Handle.Slot==binding.Slot) {
                draw.Materials[j]=entry.second.Value;
                binding.Content=root->Serial;
                ++sections;
            }
        }
        draw.InstanceContent=copy->Content=root->Serial;
        instance=copy;
    }
    double integral=0;
    const auto cells=PathLighting::Distribution(sky->Background,&integral);
    double sum=0;
    for (const auto& cell:cells) sum+=glm::uintBitsToFloat(cell.Reserved.x);
    Check(std::abs(sum-1)<1.e-7,"Sky interval mass");
    auto cfg=Camera({0,1,3.55f},.01f,192);
    cfg.Depth=1;
    cfg.InspectLightDraw=true;
    cfg.Sampler=LightSampler::Hierarchical;
    const auto t=PathLighting::Build(*root,{},true,cfg.Sampler,integral);
    Check(t.RootSize==4 && t.First.size()>1 && t.Count>sections+9,"Missing nested emitter draw");
    auto mass=CheckLightTable(t);
    // Enumerate the 23-bit midpoint intervals independently of the
    // stored reverse density. Include the parent class in every cell.
    const double parent=mass.back();
    mass.pop_back();
    const size_t firstCell=mass.size();
    mass.resize(firstCell+cells.size());
    for (unsigned i=0;i<cells.size();++i) {
        unsigned lo=0,hi=1u<<23;
        while (lo<hi) {
            unsigned mid=(lo+hi)/2;
            if (std::ldexp(mid+.5,-23)<cells[i].Threshold) lo=mid+1;
            else hi=mid;
        }
        double q=std::ldexp(double(lo),-23);
        mass[firstCell+i]+=parent*q/cells.size();
        mass.at(firstCell+cells[i].Alias)+=parent*(1-q)/cells.size();
    }
    std::vector<unsigned> hits(mass.size());
    const unsigned lanes=cfg.Extent.x*cfg.Extent.y,seeds=16;
    for (unsigned i=0;i<seeds;++i) {
        cfg.Seed=2179+3733*i;
        RayRequest request;
        request.Domain=RayDomain::Surface;
        request.Revision=root;
        request.Path=CreateRef<PathRequest>(PathRequest{cfg,{}});
        auto batch=api.InspectRays(request);
        Wait(api,batch);
        auto* values=batch->Image->Sums();
        for (unsigned j=0;j<lanes;++j) {
            const auto& v=values[j];
            const auto id=unsigned(v.x);
            Check(id<mass.size() && v.x==float(id) && v.y==v.z &&
                  std::abs(double(v.y)/mass[id]-1)<2.e-7,"Forward, hit and interval PMFs disagree");
            ++hits[id];
        }
    }
    double maxZ=0;
    for (unsigned i=0;i<mass.size();++i) {
        const double n=seeds*lanes,p=mass[i],sd=std::sqrt(n*p*(1-p));
        Check(std::abs(hits[i]-n*p)<=7*sd+2,"Joint class, section and triangle frequency");
        if (n*p>=25) maxZ=std::max(maxZ,std::abs(hits[i]-n*p)/sd);
    }
    std::cout<<"JOINT outcomes="<<mass.size()<<" sky_cells="<<cells.size()<<" sections="<<sections<<" draws="<<seeds*lanes
             <<" max_z="<<maxZ<<std::endl;
}
