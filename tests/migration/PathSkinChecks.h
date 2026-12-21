// Included in PathChecks. Exercise the published scene, native AS and guide path.
static const RenderMesh& SkinDraw(const Root& root,uint64_t id)
{
    for (auto& instance:root->Instances) if (instance->Draw.Identity==id) return instance->Draw;
    throw std::runtime_error("Missing animated actor");
}

static void SkinVertices(MetalRendererAPI& api,const Root& root)
{
    for (auto& instance:root->Instances) {
        auto& draw=instance->Draw;
        if (!draw.Posed) continue;
        auto stream=api.Device()->SceneForTesting().VerticesForTesting(draw.Posed.get()).lock();
        auto& g=draw.GeometryForDraw();
        Check(stream && stream->Skin && stream->Skin->Ready && stream->Bytes==72*g.Vertices.size(),"Skin stream");
        for (size_t i=0;i<g.Vertices.size();++i) {
            MeshVertex v;
            std::memcpy(&v,static_cast<const char*>(stream->Data())+72*i,72);
            auto& cpu=g.Vertices[i];
            Check(v.Position==cpu.Position && glm::distance(v.Normal,cpu.Normal)<2e-5f &&
                  glm::distance(v.Tangent,cpu.Tangent)<2e-5f && v.UV==cpu.UV && v.UV1==cpu.UV1 && v.Color==cpu.Color,
                  "Skin arithmetic or attribute mismatch");
            Check(glm::all(glm::greaterThanEqual(v.Position,draw.BoundsForDraw().Min)) &&
                  glm::all(glm::lessThanEqual(v.Position,draw.BoundsForDraw().Max)),"Non-conservative skin bounds");
        }
    }
}

static RayRequest SkinGrid(const Root& root,const PathSettings& cfg,glm::vec2 jitter={})
{
    RayRequest q;
    q.Revision=root;
    q.Domain=RayDomain::Surface;
    q.Measure=true;
    for (unsigned y=0;y<cfg.Extent.y;++y) for (unsigned x=0;x<cfg.Extent.x;++x) {
        auto uv=(glm::vec2(x,y)+.5f+jitter)/glm::vec2(cfg.Extent);
        SceneRay ray;
        ray.Origin=-glm::vec3(cfg.View[3]);
        ray.Direction=glm::normalize(glm::vec3((2*uv.x-1)/cfg.Projection[0][0],(1-2*uv.y)/cfg.Projection[1][1],-1));
        ray.Max=10;
        ray.Footprint.Spread=.005f;
        q.Rays.push_back(ray);
    }
    return q;
}

static void SkinHits(const RayRequest& q,const Batch& batch,const Root& prior={},const PathImage* image=nullptr)
{
    unsigned hits=0,moved=0;
    float worst=0;
    double maxDepth=0,maxBary=0,maxResidual=0;
    for (size_t k=0;k<q.Rays.size();++k) {
        auto& hit=batch->Results[k];
        if (!hit.Key.w) continue;
        auto rec=batch->Resolve(k,*q.Revision);
        auto& draw=rec.Instance.Draw;
        if (!draw.Posed) continue;
        auto& g=draw.GeometryForDraw();
        auto indices=g.Indices.data()+rec.Primitive.FirstIndex+3*hit.Key.z;
        auto& a=g.Vertices[indices[0]];
        auto& b=g.Vertices[indices[1]];
        auto& c=g.Vertices[indices[2]];
        const float u=hit.Intersection.y,v=hit.Intersection.z,w=1-u-v;
        auto point=[&](const RenderMesh& mesh) {
            auto& verts=mesh.GeometryForDraw().Vertices;
            return mesh.World*glm::vec4(w*verts[indices[0]].Position+u*verts[indices[1]].Position+v*verts[indices[2]].Position,1);
        };
        auto p=point(draw);
        auto& s=batch->Surfaces[k];
        auto& ray=q.Rays[k];
        // Intersect the selected CPU triangle independently in double precision.
        auto world=[&](const MeshVertex& vertex) {
            return glm::dvec3(glm::dmat4(draw.World)*glm::dvec4(vertex.Position,1));
        };
        auto e1=world(b)-world(a),e2=world(c)-world(a);
        auto d=glm::dvec3(ray.Direction),h=glm::cross(d,e2),t=ray.Origin-world(a);
        const double determinant=glm::dot(e1,h);
        auto cross=glm::cross(t,e1);
        const double depthError=std::abs(glm::dot(e2,cross)/determinant-hit.Intersection.x);
        const double baryError=std::max(std::abs(glm::dot(t,h)/determinant-u),std::abs(glm::dot(d,cross)/determinant-v));
        auto residual=glm::length(t+d*double(hit.Intersection.x)-e1*double(u)-e2*double(v));
        maxDepth=std::max(maxDepth,depthError);
        maxBary=std::max(maxBary,baryError);
        maxResidual=std::max(maxResidual,residual);
        // Barycentric error scales with the reciprocal projected area.
        // Bound the ray/triangle residual on *all* hits and the independent
        // barycentrics also at grazing incidence using the inverse Jacobian.
        const auto sensitivity=std::max(glm::length(h),glm::length(glm::cross(d,e1)))/std::abs(determinant);
        Check(residual<2e-6 && depthError<.0002 && baryError<=std::max(.002,2e-6*sensitivity),
              "Independent ray intersection");
        auto n=glm::normalize(glm::mat3(draw.Normal)*glm::cross(b.Position-a.Position,c.Position-a.Position));
        auto sn=glm::normalize(glm::mat3(draw.Normal)*(w*a.Normal+u*b.Normal+v*c.Normal));
        Check(glm::distance(glm::vec3(p),glm::vec3(ray.Origin)+ray.Direction*hit.Intersection.x)<.0001f &&
              glm::distance(glm::vec3(s.Position),glm::vec3(p))<.0001f &&
              glm::distance(glm::vec2(s.UV),w*a.UV+u*b.UV+v*c.UV)<.0001f &&
              glm::dot(n,glm::vec3(s.Geometric))>.999f && glm::dot(sn,glm::vec3(s.Interpolated))>.999f &&
              std::abs(glm::dot(glm::vec3(s.Tangent),glm::vec3(s.Interpolated)))<.001f,"Deformed hit correspondence");
        ++hits;
        if (image && std::min({u,v,w})>.025f) {
            auto& cfg=image->Settings;
            auto project=[&](glm::vec4 x) {
                auto clip=cfg.Projection*cfg.View*x;
                return glm::vec2(clip)/clip.w*glm::vec2(cfg.Extent)*glm::vec2(.5f,-.5f);
            };
            auto expected=project(point(SkinDraw(prior,draw.Identity)))-project(p);
            auto& vectors=image->Inspection->Planes[2];
            auto delta=glm::distance(expected,glm::vec2(vectors[2*k],vectors[2*k+1]));
            worst=std::max(worst,delta);
            moved+=glm::length(expected)>.5f;
        }
    }
    std::cout<<"SKIN hits="<<hits<<" motion="<<moved<<" max_px="<<worst<<" depth="<<maxDepth<<" bary="<<maxBary<<" residual="<<maxResidual<<std::endl;
    Check(hits>100 && (!image || (moved>100 && worst<.05f)),"Deformation motion accuracy");
}

// Compare refit with fresh builds at identical phases. For identical palettes
// the per-actor world, appearance and histories must remain independent.
static void SkinPopulation(MetalRendererAPI& api,Scene& scene,PathSettings cfg,bool cpuControl)
{
    std::vector<Entity> actors{scene.GetEntityByUUID(101),scene.GetEntityByUUID(102)};
    auto mesh=SkinDraw(scene.SealRenderScene(),101).Geometry;
    auto query=SkinGrid({},cfg);
    query.Domain=RayDomain::GeometryOnly;
    auto elapsed=[](Clock::time_point start) {
        return std::chrono::duration<double,std::micro>(Clock::now()-start).count();
    };
    for (unsigned count:{2,8,24}) {
        while (actors.size()<count) {
            auto e=scene.CreateEntity("Sprinter");
            e.AddComponent<MeshRendererComponent>(actors[1].GetComponent<MeshRendererComponent>());
            actors.push_back(e);
        }
        for (size_t i=0;i<actors.size();++i) {
            auto& tr=actors[i].GetComponent<TransformComponent>();
            tr.Translation={-.6f+.34f*(i%7),.29f,-.48f+.31f*(i/7)};
            tr.Scale=glm::vec3(.36f);
        }
        for (bool shared:{false,true}) {
            if (shared && count!=24) continue;
            PathView path;
            std::vector<std::vector<RayHit>> controls;
            for (int mode=0;mode<3;++mode) {
                if (cpuControl && mode!=2) continue;
                if (mode==2) cfg.Output=cfg.Extent;
                for (unsigned step=0;step<(mode==2 ? 20u : 36u);++step) {
                    auto start=Clock::now();
                    for (unsigned i=0;i<count;++i) {
                        auto& clock=scene.AnimationTransport(actors[i]);
                        clock.Time=.01+.012*step+(shared ? 0 : .00317*i);
                        if (!step || mode==0) ++clock.Discontinuity;
                        scene.PresentedSkin(actors[i],mesh->Geometry);
                    }
                    double pose=elapsed(start);
                    scene.GetEntityByUUID(45).GetComponent<TransformComponent>().Translation.y=1.32f+.011f*step;
                    auto root=scene.SealRenderScene();
                    double seal=elapsed(start)-pose;
                    query.Revision=root;
                    auto batch=mode==2 ? FrameFX(api,path,root,cfg,false) : api.InspectRays(query);
                    Wait(api,batch);
                    double wall=elapsed(start);
                    auto& m=batch->Metrics;
                    auto distinct=shared ? 1u : count;
                    if (step) Check(m.DeformedBytes==615384*distinct && m.BuiltPrimitives==distinct &&
                        m.RefitPrimitives==((mode==0 || step==33) ? 0 : distinct) && m.BuiltInstances &&
                        !m.RefitInstances,"Continuous refit, shared stream or rebuild bound");
                    if (mode==0) controls.push_back(batch->Results);
                    if (mode==1) for (size_t k=0;k<batch->Results.size();++k) {
                        auto& r=controls.at(step)[k];
                        auto& h=batch->Results[k];
                        Check(r.Key==h.Key && (!h.Key.w || std::abs(r.Intersection.x-h.Intersection.x)<1e-5f),
                              "Fresh and refit intersections diverged");
                    }
                    if (cpuControl) {
                        // Separate run so the exact CPU copy cannot alter the GPU timing series.
                        auto begin=Clock::now();
                        for (auto& instance:root->Instances) if (instance->Draw.Posed)
                            instance->Draw.GeometryForDraw();
                        std::cout<<"CPU_SKIN "<<count<<" "<<distinct<<" "<<step<<" "<<elapsed(begin)<<std::endl;
                        continue;
                    }
                    if (step==1 && mode==0) SkinVertices(api,root);
                    std::cout<<"POP "<<count<<" "<<distinct<<" "<<mode<<" "<<step<<" "<<pose<<" "<<seal
                        <<" "<<m.PrepareUS<<" "<<m.DeformUS<<" "<<m.PrimitiveUS<<" "<<m.InstanceUS<<" "<<m.QueryUS
                        <<" "<<m.ReconstructionUS<<" "<<m.UploadedBytes<<" "<<m.DeformedBytes<<" "<<m.PriorVertexBytes
                        <<" "<<m.PrimitiveBytes<<" "<<m.InstanceBytes<<" "<<m.ScratchBytes<<" "<<m.LiveStructures
                        <<" "<<m.ResidentBytes<<" "<<api.GraphStats().Live<<" "<<wall<<std::endl;
                }
            }
        }
    }
}

static void FrozenSkin(MetalRendererAPI& api,const Ref<Scene>& scene,const Root& frozen)
{
    StillSettings cfg;
    cfg.Extent={192,108};
    cfg.Samples=5;
    cfg.Camera=StillCamera::Capture(*scene,cfg.Extent);
    StillJob job(api,frozen,cfg);
    auto actor=scene->GetEntityByUUID(101);
    uint64_t peak=0,structures=0;
    unsigned ticks=0;
    // The viewport is suspended but simulation and scene publication can continue.
    while (job.Status().Busy() && ticks<30000) {
        job.Poll();
        scene->AnimationTransport(actor).Time=.18+.001*(ticks%200);
        auto live=scene->SealRenderScene();
        Check(!SameTransport(*live,*frozen),"Still and live poses converged");
        peak=std::max(peak,api.GraphStats().Live);
        structures=std::max<uint64_t>(structures,api.Device()->Registry().Device()->StructureBytes);
        ++ticks;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Check(job.HasImage(),job.Status().Error.c_str());
    StillJob repeat(api,frozen,cfg);
    StillJobChecks::Finish(repeat,StillPhase::Completed);
    Check(!std::memcmp(job.Preview(),repeat.Preview(),cfg.Extent.x*cfg.Extent.y*sizeof(glm::vec3)),
          "Live pose escaped into captured transport");
    StillJob cancel(api,scene->SealRenderScene(),cfg);
    cancel.Poll();
    cancel.Cancel();
    StillJobChecks::Finish(cancel,StillPhase::Cancelled);
    Check(!api.ViewportSuspended(),"Cancelled skin still retained viewport");
    std::cout<<"FROZEN ticks="<<ticks<<" peak="<<peak<<" as="<<structures<<" resident="<<job.Status().ResidentBytes
             <<" host="<<job.Status().HostBytes<<" builds="<<job.Status().Builds<<std::endl;
}

static void SkinChecks(MetalRendererAPI& api,const char* mode,const std::filesystem::path& folder)
{
    namespace fs=std::filesystem;
    const auto variant=std::string(mode);
    const bool reload=variant=="reimport";
    auto test=folder/"project";
    if (reload) {
        Check(fs::create_directory(test),"Choose a fresh reimport output directory");
        fs::copy(folder.parent_path()/"runs",test,fs::copy_options::recursive);
    }
    // The optional skin study takes a separate two-actor fixture.
    const auto* supplied=std::getenv("HAZEL_TEST_SKIN_PROJECT");
    if (!reload)
        Check(supplied && *supplied,"Set HAZEL_TEST_SKIN_PROJECT to the skin study project");
    auto project=Project::LoadCandidate(fs::absolute(reload ? test/"Stride2.hproj" : fs::u8path(supplied)));
    auto scene=project->LoadScene(project->GetConfig().StartScene);
    auto left=scene->GetEntityByUUID(101),right=scene->GetEntityByUUID(102);
    right.GetComponent<TransformComponent>().Scale={-.85f,1.03f,.96f};
    auto cfg=Camera({.5f,1.25f,4},.72f,160);
    cfg.Sampler=ProductionLightSampler;
    cfg.Depth=2;
    if (variant=="crowd") {
        std::vector<Entity> actors{left,right};
        while (actors.size()<24) {
            auto e=scene->CreateEntity("Frozen athlete");
            e.AddComponent<MeshRendererComponent>(right.GetComponent<MeshRendererComponent>());
            e.GetComponent<TransformComponent>().Translation={.32f*float(actors.size()%6),.3f,-.16f*float(actors.size()/6)};
            actors.push_back(e);
        }
        auto pose=[&](double t) {
            for (unsigned i=0;i<actors.size();++i) scene->AnimationTransport(actors[i]).Time=t+.00317*i;
            return scene->SealRenderScene();
        };
        auto resume=api.GateQueueForTesting();
        struct Gate { std::function<void()> Signal; ~Gate(){Signal();} } guard{resume};
        auto submit=[&](double t) {
            auto q=SkinGrid(pose(t),cfg);
            q.Domain=RayDomain::GeometryOnly;
            return api.InspectRays(q);
        };
        auto old=submit(.02);
        auto frozen=submit(.04);
        auto live=submit(.06);
        Check(old && frozen && live && !old->Complete && !live->Complete && live->Metrics.RefitPrimitives==24,
              "Independent crowd overlap");
        std::cout<<"CROWD live="<<api.GraphStats().Live<<" as="<<live->Metrics.LiveStructures
                 <<" native="<<api.Observe()->Snapshot().NativeBytes<<std::endl;
        resume();
        Wait(api,old);
        Wait(api,frozen);
        Wait(api,live);
        FrozenSkin(api,scene,frozen->Revision);
        return;
    }
    if (variant=="population" || variant=="cpu") return SkinPopulation(api,*scene,cfg,variant=="cpu");
    auto sample=[&](double t) {
        scene->AnimationTransport(left).Time=t;
        scene->AnimationTransport(right).Time=t*1.2;
        return scene->SealRenderScene();
    };
    auto first=sample(0);
    Check(SkinDraw(first,101).Posed==SkinDraw(first,102).Posed,"Identical palettes did not share");
    auto old=SkinGrid(first,cfg);
    auto unblock=api.GateQueueForTesting();
    struct Resume { std::function<void()> Signal; ~Resume(){Signal();} } guard{unblock};
    auto a=api.InspectRays(old);
    auto second=sample(.06);
    Check(SkinDraw(first,104).World[3].y>.7f && SkinDraw(first,104).World!=SkinDraw(second,104).World,
          "A direct seal must resolve the wrist before the first tick and after scrubbing");
    auto next=SkinGrid(second,cfg);
    auto b=api.InspectRays(next);
    Check(!a->Complete && !b->Complete,"Pose overlap");
    std::cout<<"OVERLAP live="<<api.GraphStats().Live<<" as="<<b->Metrics.LiveStructures<<std::endl;
    unblock();
    Wait(api,a);
    Wait(api,b);
    Check(a->Metrics.DeformedBytes==615384 && b->Metrics.DeformedBytes==2*615384 &&
          b->Metrics.RefitPrimitives==2 && b->Metrics.BuiltPrimitives==2 && !b->Metrics.RefitInstances,"Pose split or AS reuse");
    SkinVertices(api,first);
    SkinVertices(api,second);
    SkinHits(old,a);
    SkinHits(next,b);
    Check(!SameTransport(*first,*second) && SamePathTopology(*first,*second),"Path pose compatibility");
    auto retry=SkinGrid(sample(.1),cfg);
    api.Device()->SetCriticalMemoryPressureForTesting(true);
    bool rejected=false;
    try { api.InspectRays(retry); } catch (const MetalMemoryAdmissionError&) { rejected=true; }
    api.Device()->SetCriticalMemoryPressureForTesting(false);
    Check(rejected && !api.Device()->Registry().Stats().Reserved,"Skin pressure rollback");
    auto cancel=std::make_shared<std::atomic<bool>>(false);
    retry.Cancel=cancel;
    auto abandoned=api.InspectRays(retry);
    *cancel=true;
    Wait(api,abandoned);
    Check(abandoned->Cancelled,"Skin cancellation");
    if (reload) {
        const fs::path rig="Reference/Stride_v1/Rig";
        fs::copy(folder.parent_path()/"changed/Assets"/rig,test/"Assets"/rig,
                 fs::copy_options::recursive|fs::copy_options::overwrite_existing);
        scene->GetAssets()->Reload(rig/"Import.himport");
        auto updated=sample(.06);
        Check(!SamePathTopology(*updated,*second) &&
              SkinDraw(updated,101).Geometry->Generation!=SkinDraw(second,101).Geometry->Generation,"Stale rig generation");
        auto revised=SkinGrid(updated,cfg);
        auto result=api.InspectRays(revised);
        Wait(api,result);
        Check(!result->Metrics.RefitPrimitives && result->Metrics.BuiltPrimitives==2,"Reimport refit");
        SkinHits(revised,result);
        SkinVertices(api,updated);
        scene.reset();
        project.reset();
        auto retained=api.InspectRays(next);
        Wait(api,retained);
        SkinHits(next,retained);
        SkinVertices(api,second);
        std::cout<<"PASS reimport and retained prior generation"<<std::endl;
        return;
    }
    if (variant=="raw") {
        auto& overrides=right.GetComponent<MeshRendererComponent>().Materials;
        for (const auto& [path,diagnostic]:std::map<std::string,std::string>{
            {"Cornell_v1/Lamp","emission"},{"Optics_v2/White","optical boundaries"}}) {
            overrides.begin()->second="Reference/"+path+".hmat";
            bool refused=false;
            try { api.InspectRays(SkinGrid(scene->SealRenderScene(),cfg)); }
            catch (const std::invalid_argument& e) { refused=std::string(e.what()).find(diagnostic)!=std::string::npos; }
            Check(refused,"Unsupported deformation diagnostic");
        }
        for (auto& pair:overrides) pair.second="Reference/Direct_v1/Surfaces/Mask.hmat";
        // Surveyor UV0 is constant. Exercise the authored UV1 chart on the
        // second primitive while retaining the UV0 tangent-space normal map.
        auto altered=CreateRef<RenderRevision>(*scene->SealRenderScene());
        auto& record=altered->Materials.at(overrides.begin()->second);
        auto mat=CreateRef<MaterialDefinition>(*record.Value);
        mat->Textures[size_t(MaterialTexture::BaseColor)].Coordinates.Set=1;
        record.Value=mat;
        for (auto& item:altered->Instances) if (item->Draw.Identity==102) {
            auto replacement=CreateRef<RenderInstance>(*item);
            for (auto& material:replacement->Draw.Materials) material=mat;
            item=replacement;
        }
        auto masked=SkinGrid(altered,cfg);
        auto mask=api.InspectRays(masked);
        Wait(api,mask);
        masked.Domain=RayDomain::InspectGeometry;
        auto solid=api.InspectRays(masked);
        Wait(api,solid);
        unsigned accepted=0,rejected=0;
        for (size_t k=0;k<solid->Results.size();++k) if (solid->Results[k].Key.w &&
            solid->Resolve(k,*masked.Revision).Instance.Draw.Identity==102) {
            if (mask->Results[k].Key!=solid->Results[k].Key) { ++rejected; continue; }
            auto& surface=mask->Surfaces[k];
            auto texel=glm::vec3(surface.NormalTexel)*2.f-1.f;
            auto mapped=glm::normalize(glm::vec3(surface.Tangent)*texel.x+glm::vec3(surface.Bitangent)*texel.y+
                                       glm::vec3(surface.Interpolated)*texel.z);
            if (!mask->Resolve(k,*masked.Revision).GeometricFront) mapped=-mapped;
            Check((surface.Selection.w&4) && glm::distance(mapped,glm::vec3(surface.Normal))<.0001f &&
                  surface.BaseChart.w>0 && std::isfinite(surface.BaseChart.z),"Mapped normal or footprint");
            ++accepted;
        }
        std::cout<<"MASK accepted="<<accepted<<" rejected="<<rejected<<std::endl;
        Check(accepted && rejected && !mask->Metrics.BuiltPrimitives,"Animated MASK override");
        return;
    }
    if (variant=="still") {
        PathView reference;
        auto advance=[&](const Root& root,unsigned samples) {
            reference.Update(api,root,cfg,false,2,true);
            Wait(api,reference.Pending);
            reference.Update(api,root,cfg,true,2);
            Check(reference.Completed && reference.Completed->Samples==samples,"Mixed-pose Reference");
        };
        advance(second,1);
        advance(second,2);
        advance(first,1);
        reference.Reset();
        return FrozenSkin(api,scene,second);
    }
    Check(variant=="fx","Unknown skin control");
    cfg.Output=cfg.Extent;
    PathView view,other;
    FrameFX(api,view,first,cfg,true);
    FrameFX(api,other,second,cfg,true);
    sample(.115);
    auto current=sample(.14);
    for (auto* path:{&view,&other}) {
        auto frame=FrameFX(api,*path,current,cfg,true);
        Check(!frame->Image->ResetHistory && frame->Metrics.PriorVertexBytes,"Missing skin history");
        auto grid=SkinGrid(current,cfg,frame->Image->Jitter);
        auto hits=api.InspectRays(grid);
        Wait(api,hits);
        SkinHits(grid,hits,path==&view ? first : second,frame->Image.get());
    }
    cfg.View[3].x+=.02f;
    left.GetComponent<TransformComponent>().Translation.x+=.09f;
    auto moving=FrameFX(api,view,sample(.16),cfg,true);
    Check(!moving->Image->ResetHistory && moving->Metrics.PriorVertexBytes,"Camera plus local plus rigid motion");
    ++scene->AnimationTransport(left).Discontinuity;
    auto cut=FrameFX(api,view,sample(.4),cfg,true);
    Check(cut->Image->ResetHistory && !cut->Metrics.PriorVertexBytes,"Discontinuous pose");
    scene->DestroyEntity(right);
    Check(FrameFX(api,view,scene->SealRenderScene(),cfg,true)->Image->ResetHistory,"Deleted actor history");
}
