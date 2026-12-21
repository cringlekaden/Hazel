// Included inside PathChecks. Source order is deliberately different from
// depth order. Alpha is vertex alpha times the native linear BC-independent
// fixture step. The red channel is one on every patch.
static void StampChecks(MetalRendererAPI& api,const std::filesystem::path& folder)
{
    for (unsigned variant=0;variant<3;++variant) {
        unsigned count=variant ? 3 : 2;
        auto dir=folder/("stamps-"+std::to_string(variant));
        ShaderEval::Fixture fixture(dir,"examples/RenderingReference/Assets/Native/Direct_v1");
        auto& scene=*fixture.SceneData;
        auto rear=scene.GetEntityByUUID(102);
        auto front=scene.GetEntityByUUID(101);
        auto path=front.GetComponent<MeshRendererComponent>().Mesh;
        auto definition=ReadMesh(dir/path);
        auto manifest=ReadImport(dir/definition.Import);
        auto& mesh=manifest.Meshes.at(0);
        auto geometry=ReadMeshAsset(dir,path).Geometry;
        auto triangle=geometry.Vertices;
        geometry.Indices.clear();
        geometry.Vertices.clear();
        definition.StampGroups.resize(1);
        glm::dvec3 expected(0);
        double miss=1;
        double probabilities[3]{};
        for (unsigned i=0;i<=count;++i) {
            bool mirror=i==count;
            unsigned k=mirror ? 3 : variant==2 ? count-1-i : i;
            float u[]={8.f,9.5f,14.5f,15.5f};
            float alpha[]={.5f,.4f,.6f,1};
            if (!mirror) {
                definition.StampGroups.front().push_back(i);
                double a=k==0 ? .25 : k==1 ? .4 : .6;
                for (unsigned j=0;j<i;++j) probabilities[j]*=1-a;
                probabilities[i]=a;
                miss*=1-a;
                expected=(1-a)*expected+a*glm::dvec3(1,k==0 ? .5 : k==1 ? 1 : 0,k==2 ? 1 : 0);
            }
            for (auto vertex:triangle) {
                vertex.Position*=1.f+.1f*k;
                vertex.Position.z=-float(i)*2e-7f;
                if (mirror) vertex.Position.x+=4;
                vertex.Color.a=alpha[k];
                vertex.UV={u[k]/16,.25f};
                geometry.Indices.push_back(uint32_t(geometry.Vertices.size()));
                geometry.Vertices.push_back(vertex);
            }
        }
        geometry.Primitives.front().IndexCount=uint32_t(geometry.Indices.size());
        geometry.Primitives.front().Attributes|=MeshColor0;
        geometry.UpdateBounds();
        auto bytes=EncodeGeometry(geometry);
        mesh.GeometryHash=definition.StampGeometry=AssetHash(bytes);
        auto write=[&](auto file,const auto& value) {
            FileSystem::WriteFileAtomically(dir/file,[&](auto& out){out<<value;});
        };
        write(mesh.Geometry,bytes);
        write(definition.Import,WriteImportText(manifest));
        auto stale=definition;
        stale.StampGeometry=std::string(64,'a');
        write(path,WriteMeshText(stale));
        bool rejected=false;
        try { (void)ReadMeshAsset(dir,path); }
        catch (const std::exception&) { rejected=true; }
        Check(rejected,"Stale stamp digest");
        write(path,WriteMeshText(definition));
        fixture.Assets->Reload(path);
        Check(ReadMesh(dir/path).StampGroups==definition.StampGroups,"Stamp source identity round trip");
        MaterialDefinition mat;
        mat.Alpha=MaterialAlpha::Blend;
        mat.SpecularFactor=0;
        mat.Textures[0].Image="front.tga";
        mat.Textures[0].Mag=TextureFilter::Linear;
        mat.Textures[0].Min=TextureFilter::LinearMipmapLinear;
        auto publish=[&](const char* file,const MaterialDefinition& value) {
            write(file,WriteMaterialText(value));
            fixture.Assets->Reload(file);
        };
        publish("front.hmat",mat);
        MaterialDefinition mirror;
        mirror.Alpha=MaterialAlpha::Blend;
        mirror.Metallic=1;
        mirror.Roughness=0;
        publish("back.hmat",mirror);
        auto& back=rear.GetComponent<TransformComponent>();
        back.Translation={20,0,0};
        auto& transform=front.GetComponent<TransformComponent>();
        transform.Scale={-1.2f,.8f,2};
        auto root=CreateRef<RenderRevision>(*scene.SealRenderScene());
        root->Presentation.Background={0,0,0,1};
        root->Light=SubmittedDirectional{{0,0,1},glm::vec3(3.14159265f)};
        auto cfg=Camera({.375f,-.4f,.5f},.00001f,80);
        cfg.Depth=1;

        // An identical copy is not an additional coverage trial. The CPU
        // validator must also reject conflicts outside explicit membership.
        for (unsigned defect=0;defect<3;++defect) {
            auto bad=CreateRef<RenderRevision>(*root);
            auto& record=bad->Instances.at(0);
            auto item=CreateRef<RenderInstance>(*record);
            auto asset=CreateRef<MeshAsset>(*item->Draw.Geometry);
            auto& g=asset->Geometry;
            if (!defect) {
                for (size_t j=0;j<3;++j)
                    g.Vertices.at(j+3).Position=g.Vertices.at(j).Position;
            } else if (defect==1) std::swap(g.Indices.at(3),g.Indices.at(4));
            else asset->Definition.StampGroups.clear();
            item->Draw.Geometry=asset;
            record=item;
            bool failed=false;
            try { (void)ValidateCoverageGeometry(*bad,{}); }
            catch (const std::invalid_argument&) { failed=true; }
            Check(failed,"Duplicate, reversed or undeclared stamps admitted");
        }
        // Simulate losing only a test-owned snapshot before native upload.
        auto serial=api.Observe()->Snapshot().Submitted;
        {
            auto broken=CreateRef<RenderRevision>(*root);
            auto& image=broken->Images.at("front.tga").Value;
            auto copy=CreateRef<AcceptedImage>(image->Snapshot,image->Version);
            copy->Scope=image->Scope;
            copy->Slot=image->Slot;
            image=copy;
            Check(std::filesystem::remove(copy->Snapshot),"Missing test snapshot");
            PathView view;
            bool failed=false;
            try { view.Update(api,broken,cfg,false,1,false,true); }
            catch (const std::exception&) { failed=true; }
            Check(failed && !view.Pending && !view.Completed &&
                  api.Observe()->Snapshot().Submitted==serial,"Failed upload published");
        }
        // A yield is private to its view. A different revision with the
        // same geometry but forbidden emission must still fail on retry.
        PathView preparing;
        preparing.Update(api,root,cfg,false,1,false,true);
        Check(!preparing.Pending && !preparing.Completed,"Image miss did not yield");
        if (variant==0) {
            transform.Scale.z=500;
            auto separated=scene.SealRenderScene();
            bool refused=false;
            try { preparing.Update(api,separated,cfg,false,1,false,true); }
            catch (const std::invalid_argument&) { refused=true; }
            Check(refused && !preparing.Pending,"Separated placement reused proof");
            transform.Scale.z=2;
        } else if (variant==2) {
            // Switch projects during a miss. The next seal has the same
            // entity IDs and relative image names but different snapshots.
            ShaderEval::Fixture other(folder/"replacement","examples/RenderingReference/Assets/Native/Direct_v1");
            auto next=other.SceneData->SealRenderScene();
            preparing.Update(api,next,cfg,false,1,false,true);
            Check(!preparing.Pending && !preparing.Completed,"Project switch skipped first image");
            PathView independent;
            independent.Update(api,root,cfg,false,1,false,true);
            auto prior=independent.Pending;
            preparing.Update(api,next,cfg,false,1,false,true);
            Check(!preparing.Pending && !preparing.Completed,"Project switch skipped second image");
            preparing.Update(api,next,cfg,false,1,false,true);
            Wait(api,prior);
            Wait(api,preparing.Pending);
            Check(prior->Image && prior->Image->Revision==root && preparing.Pending->Image &&
                  preparing.Pending->Image->Revision==next && prior->Image->Mean!=preparing.Pending->Image->Mean,
                  "Interleaved views shared project state");
            preparing.Suspend();
            Check(!preparing.Pending && !preparing.Completed,"Cancelled preparation published");
            serial=api.Observe()->Snapshot().Submitted;
        }
        auto invalid=mat;
        invalid.Emissive={1,1,1};
        publish("front.hmat",invalid);
        auto changed=scene.SealRenderScene();
        bool refused=false;
        try { preparing.Update(api,changed,cfg,false,1,false,true); }
        catch (const std::invalid_argument&) { refused=true; }
        Check(refused && !preparing.Pending,"Invalid replacement reused stamp proof");
        preparing.Reset();
        publish("front.hmat",mat);

        api.Device()->SetCriticalMemoryPressureForTesting(true);
        bool pressure=false;
        try { preparing.Update(api,root,cfg,false,1,false,true); }
        catch (const MetalMemoryAdmissionError&) { pressure=true; }
        api.Device()->SetCriticalMemoryPressureForTesting(false);
        Check(pressure && !preparing.Pending && api.Observe()->Snapshot().Submitted==serial,
              "Pressure exposed incomplete stamp preparation");
        preparing.Reset();

        RayRequest request;
        request.Domain=RayDomain::Surface;
        request.Revision=root;
        std::mt19937 random(1801);
        for (unsigned i=0;i<32768;++i)
            request.Rays.push_back({{.375,-.4,.5},{0,0,-1},0,2,255,RayMode::Closest,{0,0,0},uint32_t(random())});
        auto closest=api.InspectRays(request);
        Wait(api,closest);
        for (auto& r:request.Rays) r.Mode=RayMode::Visibility;
        auto shadow=api.InspectRays(request);
        Wait(api,shadow);
        unsigned hits[3]{};
        for (size_t i=0;i<request.Rays.size();++i) {
            auto key=closest->Results[i].Key;
            Check(key.w==shadow->Results[i].Key.w,"Stamp closest and shadow disagree");
            if (!key.w) continue;
            Check(key.z<count,"Wrong stamp ordinal");
            ++hits[key.z];
            unsigned k=variant==2 ? count-1-key.z : key.z;
            double alpha=k==0 ? .25 : k==1 ? .4 : .6;
            Check(std::abs(closest->Surfaces[i].Base.a-alpha)<.002,"Stamp selected wrong UV");
        }
        for (unsigned i=0;i<count;++i) {
            std::cout<<"STAMP "<<variant<<" ordinal="<<i<<" actual="<<hits[i]/32768.<<" expected="<<probabilities[i]<<std::endl;
            Check(std::abs(hits[i]/32768.-probabilities[i])<.012,"Stamp source-over mass");
        }
        double mse[2]{};
        for (unsigned seed:{17u,113u,811u,2003u}) {
            cfg.Seed=seed;
            PathView view;
            for (unsigned sample=1;sample<=16;++sample) {
                view.Update(api,root,cfg,false,16);
                Wait(api,view.Pending);
                view.Update(api,root,cfg,true,16);
                if (sample!=1 && sample!=16) continue;
                glm::dvec3 mean(0);
                for (unsigned k=0;k<6400;++k) {
                    glm::dvec3 rgb=glm::dvec3(view.Completed->Sums()[k])/double(sample);
                    mean+=rgb/6400.;
                    mse[sample==16]+=std::pow(rgb.r-expected.r,2)/25600.;
                }
                std::cout<<"STAMP RGB "<<variant<<" "<<sample<<" "<<mean.r<<" "<<mean.g<<" "<<mean.b<<std::endl;
                Check(glm::length(mean-expected)<.035,"Conditional stamp radiance");
            }
        }
        std::cout<<"STAMP MSE "<<mse[0]<<" "<<mse[1]<<std::endl;
        Check(std::abs(mse[0]-miss*(1-miss))<.012 && std::abs(mse[1]*16-mse[0])<.015,"Stamp seed convergence");

        if (std::getenv("HAZEL_TEST_STAMP_FX")) {
            PathView fused,split;
            auto guided=cfg;
            guided.Output=guided.Extent;
            guided.SamplesPerFrame=4;
            auto a=FrameFX(api,fused,root,guided,true)->Image;
            guided.SeparateGuides=true;
            auto b=FrameFX(api,split,root,guided,true)->Image;
            const auto& planes=a->Inspection->Planes;
            for (unsigned k=0;k<7;++k)
                Check(planes[k]==b->Inspection->Planes[k],"Stamp guide split changed transport");
            glm::dvec3 mean(0);
            for (size_t pixel=0;pixel<6400;++pixel)
                for (unsigned k=0;k<3;++k) mean[k]+=planes[0].at(4*pixel+k)/6400.;
            Check(glm::length(mean-expected)<.035,"Guided stamp input radiance");
            std::cout<<"STAMP guided "<<variant<<" "<<mean.r<<" "<<mean.g<<" "<<mean.b<<std::endl;
        }

        // A white mirror sends a continuation back through the sheet.
        // At depth one only passages can see the unit sky.
        back.Scale={-1,1,-1};
        back.Translation={4,0,1};
        auto reflection=CreateRef<RenderRevision>(*scene.SealRenderScene());
        auto sky=CreateRef<PreparedEnvironment>();
        sky->Background.Side=8;
        sky->Background.Mips.emplace_back(6*64*3,1.f);
        reflection->Environment=sky;
        reflection->Presentation.Environment.Lighting=true;
        reflection->Presentation.Environment.Gain=1;
        cfg.View=glm::lookAt(glm::vec3(.375,-.4,.5),glm::vec3(.375,-.4,1),glm::vec3(0,1,0));
        PathView secondary;
        secondary.Update(api,reflection,cfg,false,1);
        Wait(api,secondary.Pending);
        double passage=0;
        for (unsigned k=0;k<6400;++k) passage+=secondary.Pending->Image->Sums()[k].r/6400.;
        std::cout<<"STAMP secondary="<<passage<<" expected="<<miss<<std::endl;
        Check(std::abs(passage-miss)<.025,"Stamp secondary passage");
    }
    std::cout<<"PASS ordered stamps"<<std::endl;
}

#include "PathLightingChecks.h"

// Private integration. Preserve the loaded camera and every accepted instance.
static void StampDay(MetalRendererAPI& api,const std::filesystem::path& folder,const char* path)
{
    auto start=Clock::now();
    auto project=Project::LoadCandidate(std::filesystem::absolute(path));
    Check(bool(project),"Missing ordered stamp project");
    auto scene=project->LoadScene(project->GetConfig().StartScene);
    scene->OnViewportResize(512,288);
    auto camera=scene->GetPrimaryCameraEntity();
    PathSettings cfg;
    cfg.Extent={512,288};
    cfg.Projection=camera.GetComponent<CameraComponent>().Camera.GetProjection();
    cfg.View=glm::inverse(scene->GetWorldTransform(camera));
    cfg.Depth=8;
    cfg.Seed=811;
    auto loaded=Clock::now();
    auto root=scene->SealRenderScene();
    if (std::getenv("HAZEL_PATH_TRACE")) {
        std::cout<<"DAY load_ms="<<std::chrono::duration<double,std::milli>(loaded-start).count()
                 <<" seal_ms="<<std::chrono::duration<double,std::milli>(Clock::now()-loaded).count()<<std::endl;
        unsigned token=0;
        for (const auto& item:root->Instances) for (const auto& m:item->Draw.Materials)
            std::cout<<"TOKEN "<<++token<<" entity="<<item->Draw.Identity<<" material="<<m->Name
                     <<" roughness="<<m->Roughness<<" metallic="<<m->Metallic<<std::endl;
        unsigned leaf=root->Light ? 1 : 0;
        for (const auto& light:root->LocalLights)
            std::cout<<"LOCAL "<<leaf++<<" entity="<<light.Identity<<" position="<<light.Position.x<<","
                     <<light.Position.y<<","<<light.Position.z<<std::endl;
    }
    Check(root->Instances.size()==86 && root->Images.size()==133,"Unexpected Day population");
    if (auto* plan=std::getenv("HAZEL_TEST_DAY_LIGHTING"))
        return LightingStudy(api,root,scene,cfg,folder,plan);
    auto sources=PathLighting::Build(*root,{},true,LightSampler::Uniform,0);
    std::vector<double> area,power;
    unsigned textured=0,sections=0;
    for (const auto& item:root->Instances) {
        const auto& draw=item->Draw;
        const auto& g=draw.GeometryForDraw();
        for (size_t i=0;i<draw.Materials.size();++i) {
            const auto& mat=*draw.Materials.at(i);
            if (!mat.EmissiveStrength || mat.Emissive==glm::vec3(0)) continue;
            ++sections;
            const auto& part=g.Primitives.at(i);
            for (size_t j=0;j<part.IndexCount;j+=3) {
                auto v=[&](size_t k){return glm::dvec3(g.Vertices.at(g.Indices.at(part.FirstIndex+j+k)).Position);};
                auto m=glm::dmat3(draw.World);
                double a=.5*glm::length(glm::cross(m*(v(1)-v(0)),m*(v(2)-v(0))));
                area.push_back(a);
                power.push_back(a*mat.EmissiveStrength*glm::dot(glm::dvec3(mat.Emissive),glm::dvec3(.2126,.7152,.0722)));
                textured+=!mat.Textures[unsigned(MaterialTexture::Emissive)].Image.empty();
            }
        }
    }
    std::cout<<"DAY sources="<<sources.Count<<" emissive_sections="<<sections<<" triangles="<<area.size()
             <<" emission_textured="<<textured<<std::endl;
    for (auto* v:{&area,&power}) {
        std::sort(v->begin(),v->end());
        double sum=0,top=0;
        for (size_t i=0;i<v->size();++i) {
            sum+=v->at(i);
            if (i>=v->size()*99/100) top+=v->at(i);
        }
        if (sum>0) std::cout<<"DAY "<<(v==&area?"area":"factor_area")<<" sum="<<sum<<" min="<<v->front()
            <<" median="<<v->at(v->size()/2)<<" max="<<v->back()<<" top1="<<top/sum<<std::endl;
    }
    PathView view;
    for (unsigned i=0;i<32;++i) {
        view.Update(api,root,cfg,false,32,true);
        auto batch=view.Pending;
        Wait(api,batch);
        view.Update(api,root,cfg,true,32);
        const auto& m=batch->Metrics;
        Check(m.Sections==86 && m.Instances==86 && m.Images==133,"Incomplete Day resources");
        if (!i) std::cout<<"DAY sections="<<m.Sections<<" images="<<m.Images<<" image_bytes="<<m.ImageBytes
            <<" geometry="<<m.GeometryBytes<<" blas="<<m.PrimitiveBytes<<" tlas="<<m.InstanceBytes
            <<" build_us="<<m.PrimitiveUS<<","<<m.InstanceUS<<std::endl;
        else Check(!m.BuiltPrimitives && !m.BuiltInstances && !m.ImageUploads,"Warm Day rebuild");
        std::cout<<"DAY sample="<<i+1<<" prepare_us="<<m.PrepareUS<<" query_us="<<m.QueryUS<<std::endl;
    }
    Save(folder/"day-32.pfm",*view.Completed);
    view.Reset();
    if (std::getenv("HAZEL_TEST_DAY_FX")) {
        cfg.Output=cfg.Extent;
        cfg.SamplesPerFrame=4;
        for (unsigned i=0;i<8;++i) FrameFX(api,view,root,cfg,true);
        SaveFX(*view.Completed,folder/"day");
    }
    std::cout<<"PASS complete Day transport"<<std::endl;
}
