#pragma once
#include "Hazel/Renderer/Resources/Texture.h"
#include "Hazel/Renderer/Scene/StillJob.h"
#include "Platform/macOS/Metal/MetalTexture.h"
#include "Hazel/Renderer/Scene/StillExport.h"
#include "Hazel/Renderer/Scene/PathTrace.h"
#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>
#include <thread>

namespace Hazel {
struct StillJobChecks {
    using Clock=std::chrono::steady_clock;
    static void Finish(StillJob& job,StillPhase expected) {
        const auto deadline=Clock::now()+std::chrono::seconds(45);
        while (job.Status().Busy() && Clock::now()<deadline) {
            job.Poll();
            std::this_thread::yield();
        }
        if (job.Status().Phase!=expected) throw std::runtime_error("Unexpected still phase. "+job.Status().Error);
    }
    static void CheckSamples(RendererAPI& api,const Ref<const RenderRevision>& root,PathSettings cfg) {
        cfg.FullExtent=cfg.Extent;
        cfg.Extent={17,11};
        cfg.TileOrigin={23,13};
        RayRequest request;
        request.Domain=RayDomain::Surface;
        request.Revision=root;
        PathSubmission first, second;
        auto input=CreateRef<PathRequest>(PathRequest{cfg,{}});
        request.Path=input;
        first.Submit(api,request);
        request.Path=CreateRef<PathRequest>(*input);
        second.Submit(api,request);
        Check(first.Batch && second.Batch,"Missing independent tile submissions");
        auto deadline=Clock::now()+std::chrono::seconds(10);
        while ((!first.Batch->Complete || !second.Batch->Complete) && Clock::now()<deadline) api.PollRays();
        const auto accepted=first.Result();
        Check(second.Result()->Mean!=accepted->Mean,"Different submissions shared a path mean");
        auto reject=[](const PathSubmission& attempt) {
            try { attempt.Result(); }
            catch (const std::runtime_error&) { return; }
            throw std::runtime_error("Published mismatched path sample");
        };
        auto wrong=first;
        wrong.Batch=second.Batch;
        reject(wrong); // same seal, camera, tile and sample, different submitter
        auto result=CreateRef<RayBatch>(*first.Batch);
        wrong.Batch=result;
        result->Revision=CreateRef<RenderRevision>(*root);
        reject(wrong);
        result->Revision=root;
        result->Complete=false;
        reject(wrong);
        result->Complete=true;
        result->Cancelled=true;
        reject(wrong);
        result->Cancelled=false;
        result->Error="Rejected feedback";
        reject(wrong);
        result->Error.clear();
        result->Image.reset();
        reject(wrong);
        input->Settings.CameraID++;
        reject(first);
        input->Settings=cfg;
        input->Settings.TileOrigin.x++;
        reject(first);
        input->Settings=cfg;
        input->Previous=second.Result();
        reject(first);
        input->Previous.reset();
        bool rejected=false;
        std::array<glm::vec4,17*11> pixels{};
        try { accepted->Mean->SetData(pixels.data(),sizeof(pixels)); }
        catch (const std::logic_error&) { rejected=true; }
        Check(rejected && first.Result()==accepted,"Published mean backing was replaceable");
        std::cout<<"PASS path writer, seal, tile, camera, history, cancellation, feedback and immutable mean"<<std::endl;
    }
    static void CheckPublication(StillJob& job,const std::filesystem::path& folder) {
        namespace fs=std::filesystem;
        const auto parent=folder/u8"Étude 東京";
        const auto shot=parent/u8"Éclairage ①";
        Check(fs::create_directory(parent),"Expected fresh export fixture");

        // Hold the device owner's publication poll. The writer closes both images
        // before writing the sidecar. Interrupt or claim the destination in this gap.
        auto stage=[&] {
            job.Export(shot,StillFormat::Both,1.32f);
            const auto until=Clock::now()+std::chrono::seconds(10);
            while (Clock::now()<until) {
                Check(!fs::exists(shot),"Writer exposed unpublished output");
                for (const auto& entry:fs::directory_iterator(parent)) {
                    const auto meta=entry.path()/"execution.txt";
                    if (fs::exists(meta) && fs::file_size(meta)>0) return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            throw std::runtime_error("Still writer did not stage metadata");
        };
        stage();
        job.Cancel();
        Finish(job,StillPhase::Cancelled);
        Check(job.HasImage() && fs::is_empty(parent),"Late cancellation leaked output or lost image");
        stage();
        // Ordinary rename could replace an empty directory, so leave the rival empty.
        Check(fs::create_directory(shot),"Cannot create competing output");
        Finish(job,StillPhase::Failed);
        Check(job.HasImage() && fs::is_directory(shot) && fs::is_empty(shot),"Replaced competing output");
        Check(fs::remove(shot) && fs::is_empty(parent),"Publication failure leaked staging files");

        fs::permissions(parent,fs::perms::owner_read|fs::perms::owner_exec);
        try {
            job.Export(shot,StillFormat::Both);
            Finish(job,StillPhase::Failed);
        } catch (...) {
            fs::permissions(parent,fs::perms::owner_all);
            throw;
        }
        fs::permissions(parent,fs::perms::owner_all);
        Check(job.HasImage() && fs::is_empty(parent),"Read-only target lost image or leaked output");
        job.Export(shot,StillFormat::Both,1.32f);
        Finish(job,StillPhase::Published);
        auto bytes=[](const fs::path& path) {
            std::ifstream input(path,std::ios::binary);
            Check(input.good(),"Missing still export file");
            return std::string(std::istreambuf_iterator<char>(input),{});
        };
        for (auto file:{"linear.pfm","display.png","render.txt"})
            Check(bytes(shot/file)==bytes(folder/"inspection"/file),"Retry changed display export");
        Check(bytes(shot/"linear.pfm")==bytes(folder/"a"/"linear.pfm") &&
              bytes(shot/"display.png")!=bytes(folder/"a"/"display.png"),"PNG gain affected wrong image");
        const auto execution=bytes(shot/"execution.txt");
        auto field=[](const std::string& text,const std::string& key) {
            const auto pos=text.find("\n"+key+" ");
            Check(pos!=std::string::npos,"Missing execution field");
            const auto start=pos+key.size()+2;
            return text.substr(start,text.find('\n',start)-start);
        };
        Check(execution.find("Hazel Reference Execution 1\n")==0 &&
              field(execution,"route")=="API" && field(execution,"backend")=="Metal" &&
              field(execution,"executable_uuid").size()==36 &&
              field(execution,"render_txt_sha256")==AssetHash(bytes(shot/"render.txt")) &&
              field(execution,"camera_lighting_sha256").size()==64 &&
              execution.find(folder.string())==std::string::npos,"Still provenance");
        const auto& cfg=job.Settings();
        const auto count=uint64_t(cfg.Extent.x)*cfg.Extent.y*cfg.Samples;
        const auto wall=std::stod(field(execution,"render_wall_s"));
        const auto rate=std::stod(field(execution,"primary_samples_per_s"));
        Check(std::stoull(field(execution,"primary_samples"))==count && wall>0 &&
              std::abs(wall*rate-count)<1.e-9*count &&
              std::stod(field(execution,"assembly_s"))>0 && std::stod(field(execution,"export_images_s"))>0 &&
              std::stoull(field(execution,"tiles"))==job.Status().Tiles,"Still accounting");
        for (auto key:{"render_wall_s","prepare_s","sampling_s","assembly_s","primary_samples",
                       "gpu_query_sum_s","cpu_submission_phases_sum_s","camera_lighting_sha256"}) {
            Check(field(execution,key)==field(bytes(folder/"a"/"execution.txt"),key),
                  "Inspection or retry changed original execution");
        }
        const auto reversed=bytes(folder/"b"/"execution.txt");
        Check(field(reversed,"tile_order")=="reverse" && field(reversed,"tile_size")=="97 63" &&
              field(reversed,"camera_lighting_sha256")==field(execution,"camera_lighting_sha256"),
              "Partition or exposure changed captured camera and light inputs");
        job.Export(shot/"render.txt",StillFormat::PFM);
        Finish(job,StillPhase::Failed);
        Check(job.HasImage() && bytes(shot/"render.txt")==bytes(folder/"inspection"/"render.txt"),
              "Existing file overwritten");
        std::cout<<"PASS still late cancellation, competing directory, read-only target and Unicode retry"<<std::endl;
    }
    static void Run(MetalRendererAPI& api,const Ref<Project>& project,const Ref<Scene>& scene,const Ref<const RenderRevision>& box,
                    const std::filesystem::path& folder) {
        {
            MetalImage image;
            auto owner=std::make_shared<GPU::Epoch>();
            auto writer=std::make_shared<GPU::Receipt>();
            writer->Device=owner;
            writer->Serial=7;
            Check(!image.ReadyForStill({},owner,7) && !image.ReadyForStill(writer,owner,7),
                  "Still admitted uninitialized mips or a pending callback");
            writer->Report(true);
            Check(!image.ReadyForStill(writer,owner,6) && image.ReadyForStill(writer,owner,7) &&
                  !image.ReadyForStill(writer,std::make_shared<GPU::Epoch>(),7),
                  "Still lost mip completion or queue identity");
            image.DispatchProduced=true;
            Check(!image.ReadyForStill(writer,owner,7),"Still shared mutable transport");
            image.DispatchProduced=false;
            image.ExternalProduced=true;
            Check(!image.ReadyForStill(writer,owner,7),"Still shared external transport");
            image.ExternalProduced=false;
            image.Complete=true;
            Check(image.ReadyForStill({},owner,0) && !image.ReadyForStill(writer,owner,7),
                  "Still accepted inconsistent host publication");
            image.Complete=false;
            owner->Failed=true;
            Check(!image.ReadyForStill(writer,owner,7),"Still accepted a failed producer epoch");
        }
        auto root=CreateRef<RenderRevision>(*box);
        SubmittedLocalLight light;
        light.Range=8;
        light.Incident={1,2,3};
        for (float x:{-.5f,.5f}) {
            light.Position={x,1,0};
            root->LocalLights.push_back(light);
        }
        const auto oldProject=Project::GetActive();
        auto replacement=Project::LoadCandidate(std::filesystem::absolute(
            "examples/RenderingReference/RenderingReference-Direct-SurfaceConventions.hproj"));
        Check(bool(replacement),"Missing project replacement");
        Project::SetActive(project);
        auto lens=scene->GetPrimaryCameraEntity();
        const auto previous=lens.GetComponent<CameraComponent>().Camera.GetProjection();
        StillSettings cfg;
        cfg.Extent={337,191};
        cfg.Samples=7;
        cfg.Seed=0xfedcba98;
        cfg.Camera=StillCamera::Capture(*scene,cfg.Extent);
        Check(previous==lens.GetComponent<CameraComponent>().Camera.GetProjection(),"Changed viewport camera");
        cfg.Camera.ExposureStops=.32f;
        PathSettings raw;
        raw.View=cfg.Camera.View;
        raw.Projection=cfg.Camera.Projection;
        raw.Sampler=ProductionLightSampler;
        raw.Extent=cfg.Extent;
        raw.Depth=cfg.Depth;
        raw.Seed=cfg.Seed;
        PathView view;
        auto start=Clock::now();
        double transport=0;
        while (!view.Completed || view.Completed->Samples<cfg.Samples) {
            view.Update(api,root,raw,false,cfg.Samples,true);
            if (view.Pending) {
                while (!view.Pending->Complete && Clock::now()-start<std::chrono::seconds(30)) api.PollRays();
                Check(view.Pending->Complete,"Reference timeout");
                transport+=view.Pending->Metrics.QueryUS;
                view.Update(api,root,raw,true,cfg.Samples);
            }
            Check(Clock::now()-start<std::chrono::seconds(30),"Reference admission timeout");
        }
        CheckSamples(api,root,raw);
        const auto live=api.GraphStats().Live;
        std::cout<<"STILL full_us="<<transport<<" viewport_live="<<live<<std::endl;
        const size_t count=cfg.Extent.x*cfg.Extent.y;
        std::vector<glm::vec3> reference(count);
        for (size_t i=0;i<count;++i) reference[i]=glm::vec3(view.Completed->Sums()[i])/float(cfg.Samples);
        {
            auto& component=lens.GetComponent<CameraComponent>();
            auto saved=component.Camera;
            PhysicalCamera glass;
            glass.LensProjection=true;
            glass.FocusDistance=1.2f;
            glass.Aperture=1.4f;
            component.Camera.SetPhysicalCamera(glass);
            auto optical=cfg;
            optical.ThinLens=true;
            optical.Camera=StillCamera::Capture(*scene,cfg.Extent);
            component.Camera=saved;
            auto invalid=optical;
            invalid.Camera.TrackedFocus=true;
            StillJob rejected(api,root,invalid);
            Check(rejected.Status().Phase==StillPhase::Failed && !api.ViewportSuspended(),"Unresolved focus accepted");
            StillJob full(api,root,optical,optical.Extent,false);
            Finish(full,StillPhase::Completed);
            StillJob reversed(api,root,optical,{97,63},true);
            Finish(reversed,StillPhase::Completed);
            Check(!std::memcmp(full.Preview(),reversed.Preview(),12*count),"Lens sampling changed with partition");
            optical.ThinLens=false;
            StillJob control(api,root,optical);
            Finish(control,StillPhase::Completed);
            Check(std::memcmp(control.Preview(),full.Preview(),12*count)!=0,"Missing pupil");
            auto changed=raw;
            changed.PupilRadius=.01f;
            changed.FocusDistance=2;
            Check(!(raw==changed),"Pupil missing from history");
            auto pulled=changed;
            pulled.FocusDistance=3;
            Check(!(changed==pulled),"Focus missing from history");
            std::cout<<"PASS thin lens full vs reversed 97x63, opt out, tracked rejection, history"<<std::endl;
        }
        auto before=cfg;
        const auto inputs=StillOutput::Describe(api,cfg,*root,{320,144},false);
        auto changedLights=CreateRef<RenderRevision>(*root);
        changedLights->LocalLights.back().Incident.x+=1;
        Check(StillOutput::Describe(api,cfg,*changedLights,{320,144},false).CameraLightingHash!=inputs.CameraLightingHash,
              "Local light edit missing from provenance");
        StillJob job(api,root,cfg);
        Check(api.ViewportSuspended(),"Still did not suspend");
        StillJob conflict(api,root,cfg);
        Check(conflict.Status().Phase==StillPhase::Failed && api.ViewportSuspended(),"Exclusive owner lost");
        cfg.Seed++;
        cfg.Camera.View[3].x+=.2f;
        Check(StillOutput::Describe(api,cfg,*root,{320,144},false).CameraLightingHash!=inputs.CameraLightingHash,
              "Camera edit missing from provenance");
        lens.GetComponent<TransformComponent>().Translation.x+=1;
        scene->GetEntityByUUID(7).GetComponent<TransformComponent>().Scale.x*=.5f;
        Check(scene->SealRenderScene()!=box,"Missing new seal");
        std::vector<unsigned> visits(count);
        uint64_t last=0,peak=0;
        const auto& progress=job.Status();
        const auto deadline=Clock::now()+std::chrono::seconds(45);
        bool released=false;
        while (progress.Busy() && Clock::now()<deadline) {
            job.Poll();
            peak=std::max(peak,api.GraphStats().Live);
            if (!released && progress.PixelSamples) {
                Check(Project::GetActive()==project,"Still changed active project");
                Project::SetActive(replacement);
                api.ReleaseAcceleration();
                released=true;
            }
            if (progress.Tiles==last) continue;
            Check(progress.Tiles==++last,"Skipped region");
            for (unsigned y=0;y<progress.UpdatedExtent.y;++y)
                for (unsigned x=0;x<progress.UpdatedExtent.x;++x)
                    ++visits.at((progress.UpdatedOrigin.y+y)*cfg.Extent.x+progress.UpdatedOrigin.x+x);
        }
        Check(job.HasImage() && !api.ViewportSuspended(),progress.Error.c_str());
        Check(Project::GetActive()==replacement,"Still reverted project switch");
        Check(job.SceneIdentity()==root->SceneIdentity && job.Settings().Seed==before.Seed &&
              job.Settings().Camera.View==before.Camera.View,"Still display lost its frozen configuration");
        Project::SetActive(oldProject);
        Check(progress.PixelSamples==count*cfg.Samples && progress.Tiles==4 && !progress.Builds &&
              std::all_of(visits.begin(),visits.end(),[](unsigned v){return v==1;}),"Tile coverage or hot AS mismatch");
        Check(!std::memcmp(reference.data(),job.Preview(),count*12),"Tiled/reference mismatch");
        Check(api.GraphStats().Live==live,"Still leaked tile storage");
        std::cout<<"STILL tiled_s="<<progress.Transport<<" peak_live="<<peak<<" restored="<<api.GraphStats().Live<<std::endl;
        StillJob prior(api,root,before,{256,144},false);
        Finish(prior,StillPhase::Completed);
        Check(!std::memcmp(reference.data(),prior.Preview(),count*12),"O1b partition mismatch");
        before.Camera.ExposureStops=1.25f;
        auto source=CreateRef<RenderRevision>(*root);
        std::weak_ptr<const RenderRevision> lifetime=source;
        StillJob reverse(api,std::move(source),before,{97,63},true);
        Check(!lifetime.expired(),"Lost immutable job source before transport");
        Finish(reverse,StillPhase::Completed);
        Check(lifetime.expired(),"Retained image pins the submitted scene");
        Check(!std::memcmp(reference.data(),reverse.Preview(),count*12),"Reverse/reference mismatch");
        job.Export(folder/"cancelled",StillFormat::Both);
        job.Cancel();
        Finish(job,StillPhase::Cancelled);
        Check(!std::filesystem::exists(folder/"cancelled") && job.HasImage(),"Cancelled export published");
        job.Export(folder/"a",StillFormat::Both);
        Finish(job,StillPhase::Published);
        std::ifstream metadata(folder/"a"/"render.txt");
        const std::string text((std::istreambuf_iterator<char>(metadata)),{});
        Check(text.find("light hierarchical-primary-spatial contributions all roulette 3")!=std::string::npos &&
              text.find("random_sequence pcg4d 2\n")!=std::string::npos,"Still sampler metadata");
        Check(text.find("png_exposure captured")!=std::string::npos,"Missing captured PNG source");
        job.Export(folder/"inspection",StillFormat::Both,1.32f);
        Finish(job,StillPhase::Published);
        Check(!std::memcmp(reference.data(),job.Preview(),count*12),"Display gain changed linear result");
        std::ifstream adjusted(folder/"inspection"/"render.txt");
        const std::string record((std::istreambuf_iterator<char>(adjusted)),{});
        auto stops=[&](const std::string& key,float expected) {
            auto at=record.find(key);
            return at!=std::string::npos && std::abs(std::stof(record.substr(at+key.size()))-expected)<1.e-6f;
        };
        Check(record.find("png_exposure display")!=std::string::npos &&
              stops("applied_png_stops ",1.32f) && stops("captured_stops ",.32f),"PNG exposure metadata");
        reverse.Export(folder/"b",StillFormat::Both);
        Finish(reverse,StillPhase::Published);
        job.Export(folder/"b",StillFormat::PFM);
        Finish(job,StillPhase::Failed);
        job.Export(folder/"missing"/"child",StillFormat::PNG);
        Finish(job,StillPhase::Failed);
        CheckPublication(job,folder);
        Check(job.HasImage() && !api.ViewportSuspended(),"Export failure lost render");
        std::ifstream in(folder/"a"/"linear.pfm",std::ios::binary);
        std::string line;
        for (int i=0;i<3;++i) std::getline(in,line);
        std::vector<glm::vec3> row(cfg.Extent.x);
        for (auto y=cfg.Extent.y;y;--y) {
            in.read(reinterpret_cast<char*>(row.data()),row.size()*12);
            Check(in && !std::memcmp(row.data(),reference.data()+(y-1)*row.size(),row.size()*12),"PFM RGB mismatch");
        }
        for (bool submitted:{false,true}) {
            StillJob stop(api,root,before);
            if (submitted) {
                while (stop.Status().Phase==StillPhase::Preparing && Clock::now()<deadline) stop.Poll();
                Check(stop.Status().Phase==StillPhase::Rendering && !stop.Status().PixelSamples,"Speculative progress");
            }
            const auto t=Clock::now();
            stop.Cancel();
            Finish(stop,StillPhase::Cancelled);
            Check(!stop.Preview() && !api.ViewportSuspended() && api.GraphStats().Live==live,"Cancellation leak");
            std::cout<<"STILL submitted="<<submitted<<" cancel_us="<<std::chrono::duration<double,std::micro>(Clock::now()-t).count()<<std::endl;
        }
        for (int i=0;i<5;++i) {
            auto invalid=before;
            if (!i) invalid.Samples=0;
            if (i==1) invalid.Depth=17;
            if (i==2) invalid.Samples=(1u<<24)+1;
            if (i==3) invalid.Extent={0,1};
            if (i==4) {
                invalid.Extent={32768,32768};
                invalid.Camera=StillCamera::Capture(*scene,invalid.Extent);
            }
            StillJob rejected(api,root,invalid);
            Check(rejected.Status().Phase==StillPhase::Failed && !api.ViewportSuspended(),"Invalid still admitted");
        }
        api.Device()->SetCriticalMemoryPressureForTesting(true);
        StillJob denied(api,root,before);
        api.Device()->SetCriticalMemoryPressureForTesting(false);
        Check(denied.Status().Phase==StillPhase::Failed && !api.ViewportSuspended(),"Critical pressure ignored");
        // A GPU overflow after admission must also restore the viewport.
        auto hot=CreateRef<RenderRevision>(*root);
        hot->Presentation.Background=glm::vec4(std::numeric_limits<float>::max());
        auto away=before;
        away.Camera.View=glm::translate(glm::mat4(1),glm::vec3(0,-1,20));
        StillJob failure(api,hot,away);
        Finish(failure,StillPhase::Failed);
        Check(failure.Status().Error.find("Nonfinite")!=std::string::npos &&
              !failure.Preview() && !api.ViewportSuspended(),"GPU failure not retired");
        // Starve the consumer deliberately. The queue owner must continue to
        // complete multiple rectangles, even when there are no editor ticks.
        using Execution=StillJob::Execution;
        {
            StillJob failed(api,hot,away,Execution::Background);
            Finish(failed,StillPhase::Failed);
            Check(failed.Status().Error.find("Nonfinite")!=std::string::npos &&
                  !failed.Preview() && !api.ViewportSuspended(),"Worker GPU failure not retired");
            StillJob interrupted(api,root,before,Execution::Background);
            interrupted.Cancel();
            Finish(interrupted,StillPhase::Cancelled);
            Check(!interrupted.Preview() && !api.ViewportSuspended(),"Worker cancellation leak");
        }
        for (bool reject:{true,false}) {
            StillJob delayed(api,root,before,{97,63},true,Execution::Background);
            const auto& state=delayed.Status();
            const auto until=Clock::now()+std::chrono::seconds(20);
            while (state.Phase==StillPhase::Preparing && Clock::now()<until) {
                delayed.Poll();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            Check(state.Busy() && api.ViewportSuspended(),"Lost worker lease");
            const auto priorTiles=state.Tiles;
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
            Check(state.Tiles==priorTiles && !delayed.HasImage() && api.ViewportSuspended(),"Unpolled result escaped");
            if (reject) delayed.Cancel();
            delayed.Poll();
            if (reject) {
                Finish(delayed,StillPhase::Cancelled);
                Check(!delayed.Preview() && !delayed.HasImage(),"Late cancellation replaced result");
            } else {
                Check(state.Tiles>=priorTiles+2,"Background transport waited for consumer");
                Finish(delayed,StillPhase::Completed);
                Check(!std::memcmp(reference.data(),delayed.Preview(),count*12),"Worker altered linear samples");
                std::fill(visits.begin(),visits.end(),0);
                for (uint64_t i=0;i<state.Tiles;++i) {
                    glm::uvec2 origin,extent;
                    delayed.CompletedTile(i,origin,extent);
                    for (unsigned y=0;y<extent.y;++y)
                        for (unsigned x=0;x<extent.x;++x)
                            ++visits.at((origin.y+y)*before.Extent.x+origin.x+x);
                }
                Check(std::all_of(visits.begin(),visits.end(),[](unsigned v){return v==1;}),"Worker tile coverage");
            }
            Check(!api.ViewportSuspended() && api.GraphStats().Live==live,"Worker retirement");
        }
        {
            auto deep=before;
            deep.Samples=16384;
            StillJob abandoned(api,root,deep,Execution::Background);
            while (!abandoned.Status().PixelSamples && abandoned.Status().Busy() && Clock::now()<deadline)
                abandoned.Poll();
            Check(abandoned.Status().PixelSamples && !abandoned.Status().Tiles,"Expected pending transport");
        }
        Check(!api.ViewportSuspended(),"Destruction stranded lease");
        std::cout<<"PASS worker failure, late cancel, paused consumer, reverse parity, abandonment"<<std::endl;
        before.Samples=1025;
        StillJob custom(api,root,before);
        Check(custom.Status().Busy(),"Unexpected 1024 spp cap");
        custom.Cancel();
        Finish(custom,StillPhase::Cancelled);
        view.Update(api,root,raw,false,8,true);
        while (view.Pending && !view.Pending->Complete && Clock::now()<deadline) api.PollRays();
        view.Update(api,root,raw,true,8);
        Check(view.Completed && view.Completed->Samples==8,"Viewport failed to resume");
        std::cout<<"PASS still workflow"<<std::endl;
    }
};
}
