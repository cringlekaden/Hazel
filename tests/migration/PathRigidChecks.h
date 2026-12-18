// Included inside PathChecks. Use the ordinary publisher, device ring and query pipeline.
static void RigidPopulation(MetalRendererAPI& api,Scene& scene)
{
    auto source=scene.GetEntityByUUID(8);
    std::vector<Entity> cubes;
    for (int i=0;i<256;++i) cubes.push_back(scene.DuplicateEntity(source));
    RayRequest request;
    request.Domain=RayDomain::GeometryOnly;
    request.Measure=true;
    request.Rays.resize(65536);
    std::vector<float> distances(256);
    auto place=[&](unsigned count,int step) {
        for (unsigned i=0;i<count;++i) {
            auto& t=cubes[i].GetComponent<TransformComponent>();
            float theta=.025f*step+.03f*i;
            t.Translation={5.f+(i%16)*1.5f,(i/16)*1.5f,.4f*std::sin(theta)};
            t.Rotation={0,theta,0};
            t.Scale={.75f,.6f,.4f+.15f*std::cos(theta)};
            distances[i]=4-t.Translation.z-.5f*std::min(t.Scale.x/std::abs(std::sin(theta)),t.Scale.z/std::abs(std::cos(theta)));
            for (unsigned k=i;k<request.Rays.size();k+=256) {
                request.Rays[k].Origin={t.Translation.x,t.Translation.y,4};
                request.Rays[k].Max=8;
            }
        }
    };
    auto submit=[&] {
        auto start=Clock::now();
        request.Revision=scene.SealRenderScene();
        double seal=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
        auto batch=api.InspectRays(request);
        Check(bool(batch),"Missing rigid batch");
        return std::make_pair(batch,seal);
    };
    auto verify=[&](const Batch& b,const auto& expected) {
        Wait(api,b);
        for (unsigned i=0;i<256;++i) {
            auto& hit=b->Results.at(i);
            Check(hit.Key.w && b->Revision->Instances.at(hit.Key.x)->Draw.Identity==uint64_t(cubes[i].GetUUID()) &&
                  std::abs(hit.Intersection.x-expected[i])<.0001f,"Rigid slab distance or identity");
        }
    };
    place(256,0);
    auto resume=api.GateQueueForTesting();
    struct Unblock { std::function<void()> Signal; ~Unblock(){Signal();} } guard{resume};
    auto old=submit().first;
    auto prior=distances;
    place(256,1);
    auto next=submit().first;
    bool concurrent=!old->Complete && !next->Complete;
    resume();
    Check(concurrent,"Missing overlap");
    verify(old,prior);
    verify(next,distances);
    Check(!next->Metrics.BuiltPrimitives && next->Metrics.BuiltInstances,"Pending BLAS reuse");
    old.reset(); next.reset();
    for (unsigned count:{0,1,32,128,256}) for (int step=2;step<38;++step) {
        place(count,step);
        auto [b,seal]=submit();
        verify(b,distances);
        auto& m=b->Metrics;
        Check(!m.BuiltPrimitives && !m.UploadedBytes && m.BuiltInstances==unsigned(count!=0),"Unexpected rigid builds");
        if (step>=6) std::cout<<"RIGID "<<count<<" "<<seal<<" "<<m.PrepareUS<<" "<<m.InstanceUS<<" "<<m.QueryUS
            <<" "<<m.Primitives<<" "<<m.LiveStructures<<" "<<m.ScratchBytes<<" "<<api.GraphStats().Live<<std::endl;
    }
    PathView view;
    auto cfg=Camera({16.25f,11.25f,31.f},.82f,192);
    cfg.Output=cfg.Extent;
    cfg.Sampler=ProductionLightSampler;
    cfg.Depth=2;
    FrameFX(api,view,scene.SealRenderScene(),cfg,false);
    for (unsigned n:{0,1,32,128,256}) for (int step=38;step<56;++step) {
        place(n,step);
        auto start=Clock::now();
        auto root=scene.SealRenderScene();
        double publish=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
        auto batch=FrameFX(api,view,root,cfg,false);
        auto& m=batch->Metrics;
        Check(!m.BuiltPrimitives && !m.ImageUploads && !m.MaterialUploads && !m.LightPreparationUS,
              "Unrelated static resources changed");
        if (step>=40) std::cout<<"RIGID_FX "<<n<<" "<<publish<<" "<<m.PrepareUS<<" "<<m.InstanceUS<<" "
            <<m.QueryUS<<" "<<m.ReconstructionUS<<" "<<m.SectionBytes<<" "<<m.DescriptorUpload<<" "
            <<m.PriorTransformBytes<<" "<<m.ResidentBytes<<" "<<api.GraphStats().Live<<std::endl;
    }
    view.Suspend();
    for (auto e:cubes) scene.DestroyEntity(e);
    std::cout<<"PASS rigid transforms and overlap"<<std::endl;
}

static void RigidMotion(MetalRendererAPI& api,Scene& scene,PathSettings cfg,const std::filesystem::path& folder)
{
    cfg.Extent=cfg.Output={192,192};
    cfg.Sampler=ProductionLightSampler;
    auto& block=scene.GetEntityByUUID(8).GetComponent<TransformComponent>();
    block.Rotation={};
    PathView view;
    auto start=scene.SealRenderScene();
    auto a=FrameFX(api,view,start,cfg,true);
    SaveFX(*a->Image,folder/"initial",true);
    block.Translation.x+=.04f;
    scene.SealRenderScene(); // deliberately skipped
    block.Translation.x+=.08f;
    auto next=scene.SealRenderScene();
    auto b=FrameFX(api,view,next,cfg,true);
    SaveFX(*b->Image,folder/"move",true);
    auto& m=b->Metrics;
    Check(!b->Image->ResetHistory && !m.BuiltPrimitives && m.RefitInstances &&
          !m.LightPreparationUS && !m.ImageUploads && !m.MaterialUploads,"Rigid history or reuse");
    auto& old=a->Image->Inspection->Planes;
    auto& now=b->Image->Inspection->Planes;
    unsigned moved=0,exposed=0;
    for (size_t k=0;k<now[1].size();++k) {
        float v=now[2][2*k];
        if (std::abs(v)>.01f) {
            float z=cfg.Projection[3][2]/(2*now[1][k]-1+cfg.Projection[2][2]);
            Check(std::abs(v+.12f*96*cfg.Projection[0][0]/z)<.02f && std::abs(now[2][2*k+1])<.01f,
                  "Rigid object motion must use last reconstructed transform");
            ++moved;
        } else if (now[1][k]>old[1][k]+.0003f) ++exposed;
    }
    Check(moved>400 && exposed>80,"Missing motion or disocclusion");
    std::cout<<"MOTION pixels="<<moved<<" retreat="<<exposed<<" descriptors="<<m.DescriptorUpload
             <<" sections="<<m.SectionBytes<<" previous="<<m.PriorTransformBytes<<std::endl;
    cfg.View[3].x+=.02f;
    block.Translation.x+=.05f;
    auto both=FrameFX(api,view,scene.SealRenderScene(),cfg,true);
    auto& vectors=both->Image->Inspection->Planes[2];
    Check(!both->Image->ResetHistory && *std::min_element(vectors.begin(),vectors.end()) < -4.f,"Combined motion");
    auto lit=CreateRef<RenderRevision>(*both->Revision);
    SubmittedLocalLight point;
    point.Position={0,1.2f,.4f}; point.Incident={1,2,1};
    lit->LocalLights.push_back(point);
    auto spot=point;
    spot.OuterCos=.6f; spot.InnerCos=.9f;
    lit->LocalLights.push_back(spot);
    lit->Light=SubmittedDirectional{{0,0,1},{1,1,1}};
    auto changed=FrameFX(api,view,lit,cfg,true);
    Check(changed->Image->ResetHistory && changed->Metrics.LightPreparationUS>0 && !changed->Metrics.BuiltInstances,
          "Lighting changed geometry or retained history");
    auto pose=CreateRef<RenderRevision>(*lit);
    pose->Light->ToLight={.6f,0,.8f};
    pose->LocalLights[0].Position.x+=.3f;
    pose->LocalLights[1].Direction={.6f,0,-.8f};
    auto packed=PathLighting::Build(*lit,{},false,ProductionLightSampler,0);
    PathLighting::WriteAnalyticPoses(packed.Words.data()+packed.Words.size()-9,*pose,{});
    Check(packed.Words==PathLighting::Build(*pose,{},false,ProductionLightSampler,0).Words,"Pose payload differs from rebuild");
    auto movedLights=FrameFX(api,view,pose,cfg,true);
    Check(movedLights->Image->ResetHistory && !movedLights->Metrics.BuiltInstances,"Moving analytic light reset");
    auto edit=CreateRef<RenderRevision>(*lit);
    edit->Light->ToLight={.6f,0,.8f};
    edit->LocalLights[0].Position.x+=.3f;
    edit->LocalLights[1].Direction={.6f,0,-.8f};
    edit->LocalLights[1].Incident={2,1,3};
    auto updated=FrameFX(api,view,edit,cfg,true);
    Check(updated->Image->ResetHistory && updated->Metrics.LightPreparationUS>0 &&
          updated->Image->Inspection->Planes[0]!=changed->Image->Inspection->Planes[0],"Stale analytic light");
    auto mass=[](const Root& root) {
        auto table=PathLighting::Build(*root,{},false,ProductionLightSampler,0);
        double area=0,total=0;
        for (unsigned i=0;i<table.Count;++i) {
            auto& w=table.Words[i];
            double p=glm::uintBitsToFloat(w.w);
            Check(p>0,"Zero emitter probability");
            total+=p;
            if (w.x==2) area+=p;
        }
        Check(std::abs(total-1)<1e-6,"Unnormalized light table");
        return area;
    };
    auto& lamp=scene.GetEntityByUUID(7).GetComponent<TransformComponent>();
    lamp.Scale*=.5f;
    lamp.Translation.x+=.12f;
    auto smaller=CreateRef<RenderRevision>(*scene.SealRenderScene());
    smaller->Light=edit->Light; smaller->LocalLights=edit->LocalLights;
    auto area=FrameFX(api,view,smaller,cfg,false);
    Check(area->Image->ResetHistory && area->Metrics.LightPreparationUS>0 &&
          mass(smaller)<mass(edit),"World area did not change light mass");
    std::cout<<"LIGHT area_mass="<<mass(edit)<<" scaled="<<mass(smaller)<<" prep_us="
             <<area->Metrics.LightPreparationUS<<std::endl;
    auto inserted=scene.DuplicateEntity(scene.GetEntityByUUID(7));
    inserted.GetComponent<TransformComponent>().Translation.x=-.6f;
    auto created=FrameFX(api,view,scene.SealRenderScene(),cfg,false);
    Check(created->Image->ResetHistory && !created->Metrics.BuiltPrimitives &&
          created->Metrics.BuiltInstances && !created->Metrics.RefitInstances,"Inserted emitter");
    auto id=inserted.GetUUID();
    scene.DestroyEntity(inserted);
    auto removed=FrameFX(api,view,scene.SealRenderScene(),cfg,false);
    Check(removed->Image->ResetHistory && !removed->Metrics.RefitInstances,"Removed emitter");
    auto replacement=scene.DuplicateEntity(scene.GetEntityByUUID(8));
    Check(replacement.GetUUID()!=id,"Reused entity identity");
    auto replaced=FrameFX(api,view,scene.SealRenderScene(),cfg,false);
    Check(replaced->Image->ResetHistory && !replaced->Metrics.BuiltPrimitives,"Replacement reused history");
    view.Suspend();
    cfg.Output={};
    cfg.Extent={64,64};
    cfg.Contributions=PathSettings::Point|PathSettings::Spot|PathSettings::Sun;
    cfg.Depth=1;
    auto energy=[&](const Root& root,const PathSettings& sample) {
        PathView raw;
        raw.Update(api,root,sample,false,1);
        Wait(api,raw.Pending);
        raw.Update(api,root,sample,true,1);
        double total=0;
        for (unsigned k=0;k<sample.Extent.x*sample.Extent.y;++k) total+=PathLighting::Luma(glm::dvec3(raw.Completed->Sums()[k]));
        return total;
    };
    auto twice=CreateRef<RenderRevision>(*edit);
    twice->Light->Incident*=2;
    for (auto& l:twice->LocalLights) l.Incident*=2;
    double ratio=energy(twice,cfg)/energy(edit,cfg);
    Check(std::abs(ratio-2)<.2,"Analytic energy response");
    // The eye lies under both emitter footprints. At 90 degrees the lower
    // face fills area / (2 * eye distance)^2 of the image at radiance 14.
    auto up=Camera({},1.570796327f,192);
    up.View=glm::lookAt(glm::vec3(0,1.5f,-.05f),glm::vec3(0,2,-.05f),glm::vec3(0,0,-1));
    up.Depth=0;
    up.Sampler=ProductionLightSampler;
    up.Contributions=PathSettings::Area;
    auto fraction=[&](const Root& r) {return energy(r,up)/(14*192*192);};
    double full=fraction(edit),small=fraction(smaller);
    Check(std::abs(full-.3348/(.95*.95))<.003 && std::abs(small-.0837/(.96*.96))<.003,
          "Moving emitter projected energy");
    std::cout<<"EMISSION projected="<<full<<" scaled="<<small<<std::endl;
    PathView reference;
    reference.Update(api,start,cfg,false,0);
    Wait(api,reference.Pending);
    reference.Update(api,next,cfg,false,0);
    Wait(api,reference.Pending);
    reference.Update(api,next,cfg,false,0);
    Check(reference.Completed && reference.Completed->Samples==1 && reference.Completed->Revision==next,"Mixed raw transport");
    Wait(api,reference.Pending);
    reference.Update(api,next,cfg,true,0);
    Check(reference.Completed->Samples==2,"Settled Reference did not accumulate");
    reference.Suspend();

    auto glass=Project::LoadCandidate(std::filesystem::absolute("examples/RenderingReference/RenderingReference-SmoothGlass.hproj"));
    Check(bool(glass),"Missing glass project");
    auto cell=glass->LoadScene(glass->GetConfig().StartScene);
    PathView optical;
    auto lens=Camera({0,1,3.55f},.785398185f,96);
    lens.Output=lens.Extent;
    lens.Depth=8;
    FrameFX(api,optical,cell->SealRenderScene(),lens,true);
    auto& slab=cell->GetEntityByUUID(2).GetComponent<TransformComponent>().Translation;
    slab.x+=.04f;
    auto slid=FrameFX(api,optical,cell->SealRenderScene(),lens,true);
    Check(slid->Metrics.RefitInstances && !slid->Metrics.BuiltPrimitives && !slid->Image->ResetHistory,
          "Moving disjoint glass");
    auto safe=slab;
    slab=cell->GetEntityByUUID(3).GetComponent<TransformComponent>().Translation;
    bool rejected=false;
    try { optical.Update(api,cell->SealRenderScene(),lens,false,0,true); }
    catch (const std::invalid_argument& e) {
        rejected=std::string(e.what()).find("Overlapping or nested dielectric bounds")!=std::string::npos;
    }
    Check(rejected && !optical.Pending,"Overlapping glass admitted");
    slab=safe;
    slab.x+=.02f;
    auto restored=FrameFX(api,optical,cell->SealRenderScene(),lens,true);
    Check(restored->Metrics.RefitInstances && !restored->Metrics.BuiltPrimitives,"Glass recovery");
    std::cout<<"PASS moving glass, overlap rejection and recovery"<<std::endl;
    std::cout<<"PASS motion, lights, replacement and Reference energy_ratio="<<ratio<<std::endl;
}

static void RigidDay(MetalRendererAPI& api,const char* path,const std::filesystem::path& folder)
{
    auto project=Project::LoadCandidate(std::filesystem::absolute(path));
    auto scene=project->LoadScene(project->GetConfig().StartScene);
    scene->OnViewportResize(320,180);
    auto root=scene->SealRenderScene();
    Check(root->Instances.size()==86 && root->Images.size()==133,"Incomplete Day");
    uint64_t propID=0;
    size_t count=SIZE_MAX;
    for (auto& item:root->Instances) {
        auto& draw=item->Draw;
        auto& m=*draw.Materials.front();
        auto size=draw.GeometryForDraw().Indices.size();
        if (size<count && m.Alpha==MaterialAlpha::Opaque && !m.TransmissionFactor &&
            m.Emissive==glm::vec3(0)) { propID=draw.Identity; count=size; }
    }
    auto prop=scene->GetEntityByUUID(propID);
    Check(bool(prop),"Missing rigid prop");
    PathSettings cfg;
    cfg.Sampler=ProductionLightSampler;
    cfg.Extent=cfg.Output={320,180};
    cfg.View=glm::inverse(scene->GetWorldTransform(scene->GetEntityByUUID(3)));
    cfg.Projection=scene->GetPrimaryCameraEntity().GetComponent<CameraComponent>().Camera.GetProjection();
    PathView view;
    for (int i=0;i<12;++i) {
        if (i) prop.GetComponent<TransformComponent>().Translation.x+=.0125f;
        auto time=Clock::now();
        root=scene->SealRenderScene();
        double publish=std::chrono::duration<double,std::micro>(Clock::now()-time).count();
        auto batch=FrameFX(api,view,root,cfg,i==11);
        auto& m=batch->Metrics;
        if (i) Check(!m.BuiltPrimitives && m.RefitInstances && !m.ImageUploads && !m.UploadedBytes,"Day static reuse failed");
        std::cout<<"DAY_RIGID "<<i<<" "<<uint64_t(prop.GetUUID())<<" "<<count/3<<" "<<publish<<" "<<m.PrepareUS
                 <<" "<<m.InstanceUS<<" "<<m.QueryUS<<" "<<m.ReconstructionUS<<" "<<m.LightPreparationUS
                 <<" "<<m.DescriptorUpload<<" "<<m.SectionBytes<<" "<<m.PriorTransformBytes<<" "<<m.LiveStructures<<std::endl;
    }
    SaveFX(*view.Completed,folder/"day",true);
    auto changed=CreateRef<RenderRevision>(*root);
    Check(bool(changed->Light) && !changed->LocalLights.empty(),"Day analytic lights");
    changed->Light->ToLight=glm::normalize(changed->Light->ToLight+glm::vec3(.1f,0,0));
    changed->LocalLights[0].Position.x+=.1f;
    auto pose=FrameFX(api,view,changed,cfg,false);
    Check(pose->Image->ResetHistory && !pose->Metrics.BuiltInstances,"Moving Day lighting");
    auto power=CreateRef<RenderRevision>(*changed);
    power->LocalLights[0].Incident*=.8f;
    PathLighting::AreaPowers cache;
    PathLighting::Build(*changed,{},true,ProductionLightSampler,1,&cache);
    auto cached=PathLighting::Build(*power,{},true,ProductionLightSampler,1,&cache);
    auto rebuilt=PathLighting::Build(*power,{},true,ProductionLightSampler,1);
    Check(cached.Words==rebuilt.Words && cached.First==rebuilt.First,"Day alias cache changed MIS");
    auto intensity=FrameFX(api,view,power,cfg,false);
    Check(intensity->Image->ResetHistory && !intensity->Metrics.BuiltInstances,"Day intensity");
    std::cout<<"DAY_LIGHT pose_us="<<pose->Metrics.LightPreparationUS
             <<" power_us="<<intensity->Metrics.LightPreparationUS<<std::endl;
}
