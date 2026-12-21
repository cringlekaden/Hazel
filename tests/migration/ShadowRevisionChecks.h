#pragma once
#include "Platform/macOS/Metal/MetalAcceleration.h"
#include "Platform/macOS/Metal/MetalRenderer2DFrame.h"

// Enable the existing offscreen readback only on these test packets. Inspect
// the actual nested producers after the parent retires, before slot reuse.
namespace Hazel {
struct ShadowPacketCheck {
    static auto Recorded(const Ref<Framebuffer>& target) {
        return static_cast<MetalFramebuffer&>(*target).m_Frame;
    }
    // Separate invocation because the diagnostic queue gate is single-use.
    static void DirectionalOverlap(MetalRendererAPI& api, const SceneCameraView& camera,
                                   const std::array<ShaderEval::Root,3>& roots)
    {
        const bool mirror=std::getenv("HAZEL_MIRROR_PENDING")!=nullptr;
        const char* key=mirror ? "HAZEL_A2R" : "HAZEL_A2H";
        const char* value=mirror ? "ray" : "enabled";
        auto& device = *api.Device();
        const auto occupied = [&] {
            return std::count_if(device.m_DirectionalPool.begin(),device.m_DirectionalPool.end(),
                                 [](const auto& slot) { return bool(slot); });
        };
        auto target = SceneTarget();
        bool combined=false;
        const auto record = [&](const ShaderEval::Root& root, unsigned width=1280, unsigned height=720) {
            target->Resize(width,height);
            auto eye=camera;
            if (combined) {
                eye.Orthographic=false;
                eye.Projection=glm::perspective(1.f,1280.f/720,.1f,5.f);
                eye.ViewProjection=eye.Projection*eye.View;
            }
            auto frame = SceneRenderer::ProjectView(root,eye,{width,height});
            frame.Debug = SurfaceView::Shaded;
            frame.Presentation.SceneReferred = frame.Presentation.ScreenReflections.Enabled = mirror || combined;
            frame.Presentation.TemporalAA = false;
            frame.Presentation.AmbientOcclusion.Enabled = false;
            frame.Presentation.OpaqueSamples = 1;
            SceneRenderView view;
            Begin(target);
            SceneRenderer::Render(frame,view,target,[]{},[]{});
            auto packet = Recorded(target);
            target->Unbind();
            if (mirror || combined) {
                Check(packet && packet->World && packet->World->Reflections && packet->World->World,
                      "Expected HDR, resolve and reflection surface");
                return packet->World->World;
            }
            return packet;
        };
        using Pixels = Ref<const FramebufferReadback>;
        const auto retire = [&](const Pixels& image) {
            const auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(10);
            while (image && !image->Completed && std::chrono::steady_clock::now()<deadline) target->Poll();
            Check(image && image->Completed && image->Error.empty() &&
                  image->Color.size()==size_t(image->Width)*image->Height,"Invalid directional readback");
        };
        RayMetrics accepted;
        uint64_t submittedBytes = 0;
        const auto render = [&](bool requested, bool admitted, unsigned width=1280, unsigned height=720) {
            auto packet = record(roots[0],width,height);
            Check(bool(packet->Trial)==requested,"Unexpected directional request");
            auto image = target->Submit();
            submittedBytes = api.Observe()->Snapshot().TrackedBytes;
            Check(bool(packet->Trial)==admitted,"Unexpected directional admission");
            if (admitted) {
                Check(packet->Trial->Work && packet->Trial->Work->Result,"Missing submitted ray metrics");
                accepted=packet->Trial->Work->Result->Metrics;
            }
            retire(image);
            return image;
        };
        Check(!std::getenv(key) && !occupied(),"Directional overlap requires fresh disabled state");
        auto conventional = render(false,false);
        Check(!occupied(),"Fresh disabled path allocated receiver storage");
        Check(setenv(key,value,1)==0,"Cannot enable test");
        const auto submitted = api.Observe()->Snapshot().Submitted;
        Check(bool(record(roots[0])->Trial),"Missing cancellable receiver");
        target->Cancel();
        Check(!occupied() && api.Observe()->Snapshot().Submitted==submitted,"Cancelled receiver published");
        device.m_FailDirectionalForTesting = true;
        Check(render(true,false)->Color==conventional->Color && !device.m_FailDirectionalForTesting &&
              !occupied(),"Partial acquisition leaked or changed fallback");

        // A complete conventional submission fits. Its optional visibility
        // map and receiver planes do not. Exercise final device admission.
        // Warm the third command slot too. Its conventional readback buffer
        // must be accounted for before setting a limit on optional storage.
        unsetenv(key);
        Check(render(false,false)->Color==conventional->Color,"Unstable budget control");
        const auto budget = device.m_TrackedBudget;
        device.m_TrackedBudget = submittedBytes + 12 * 1024 * 1024;
        try {
            Check(render(false,false)->Color==conventional->Color,"Conventional control exceeded budget");
            Check(setenv(key,value,1)==0,"Cannot re-enable budget probe");
            Check(render(true,false)->Color==conventional->Color && !occupied(),
                  "Budget rejection stranded receiver storage or lost conventional lighting");
        } catch (...) { device.m_TrackedBudget = budget; throw; }
        device.m_TrackedBudget = budget;

        // Hold three different mask versions, then drop the submitting view
        // and target. After completion keep only a CPU alias of one plane of
        // each pair to test that a receipt alone cannot grant write access.
        std::array<Pixels,3> images;
        std::array<Ref<const RayBatch>,3> work;
        std::array<std::shared_ptr<const MetalFramebufferAttachments>,3> aliases;
        std::array<std::weak_ptr<MetalDirectionalStorage>,3> slots;
        auto resume = api.GateQueueForTesting();
        try {
            for (unsigned i=0; i<3; ++i) {
                auto packet = record(roots[i]);
                images[i] = target->Submit();
                Check(images[i] && !images[i]->Completed && packet->Trial && packet->Trial->Work,
                      "Expected pending directional submission");
                const auto& trial = *packet->Trial;
                if(mirror) Check(trial.Mirror==1 && !trial.Shadow && trial.Resolve.lock() &&
                    trial.Output->pixelFormat()==MTL::PixelFormatRGBA16Float,"Wrong reflection result");
                Check(packet->AdmittedRays==trial.Work.get() && trial.Work->MatchesDirectional(trial,device.m_Recording) &&
                      !trial.Work->MatchesDirectional(trial,device.m_Recording+1),"Missing hybrid recording proof");
                work[i] = trial.Work->Result;
                const auto& slot = trial.Storage;
                Check(slot && trial.Revision==roots[i] && work[i]->Revision==roots[i] &&
                      slot->LastUse && slot->LastUse->Serial==images[i]->Serial &&
                      !slot->LastUse->Retired(device.m_Completed->signaledValue()),"Lost revision or receipt");
                for (unsigned k=0;k<2;++k) {
                    const auto& plane = slot->Planes[k];
                    Check(trial.Receivers[k]->Attachments.get()==&plane &&
                          plane.Targets[0]->storageMode()==MTL::StorageModePrivate &&
                          plane.Targets[1]->storageMode()==MTL::StorageModeMemoryless &&
                          plane.Targets[2]->storageMode()==MTL::StorageModeMemoryless,"Wrong receiver backing");
                }
                for (unsigned j=0;j<i;++j) {
                    auto prior = slots[j].lock();
                    Check(prior && prior->Buffers && slot->Buffers && prior->Buffers!=slot->Buffers,
                          "Shared outstanding ray cache");
                    for (const auto& current:slot->Buffers->Backing) if (current)
                        for (const auto& pending:prior->Buffers->Backing) if (pending)
                            Check(current->Backing!=pending->Backing,"Overwrote outstanding native buffer");
                    Check(prior && prior->Visibility.get()!=slot->Visibility.get() &&
                          prior->Planes[0].Targets[0].get()!=slot->Planes[0].Targets[0].get() &&
                          prior->Planes[1].Targets[0].get()!=slot->Planes[1].Targets[0].get(),
                          "Reused an outstanding directional texture");
                }
                aliases[i] = trial.Receivers[0]->Attachments;
                slots[i] = slot;
                target->Cancel();
            }
            Check(occupied()==3 && api.Observe()->Snapshot().InFlight==3,"Expected three pending frames");
            auto busy = record(roots[0]);
            Check(!target->Submit() && busy->Trial && !busy->Trial->Storage,"Busy slot admitted a fourth set");
            target->Cancel();
            target->Resize(256,256);
            target.reset();
            const auto pendingStructures = device.Registry().Device()->StructureBytes.load();
            api.ReleaseAcceleration();
            Check(pendingStructures && device.Registry().Device()->StructureBytes.load()==pendingStructures,
                  "Released acceleration while the queue was gated");
            for (const auto& result : work) Check(!result->Complete,"Retired before event");
        } catch (...) { resume(); throw; }
        resume();
        target = SceneTarget();
        for (unsigned i=0; i<3; ++i) {
            retire(images[i]);
            Check(work[i]->Complete && work[i]->Error.empty() && !work[i]->Cancelled &&
                  !slots[i].expired() && slots[i].lock()->LastUse->Valid(device.m_Completed->signaledValue()),
                  "Directional completion failed");
        }
        Check(!device.Registry().Device()->StructureBytes.load(),
              "Retired commands retained acceleration after cache release");
        Check(images[0]->Color!=images[1]->Color && images[1]->Color!=images[2]->Color &&
              images[0]->Color!=images[2]->Color,"Pending directional masks collapsed");
        Check(render(true,false)->Color==conventional->Color && occupied()==3,"Overwrote a CPU alias");
        aliases[1].reset();
        Check(render(true,true)->Color==images[0]->Color && !slots[1].expired() &&
              slots[1].lock()->LastUse->Serial>images[2]->Serial && occupied()==3,
              "No exact recovery with one retired backing");
        aliases = {};
        unsetenv(key);
        Check(render(false,false)->Color==conventional->Color,"Disable changed conventional lighting");
        Check(setenv(key,value,1)==0,"Cannot re-enable test");
        // The old 720p cap is gone. Check actual resize and both remaining limits.
        Check(MetalDirectionalTrial::Supported(4096,2048) && MetalDirectionalTrial::Supported(719,1281) &&
              !MetalDirectionalTrial::Supported(4096,2049) && !MetalDirectionalTrial::Supported(4097,1) &&
              !MetalDirectionalTrial::Supported(1,4097) && !MetalDirectionalTrial::Supported(0,720),
              "Directional extent contract changed");
        auto resized=render(true,true,1600,900);
        Check(resized->Width==1600 && resized->Height==900,"Directional resize lost native extent");
        Check(render(true,true)->Color==images[0]->Color,"Stale receiver after resize");
        // Simulate an allocator warning without inducing system pressure.
        const auto old = device.m_MemoryPressure.exchange(DISPATCH_MEMORYPRESSURE_WARN);
        try {
            Check(render(true,false)->Color==conventional->Color && !occupied(),"Pressure fallback or trim failed");
        } catch (...) { device.m_MemoryPressure.store(old); throw; }
        device.m_MemoryPressure.store(old);
        for (auto& weak : slots) Check(weak.expired(),"Retired receiver survived trim");
        const auto structures=[&] { return device.Registry().Device()->StructureBytes.load(); };
        const auto pressureBytes=structures();
        Check(render(true,true)->Color==images[0]->Color && occupied()==1,"Stale receiver after pressure");

        // Count actual registry leases after retirement, before any manual release.
        // A short toggle keeps the hot set. A longer absence must release both
        // backing and acceleration and a fresh query must rebuild the exact image.
        const auto activeBytes=structures();
        const auto initialSerial=device.m_Serial;
        const auto children=accepted.Primitives;
        Check(children && activeBytes && activeBytes==accepted.PrimitiveBytes+accepted.InstanceBytes,
              "Missing or unrelated acceleration in idle control");
        unsetenv(key);
        for (unsigned i=0;i<31;++i)
            Check(render(false,false)->Color==conventional->Color,"Idle conventional lighting changed");
        const auto warmBytes=structures();
        Check(device.m_Serial==initialSerial+31 && warmBytes==activeBytes && occupied()==1,
              "Early retirement in the short toggle window");
        Check(render(false,false)->Color==conventional->Color && device.m_Serial==initialSerial+32 &&
              !occupied(),"Idle receiver did not retire");
        const auto idleBytes=structures();
        Check(setenv(key,value,1)==0 && render(true,true)->Color==images[0]->Color,
              "Idle recovery did not reproduce the accepted ray image");
        std::cout<<"Hybrid retirement mirror="<<mirror<<" blas="<<children<<" tlas=1 pressure_bytes="
                 <<pressureBytes<<" active_bytes="<<activeBytes<<" idle31_bytes="<<warmBytes
                 <<" idle32_bytes="<<idleBytes<<" recovered_bytes="<<structures()
                 <<" rebuilt_blas="<<accepted.BuiltPrimitives<<" rebuilt_tlas="<<accepted.BuiltInstances
                 <<std::endl;
        Check(!pressureBytes && !idleBytes && accepted.BuiltPrimitives==children &&
              accepted.BuiltInstances==1 && structures()==activeBytes,
              "Hybrid acceleration survived pressure or inactivity, or failed to rebuild");
        // Same root and dimensions do not identify a view. Retain one
        // unsubmitted receiver pair to challenge a subsequent recording.
        auto other=record(roots[0]);
        target->Cancel();
        for (int fault=0;fault<5;++fault) {
            auto packet=record(roots[0]);
            Check(packet->Trial && other->Trial,"Missing hybrid challenge inputs");
            auto& trial=*packet->Trial;
            if (fault==0) trial.Revision=roots[1];
            if (fault==1) std::swap(trial.Receivers[0],trial.Receivers[1]);
            if (fault==2) trial.Receivers[0]=other->Trial->Receivers[0];
            if (fault==3) packet->Trial=other->Trial;
            if (fault==4) std::swap(trial.Receivers[0]->Draws,trial.Receivers[1]->Draws);
            auto image=target->Submit();
            retire(image);
            std::cout<<"Hybrid challenge "<<fault<<" admitted="<<bool(packet->Trial)
                     <<" conventional="<<(image->Color==conventional->Color)<<std::endl;
            Check(!packet->Trial && image->Color==conventional->Color,"Invalid hybrid producer admitted");
            Check(render(true,true)->Color==images[0]->Color,"Failed hybrid retry");
        }
        if (mirror && std::getenv("HAZEL_A2R_CHALLENGE")) {
            for (const char* fault:{"buffers","device","missing","cancel","stale","clear"}) {
                Check(!setenv("HAZEL_A2R_FAULT",fault,1),"Missing diagnostic environment");
                Check(render(true,false)->Color==conventional->Color,"Incorrect fallback after incomplete setup");
                unsetenv("HAZEL_A2R_FAULT");
                Check(render(true,true)->Color==images[0]->Color,"Failed to recover from partial setup");
            }
            std::cout << "R1_RECOVERY six faults and six matching recoveries" << std::endl;
            auto challenge=record(roots[0]);
            Check(challenge && challenge->Trial && challenge->Trial->Revision==roots[0],"Initial mirror generation lost");
            challenge->Trial->Revision=roots[1];
            auto replay=target->Submit();
            retire(replay);
            Check(!challenge->Trial && replay->Color==conventional->Color && replay->Color!=images[1]->Color,
                  "Stale revision presented as current");
            std::cout << "A2R_SWAP admitted=" << bool(challenge->Trial)
                      << " active=" << (replay->Color==images[0]->Color) << " stale=" << (replay->Color==images[1]->Color)
                      << " fallback=" << (replay->Color==conventional->Color) << std::endl;
            auto empty=SceneRenderer::ProjectView(roots[0],camera,{1280,720});
            empty.Meshes.clear();
            empty.Presentation.SceneReferred=empty.Presentation.ScreenReflections.Enabled=true;
            empty.Presentation.TemporalAA=empty.Presentation.AmbientOcclusion.Enabled=false;
            empty.Presentation.OpaqueSamples=1;
            empty.Debug=SurfaceView::Shaded;
            const auto clear=[&] {
                SceneRenderView view;
                Begin(target);
                SceneRenderer::Render(empty,view,target,[]{},[]{});
                auto top=Recorded(target);
                target->Unbind();
                Check(top && !top->Trial && (!top->World || (!top->World->Trial && !top->World->Reflections && !top->World->World)),"Stale mirror on empty surface");
                auto cleared=target->Submit();
                retire(cleared);
                return cleared;
            };
            auto a=clear();
            unsetenv(key);
            auto b=clear();
            Check(a->Color==b->Color && a->Color!=images[0]->Color,"Empty reflected image did not clear");
            std::cout << "A2R_EMPTY stored clear identical" << std::endl;
        }
        if (!mirror) {
            // Reject only the requested mirror, preserving an independently
            // captured shadow query and its original SSR surface.
            combined=true;
            auto shadows=render(true,true);
            Check(!setenv("HAZEL_A2R","ray",1),"Cannot request combined query");
            auto packet=record(roots[0]);
            Check(packet->Trial && packet->Trial->Mirror && packet->Trial->Shadow && packet->Trial->ShadowFallback,
                  "Incomplete combined request");
            packet->Trial->Receivers[1].reset();
            auto image=target->Submit();
            retire(image);
            Check(packet->Trial && packet->Trial->Shadow && !packet->Trial->Mirror && image->Color==shadows->Color,
                  "Rejected mirror lost valid shadows");
            packet=record(roots[0]);
            image=target->Submit();
            retire(image);
            Check(packet->Trial && packet->Trial->Mirror && packet->Trial->Shadow && !packet->Trial->ShadowFallback,
                  "Combined query retry failed");
            unsetenv("HAZEL_A2R");
            std::cout<<"Hybrid combined rejection preserved shadow pixels and recovered"<<std::endl;
        }
        unsetenv(key);
        api.ReleaseAcceleration();
        std::cout << "PASS directional overlap, partial allocation rollback, three mask revisions, CPU aliases, "
                     "busy cancellation, teardown, resize, pressure and recovery\n";
    }
};
}

static void ShadowRevisions(const std::filesystem::path& directory)
{
    const auto project = FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT");
    auto& api = static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    const auto baseline = api.GraphStats();
    unsigned errors = 0;
    for (int kind = 0; kind < 3; ++kind) {
        const auto folder = directory / ("Shadow" + std::to_string(kind));
        ShaderEval::Fixture fixture(folder, project.parent_path()/"Assets/Native/Direct_v1");
        auto& scene = *fixture.SceneData;
        auto& settings = scene.Presentation();
        settings.Shadows.Enabled = kind == 0;
        settings.Shadows.Resolution = 256;
        auto light = scene.CreateEntity("Light");
        const glm::vec3 origin(0,0,2);
        light.GetComponent<TransformComponent>().Translation = origin;
        if (!kind) light.AddComponent<DirectionalLightComponent>().Intensity = 4;
        if (kind == 1) light.AddComponent<SpotLightComponent>().CastShadows = true;
        if (kind == 2) light.AddComponent<PointLightComponent>().CastShadows = true;

        // Mirrored triangle at z=0, outside the camera. UV1 = UV0/2.
        auto front = scene.GetEntityByUUID(101);
        front.GetComponent<TransformComponent>().Scale = {-1,1,1};
        auto receiver = scene.GetEntityByUUID(102);
        receiver.GetComponent<TransformComponent>().Scale = {-2,2,1};
        MaterialDefinition solid;
        solid.Metallic = 0;
        const bool mirror=std::getenv("HAZEL_MIRROR_PENDING")!=nullptr;
        if(mirror) {
            solid.Roughness=.09f;
            solid.Metallic=1;
            settings.Shadows.Enabled=false;
        }
        FileSystem::WriteFileAtomically(folder/"back.hmat",[&](auto& out){ out << WriteMaterialText(solid); });
        fixture.Assets->Reload("back.hmat");
        auto cutout = solid;
        if(mirror) cutout.Emissive=glm::vec3(1,.125f,.25f);
        cutout.DoubleSided = true;
        cutout.Alpha = MaterialAlpha::Mask;
        cutout.AlphaCutoff = .5f;
        auto& map = cutout.Textures[0];
        map.Image = "front.tga";
        map.Coordinates = {1,{0,0},{2,2},0};
        map.Min = map.Mag = TextureFilter::Nearest;
        FileSystem::WriteFileAtomically(folder/"front.hmat",[&](auto& out){ out << WriteMaterialText(cutout); });
        fixture.Assets->Reload("front.hmat");
        // Also place a cutout two metres along each other cube axis.
        std::array<uint64_t,6> ids{101,101,101,101,101,101};
        if (kind == 2) for (int i=0; i<5; ++i) {
            auto entity = scene.CreateEntity("Axis");
            ids[i] = entity.GetUUID();
            auto& t = entity.GetComponent<TransformComponent>();
            t.Translation = origin;
            t.Translation[i/2] += i%2 ? -2.f : 2.f;
            t.Scale = {-1,1,1};
            if (i<2) t.Rotation.y = i ? 1.5707963f : -1.5707963f;
            else if (i<4) t.Rotation.x = i==2 ? 1.5707963f : -1.5707963f;
            auto binding = front.GetComponent<MeshRendererComponent>();
            entity.AddComponent<MeshRendererComponent>(binding);
        }
        auto publish = [&](int mask) {
            FileSystem::WriteFileAtomically(folder/"edit.tga",[&](auto& out) {
                const unsigned char header[] = {0,0,2,0,0,0,0,0,0,0,0,0,16,0,16,0,32,40};
                out.write(reinterpret_cast<const char*>(header),18);
                for(int n=0; n<256; ++n) {
                    const int x = n%16;
                    out.put(char(255)); out.put(char(255)); out.put(char(255));
                    out.put(char((mask==0 ? x<6 : mask==1 ? x>=8 : x>=5 && x<12) ? 255 : 0));
                }
            });
            fixture.Assets->ImportTexture(folder/"edit.tga",map.Image,AssetHash(ReadAssetBytes(folder/map.Image,4096)));
            return scene.SealRenderScene();
        };
        SceneCameraView camera;
        camera.Position = {0,0,-.25f};
        camera.Orthographic = true;
        camera.View = glm::translate(glm::mat4(1),-camera.Position);
        camera.Projection = glm::ortho(-1.5f,1.5f,-1.5f,1.5f,.1f,5.f);
        camera.ViewProjection = camera.Projection * camera.View;
        auto projectView = [&](const ShaderEval::Root& root) {
            auto frame = SceneRenderer::ProjectView(root,camera,{256,256});
            frame.Debug = SurfaceView::Direct;
            frame.LinearLightingInspection = true;
            Check(frame.Meshes.size()==1 && frame.Meshes.front().Identity==102 && frame.ShadowCasters.size()==(kind==2?7:2),
                  "Expected only the receiver visible and all casters retained");
            return frame;
        };
        const auto a = publish(0), b = publish(1);
        if (mirror) {
            const auto c=publish(2);
            std::filesystem::remove(folder/map.Image);
            camera.Orthographic=false;
            camera.Projection=glm::perspective(1.f,1280.f/720,.1f,5.f);
            camera.ViewProjection=camera.Projection*camera.View;
            ShadowPacketCheck::DirectionalOverlap(api,camera,{b,a,c});
            return;
        }
        Check(a->Images.at(map.Image).Value != b->Images.at(map.Image).Value &&
              ReadAssetBytes(a->Images.at(map.Image).Value->Snapshot,4096)!=ReadAssetBytes(b->Images.at(map.Image).Value->Snapshot,4096),
              "Masks did not change");
        auto target = SceneTarget();
        auto render = [&](const ShaderEval::Root& root, int mask) {
            const auto& accepted = *root->Images.at(map.Image).Value;
            auto frame = projectView(root);
            SceneRenderView view;
            const auto before = api.GraphStats();
            Begin(target);
            SceneRenderer::Render(frame,view,target,[]{},[]{});
            auto parent = ShadowPacketCheck::Recorded(target);
            auto packet = kind==0 ? parent->ShadowSource : kind==1 ? parent->SpotShadowSource : parent->PointShadowSource;
            Check(packet && packet->QueueOrderedProducer,"Missing shadow producer");
            packet->Readback = true;
            packet->Result = std::make_shared<FramebufferReadback>();
            packet->CompletedDepth.resize(packet->Width * packet->Height);
            const auto lit = Finish(target,scene);
            packet->Complete();
            const auto& depths = packet->Result->Depth;
            unsigned bound = 0, live = 0, failures = 0;
            uint64_t physical = 0;
            for (const auto& draw : packet->Draws) {
                const auto& version = draw.Textures.at(0);
                if (version->Texture->width()==1) continue; // opaque fallback
                if (!version->Image) { ++live; continue; }
                const auto& image = *version->Image;
                if (image.ID.Scope != accepted.Scope || image.ID.Slot != accepted.Slot ||
                    image.ID.Content != accepted.Version || image.Backing != version->Texture.get() ||
                    draw.Scene.Instance.expired() || (physical && physical!=image.Physical)) ++failures;
                physical = image.Physical;
                ++bound;
            }
            const unsigned tiles = kind==0 ? 4 : kind==1 ? 1 : 6;
            const unsigned columns = kind==0 ? 2 : kind==1 ? 1 : 3;
            const unsigned side = packet->Width / columns;
            // Independent projected interior samples. Treat receiver depth as
            // an open hole. Avoid both the silhouette and the PCF transition.
            float light[2]{};
            for (unsigned i=0; i<tiles; ++i) {
                auto vp = kind==0 ? FitDirectionalShadows(frame).VP[i] :
                          kind==1 ? FitSpotShadows(frame).Data.VP[i] : FitPointShadows(frame).VP[i];
                auto world = scene.GetEntityByUUID(ids[i]).GetComponent<TransformComponent>().GetTransform();
                for (int s=0; s<2; ++s) {
                    const glm::vec4 p = world * glm::vec4(s ? .25f : -.625f,-.6875f,0,1);
                    auto clip = vp * (p - glm::vec4(kind ? origin : glm::vec3(0),0));
                    auto uvz = glm::vec3(clip)/clip.w*.5f+.5f;
                    const unsigned x = (i%columns)*side+unsigned(uvz.x*side);
                    const unsigned y = (i/columns)*side+unsigned(uvz.y*side);
                    float z = depths.at(y*packet->Width+x);
                    const bool covered = s==mask;
                    if (!(covered ? std::abs(z-uvz.z)<.0001f : z>uvz.z+.0001f)) ++failures;
                    if (ids[i]!=101) continue;
                    auto pixel = glm::vec2(p) * (kind ? 1.5f : 1.f)/3.f + .5f;
                    auto index = unsigned(pixel.y*256)*256 + unsigned(pixel.x*256);
                    Check(lit->Entity.at(index)==frame.Meshes.front().Picking,"Receiver pick mismatch");
                    light[s] = lit->Color.at(index).r;
                }
            }
            if (!(light[1-mask]>.001f && light[mask]<light[1-mask]*.2f)) ++failures;
            const auto created = api.GraphStats().CreatedImages-before.CreatedImages;
            std::cout << "Shadow kind=" << kind << " mask=" << mask << " accepted=" << accepted.Version
                      << " physical=" << physical << " bound=" << bound << " unleased=" << live
                      << " uploads=" << created << " failures=" << failures << " light=" << light[0] << "/" << light[1] << std::endl;
            errors += failures + (bound<tiles || live || !physical);
            return created;
        };
        if (!kind) {
            // Same view reuses its physical atlas. A writer of the same size
            // from a different capture must not satisfy this reader.
            SceneRenderView shared;
            auto capture = [&](const ShaderEval::Root& root) {
                Begin(target);
                SceneRenderer::Render(projectView(root),shared,target,[]{},[]{});
                auto parent = ShadowPacketCheck::Recorded(target);
                target->Unbind();
                return parent;
            };
            Begin(target);
            bool invalidKind = false;
            try { target->PrepareShadowDepth({}, static_cast<ShadowMapKind>(3)); }
            catch (const std::logic_error& error) { invalidKind = std::string(error.what()) == "Unknown shadow map kind"; }
            Check(invalidKind, "Invalid atlas slot reached shadow capture");
            SceneRenderer::Render(projectView(b),shared,target,[]{},[]{});
            auto prior = ShadowPacketCheck::Recorded(target);
            target->Unbind();
            Check(bool(target->Submit()),"Missing retained B");
            const auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(10);
            while (!prior->Result->Completed && std::chrono::steady_clock::now()<deadline) target->Poll();
            Check(prior->Result->Completed,"Timed out waiting for retained B");
            Check(prior->Result->Error.empty(),"B submission failed");
            const auto oldRecording = prior->ShadowSource->Attachments->DepthRecording;
            Check(oldRecording && prior->ShadowsReady(oldRecording),"Lost B depth store");
            for (int fault=0; fault<6; ++fault) {
                auto reader = capture(a);
                auto& child = reader->ShadowSource;
                Check(child && child->Attachments == prior->ShadowSource->Attachments,
                      "Expected queue ordered shadow reuse");
                const auto serial = api.Observe()->Snapshot().Submitted;
                if (fault==0) child.reset();
                if (fault==1) child = prior->ShadowSource;
                if (fault==2) child->Draws.clear();
                if (fault==3) { child.reset(); reader->ShadowInputs[0].Borrowed = true; }
                if (fault==4) { child.reset(); reader->ShadowInputs[0] = {}; }
                if (fault==5) { child.reset(); reader->ShadowInputs[0].Writer.reset(); }
                bool rejected = false;
                try { target->Submit(); }
                catch (const std::invalid_argument&) { rejected = true; }
                Check(rejected && api.Observe()->Snapshot().Submitted==serial,"Unproduced shadow submitted");
            }
            auto empty = projectView(a);
            empty.ShadowCasters.clear();
            Begin(target);
            SceneRenderer::Render(empty,shared,target,[]{},[]{});
            auto reader = ShadowPacketCheck::Recorded(target);
            auto clear = reader->ShadowSource;
            Check(clear && clear->Draws.empty(),"Missing empty shadow pass");
            clear->Readback = true;
            clear->Result = std::make_shared<FramebufferReadback>();
            clear->CompletedDepth.resize(clear->Width*clear->Height);
            Finish(target,scene);
            clear->Complete();
            Check(!clear->Result->Depth.empty() &&
                  std::all_of(clear->Result->Depth.begin(),clear->Result->Depth.end(),[](float v){ return v==1.f; }) &&
                  reader->ShadowsReady(clear->Attachments->DepthRecording) && !prior->ShadowsReady(oldRecording),
                  "Stored shadow clear or replacement lost");
            std::cout << "PASS shadow drop, exchange, lost draws, stale borrow, missing edge and stored clear\n";
        }
        if (kind) {
            SceneRenderView shared, other;
            auto capture = [&](SceneRenderView& view, const ShaderEval::Root& root, bool empty=false) {
                auto frame = projectView(root);
                if (empty) frame.ShadowCasters.clear();
                Begin(target);
                SceneRenderer::Render(frame,view,target,[]{},[]{});
                return ShadowPacketCheck::Recorded(target);
            };
            auto prior = capture(other,b);
            const auto old = prior->ShadowInputs[kind].Generation;
            auto reference = Finish(target,scene);
            for (int fault=0; fault<3; ++fault) {
                auto reader = capture(shared,b);
                auto& input = reader->ShadowInputs[kind];
                auto& child = kind==1 ? reader->SpotShadowSource : reader->PointShadowSource;
                Check(child && child->LocalShadow && old!=input.Generation && old->DepthRecording &&
                      old->Width==child->Width && old->Height==child->Height,"Local stale control");
                const auto serial = api.Observe()->Snapshot().Submitted;
                target->Unbind();
                if (fault==0) input.Generation = old;
                if (fault==1) {
                    auto& vp = child->Draws.at(0).Raster.Viewport;
                    vp.x = kind==1 ? 1 : (vp.x + vp.z) % int(child->Width);
                }
                if (fault==2) child->LocalShadow->Regions[0].Light += 1;
                std::string reason;
                try { target->Submit(); } catch (const std::invalid_argument& e) { reason=e.what(); }
                Check(reason==(fault==0 ? "Shadow packet changed after capture" : fault==1 ?
                      "Local shadow coverage" : kind==1 ? "Spot or rectangle shadow region" : "Point shadow face") &&
                      api.Observe()->Snapshot().Submitted==serial,"Invalid local shadow reached commit");
                auto retry = capture(shared,b);
                Check(retry->ShadowInputs[kind].Generation==child->Attachments &&
                      Finish(target,scene)->Color==reference->Color,"Local shadow retry or reuse");
            }
            auto empty = capture(shared,a,true);
            const auto& writer = empty->ShadowInputs[kind].Writer;
            Check(writer->Draws.empty() && writer->LocalShadow->Count==(kind==1 ? 1u : 6u),
                  "Lost clear-only region");
            Finish(target,scene);
            Check(empty->ShadowsReady(writer->Attachments->DepthRecording),"Local clear not stored");
            front.GetComponent<TransformComponent>().Translation.x=.25f;
            capture(shared,scene.SealRenderScene());
            Check(Finish(target,scene)->Color!=reference->Color,"Moving local mask did not affect lighting");
            front.GetComponent<TransformComponent>().Translation.x=0;
            std::cout << "PASS local stale, redirect, light, clear, moving mask and retry kind=" << kind << std::endl;
        }
        render(b,1);
        render(a,0);
        errors += render(b,1)!=0;
        errors += render(a,0)!=0;
        if (!kind && std::getenv("HAZEL_SHADOW_BENCHMARK")) {
            for(bool moving : {false,true}) {
                SceneRenderView view;
                std::vector<double> cpu, wall, gpu;
                auto start = api.GraphStats();
                for (int n=0; n<75; ++n) {
                    if (moving) front.GetComponent<TransformComponent>().Translation.x=.2f*std::sin(n*.1f);
                    auto frame = projectView(scene.SealRenderScene());
                    frame.LocalMetrics = view.LocalMetrics;
                    auto t0 = std::chrono::steady_clock::now();
                    Begin(target);
                    SceneRenderer::Render(frame,view,target,[]{},[]{});
                    auto t1 = std::chrono::steady_clock::now();
                    Finish(target,scene);
                    auto t2 = std::chrono::steady_clock::now();
                    if (n>=15) {
                        cpu.push_back(std::chrono::duration<double,std::milli>(t1-t0).count());
                        wall.push_back(std::chrono::duration<double,std::milli>(t2-t0).count());
                        gpu.push_back(view.LocalMetrics->ShadowMilliseconds);
                    }
                }
                for(auto* v:{&cpu,&wall,&gpu}) std::sort(v->begin(),v->end());
                std::cout<<"Shadow cost moving="<<moving<<" CPU_ms="<<cpu[30]<<"/"<<cpu[56]<<" serialized_ms="<<wall[30]<<"/"<<wall[56]<<" gpu_shadow_ms="<<gpu[30]<<"/"<<gpu[56]<<" created="<<api.GraphStats().CreatedImages-start.CreatedImages<<" peak="<<api.Observe()->Snapshot().PeakResourceBytes<<std::endl;
            }
        }

        // A rejected record must not submit a partial atlas or poison a retry.
        for (int fault=0; fault<3; ++fault) {
            auto frame = projectView(a);
            if (fault==0) ++frame.ShadowCasters.front().Instance.Generation;
            if (fault==1) frame.Revision.reset();
            if (fault==2) {
                auto stale = CreateRef<RenderRevision>(*a);
                ++stale->Images.at(map.Image).Handle.Epoch;
                frame.Revision = stale;
            }
            const auto submitted = api.Observe()->Snapshot().Submitted;
            SceneRenderView view;
            Begin(target);
            bool rejected = false;
            try { SceneRenderer::Render(frame,view,target,[]{},[]{}); }
            catch (const std::invalid_argument&) { rejected = true; }
            target->Cancel();
            Check(rejected && api.Observe()->Snapshot().Submitted==submitted,"Invalid shadow packet published");
        }
        // The device queue gate is single-use. Exercise pending readers in
        // a second invocation, independently of RetainedImagePixels.
        if (!kind && std::getenv("HAZEL_DIRECTIONAL_PENDING"))
            ShadowPacketCheck::DirectionalOverlap(api,camera,{a,b,publish(2)});
        if (kind==2 && std::getenv("HAZEL_SHADOW_PENDING") && !std::getenv("HAZEL_DIRECTIONAL_PENDING")) {
            const auto c = publish(2);
            std::array<Ref<const FramebufferReadback>,3> readers;
            std::array<std::weak_ptr<const MetalFramebufferAttachments>,3> atlases;
            auto resume = api.GateQueueForTesting();
            try {
                unsigned i=0;
                for (auto root : {a,b,c}) {
                    SceneRenderView view;
                    Begin(target);
                    SceneRenderer::Render(projectView(root),view,target,[]{},[]{});
                    auto atlas = !kind ? view.ShadowDepth : kind==1 ? view.SpotShadowDepth : view.PointShadowDepth;
                    atlases[i] = std::static_pointer_cast<MetalFramebuffer>(atlas)->Snapshot();
                    target->Unbind();
                    readers[i] = target->Submit();
                    Check(readers[i] && !readers[i]->Completed,"Expected pending shadow reader");
                    ++i;
                }
                target->Resize(128,128);
                for (const auto& weak : atlases) Check(!weak.expired(),"Pending atlas retired");
            } catch (...) { resume(); throw; }
            resume();
            const auto until = std::chrono::steady_clock::now()+std::chrono::seconds(10);
            for (const auto& reader : readers) {
                while (!reader->Completed && std::chrono::steady_clock::now()<until) target->Poll();
                Check(reader->Completed && reader->Error.empty(),"Pending shadow reader failed");
            }
            for (const auto& weak : atlases) Check(weak.expired(),"Completed shadow atlas retained");
            Check(readers[0]->Color!=readers[1]->Color && readers[1]->Color!=readers[2]->Color &&
                  readers[0]->Color!=readers[2]->Color,"Pending masks collapsed");
            target->Resize(256,256);
            std::cout << "PASS three pending point shadow revisions and resize\n";
        }

        if (!kind) {
            auto capture = [&](bool edit) {
                ReflectionProbeCapture probe(fixture.SceneData,camera.Position,128);
                while (!probe.Advance()) {
                    if (edit && probe.FacesComplete()) { publish(1); edit=false; }
                    std::this_thread::yield();
                }
                return probe.Image().Mips.front();
            };
            publish(0);
            const auto original = capture(false);
            const auto retained = capture(true);
            const auto replacement = capture(false);
            Check(original==retained && original!=replacement,"Shadow changed mid-probe or failed to reload");
        }
        if (!kind) {
            auto frame=projectView(a);
            frame.Debug=SurfaceView::Shaded;
            frame.LinearLightingInspection=false;
            frame.Presentation.TemporalAA=false;
            SceneRenderView view;
            view.PlanarDiagnostic=PlanarReflectionDiagnostic{102,-.25f,{-2,-2,2,2}};
            const auto record=[&] {
                Begin(target);
                SceneRenderer::Render(frame,view,target,[]{},[]{});
                auto packet=ShadowPacketCheck::Recorded(target);
                target->Unbind();
                return packet->World;
            };
            // An inspection suppresses the consumer. It must leave no pending
            // capture on the persistent view when shaded rendering resumes.
            frame.ShadowView=1;
            record();
            target->Cancel();
            frame.ShadowView=0;
            auto old=record();
            Check(old && old->PlanarSource,"Missing planar control");
            target->Cancel();
            for (int fault=0;fault<3;++fault) {
                frame.Camera.Position.x+=.01f;
                auto packet=record();
                if (fault==0) packet->PlanarSource=old->PlanarSource;
                if (fault==1) packet->World=old->World;
                if (fault==2) packet->PlanarSource.reset();
                const auto serial=api.Observe()->Snapshot().Submitted;
                bool rejected=false;
                try { target->Submit(); }
                catch (const std::invalid_argument&) { rejected=true; }
                Check(rejected && api.Observe()->Snapshot().Submitted==serial,"Foreign reflection submitted");
            }
            std::cout<<"PASS planar inspection recovery and three rejected replacements"<<std::endl;
        }
        if (!kind) for (auto root : {a,b}) {
            auto frame = projectView(root);
            frame.Debug = SurfaceView::Shaded;
            frame.LinearLightingInspection = false;
            frame.Presentation.TemporalAA = false;
            SceneRenderView view;
            view.PlanarDiagnostic = PlanarReflectionDiagnostic{102,-.25f,{-2,-2,2,2}};
            Begin(target);
            SceneRenderer::Render(frame,view,target,[]{},[]{});
            auto world = ShadowPacketCheck::Recorded(target)->World;
            Check(world && world->PlanarSource && world->PlanarSource->ShadowSource,"Missing planar shadow source");
            unsigned masks = 0;
            for (const auto& draw : world->PlanarSource->ShadowSource->Draws) {
                const auto& version = draw.Textures[0];
                if (version->Texture->width()==1) continue;
                Check(version->Image && version->Image->ID.Content==root->Images.at(map.Image).Value->Version,
                      "Reflected camera sampled a different mask");
                ++masks;
            }
            Check(masks==4,"Planar capture missed masked cascades");
            Finish(target,scene);
        }
        fixture.Assets->Refresh();
        const auto cold = publish(0);
        std::filesystem::remove(folder/map.Image);
        Check(std::filesystem::exists(cold->Images.at(map.Image).Value->Snapshot),"Lost backing");
        try { render(cold,0); }
        catch (const std::exception& e) {
            target->Cancel();
            std::cout << "Shadow cold failure: " << e.what() << std::endl;
            ++errors;
        }
    }
    SceneTarget()->Poll();
    Check(!errors,"Shadow binding, depth or receiver mismatch");
    Check(api.GraphStats().LiveImages <= baseline.LiveImages,"Leaked retired shadow image");
    std::cout << "PASS retained directional, spot and point shadow packets, depth and receiver\n";
}
