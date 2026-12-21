// Private real-device regression, included in SceneGPUSmoke on macOS.
#include "Platform/macOS/Metal/MetalPathLighting.h"
#include "Platform/macOS/Metal/MetalTexture.h"
#include "Hazel/Renderer/Scene/PathTrace.h"
#include "Hazel/Renderer/Scene/StillJob.h"
#include <fstream>
#include <iomanip>
namespace Hazel
{
struct DaylightGraphChecks
{
    template<class F> static void Reject(F test,const char* why)
    {
        bool caught=false;
        try { test(); } catch (const std::exception& e) {
            caught=true;
            std::cout<<"REJECT "<<why<<" ["<<e.what()<<"]\n";
        }
        Check(caught,why);
    }
    static void Receipts(const Ref<EnvironmentResources>& set)
    {
        unsigned ranges=0;
        for (const auto& asset:{set->Background,set->Irradiance,set->Specular}) {
            auto cube=std::dynamic_pointer_cast<MetalTextureCube>(asset);
            auto v=cube->m_Version;
            auto& native=v->Image->Native;
            auto test=[&] {
                GPU::Graph g;
                GPU::Pass producer{"unused",GPU::Operation::Transfer,{}};
                GPU::Pass read{"sky",GPU::Operation::Graphics,{}};
                Check(!v->DeclareImage(g,producer,read,GPU::Stage::Fragment),"Unrequested mip generation");
                auto range=read.Uses.at(0).Region;
                Check(g.Resources.at(0).Layers==6 && range.Layers==6 &&
                    range.Count==v->Texture->mipmapLevelCount(),"Wrong cube exposure");
            };
            Check(v->CubeGeneration==set->Generation && native.HostGeneration==set->Generation,"Mixed cube generations");
            test();
            auto mask=native.HostRanges;
            native.HostRanges&=~uint64_t(8);
            Reject(test,"missing face");
            native.HostRanges=mask;
            if (v->Texture->mipmapLevelCount()>1) {
                native.HostRanges&=~(uint64_t(1)<<(6*v->Texture->mipmapLevelCount()-1));
                Reject(test,"missing final mip");
                native.HostRanges=mask;
            }
            native.HostGeneration++;
            Reject(test,"stale generation");
            native.HostGeneration=v->CubeGeneration;
            test();
            Check(!cube->Idle(),"Version still retained");
            ranges+=unsigned(v->Texture->mipmapLevelCount())*6;
        }
        Check(ranges==42,"Missing generated subresource");
        std::cout<<"PASS graph daylight ranges="<<ranges<<" sun="<<set->Generation<<std::endl;
    }
    static void Distribution(const PreparedEnvironment& sky)
    {
        auto check=[](const LightingImage& input) {
            double integral=-1, mass=0, realized=0;
            auto cells=PathLighting::Distribution(input,&integral);
            for (auto& c:cells) {
                Check(c.Alias<cells.size() && c.Threshold>=0 && c.Threshold<=1,"Invalid path alias");
                mass+=c.Value.w;
                realized+=glm::uintBitsToFloat(c.Reserved.x);
            }
            std::cout<<"PDF n="<<cells.size()<<" integral="<<integral<<" mass="<<mass<<" actual="<<realized<<'\n';
            Check(std::abs(mass-1)<1e-6 && std::abs(realized-1)<1e-6,"Path normalization");
            return integral;
        };
        auto image=sky.Background;
        Check(check(image)>0,"Empty generated sky distribution");
        auto& data=image.Mips.at(0);
        std::fill(data.begin(),data.end(),0);
        Check(check(image)==0,"All-dark sampler");
        std::fill(data.begin(),data.end(),.5f);
        Check(std::abs(check(image)-2*3.141592653589793)<1e-6,"Constant-sky solid angle");
        data.resize(data.size()*5/6);
        Reject([&]{check(image);},"incomplete distribution");
    }
    // Drive the same native sampler with attribution masks only. Every mask
    // sees identical dimensions, proposals, MIS weights and random streams.
    static void Reference(const std::filesystem::path& root,const std::filesystem::path& out,
                          const Ref<Scene>& scene,const Ref<ProjectAssets>& assets)
    {
        auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
        auto expose=[&](const Ref<Scene>& source, const char* name,unsigned depth,unsigned count,bool dark) {
            const auto accepted=source->SealRenderScene();
            PathSettings cfg;
            cfg.Extent={320,180};
            auto camera=StillCamera::Capture(*source,cfg.Extent,1);
            cfg.View=camera.View;
            cfg.Projection=camera.Projection;
            cfg.CameraID=camera.Identity;
            cfg.Sampler=ProductionLightSampler;
            cfg.Seed=811;
            cfg.Depth=depth;
            Check(accepted->Environment && accepted->Environment->GeneratedSky,"Reference lost the daylight generation");
            std::vector<glm::vec3> difference;
            double maximum=0,peak=0,sum=0,isolated=0;
            for (auto mask:{PathSettings::All,PathSettings::Sun,PathSettings::Sky})
            {
                cfg.Contributions=mask;
                PathView path;
                for (unsigned i=0;i<count;++i)
                {
                    path.Update(api,accepted,cfg,false,count);
                    PathChecks::Wait(api,path.Pending);
                    path.Update(api,accepted,cfg,true,count);
                    Check(path.Completed && path.Completed->Samples==i+1 &&
                          path.Completed->Revision==accepted,"Reference changed inputs or restarted");
                }
                auto part=mask==PathSettings::All ? "all" : mask==PathSettings::Sun ? "sun" : "sky";
                PathChecks::Save(out/(std::string(name)+"-"+part+".pfm"),*path.Completed);
                size_t total=cfg.Extent.x*cfg.Extent.y;
                if (difference.empty()) difference.resize(total,glm::vec3(0));
                for (size_t i=0;i<total;++i)
                {
                    glm::vec3 pixel=glm::vec3(path.Completed->Sums()[i])/float(count);
                    for (int c=0;c<3;++c)
                    {
                        const double v=pixel[c];
                        Check(std::isfinite(v) && v>=0,"Invalid Reference radiance");
                        if (mask==PathSettings::All) sum+=v;
                        if (mask==PathSettings::Sun) isolated+=v;
                        peak=std::max(peak,v);
                    }
                    difference[i]+=mask==PathSettings::All ? pixel : -pixel;
                }
            }
            for (auto d:difference)
                for (int i=0;i<3;++i) maximum=std::max(maximum,std::abs(double(d[i])));
            std::cout<<"ATTRIBUTION "<<name<<" spp="<<count<<" depth="<<depth<<" sum="<<sum
                     <<" direct="<<isolated<<" max="<<peak<<" residual="<<maximum
                     <<" generation="<<accepted->Environment->Generation<<std::endl;
            Check(maximum<1e-4*std::max(peak,1.),"Inconsistent Reference split");
            Check(accepted->Light ? isolated>0 : isolated==0,"Unexpected solar path");
            Check(dark ? peak==0 : peak>0,"Dark Reference transport");
        };
        expose(scene,"court",1,256,false);
        auto& d=scene->Presentation().Daylight;
        const auto prior=d;
        d.Elevation=-3;
        expose(scene,"afterglow",2,16,false);
        d.Elevation=-21;
        expose(scene,"dark",2,8,true);
        d=prior;
        auto hall=CreateRef<Scene>();
        hall->SetAssets(assets);
        SceneSerializer reader(hall,root,false,assets);
        if (!reader.Deserialize((root/"Scenes/Meridian.hazel").generic_u8string()))
            throw std::runtime_error("Meridian: "+reader.Report().Error);
        expose(hall,"arcade",2,256,false);

        // A new request every poll used to starve async sky preparation.
        // Require progress without ever averaging across two moving inputs.
        PathView preview;
        PathSettings cfg;
        cfg.Extent={128,72};
        auto camera=StillCamera::Capture(*hall,cfg.Extent,1);
        cfg.View=camera.View;
        cfg.Projection=camera.Projection;
        cfg.CameraID=camera.Identity;
        cfg.Sampler=ProductionLightSampler;
        auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(20);
        uint64_t last=0;
        unsigned changes=0;
        for (unsigned i=0;changes<3;++i) {
            Check(std::chrono::steady_clock::now()<limit,"Moving Reference starved");
            hall->SetSolarTime(7.+double(i%600)*.005);
            auto next=hall->SealRenderScene();
            preview.Advance(next,cfg,false,4);
            if (preview.Selected) {
                Check(preview.Selected->Samples==1,"Accumulated different daylight inputs");
                auto generation=preview.Selected->Revision->Environment->Generation;
                if (generation!=last) { ++changes; last=generation; }
            }
        }
        ++cfg.CameraID;
        auto held=hall->SealRenderScene();
        preview.Advance(held,cfg,false,4);
        Check(!preview.Selected || preview.Selected->Settings.CameraID==cfg.CameraID,"Prior camera survived a cut");
        Ref<const PathImage> third;
        while (!preview.Completed || preview.Completed->Samples<4) {
            Check(std::chrono::steady_clock::now()<limit,"Stopped clock failed to converge");
            preview.Advance(held,cfg,false,4);
            if (preview.Completed && preview.Completed->Samples==3) third=preview.Completed;
        }
        Check(third && preview.Completed->Revision==held,"Reference converged on the wrong environment");
        {
            auto display=SceneTarget();
            preview.Composite(display,0);
            display->Unbind();
            auto& draw=C1Packet(display)->World->Draws.at(0);
            draw.Textures[1]=std::static_pointer_cast<MetalTexture2D>(third->Mean)->Snapshot();
            const auto serial=api.Observe()->Snapshot().Submitted;
            std::string reason;
            try { display->Submit(); } catch (const std::invalid_argument& e) { reason=e.what(); }
            Check(reason=="Path display quad" && api.Observe()->Snapshot().Submitted==serial,
                  "Published an earlier same-size path sample");
            preview.Composite(display,0);
            Finish(display,*hall);
            Check(!preview.Displayed(),"Offscreen retirement counted as visible presentation");
            std::cout<<"PASS path display stale same-size mean rejection and retry"<<std::endl;
        }
        third.reset();
        const auto yaw=hall->Presentation().Daylight.North;
        hall->Presentation().Daylight.North=yaw+30;
        auto rotated=hall->SealRenderScene();
        Check(rotated->Environment==held->Environment && !SameTransport(*held,*rotated),
              "Yaw-only change lost its transport revision");
        preview.Advance(rotated,cfg,false,4);
        Check(!preview.Completed || preview.Completed->Samples==1,"Yaw reused old accumulation");
        preview.Suspend();
        std::cout<<"PASS moving Reference, camera cut, four settled samples and yaw invalidation"<<std::endl;
    }
    static void Histories(const std::filesystem::path& root)
    {
        auto assets=CreateRef<ProjectAssets>(root);
        auto scene=CreateRef<Scene>();
        scene->SetAssets(assets);
        SceneSerializer reader(scene,root,false,assets);
        Check(reader.Deserialize((root/"Scenes/Meridian.hazel").generic_u8string()),"Missing history fixture");
        auto& settings=scene->Presentation();
        settings.TemporalAA=true;
        settings.OpaqueSamples=1;
        settings.Exposure={ExposureMode::Automatic,.25f};
        settings.Shadows.Enabled=false;
        SceneCameraView camera;
        camera.Identity=1;
        camera.Position={-.8f,1.51f,6.89f};
        camera.NearClip=.115f;
        camera.FarClip=6000;
        camera.Projection=glm::perspective(glm::radians(52.f),1.f,camera.NearClip,camera.FarClip);
        auto target=SceneTarget();
        SceneRenderView view;
        auto record=[&](double hour,bool cancel=false) {
            scene->SetSolarTime(hour);
            auto revision=scene->SealRenderScene();
            camera.View=glm::lookAt(camera.Position,camera.Position-camera.ToCamera,glm::vec3(0,1,0));
            camera.ViewProjection=camera.Projection*camera.View;
            auto frame=SceneRenderer::ProjectView(revision,camera,{256,256});
            frame.FrameSeconds=1.f/60;
            RenderCommand::StateScope state;
            Begin(target);
            try {
                SceneRenderer::Render(frame,view,target,[]{},[]{});
                if (cancel) target->Cancel();
                else {
                    auto image=Finish(target,*scene);
                    for (auto color:image->Color)
                        for (int i=0;i<3;++i) Check(std::isfinite(color[i]),"Bad history pixel");
                }
            } catch (...) {
                target->Cancel();
                throw;
            }
            Check(view.Temporal.Submitted && view.Exposure.Submitted &&
                  view.Temporal.Submitted->load()!=cancel && view.Exposure.Submitted->load()!=cancel,
                  "Temporal or meter receipt crossed a cancellation");
            return revision->Environment;
        };
        auto start=record(6.42);
        Check(start && view.Temporal.ResetHistory && view.Temporal.Phase==1,"Initial solar history");
        auto histogram=view.Exposure.Histogram;
        const auto slot=view.Exposure.Latest;
        Ref<const PreparedEnvironment> next;
        for (int i=1;i<=9;++i) {
            next=record(6.42+.001*i);
            Check(next && next!=start && !view.Temporal.ResetHistory && view.Temporal.Phase==unsigned(i+1) &&
                  view.Exposure.Histogram==histogram && view.Exposure.Latest==(slot^unsigned(i&1)),
                  "Ordinary clock motion reset the view or its meter");
        }
        camera.ToCamera=glm::normalize(glm::vec3(-.01f,.02f,1));
        Check(record(6.429)==next && !view.Temporal.ResetHistory,"Camera yaw rebaked lighting or lost history");
        settings.Exposure.CompensationStops=-.25f;
        Check(record(6.429)==next && !view.Temporal.ResetHistory,"Exposure rebaked lighting or reset TAA");
        ++camera.Identity;
        Check(record(6.429)==next && view.Temporal.ResetHistory && view.Temporal.Phase==1,"Camera cut was missed");
        record(6.43,true);
        record(6.431);
        Check(view.Temporal.ResetHistory && view.Temporal.Phase==1,"Applied discarded sun history");
        settings.Daylight.Linked=false;
        settings.Environment.Asset="Native/Environment_v1/Neutral.henv";
        auto hdr=record(6.432);
        Check(hdr && !hdr->GeneratedSky && view.Temporal.ResetHistory && !view.DaylightResources,"Stale linked view after HDRI switch");
        settings.Daylight.Linked=true;
        auto linked=record(6.433);
        Check(linked && linked->GeneratedSky && view.Temporal.ResetHistory &&
              view.DaylightResources && view.DaylightResources->Generation==linked->Generation,"Stale HDRI history after relink");
        // Coalesce a burst of edits before each view. Change haze across
        // the supported range, reverse through the horizon and then settle.
        double worst=0;
        for (int i=0;i<18;++i) {
            const double hour=18.+.025*(i<9 ? i-4 : 13-i);
            for (int edit=0;edit<8;++edit) {
                scene->SetDaylightHaze(.25f+2.75f*((i+edit)%9)/8.f);
                scene->SetSolarTime(hour+.001*edit);
            }
            const auto serial=view.DaylightRevision->Serial;
            auto current=record(hour);
            Check(current!=linked && view.DaylightRevision->Serial==serial+1 &&
                  view.DaylightRevision->SolarTime==hour &&
                  view.DaylightRevision->SolarHaze==scene->DaylightHaze() &&
                  view.DaylightResources->Generation==current->Generation,"Haze scrub retained a stale view");
            worst=std::max(worst,double(current->Seconds));
            linked=current;
        }
        for (int i=0;i<6;++i)
            Check(record(17.9)==linked,"Static sky did not settle after scrubbing");
        std::cout<<"PASS 18 haze bursts and static settle, peak producer ms="<<1000*worst<<std::endl;
        view.Reset();
        Check(!view.Temporal.Submitted && !view.Exposure.Histogram && !view.DaylightRevision,"Reset leaked view state");
        std::cout<<"PASS daylight continuity, TAA, meter, yaw, cut, cancellation and HDRI round trip"<<std::endl;
    }
    static int Run(const std::filesystem::path& root,const std::filesystem::path& out)
    {
        std::cout<<std::setprecision(10);
        auto assets=CreateRef<ProjectAssets>(root);
        auto scene=CreateRef<Scene>();
        scene->SetAssets(assets);
        SceneSerializer reader(scene,root,false,assets);
        if (!reader.Deserialize((root/"Scenes/Court.hazel").generic_u8string()))
            throw std::runtime_error("Court: "+reader.Report().Error);
        auto& display=scene->Presentation();
        auto& light=display.Daylight;
        Check(light.Linked && light.Manual && light.Sun==2 && scene->DaylightProblem().empty(),"No linked court");
        if (std::getenv("HAZEL_TEST_DAYLIGHT_PATHS"))
        {
            std::filesystem::create_directories(out);
            Reference(root,out,scene,assets);
        }
        SceneCameraView camera;
        camera.Position={1.4f,9,.3f};
        camera.ToCamera={0,1,0};
        camera.Orthographic=true;
        camera.View=glm::lookAt(camera.Position,glm::vec3(1.4f,0,.3f),glm::vec3(0,0,-1));
        camera.Projection=glm::ortho(-5.f,5.f,-5.f,5.f,.05f,100.f);
        camera.ViewProjection=camera.Projection*camera.View;
        camera.NearClip=.05f;
        camera.FarClip=100;
        camera.Identity=3;
        const auto overhead=camera;
        SceneRenderView view;
        auto target=SceneTarget();
        auto render=[&](const Ref<const RenderRevision>& revision,bool linear) {
            revision->Presentation.Validate();
            auto submission=SceneRenderer::ProjectView(revision,camera,{256,256},linear);
            RenderCommand::StateScope state;
            Begin(target);
            try {
                SceneRenderer::Render(submission,view,target,[] {},[] {});
                return Finish(target,*scene);
            } catch (...) {
                target->Cancel();
                throw;
            }
        };
        auto draw=[&](Scene::DaylightView mode,const char* name) {
            scene->InspectDaylight=mode;
            auto revision=scene->SealRenderScene();
            auto image=render(revision,true);
            std::ofstream file(out/(std::string(name)+".pfm"),std::ios::binary);
            file<<"PF\n256 256\n-1.0\n";
            for (const auto& color:image->Color) {
                for (int k=0;k<3;++k) Check(std::isfinite(color[k]),"Nonfinite radiance");
                file.write(reinterpret_cast<const char*>(&color.x),12);
            }
            file.close();
            Check(bool(file),"PFM write");
            auto sample=image->Color.at(58*256+48);
            std::cout<<"LINEAR "<<name<<" patch="<<sample.x<<','<<sample.y<<','<<sample.z<<std::endl;
            return image;
        };
        using View=Scene::DaylightView;
        std::filesystem::create_directories(out);
        auto direct=draw(View::Direct,"direct");
        auto sky=draw(View::Sky,"sky");
        auto both=draw(View::Combined,"combined");
        auto accepted=view.DaylightRevision;
        Check(accepted && accepted->Light && accepted->Environment,"Incomplete display revision");
        {
            auto projected=SceneRenderer::ProjectView(accepted,camera,{256,256},true);
            auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
            const auto serial=api.Observe()->Snapshot().Submitted;
            auto reject=[&](const char* why) {
                Begin(target);
                Reject([&]{SceneRenderer::Render(projected,view,target,[]{},[]{});},why);
                target->Cancel();
                Check(view.DaylightRevision==accepted && api.Observe()->Snapshot().Submitted==serial,
                      "Invalid lighting changed the published view");
            };
            projected.Light->Incident.x+=1;
            reject("wrong sun for sky");
            projected.Light=accepted->Light;
            projected.Environment.reset();
            reject("missing sealed sky");
            projected.Environment=accepted->Environment;
            projected.RectLights.emplace_back();
            reject("foreign rectangle");
        }
        auto sun=*accepted->Light;
        auto expected=sun.Incident*(sun.ToLight.y*.18f/3.14159265f);
        std::cout<<"SUN to="<<sun.ToLight.x<<','<<sun.ToLight.y<<','<<sun.ToLight.z<<" expected="
            <<expected.x<<','<<expected.y<<','<<expected.z<<std::endl;
        double delta=0,add=0;
        for (size_t i=0;i<both->Color.size();++i)
            for (int k=0;k<3;++k) {
                if (i==58*256+48) delta=std::max(delta,std::abs(double(direct->Color.at(i)[k])-expected[k]));
                add=std::max(add,std::abs(double(direct->Color[i][k])+sky->Color[i][k]-both->Color[i][k]));
            }
        std::cout<<"ENERGY diffuse_max="<<delta<<" add_max="<<add<<std::endl;
        // Select the dark component touching the post. A second, disjoint
        // shadow belongs to a roughness sphere further along this bearing.
        glm::vec2 dir=glm::normalize(glm::vec2(-sun.ToLight.x,sun.ToLight.z));
        const auto seed=glm::ivec2(glm::round(glm::vec2(127.5f)+dir*4.f));
        std::vector<glm::ivec2> queue{seed}, region;
        std::vector<bool> visited(256*256,false);
        glm::vec2 axis(0);
        while (!queue.empty()) {
            auto p=queue.back();
            queue.pop_back();
            if (p.x<0 || p.x>=256 || p.y<0 || p.y>=256) continue;
            auto i=p.y*256+p.x;
            if (visited[i] || direct->Color.at(i).r>=expected.r*.5f) continue;
            visited[i]=true;
            axis+=glm::vec2(p)-127.5f;
            region.push_back(p);
            for (int y=-1;y<=1;++y) for (int x=-1;x<=1;++x)
                if (x||y) queue.push_back(p+glm::ivec2(x,y));
        }
        Check(!region.empty(),"Missing post shadow");
        axis=glm::normalize(axis);
        float end=0;
        for (auto pixel:region)
            end=std::max(end,glm::dot(glm::vec2(pixel)-127.5f,axis)*(10.f/256));
        const auto area=region.size();
        const float measured=end-.054f; // subtract the physical post radius
        const float length=2/glm::tan(glm::radians(light.Elevation));
        const float angle=glm::degrees(glm::acos(glm::clamp(glm::dot(glm::normalize(axis),dir),-1.f,1.f)));
        std::cout<<"POST h=2 predicted="<<length<<" measured_end="<<measured<<" angle_error="<<angle<<" pixels="<<area<<std::endl;
        Check(delta<.003 && add<.003,"Court energy mismatch");
        Check(std::abs(measured-length)<.13 && angle<2 && area>45,"Court post alignment");
        Distribution(*accepted->Environment);
        {
            const auto& source=accepted->Environment;
            const auto cells=PathLighting::Distribution(source->Background);
            const size_t bytes=cells.size()*sizeof(PathLighting::SkyCell);
            PathLighting::SkyReceipt proof;
            proof.Source=source;
            proof.Generation=source->Generation;
            proof.CompletedCells=cells.size()-1;
            Check(!proof.Ready(source,bytes),"Distribution admitted a short worker copy");
            ++proof.CompletedCells;
            Check(proof.Ready(source,bytes) && !proof.Ready(source,bytes-1),"Distribution extent mismatch");
            auto substitute=CreateRef<PreparedEnvironment>(*source);
            Check(!proof.Ready(substitute,bytes),"Worker completion followed a superseding request");
            ++proof.Generation;
            Check(!proof.Ready(source,bytes),"Stale distribution reached sampling");
            proof.Generation=source->Generation;
            proof.Integral=std::numeric_limits<double>::quiet_NaN();
            Check(!proof.Ready(source,bytes),"Distribution admitted a nonfinite integral");
            proof.Integral=0;
            Check(proof.Ready(source,bytes),"Dark distribution rejected");
            std::cout<<"PASS distribution length, capacity, source, supersession, generation and dark fallback"<<std::endl;
        }
        auto slot=view.DaylightResources;
        Receipts(slot);
        auto bad=CreateRef<PreparedEnvironment>(*accepted->Environment);
        Reject([&]{assets->RealizeEnvironment(bad);},"reused ID with unrelated input");
        bad->Generation=0;
        Reject([&]{assets->RealizeEnvironment(bad);},"unversioned input");
        bad->Generation=UINT64_MAX;
        bad->Specular.Mips.pop_back();
        Reject([&]{assets->RealizeEnvironment(bad);},"incomplete chain");
        light.Elevation=-4;
        auto below=scene->SealRenderScene();
        Check(!below->Light && !SamePathScene(*accepted,*below),"Dark sky retained direct sun or history");
        draw(View::Combined,"dusk");
        light.Elevation=-22;
        auto night=draw(View::Combined,"night");
        float peak=0;
        for (auto c:night->Color) peak=std::max({peak,c.x,c.y,c.z});
        std::cout<<"NIGHT max="<<peak<<std::endl;
        Check(peak<1e-6,"Night leak");
        light.Elevation=35;
        render(accepted,false);
        Check(view.DaylightRevision==accepted,"Restored view did not publish");
        // Hold readers on every backing. No waiting on the GPU or EvictAll.
        std::vector<Ref<EnvironmentResources>> pinned={slot};
        for (int i=0;i<7;++i) {
            light.Elevation=43.f+i;
            auto next=scene->SealRenderScene();
            auto resource=assets->RealizeEnvironment(next->Environment);
            Check(resource->Generation==next->Environment->Generation,"Stale generation admitted");
            pinned.push_back(std::move(resource));
        }
        for (int i=0;i<55;++i) light.Elevation=8+i;
        auto latest=scene->SealRenderScene();
        Reject([&]{assets->RealizeEnvironment(latest->Environment);},"capacity exhausted");
        render(latest,false);
        Check(view.DaylightRevision==accepted && view.DaylightResources==slot,"Partial upload reached the view");
        auto other=Scene::CopyForAuthoring(scene);
        auto changed=other->SealRenderScene();
        Reject([&]{render(changed,false);},"cross-scene hold");
        pinned.pop_back();
        render(latest,false);
        Check(view.DaylightRevision==latest && view.DaylightResources->Generation==latest->Environment->Generation,
              "Retry did not converge");
        pinned.clear();
        view.Reset();
        Check(!view.DaylightRevision && !view.DaylightResources,"View reset retained state");
        // Six asynchronous faces use a frozen, disk-free copy while live time changes.
        light.Elevation=25;
        ReflectionProbeCapture capture(scene,{0,5,2},128);
        auto probeSky=scene->SealRenderScene()->Environment;
        const auto originalAxis=scene->PublishedDaylight().Sun.ToSun;
        light.Elevation=-23;
        auto replacement=scene->SealRenderScene();
        while (!capture.Advance()) std::this_thread::yield();
        const auto& probe=capture.Image();
        probe.Validate();
        const auto top=SampleBackgroundCube(probe,{0,1,0});
        const auto incident=SampleBackgroundCube(probeSky->Background,{0,1,0});
        std::cout<<"PROBE pinned="<<top.r<<" original="<<incident.r<<" current="<<replacement->Environment->Generation<<std::endl;
        Check(glm::length(top-incident)<.002 && top.b>.01,"Probe changed illumination between faces");
        // This record belongs to the immutable capture, not the current sun.
        auto stamp=capture.Daylight();
        const auto& live=scene->PublishedDaylight();
        Check(stamp && stamp->Matches(probeSky->Producer,originalAxis,light.Haze) &&
              !stamp->Matches(probeSky->Producer,originalAxis,light.Haze+.1f) &&
              !stamp->Matches(probeSky->Producer,live.Sun.ToSun,live.Haze) &&
              !stamp->Matches("changed",originalAxis,light.Haze),"Invalid static sun comparison");
        EnvironmentDefinition descriptor;
        descriptor.SceneCapture=true;
        descriptor.Image="Capture.hlight";
        descriptor.Daylight=stamp;
        descriptor.Profile={16,128,32,1024};
        auto text=WriteEnvironmentText(descriptor);
        Check(ReadEnvironmentText(text)==descriptor,"Captured daylight round-trip");
        auto legacy=descriptor;
        legacy.Daylight.reset();
        Check(WriteEnvironmentText(legacy).find("Daylight")==std::string::npos &&
              EnvironmentIntent(legacy)!=EnvironmentIntent(descriptor),"Legacy or intent identity");
        auto badStamp=descriptor;
        badStamp.Daylight->ToSun={0,0,0};
        Reject([&]{badStamp.Validate();},"zero captured direction");
        badStamp=descriptor;
        badStamp.SceneCapture=false;
        badStamp.Image="Unused.hdr";
        Reject([&]{badStamp.Validate();},"stamped HDRI");
        FileSystem::WriteNewFile(out/"Probe.henv",text);
        FileSystem::WriteNewFile(out/"Capture.hlight",EncodeLightingImage(probe));
        if (std::getenv("HAZEL_TEST_DAYLIGHT_REBAKE")) {
            // A real second capture in a separate asset directory. The tool
            // and reload phases run in their own guarded processes.
            auto second=out/"Rebake";
            std::filesystem::create_directories(second);
            light.Elevation=54;
            ReflectionProbeCapture changedProbe(scene,{0,5,2},128);
            while (!changedProbe.Advance()) std::this_thread::yield();
            descriptor.Daylight=changedProbe.Daylight();
            Check(descriptor.Daylight && !(*descriptor.Daylight==*stamp),"Capture stamp failed to change");
            FileSystem::WriteNewFile(second/"Probe.henv",WriteEnvironmentText(descriptor));
            FileSystem::WriteNewFile(second/"Capture.hlight",EncodeLightingImage(changedProbe.Image()));
            light.Elevation=-23;
        }
        view.Reset();
        display.Shadows.Enabled=false;
        auto pivot=scene->CreateEntity("Sun gimbal");
        pivot.GetComponent<TransformComponent>().Rotation={.91f,-1.11f,.1f};
        scene->Reparent(scene->GetEntityByUUID(2),pivot,TransformPolicy::KeepLocal);
        camera.Orthographic=false;
        camera.Position={0,12,0};
        camera.NearClip=.25f;
        camera.FarClip=100;
        camera.Projection=glm::perspective(glm::radians(16.f),1.f,camera.NearClip,camera.FarClip);
        for (glm::vec3 angles: {glm::vec3(124,35,0),glm::vec3(-87.1f,17.61f,71.24f),
                                glm::vec3(22.19f,3.53f,-49.16f)}) {
            light.Azimuth=angles.x;
            light.Elevation=angles.y;
            light.North=angles.z;
            auto revision=scene->SealRenderScene();
            auto axis=revision->Light->ToLight;
            camera.ToCamera=-glm::normalize(axis+glm::vec3(-.04f,.027f,.031f));
            camera.View=glm::lookAt(camera.Position,camera.Position-camera.ToCamera,glm::vec3(0,1,0));
            camera.ViewProjection=camera.Projection*camera.View;
            auto lit=render(revision,true);
            auto diskFree=render(scene->SealRenderScene(nullptr,true),true);
            glm::vec4 pos=camera.ViewProjection*glm::vec4(axis,0);
            glm::dvec2 expected=(glm::dvec2(pos)/double(pos.w)+1.)*128.;
            double weight=0,background=0;
            glm::dvec2 moment(0);
            for (int y=0;y<256;++y) for (int x=0;x<256;++x) {
                auto index=y*256+x;
                auto q=double(lit->Color[index].r-diskFree->Color[index].r);
                background=std::max(background,double(diskFree->Color[index].r));
                weight+=q;
                moment+=q*glm::dvec2(x+.5,y+.5);
            }
            double error=glm::length(moment/weight-expected);
            auto d=glm::dvec2(pos)/double(pos.w)*std::tan(glm::radians(8.));
            double f=128/std::tan(glm::radians(8.));
            double power=weight/(f*f*std::pow(1+glm::dot(d,d),1.5));
            std::cout<<"DISK elevation="<<angles.y<<" expected="<<expected.x<<','<<expected.y
                     <<" measured="<<moment.x/weight<<','<<moment.y/weight<<" error_px="<<error
                     <<" red_integral="<<power<<" direct="<<revision->Light->Incident.r
                     <<" probe_max="<<background<<std::endl;
            Check(weight>0 && error<.35 && background<20,"Solar disk, sign or disk-free sky");
            Check(std::abs(power/revision->Light->Incident.r-1)<.06,"Solar disk energy");
        }
        // Look straight down onto the Lambertian floor along an exaggerated
        // segment. The local atmospheric observer is always 2 m above datum.
        light.Azimuth=124; light.North=0; light.Elevation=35;
        camera.ToCamera={0,1,0};
        camera.FarClip=5000;
        for (float metres : {12.f, 740.f, 3280.f}) {
            camera.Position={-2,metres,3};
            camera.View=glm::lookAt(camera.Position,camera.Position-camera.ToCamera,glm::vec3(0,0,-1));
            camera.Projection=glm::perspective(2*std::atan(4.f/metres),1.f,camera.NearClip,camera.FarClip);
            camera.ViewProjection=camera.Projection*camera.View;
            light.Aerial=false;
            auto clear=scene->SealRenderScene();
            auto clearImage=render(clear,true);
            light.Aerial=true;
            auto air=scene->SealRenderScene();
            auto airImage=render(air,true);
            Check(air->Environment==clear->Environment && !SamePathScene(*air,*clear),"Air toggle reused path history or rebuilt IBL");
            auto before=glm::dvec3(clearImage->Color.at(128*256+128));
            auto after=glm::dvec3(airImage->Color.at(128*256+128));
            const glm::dvec3 beta(.005802,.013558,.0331),sun(air->Light->Incident),mean(air->AirMean);
            double mu=-air->Light->ToLight.y;
            double pr=3*(1+mu*mu)/(16*glm::pi<double>());
            double pm=.36/(4*glm::pi<double>()*std::pow(1.64-1.6*mu,1.5));
            glm::dvec3 estimate(0),tr(1);
            const double step=.001*metres/4096;
            for (int i=0;i<4096;++i) {
                double h=std::max(0.,.002-step*(i+.5));
                auto molecular=beta*std::exp(-h/8.);
                double extinction=.00444*air->SolarHaze*std::exp(-h/1.2);
                auto source=molecular*(pr*sun+mean)+(.9*extinction)*(pm*sun+mean);
                auto mid=glm::exp(-.5*step*(molecular+extinction));
                estimate+=step*tr*mid*source;
                tr*=mid*mid;
            }
            estimate+=before*tr;
            double residual=glm::length(after-estimate);
            std::cout<<"AERIAL metres="<<metres<<" before="<<before.r<<" observed="<<after.r
                <<" expected="<<estimate.r<<" error="<<residual<<std::endl;
            Check(residual<.0005 && glm::length(after-before)>1.e-6,"Air segment residual or missing effect");
        }
        // Gate the real queue at three independent sky generations. Each
        // view dies before the queue opens. No simulated Metal handles.
        {
            auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
            auto device=api.Device();
            auto registry=device->Registry().Device();
            auto owner=CreateRef<ProjectAssets>(root);
            auto track=Scene::CopyForAuthoring(scene);
            track->SetAssets(owner);
            auto& config=track->Presentation();
            config.Shadows.Enabled=false;
            config.Daylight.Aerial=false;
            config.Daylight.North=0;
            config.Daylight.Azimuth=124;
            auto seal=[&](float elevation) {
                config.Daylight.Elevation=elevation;
                return track->SealRenderScene();
            };
            auto first=seal(7);
            std::weak_ptr<EnvironmentResources> warm;
            {
                auto good=owner->RealizeEnvironment(first->Environment);
                warm=good;
                auto second=seal(12);
                const auto bytes=registry->ImageBytes.load();
                device->SetCriticalMemoryPressureForTesting(true);
                try {
                    Reject([&]{owner->RealizeEnvironment(second->Environment);},"critical pressure");
                } catch (...) { device->SetCriticalMemoryPressureForTesting(false); throw; }
                device->SetCriticalMemoryPressureForTesting(false);
                Check(owner->RealizeEnvironment(first->Environment)==good && registry->ImageBytes.load()==bytes,
                    "Failed allocation displaced accepted daylight or leaked a backing");
            }
            // The invalid suffix fails after two successful subresource groups.
            auto broken=CreateRef<PreparedEnvironment>(*first->Environment);
            broken->Generation=UINT64_MAX-1;
            broken->Specular.Mips.back().pop_back();
            Reject([&]{owner->RealizeEnvironment(broken);},"short final mip on reused backing");
            Check(warm.lock() && !warm.lock()->Generation && warm.lock()->Source.expired(),"Partially overwritten version is visible");
            auto restored=owner->RealizeEnvironment(first->Environment);
            Check(restored==warm.lock() && owner->RealizeEnvironment(first->Environment)==restored,
                  "Retry abandoned reusable allocation");
            Receipts(restored);
            restored.reset();
            std::array<Ref<const FramebufferReadback>,3> images;
            std::array<std::weak_ptr<EnvironmentResources>,3> pending;
            std::array<uint64_t,3> generations{};
            auto submit=[&](unsigned side,float elevation,bool cancel) {
                auto rev=seal(elevation);
                SceneRenderView local;
                auto packet=SceneRenderer::ProjectView(rev,overhead,{side,side},true);
                target->Resize(side,side);
                Begin(target);
                SceneRenderer::Render(packet,local,target,[]{},[]{});
                target->Unbind();
                auto set=local.DaylightResources;
                Check(set && set->Generation==rev->Environment->Generation,"Submitted old generation");
                auto pixels=cancel ? Ref<const FramebufferReadback>{} : target->Submit();
                target->Cancel();
                local.Reset();
                return std::make_pair(pixels,std::weak_ptr<EnvironmentResources>(set));
            };
            const auto beforeCancel=api.Observe()->Snapshot().Submitted;
            submit(160,11,true);
            Check(api.Observe()->Snapshot().Submitted==beforeCancel,"Cancelled setup submitted work");
            auto resume=api.GateQueueForTesting();
            try {
                for (unsigned k=0;k<3;++k) {
                    auto pair=submit(160+k*32,9.f+23*k,false);
                    images[k]=pair.first;
                    pending[k]=pair.second;
                    Check(images[k] && !images[k]->Completed,"Expected pending daylight frame");
                    generations[k]=pending[k].lock()->Generation;
                }
                Check(api.Observe()->Snapshot().InFlight==3,"Expected three queued versions");
                submit(256,70,true);
                for (unsigned k=0;k<3;++k) {
                    auto live=pending[k].lock();
                    Check(live && live->Generation==generations[k] && !live->Idle(),"Reused unretired daylight");
                    for (unsigned j=0;j<k;++j)
                        Check(live!=pending[j].lock() && generations[k]!=generations[j],"Collapsed queued publications");
                }
                target->Resize(128,128);
                target.reset();
                first.reset();
                track.reset();
                owner.reset();
                for (auto& ref:pending) Check(!ref.expired(),"Closing a scene evicted a pending packet");
            } catch (...) { resume(); throw; }
            resume();
            target=SceneTarget();
            auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
            for (unsigned k=0;k<3;++k) {
                auto& q=images[k];
                while (!q->Completed && std::chrono::steady_clock::now()<deadline) target->Poll();
                Check(q->Completed && q->Error.empty() && q->Width==160+k*32,"Failed delayed reader");
            }
            target->Poll();
            for (auto& ref:pending) Check(ref.expired(),"Completed daylight set is still pinned");
            Check(!api.Observe()->Snapshot().InFlight,"Daylight reader did not drain");
            std::cout<<"PASS delayed three daylight sets, pressure, failed tail, retry, resize and scene teardown"<<std::endl;
        }
        Histories(root);
        std::cout<<"PASS daylight graph, FP32, alias, prior view, eight held versions, retry and pinned probe"<<std::endl;
        return 0;
    }
};
}
