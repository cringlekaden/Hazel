// Included inside PathChecks to share the frozen cameras, fixtures and reference exporter.
static void SubmitFX(MetalRendererAPI& api,PathView& view,const Root& root,const PathSettings& cfg,bool inspect)
{
    auto deadline=Clock::now()+std::chrono::seconds(30);
    do {
        view.Update(api,root,cfg,false,0,true,false,inspect);
        if (view.Pending) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (Clock::now()<deadline);
    throw std::runtime_error("MetalFX preparation timed out");
}

static Batch FrameFX(MetalRendererAPI& api,PathView& view,const Root& root,const PathSettings& cfg,bool inspect)
{
    SubmitFX(api,view,root,cfg,inspect);
    auto batch=view.Pending;
    Wait(api,batch);
    view.Update(api,root,cfg,true,0);
    Check(view.Completed && view.Completed==batch->Image && !view.Completed->Sums() &&
          view.Completed->Mean->GetWidth()==cfg.Output.x && view.Completed->Mean->GetHeight()==cfg.Output.y &&
          bool(view.Completed->Inspection)==inspect,"Invalid reconstruction publication");
    return batch;
}

static void SaveFX(const PathImage& image,const std::filesystem::path& base,bool guides=false)
{
    const char* names[]={"noisy","depth","motion","normal","diffuse","specular","roughness",image.Settings.SpecularDistance ? "distance" : "strength","fx"};
    for (size_t i=0;i<std::size(names);++i) {
        auto& src=image.Inspection->Planes[i];
        if (src.empty()) continue;
        bool output=i==size_t(PathPlane::Output);
        if (!guides && !output && i) continue;
        auto size=output ? image.Settings.Output : image.Settings.Extent;
        auto channels=src.size()/(size.x*size.y);
        std::ofstream file(base.string()+"-"+names[i]+".pfm",std::ios::binary);
        file<<"PF\n"<<size.x<<" "<<size.y<<"\n-1.0\n";
        for (unsigned y=size.y;y>0;--y) for (unsigned x=0;x<size.x;++x) {
            float rgb[3]{};
            auto offset=((y-1)*size.x+x)*channels;
            for (unsigned c=0;c<std::min<size_t>(3,channels);++c) {
                rgb[c]=src[offset+c];
                Check(std::isfinite(rgb[c]),"Nonfinite MetalFX plane");
            }
            file.write(reinterpret_cast<char*>(rgb),12);
        }
        Check(bool(file),"Cannot write reconstruction control");
    }
}

static void ControlsFX(MetalRendererAPI& api,const Root& root,PathSettings cfg,const std::filesystem::path& folder)
{
    cfg.Output=cfg.Extent;
    PathView a,b;
    auto first=FrameFX(api,a,root,cfg,true);
    SaveFX(*first->Image,folder/"first",true);
    auto prior=a.Completed;
    auto next=FrameFX(api,a,root,cfg,true);
    Check(next->Image->Samples==2 && prior->Jitter!=next->Image->Jitter &&
        prior->Inspection->Planes[0]!=next->Image->Inspection->Planes[0],"Repeated noisy input");
    for (float x:next->Image->Inspection->Planes[size_t(PathPlane::Motion)])
        Check(std::abs(x)<.001,"Stationary jitter leaked into motion");
    FrameFX(api,b,root,cfg,true);
    Check(b.Completed->Samples==1 && b.Completed->Mean!=a.Completed->Mean &&
        b.Completed->Inspection->Planes[0]==prior->Inspection->Planes[0],"Independent view failed");
    auto weighted=cfg;
    weighted.Sampler=LightSampler::Hierarchical;
    FrameFX(api,b,root,weighted,true);
    Check(b.Completed->Samples==1,"MetalFX retained uniform history");
    weighted.Sampler=LightSampler::Spatial;
    FrameFX(api,b,root,weighted,true);
    Check(b.Completed->Samples==1,"MetalFX mixed sampling laws");
    FrameFX(api,b,root,cfg,true);
    Check(b.Completed->Samples==1,"MetalFX retained weighted history");
    auto moved=cfg;
    moved.View[3].x+=.03f;
    FrameFX(api,a,root,moved,true);
    Check(a.Completed->Samples==3,"Ordinary translation reset history");
    SaveFX(*a.Completed,folder/"move",true);
    auto& planes=a.Completed->Inspection->Planes;
    auto mid=(cfg.Extent.x/2)*(cfg.Extent.x+1);
    float depth=planes[1][mid];
    float z=cfg.Projection[3][2]/(2*depth-1+cfg.Projection[2][2]);
    float expected=-.03f*cfg.Projection[0][0]*cfg.Extent.x/(2*z);
    Check(depth>0 && depth<1 && std::abs(planes[2][2*mid]-expected)<.02f &&
        std::abs(planes[2][2*mid+1])<.01f,"Projected depth or translation convention");
    // Project the actual jittered sample through stable matrices. Include
    // vertical motion, rotation, non-square input and 2x output scaling.
    auto wide=cfg;
    wide.Extent={128,72};
    wide.Output=wide.Extent*2u;
    wide.Projection=glm::perspective(.785398185f,16.f/9,.01f,100.f);
    FrameFX(api,a,root,wide,false);
    Check(a.Completed->Samples==1,"Resize retained history");
    auto rotated=wide;
    rotated.View=glm::rotate(glm::mat4(1),.023f,glm::vec3(0,1,0))*wide.View;
    rotated.View[3].y+=.035f;
    auto exposed=CreateRef<RenderRevision>(*root);
    exposed->Presentation.Exposure.CompensationStops+=2;
    FrameFX(api,a,exposed,rotated,true);
    Check(a.Completed->Samples==2,"Rotation or display gain reset history");
    const auto& sampled=a.Completed->Inspection->Planes;
    auto priorClip=glm::dmat4(wide.Projection)*glm::dmat4(wide.View)*
        glm::inverse(glm::dmat4(rotated.View))*glm::inverse(glm::dmat4(rotated.Projection));
    unsigned checked=0;
    for (unsigned k=0;k<wide.Extent.x*wide.Extent.y;++k) {
        double depth=sampled[1][k];
        if (depth>=1) continue;
        glm::dvec2 size(wide.Extent);
        auto xy=(glm::dvec2(k%wide.Extent.x,k/wide.Extent.x)+.5+glm::dvec2(a.Completed->Jitter))/size;
        auto ndc=(xy-.5)*glm::dvec2(2,-2);
        auto previous=priorClip*glm::dvec4(ndc,2*depth-1,1);
        auto pixels=(glm::dvec2(previous)/previous.w-ndc)*size*glm::dvec2(.5,-.5);
        Check(glm::length(pixels-glm::dvec2(sampled[2][2*k],sampled[2][2*k+1]))<.01,
              "Incorrect stable motion in input pixels");
        ++checked;
    }
    Check(checked>1000,"Missing moving geometry");
    FrameFX(api,a,root,moved,false);
    Check(a.Completed->Samples==1,"Restoring resolution retained history");
    auto cut=moved;
    cut.View[3].x-=2;
    FrameFX(api,a,root,cut,false);
    Check(a.Completed->Samples==1,"Camera cut retained history");
    auto changed=CreateRef<RenderRevision>(*root);
    changed->Presentation.Background.r+=.3f;
    FrameFX(api,b,changed,cfg,false);
    Check(b.Completed->Samples==1,"Background edit retained history");
    auto resume=api.GateQueueForTesting();
    SubmitFX(api,b,changed,cfg,false);
    auto cancelled=b.Pending;
    b.Suspend();
    resume();
    Wait(api,cancelled);
    Check(!cancelled->Image && cancelled->Cancelled,"Cancelled MetalFX output published");
    FrameFX(api,b,changed,cfg,false);
    Check(b.Completed->Samples==1,"Cancelled history reused");
    api.Device()->SetCriticalMemoryPressureForTesting(true);
    bool rejected=false;
    auto rejectedPose=cfg;
    rejectedPose.View[3].x+=.24f;
    try { b.Update(api,changed,rejectedPose,false,0); }
    catch (const MetalMemoryAdmissionError&) { rejected=true; }
    api.Device()->SetCriticalMemoryPressureForTesting(false);
    Check(rejected && !b.Pending && b.Completed->Samples==1,"Pressure displaced valid output");
    auto resumed=cfg;
    resumed.View[3].x-=.24f;
    FrameFX(api,b,changed,resumed,true);
    Check(b.Completed->Samples==2,"Rejected pose caused a false cut");
    Check(b.Completed->Inspection->Planes[2][2*mid]>0,"Pressure advanced motion history");
    auto lit=CreateRef<RenderRevision>(*changed);
    lit->Light=SubmittedDirectional{{0,0,1},{2,2,2}};
    FrameFX(api,b,lit,cfg,true);
    Check(b.Completed->ResetHistory,"Light edit retained history");
    SaveFX(*b.Completed,folder/"light",true);
    auto project=Project::LoadCandidate(std::filesystem::absolute("examples/RenderingReference/RenderingReference-Cornell.hproj"));
    auto replacement=project->LoadScene(project->GetConfig().StartScene)->SealRenderScene();
    Check(replacement->SceneIdentity!=lit->SceneIdentity,"Expected fresh Cornell scene");
    FrameFX(api,b,replacement,cfg,false);
    Check(b.Completed->Samples==1,"Scene replacement retained history");
    auto sky=Camera({4,4,-20},.785398185f,96);
    sky.Output=sky.Extent;
    FrameFX(api,b,root,sky,false);
    sky.View[3].x+=.02f;
    FrameFX(api,b,root,sky,true);
    Check(b.Completed->Samples==2,"Sky translation reset");
    for (float x:b.Completed->Inspection->Planes[2]) Check(std::abs(x)<.002,"Sky translation leaked");
    sky.View=glm::rotate(glm::mat4(1),.03f,glm::vec3(0,1,0))*sky.View;
    FrameFX(api,b,root,sky,true);
    Check(b.Completed->Samples==3 && b.Completed->Inspection->Planes[1][mid]==1 &&
          std::abs(b.Completed->Inspection->Planes[2][2*mid]-std::tan(.03f)*48*sky.Projection[0][0])<.01f,
          "Sky rotation or far depth incorrect");
    auto hot=CreateRef<RenderRevision>(*root);
    hot->Presentation.Background=glm::vec4(std::numeric_limits<float>::max());
    sky.SamplesPerFrame=2;
    for (bool split:{false,true}) {
        sky.SeparateGuides=split;
        SubmitFX(api,b,hot,sky,false);
        auto failed=b.Pending;
        auto deadline=Clock::now()+std::chrono::seconds(10);
        while (!failed->Complete && Clock::now()<deadline) api.PollRays();
        bool overflow=false;
        try { b.Update(api,hot,sky,true,0); }
        catch (const std::runtime_error& e) {
            overflow=std::string(e.what()).find("Nonfinite path sum")!=std::string::npos;
        }
        Check(overflow && failed->Complete && !failed->Image && !b.Completed && !b.Pending,"Failed reconstruction advanced history");
        FrameFX(api,b,root,cfg,false);
        Check(b.Completed->Samples==1,"Stale history after nonfinite sum");
    }
    std::cout<<"PASS fused and split overflow rejection and recovery"<<std::endl;
    auto invalid=cfg;
    invalid.Output=cfg.Extent*4u;
    rejected=false;
    try { SubmitFX(api,b,root,invalid,false); }
    catch (const std::invalid_argument&) { rejected=true; }
    Check(rejected && !b.Pending && !b.Completed,"Invalid scale accepted");
    for (auto failure:{MetalDenoiserFailure::Unsupported,MetalDenoiserFailure::Initialization}) {
        b.Reset();
        api.FailNextDenoiserForTesting(failure);
        bool failed=false;
        try { SubmitFX(api,b,root,cfg,false); }
        catch (const PathDenoiserUnavailable& e) {
            std::cout<<"PASS injected "<<e.what()<<std::endl;
            failed=true;
        }
        Check(failed && !b.Pending && !b.Completed,"Failed scaler advertised output");
    }
    b.Update(api,root,Camera({0,1,3.55f},.785398185f,96),false,1);
    Wait(api,b.Pending);
    Check(b.Pending->Image->Sums()!=nullptr,"Reference unavailable after scaler failure");
    ShaderEval::Fixture fixture(folder/"mask","examples/RenderingReference/Assets/Native/Direct_v1");
    auto& scene=*fixture.SceneData;
    auto mask=Camera({0,0,2.5},.85f,192);
    mask.Output=mask.Extent;
    mask.SeparateGuides=true;
    mask.SpecularDistance=true;
    auto masked=scene.SealRenderScene();
    for (unsigned i=0;i<16;++i) FrameFX(api,a,masked,mask,i==15);
    SaveFX(*a.Completed,folder/"mask",true);
    auto front=fixture.Assets->Root()/"front.hmat";
    MaterialDefinition material;
    material.BaseColor={.65f,.35f,.2f,1};
    material.Metallic=1;
    material.Roughness=.35f;
    FileSystem::WriteFileAtomically(front,[&](auto& out){out<<WriteMaterialText(material);});
    fixture.Assets->Reload("front.hmat");
    FrameFX(api,a,scene.SealRenderScene(),mask,true);
    Check(a.Completed->Samples==1,"Material edit retained history");
    auto& metal=a.Completed->Inspection->Planes;
    bool found=false;
    for (size_t k=0;k<metal[6].size();++k) if (std::abs(metal[6][k]-.35f)<.001f) {
        Check(metal[4][4*k]==0 && metal[5][4*k]>.1f && std::abs(metal[3][4*k+2])>.99f,
              "Incorrect metal albedo or normal");
        found=true;
    }
    Check(found,"Missing controlled metal");
    SaveFX(*a.Completed,folder/"material",true);
    std::cout<<"PASS MetalFX motion independent cut edit cancel pressure scale fallback"<<std::endl;
}

static void StudyFX(MetalRendererAPI& api,const Root& root,PathSettings cfg,
                    const std::filesystem::path& folder,const std::string& name,bool timing)
{
    if (timing) {
        for (unsigned height:{1080u,1440u}) for (int scale:{0,1,2,3}) for (unsigned spp:{1u,2u,4u}) {
            cfg.Output={height*16/9,height};
            cfg.Extent=PathOptions{true,scale}.Input(cfg.Output);
            cfg.SamplesPerFrame=spp;
            for (bool separate:{false,true}) {
                if (separate && (spp!=1 || scale!=0)) continue;
                cfg.SeparateGuides=separate;
                PathView view;
                for (unsigned i=0;i<19;++i) {
                    auto before=Clock::now();
                    auto batch=FrameFX(api,view,root,cfg,false);
                    auto ms=std::chrono::duration<double,std::milli>(Clock::now()-before).count();
                    auto& m=batch->Metrics;
                    std::cout<<"BENCH "<<height<<" "<<scale<<" "<<spp<<" "<<separate<<" "<<i<<" "
                        <<m.QueryUS<<" "<<m.GuideUS<<" "<<m.ReconstructionUS<<" "<<m.PrepareUS<<" "
                        <<m.RegisterUS+m.CompileUS<<" "<<m.EncodeUS<<" "<<ms<<" "<<api.GraphStats().Live
                        <<" "<<api.Device()->NativeDevice()->currentAllocatedSize()<<std::endl;
                }
            }
        }
        return;
    }
    auto reference=cfg;
    reference.Seed=811;
    Render(api,root,reference,name=="imported" ? 1024 : 4096,folder,name+"-held");
    const auto output=cfg.Extent;
    cfg.Output=output;
    for (int scale:{3,0,1,2}) for (unsigned spp:{1u,2u,4u}) {
        cfg.Extent=PathOptions{true,scale}.Input(output);
        cfg.SamplesPerFrame=spp;
        for (int mode:{0,1,2}) {
            if (mode && (scale!=3 || spp!=1)) continue;
            cfg.SeparateGuides=mode==1;
            cfg.SpecularDistance=mode==2;
            PathView view;
            const auto tag=name+"-"+std::to_string(scale)+"-"+std::to_string(spp)+"-"+std::to_string(mode);
            for (unsigned i=1;i<=32;++i) {
                bool capture=i==1 || i==8 || i==32;
                auto batch=FrameFX(api,view,root,cfg,capture);
                Check(batch->Image->Samples==i,"Unstable reconstruction sequence");
                if (capture) SaveFX(*batch->Image,folder/(tag+"-"+std::to_string(i)),i==32 && scale==3 && spp==1);
            }
        }
    }
    if (name=="imported") return;
    PathView view,half;
    cfg.Extent=output;
    cfg.SamplesPerFrame=1;
    for (unsigned i=0;i<64;++i) {
        auto pose=cfg;
        if (i>=8 && i<48) pose.View[3].x+=.55f*std::sin(float(i-8)*.105f);
        if (i>=48) pose.View[3].x+=name=="cornell" ? .35f : .95f;
        if (i>=48) pose.CameraID=2;
        FrameFX(api,view,root,pose,true);
        auto tag=name+"-pan-"+std::to_string(i);
        SaveFX(*view.Completed,folder/tag);
        auto reduced=pose;
        reduced.Extent=pose.Output/2u;
        FrameFX(api,half,root,reduced,true);
        SaveFX(*half.Completed,folder/(tag+"-half"));
        Check(view.Completed->Samples==(i<48 ? i+1 : i-47) &&
              half.Completed->Samples==view.Completed->Samples,"Unexpected motion reset or missed cut");
        if (i%4==0 || i==47 || i==49) {
            pose.Output={};
            pose.Seed=811;
            Render(api,root,pose,128,folder,tag+"-held");
        }
    }
}
