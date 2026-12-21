#include "CookedTextureChecks.h"
#include "Hazel/Assets/AssetData.h"
#include "Hazel/Core/Log.h"
#include "Renderer2DParity.h"
#include "Renderer3DParity.h"
#include "ReflectionProbeQualification.h"
#include "MultiscatteringQualification.h"
#include "LocalLightingQualification.h"
#include "DirectionalShadowQualification.h"
#include "SpotShadowQualification.h"
#include "PointShadowQualification.h"
#include "XeGTAOQualification.h"
#include "TemporalAAQualification.h"
#include "TemporalEdgeQualification.h"
#include "SampleMotionQualification.h"
#include "Hazel/Renderer/Drawing/MeshGeometry.h"
#include "Hazel/Renderer/Resources/UniformBuffer.h"
#include "Renderer2DLines.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "Hazel/Scene/Scene.h"
#include "Hazel/Scene/RuntimeSession.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Scene/Entity.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "Hazel/Renderer/Drawing/Renderer2D.h"
#include "Platform/macOS/Metal/MetalRendererAPI.h"
#include "Platform/macOS/Metal/MetalDevice.h"
#include "Platform/macOS/Metal/MetalScene.h"
#include "Hazel/Renderer/Resources/Framebuffer.h"
#include "Hazel/Renderer/Resources/ComputePipeline.h"
#include <cstring>
#include "Platform/macOS/Metal/MetalFramebuffer.h"
#include "Platform/macOS/Metal/MetalRenderer2DFrame.h"
#include "Platform/macOS/Metal/MetalTemporalAA.h"
#include "Platform/macOS/Metal/MetalFXTemporal.h"
namespace Hazel {
struct TemporalPacketCheck {
    static auto Packet(const Ref<Framebuffer>& target) {
        return static_cast<MetalFramebuffer&>(*target).m_Frame;
    }
    // Prepare only, without entering recording or queue submission.
    static void Prepare(MetalDevice& device,const Ref<Framebuffer>& target) {
        auto& slot=device.m_Frames[device.m_Next];
        if (slot.Pending) throw std::logic_error("Temporal probe needs a free slot");
        slot.Renderer2DCursor=slot.LocalLightCursor=0;
        try { device.PrepareAndAdmit(Packet(target)); }
        catch (...) { slot.Renderer2DBuffers.clear(); throw; }
        slot.Renderer2DBuffers.clear();
    }
};
}
#include "Platform/macOS/Metal/MetalTexture.h"
#include "Platform/macOS/Metal/MetalShader.h"
#include <glm/gtc/matrix_transform.hpp>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <thread>

namespace {
void Check(bool value, const std::string& message) { if (!value) throw std::runtime_error(message); }
template<class F> void Reject(const char* name, F&& action)
{
    try { action(); } catch (const std::exception& error) { std::cout << "PASS rejected " << name << ": " << error.what() << '\n'; return; }
    throw std::runtime_error(std::string("Expected rejection: ") + name);
}
Hazel::TextureSpecification Specification(bool linear = false)
{
    Hazel::TextureSpecification specification;
    specification.Width = specification.Height = 2;
    specification.GenerateMips = false;
    specification.MinFilter = specification.MagFilter = linear ? Hazel::TextureFilter::Linear : Hazel::TextureFilter::Nearest;
    specification.WrapS = specification.WrapT = Hazel::TextureWrap::ClampToEdge;
    return specification;
}
Hazel::FramebufferSpecification TargetSpecification(uint32_t width = 32, uint32_t height = 32)
{
    Hazel::FramebufferSpecification specification;
    specification.Width = width; specification.Height = height;
    specification.Attachments = {Hazel::FramebufferTextureFormat::RGBA32F,
        Hazel::FramebufferTextureFormat::RED_INTEGER, Hazel::FramebufferTextureFormat::DEPTH32F};
    return specification;
}
void Begin(const Hazel::Ref<Hazel::Framebuffer>& framebuffer, uint32_t width, uint32_t height, glm::vec4 clear = glm::vec4(0))
{
    if (framebuffer->GetSpecification().Width != width || framebuffer->GetSpecification().Height != height)
        framebuffer->Resize(width, height);
    framebuffer->Bind(); framebuffer->Clear(clear);
}
Hazel::Ref<const Hazel::FramebufferReadback> Submit(const Hazel::Ref<Hazel::Framebuffer>& framebuffer)
{
    framebuffer->Unbind(); return framebuffer->Submit();
}
glm::mat4 Transform(float x, float z, float width = 1.5f, float height = 3.f)
{
    return glm::translate(glm::mat4(1), {x, 0, z}) * glm::scale(glm::mat4(1), {width, height, 1});
}
void Wait(Hazel::Framebuffer& framebuffer, const std::shared_ptr<const Hazel::FramebufferReadback>& result)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!result->Completed)
    {
        framebuffer.Poll();
        if (std::chrono::steady_clock::now() >= deadline) throw std::runtime_error("Quad completion timeout");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Check(result->Error.empty(), result->Error);
}
void Pixel(const Hazel::FramebufferReadback& result, size_t x, size_t y, glm::vec4 color, int32_t id, float depth, float tolerance = 1e-6f)
{
    const auto i = y * result.Width + x;
    Check(result.Entity[i] == id, "Signed ID/orientation mismatch at " + std::to_string(x) + "," + std::to_string(y));
    for (int c = 0; c < 4; ++c) Check(std::abs(result.Color[i][c] - color[c]) <= tolerance, "Color/UV/sampling/version mismatch at " + std::to_string(x) + "," + std::to_string(y) + " channel=" + std::to_string(c) + " actual=" + std::to_string(result.Color[i][c]) + " expected=" + std::to_string(color[c]));
    Check(std::abs(result.Depth[i] - depth) <= 1e-6f, "Depth/camera/version mismatch");
}
void Save(const Hazel::FramebufferReadback& result, const std::filesystem::path& path)
{
    std::ofstream output(path, std::ios::binary);
    for (size_t i = 0; i < result.Color.size(); ++i)
    {
        output.write(reinterpret_cast<const char*>(&result.Color[i]), 16);
        output.write(reinterpret_cast<const char*>(&result.Entity[i]), 4);
        output.write(reinterpret_cast<const char*>(&result.Depth[i]), 4);
    }
    Check(bool(output), "Cannot save quad readback");
}
}
namespace {
void ComputeDependencies(Hazel::MetalRendererAPI& backend, const std::filesystem::path& output)
{
    using namespace Hazel;
    auto pipeline = ComputePipeline::Create(output / "ColorDependency.metallib", "ColorDependency");
    Reject("missing compute entry", [&] { ComputePipeline::Create(output / "ColorDependency.metallib", "MissingEntry"); });
    auto source = Framebuffer::Create(TargetSpecification(31, 19));
    auto computed = Framebuffer::Create(TargetSpecification(31, 19));
    Reject("compute without producer", [&] { source->DispatchColorTo(computed, pipeline, std::vector<uint8_t>(16)); });
    auto gate = backend.GateQueueForTesting();
    std::array<Ref<const FramebufferReadback>,3> results;
    std::array<std::weak_ptr<const MetalFramebufferAttachments>,3> generations;
    for (size_t frame = 0; frame < 3; ++frame) {
        Begin(source, 31, 19, {.125f,.25f,.5f,1});
        source->ClearAttachment(1, -2000000003);
        Renderer2D::BeginScene(glm::mat4(1));
        Renderer2D::DrawQuad(Transform(0,0,1,1), glm::vec4(.25f,.375f,.625f,1), 2000000003);
        Renderer2D::EndScene(); source->Unbind();
        glm::vec4 parameters(frame == 0 ? 4.f : 1.f, float(frame+1)/64,0,0);
        std::vector<uint8_t> bytes(sizeof(parameters)); std::memcpy(bytes.data(), &parameters, bytes.size());
        Reject("in-place compute", [&] { source->DispatchColorTo(source,pipeline,bytes); });
        Reject("compute parameter ABI size", [&] { source->DispatchColorTo(computed,pipeline,std::vector<uint8_t>(8)); });
        source->DispatchColorTo(computed,pipeline,bytes);
        std::fill(bytes.begin(),bytes.end(),0xff); // CPU mutation must not change captured parameters
        if (frame == 1) {
            auto display = Framebuffer::Create(TargetSpecification(31,19));
            Begin(display,31,19); computed->CompositeWorldTo(display,0);
            results[frame] = Submit(display);
            generations[frame] = std::dynamic_pointer_cast<MetalFramebuffer>(display)->Snapshot();
        } else {
            results[frame] = computed->Submit();
            generations[frame] = std::dynamic_pointer_cast<MetalFramebuffer>(computed)->Snapshot();
        }
        Check(bool(results[frame]) && !results[frame]->Completed, "Compute dependency was not retained behind queue gate");
    }
    std::weak_ptr<ComputePipeline> pipelineOwner = pipeline;
    source.reset(); computed.reset(); pipeline.reset();
    Check(!pipelineOwner.expired(), "Pending compute pipeline released early");
    for (const auto& generation : generations) Check(!generation.expired(), "Pending compute generation released early");
    Check(backend.Observe()->Snapshot().InFlight == 3, "Compute dependencies did not use all three production slots");
    gate();
    auto poller = Framebuffer::Create(TargetSpecification(1,1));
    for (size_t frame = 0; frame < 3; ++frame) {
        Wait(*poller,results[frame]);
        const auto& result = *results[frame];
        for (uint32_t y=0; y<19; ++y) for (uint32_t x=0; x<31; ++x) {
            const auto pixel = size_t(y)*31+x;
            // Independent pixel-center coverage oracle at an odd extent.
            const bool covered = x >= 8 && x <= 22 && y >= 5 && y <= 13;
            Check(result.Entity[pixel] == (covered ? 2000000003 : -2000000003), "Compute changed signed ID or coverage");
            glm::vec4 expected = covered ? glm::vec4(.25f,.375f,.625f,1) : glm::vec4(.125f,.25f,.5f,1);
            if (frame == 0) expected *= glm::vec4(4,4,4,1); // HDR must survive the native storage write/readback.
            expected += glm::vec4(glm::vec3(float(frame+1)/64),0);
            if (frame == 1) expected -= glm::vec4(.04f,.04f,.04f,0); // independent low-range Neutral branch
            Pixel(result,x,y,expected,result.Entity[pixel],covered ? .5f : 1.f);
        }
        Save(result, output / ("compute-"+std::to_string(frame)+".bin"));
    }
    Check(pipelineOwner.expired(), "Completed compute pipeline did not retire");
    for (const auto& generation : generations) Check(generation.expired(), "Completed compute generation did not retire");
    Check(backend.Observe()->Snapshot().Errors == 0, "Native compute validation failed");
    std::cout << "PASS production render-compute-readback and render-compute-render-readback: three gated slots, immutable constants, signed IDs/depth, odd extent, pending destruction and retirement\n";
}
// Inspect the completed private world surface before another view can reuse it.
using SurfaceDigests = std::array<Hazel::ContentDigest, 6>;
SurfaceDigests ReadSurfaceDigests(Hazel::MetalRendererAPI& backend, const Hazel::Ref<Hazel::Framebuffer>& surface,
                                  size_t count)
{
    Check(surface && count <= 6, "Missing completed surface");
    auto attachments = std::static_pointer_cast<Hazel::MetalFramebuffer>(surface)->Snapshot();
    auto* device = backend.Device()->NativeDevice();
    auto queue = NS::TransferPtr(device->newCommandQueue());
    auto* command = queue->commandBuffer();
    auto* copy = command->blitCommandEncoder();
    constexpr std::array<size_t, 6> pixelBytes{16,4,4,8,8,16};
    std::array<NS::SharedPtr<MTL::Buffer>, 6> buffers;
    for (size_t i = 0; i < count; ++i) {
        auto* texture = attachments->Targets[i].get();
        Check(texture != nullptr, "Missing framebuffer attachment");
        const size_t stride = (texture->width() * pixelBytes[i] + 255) & ~size_t(255);
        buffers[i] = NS::TransferPtr(device->newBuffer(stride * texture->height(), MTL::ResourceStorageModeShared));
        Check(bool(buffers[i]), "Cannot allocate framebuffer readback");
        copy->copyFromTexture(texture, 0, 0, {0,0,0}, {texture->width(),texture->height(),1},
                              buffers[i].get(), 0, stride, 0);
    }
    copy->endEncoding();
    command->commit();
    command->waitUntilCompleted();
    Check(command->status() == MTL::CommandBufferStatusCompleted, "Surface readback failed");
    SurfaceDigests digests{};
    for (size_t i = 0; i < count; ++i) {
        const size_t stride = buffers[i]->length() / attachments->Height;
        const size_t rowBytes = pixelBytes[i] * attachments->Width;
        std::vector<uint8_t> packed(rowBytes * attachments->Height);
        auto* bytes = static_cast<const uint8_t*>(buffers[i]->contents());
        for (size_t row = 0; row < attachments->Height; ++row)
            std::memcpy(packed.data() + row * rowBytes, bytes + row * stride, rowBytes);
        digests[i] = Hazel::AssetSHA256(packed.data(), packed.size());
    }
    return digests;
}

void RawPavilionLifetime(Hazel::MetalRendererAPI& backend, const std::filesystem::path& output, bool msaa)
{
    using namespace Hazel;
    using namespace RawForwardQualification;
    const auto project = Project::LoadCandidate(FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT"));
    auto assets = CreateRef<ProjectAssets>(project->GetAssetRoot());
    const auto path = Project::ResolveOwnedAsset(assets->Root(), project->GetConfig().StartScene);
    auto load = [&] {
        auto scene = CreateRef<Scene>();
        SceneSerializer serializer(scene, assets->Root(), false, assets);
        Check(serializer.DeserializeText(FileDocument::Read(path), false), "Pavilion lifetime load failed");
        return scene;
    };
    const RuntimeCameraTour track(Project::ResolveOwnedAsset(assets->Root(), project->GetConfig().CameraTour));
    const std::array<double, 3> times{8.5 + 26./30, 15.5 + 20./30, 25.5 + 14./30};
    const std::array<unsigned, 3> widths{320, 336, 320};
    std::array<Image, 3> reference, pending;
    auto target = Target(320, 180);
    auto encode = [&](const Ref<Framebuffer>& destination, Scene& scene, unsigned index, SceneRenderView& view, bool centerControl=false) {
        const unsigned w = widths[index], h = w*9/16;
        scene.OnViewportResize(w, h);
        auto camera = scene.GetPrimaryCameraEntity();
        const auto original = camera.GetComponent<CameraComponent>();
        track.Apply(camera, original, times[index]);
        const auto world = scene.GetWorldTransform(camera);
        SceneCameraView lens;
        lens.Position = glm::vec3(world[3]);
        lens.ToCamera = glm::normalize(glm::vec3(world[2]));
        lens.View = glm::inverse(world);
        lens.Projection = camera.GetComponent<CameraComponent>().Camera.GetProjection();
        lens.ViewProjection = lens.Projection * lens.View;
        lens.Identity = camera.GetUUID();
        auto frame = SceneRenderer::Collect(scene, lens, {w,h});
        if (msaa) {
            Check(frame.Presentation.OpaqueSamples > 1 && frame.Presentation.ScreenReflections.Enabled,
                  "Opaque MSAA fixture requires authored MSAA and SSR");
            if (centerControl) frame.Presentation.OpaqueSamples = 1;
            destination->ConfigureSceneReconstruction();
        } else DisableEffects(frame, "full");
        Begin(destination,w,h,frame.Presentation.Background);
        destination->ClearAttachment(1,-1);
        SceneRenderer::Render(frame,view,destination,[]{},[]{});
        destination->Unbind();
    };
    for(unsigned i=0;i<3;++i) {
        auto scene=load();
        SceneRenderView view;
        encode(target,*scene,i,view);
        reference[i]=target->Submit();
        Check(bool(reference[i]), "Serialized Pavilion submit busy");
        Wait(*target,reference[i]);
        if (msaa) {
            Check(bool(view.ReflectionSurface), "Opaque fixture missed the reflection surface");
            std::ofstream verdict(output / ("pose-"+std::to_string(i)+".sha256"));
            auto capture = [&](const char* label, const Ref<Framebuffer>& surface, size_t count) {
                auto digests = ReadSurfaceDigests(backend, surface, count);
                for (size_t j=0; j<count; ++j)
                    verdict << DigestText(digests[j]) << "  " << label << "-" << j << '\n';
                return digests;
            };
            const auto opaque = capture("opaque", view.ReflectionSurface, 6);
            capture("motion", view.Motion, 3);
            if (view.StableMotion) capture("stable", view.StableMotion, 3);
            capture("display", target, 3);
            Check(bool(verdict), "Cannot save Pavilion surface digests");

            auto centerScene = load();
            SceneRenderView centerView;
            encode(target, *centerScene, i, centerView, true);
            auto centerFrame = target->Submit();
            Check(bool(centerFrame), "Serialized center control submit busy");
            Wait(*target, centerFrame);
            const auto center = ReadSurfaceDigests(backend, centerView.ReflectionSurface, 6);
            Check(std::equal(opaque.begin()+1,opaque.end(),center.begin()+1),
                  "MSAA changed center ID, depth or reflection material data");
        }
        Check(std::any_of(reference[i]->Entity.begin(),reference[i]->Entity.end(),[](int id){return id!=-1;}),
            "Empty serialized Pavilion image");
    }
    // Prepare the expensive Pavilion scene packets before stalling the native queue.
    // A GPU queue wait must cover submission and retirement, not asset loading in Debug.
    std::array<Ref<Framebuffer>,4> targets;
    const std::array<unsigned,4> order{2,0,1,0};
    auto preparePacket = [&](size_t n) {
        targets[n] = msaa ? Target(320,180) : target;
        auto scene = load();
        SceneRenderView view;
        encode(targets[n],*scene,order[n],view);
    };
    if (msaa)
        for (size_t n=0; n<order.size(); ++n) preparePacket(n);
    struct Gate { std::function<void()> Release; ~Gate(){if(Release)Release();} } gate{backend.GateQueueForTesting()};
    for (size_t n=0; n<3; ++n) {
        if (!msaa) preparePacket(n);
        auto& submitted = pending[order[n]];
        submitted = targets[n]->Submit();
        Check(submitted && !submitted->Completed,"Held Pavilion submit busy or already completed");
        if (msaa) targets[n]->Resize(321,181);
    }
    Check(backend.Observe()->Snapshot().InFlight==3,"Expected three held Pavilion submissions");
    if (!msaa) preparePacket(3);
    Check(!targets[3]->Submit(),"Fourth Pavilion submit bypassed busy ring");
    targets[3]->Cancel();
    targets = {};
    target.reset();
    gate.Release();
    gate.Release={};
    auto poller=Target(1,1);
    for(unsigned i=0;i<3;++i) {
        Wait(*poller,pending[i]);
        Check(pending[i]->Error.empty() && SameBits(reference[i]->Entity,pending[i]->Entity) &&
            SameBits(reference[i]->Depth,pending[i]->Depth) && SameBits(reference[i]->Color,pending[i]->Color),
            "Held Pavilion differs from serialized HDR/ID/depth");
    }
    Check(backend.Observe()->Snapshot().Errors==0,"Held Pavilion GPU error");
    std::cout<<"PASS Pavilion serial versus held Helmet/Arrival/Exhibit, resize, scene/view destruction, busy cancellation and target retirement\n";
}

void SpatialLifetime(Hazel::MetalRendererAPI& backend, bool metalFX = false)
{
    using namespace Hazel;
    auto scene=Framebuffer::Create(TargetSpecification());
    if (metalFX) scene->SetReconstruction(ReconstructionMode::MetalFX);
    if (!metalFX && std::getenv("HAZEL_SCALE_CHECK")) {
        auto other=Framebuffer::Create(TargetSpecification());
        Ref<Framebuffer> a,b;
        auto prepare=[](auto& input,auto& output) {
            Begin(input,31,19,{.25f,.5f,.75f,1});
            input->SetOutputSize({73,51});
            auto target=input->BeginOutputComposition(output);
            target->Unbind();
            return TemporalPacketCheck::Packet(target);
        };
        auto x=prepare(scene,a),y=prepare(other,b);
        auto count=backend.Observe()->Snapshot().Submitted;
        x->SpatialSource=y->SpatialSource;
        std::string reason;
        try { TemporalPacketCheck::Prepare(*backend.Device(),a); }
        catch (const std::invalid_argument& error) { reason=error.what(); }
        std::cout<<"SCALE substituted=["<<reason<<"] count="<<count<<std::endl;
        Check(reason=="Spatial packet identity" && backend.Observe()->Snapshot().Submitted==count,"Scale producer check");
        a->Cancel();b->Cancel();
        prepare(scene,a);
        auto result=a->Submit();Check(bool(result),"Scale retry");Wait(*a,result);
        Pixel(*result,1,1,{.25f,.5f,.75f,1},-1,1,1e-6f);
        scene->SetReconstruction(ReconstructionMode::MetalFX);
        Begin(scene,64,42,{.25f,.5f,.75f,1});
        scene->SetOutputSize({37,27});
        auto fallback=scene->BeginOutputComposition(a);
        Check(scene->ReconstructionStatus()=="requested=metalfx active=basic fallback: downsampling","Scale fallback policy");
        auto denied=Submit(fallback);Check(bool(denied),"Denied scale");Wait(*a,denied);
        scene->SetReconstruction(ReconstructionMode::Basic);
    }
    Ref<Framebuffer> composition;
    const glm::uvec2 inputs[]={{32,32},{48,27},{48,27},{29,17}};
    const glm::uvec2 outputs[]={{64,64},{64,64},{77,55},{43,31}};
    std::array<Ref<const FramebufferReadback>,3> results;
    struct QueueGate {
        std::function<void()> Release;
        ~QueueGate(){if(Release) Release();}
    } gate{backend.GateQueueForTesting()};
    for (unsigned i=0;i<4;++i) {
        Begin(scene,inputs[i].x,inputs[i].y,glm::vec4(.125f*i,.25f,.5f,metalFX ? .5f : 1.f));
        scene->ClearAttachment(1,-1234567-int(i));
        scene->SetOutputSize(outputs[i]);
        auto target=scene->BeginOutputComposition(composition);
        if (metalFX) Check(scene->ReconstructionStatus() == "requested=metalfx active=metalfx", "Spatial lifetime silently used fallback");
        auto result=Submit(target);
        if (i<3) {
            Check(bool(result),"Scaled resize failed to submit to a free slot");
            results[i]=result;
        } else {
            Check(!result,"Fourth scaled resize reused a pending slot");target->Cancel();
        }
    }
    composition.reset();scene.reset();
    Check(backend.Observe()->Snapshot().InFlight==3,"Lost a pending scaled frame");
    gate.Release();gate.Release={};
    auto poller=Framebuffer::Create(TargetSpecification(1,1));
    for (unsigned i=0;i<3;++i) {
        Wait(*poller,results[i]);
        const auto extent=ViewResolution::Fit(inputs[i],outputs[i]).Output.Extent;
        Check(results[i]->Width==extent.x && results[i]->Height==extent.y,"Scaled generation extent changed");
        Pixel(*results[i],extent.x/2,extent.y/2,{.125f*i,.25f,.5f,metalFX ? .5f : 1.f},-1234567-int(i),1,metalFX ? 1.f/255 : 1e-6f);
    }
    std::cout<<"PASS three pending scaled resizes, fourth-packet cancellation and retired view ownership\n";
}

// Interleave two source views and change providers with identical raster geometry.
// Validate linear color before display transfer and signed ownership at every output pixel.
void SpatialSignals()
{
    using namespace Hazel;
    std::array<Ref<Framebuffer>, 2> scenes, compositions;
    for (auto& scene : scenes) scene = Framebuffer::Create(TargetSpecification(96, 48));
    for (unsigned step = 0; step < 3; ++step) {
        std::array<Ref<const FramebufferReadback>, 2> pending;
        for (unsigned view = 0; view < scenes.size(); ++view) {
            auto& scene = scenes[view];
            bool fx = (step + view) % 2 == 0;
            scene->SetReconstruction(fx ? ReconstructionMode::MetalFX : ReconstructionMode::Basic);
            scene->SetOutputSize({157, 83});
            Begin(scene, 96, 48, {0, 0, 0, 1});
            scene->ClearAttachment(1, -1);
            Renderer2D::BeginScene(glm::mat4(1));
            for (unsigned stripe = 0; stripe < 8; ++stripe) {
                const float level = float(stripe) / 7;
                const glm::vec4 color = view ? glm::vec4(level, level, level, 1) :
                    glm::vec4(stripe & 1, (stripe >> 1) & 1, (stripe >> 2) & 1, 1);
                const auto transform = glm::scale(glm::translate(glm::mat4(1), {-.875f + .25f * stripe, 0, 0}), {.25f, 2.f, 1.f});
                Renderer2D::DrawQuad(transform, color, int(stripe) + 100 * int(view));
            }
            Renderer2D::EndScene();
            auto target = scene->BeginOutputComposition(compositions[view]);
            Check(scene->ReconstructionStatus() == (fx ? "requested=metalfx active=metalfx" : "requested=basic active=basic"),
                "Unexpected active provider after mode switch");
            pending[view] = Submit(target);
            Check(bool(pending[view]), "Independent spatial view was skipped");
        }
        for (unsigned view = 0; view < scenes.size(); ++view) {
            Wait(*compositions[view], pending[view]);
            const auto& result = *pending[view];
            float edgeOvershoot = 0, edgeUndershoot = 0;
            for (unsigned y = 0; y < result.Height; ++y) for (unsigned x = 0; x < result.Width; ++x) {
                const unsigned source = (2 * x + 1) * 96 / (2 * result.Width);
                unsigned stripe = source / 12;
                const auto pixel = y * result.Width + x;
                Check(result.Entity[pixel] == int(stripe + view * 100), "Spatial signal ID crossed an edge");
                const auto actual = result.Color[pixel];
                for (int c = 0; c < 4; ++c) Check(std::isfinite(actual[c]), "Nonfinite reconstructed signal");
                Check(std::abs(result.Depth[pixel] - .5f) < 1e-6f, "Spatial signal depth changed");
                if (source % 12 < 3 || source % 12 > 8) {
                    if (view == 1) {
                        const int neighbor = std::clamp(int(stripe) + (source % 12 < 3 ? -1 : 1), 0, 7);
                        const float low = float(std::min(int(stripe), neighbor)) / 7;
                        const float high = float(std::max(int(stripe), neighbor)) / 7;
                        edgeOvershoot = std::max(edgeOvershoot, actual.r - high);
                        edgeUndershoot = std::max(edgeUndershoot, low - actual.r);
                    }
                    continue;
                }
                const float level = float(stripe) / 7;
                const glm::vec3 expected = view ? glm::vec3(level) :
                    glm::vec3(stripe & 1, (stripe >> 1) & 1, (stripe >> 2) & 1);
                for (int c = 0; c < 3; ++c) Check(std::abs(actual[c] - expected[c]) <= 2.f / 255,
                    "Spatial signal interior outside two linear codes: " + std::to_string(actual[c]) + " vs " + std::to_string(expected[c]));
            }
            if (view == 1)
                std::cout << "Spatial grayscale step " << scenes[view]->ReconstructionStatus()
                          << " max overshoot=" << edgeOvershoot << " undershoot=" << edgeUndershoot << '\n';
        }
    }
    std::cout << "PASS two interleaved spatial views, mode switch, saturated steps, gray ramp, finite edges, exact ID and depth\n";
}

void TemporalLifetime(Hazel::MetalRendererAPI& backend, bool shadows=false, bool resizePending=false, bool fx=false, bool spatial=false, unsigned samples=1) {
    using namespace Hazel;
    auto target=Framebuffer::Create(TargetSpecification());SceneRenderView view;
    view.SpatialReconstruction = spatial;
    const bool geometry = !spatial && !FileSystem::GetEnvironmentPath("HAZEL_TEMPORAL_GEOMETRY").empty();
    view.TemporalGeometryCoverage = geometry;
    SceneSubmission frame;frame.Presentation.SceneReferred=true;frame.Presentation.TemporalAA=true;
    frame.Presentation.OpaqueSamples=samples;
    frame.Presentation.Shadows.Enabled=shadows;
    if(shadows)frame.Light=SubmittedDirectional{glm::vec3(0,0,1),glm::vec3(1)};
    auto project=Project::LoadCandidate(std::filesystem::absolute("examples/RenderingReference/RenderingReference-Direct-PerspectivePBR.hproj"));
    frame.Assets=CreateRef<ProjectAssets>(project->GetAssetRoot());auto mesh=frame.Assets->Mesh("Native/Direct_v1/UnitCube.hmesh");
    Check(bool(mesh.Accepted),mesh.Error);
    auto material=CreateRef<MaterialDefinition>();material->Model=MaterialModel::Unlit;material->BaseColor={.1f,.2f,.3f,1};
    SubmittedMesh draw;draw.Geometry=mesh.Accepted;draw.Materials={material};draw.Identity=1;draw.Picking=-2000000003;
    frame.Meshes={draw};frame.Camera.Orthographic=true;frame.Camera.Position={0,0,3};
    frame.Camera.ViewProjection=glm::ortho(-1.f,1.f,-1.f,1.f,.1f,10.f)*glm::lookAt(frame.Camera.Position,glm::vec3(0),glm::vec3(0,1,0));
    // Compare complete moving diagonal-edge results with serialized submissions.
    // This catches history phase/read-write hazards hidden by flat interiors.
    auto pose=[&](unsigned index){
        material->BaseColor = spatial ? glm::vec4(3.f + float(index), .2f, .3f, 1) :
            glm::vec4(.1f + float(index) * .2f, .2f, .3f, 1);
        frame.Meshes[0].SetWorld(glm::translate(glm::mat4(1),{float(index)*.01f,0,0})*
            glm::rotate(glm::mat4(1),.37f,{0,0,1})*glm::scale(glm::mat4(1),{1.3f,.6f,.1f}));
        if(shadows)frame.ShadowCasters=frame.Meshes;
    };
    if (samples > 1) {
        // Render the same slanted edge at 1x and native MSAA. Center depth/ID
        // stay discrete even where resolved linear radiance has fractional coverage.
        pose(0);
        auto edge = [&](unsigned count) {
            Begin(target,32,32,glm::vec4(0));
            auto metal = std::static_pointer_cast<MetalFramebuffer>(target);
            if (count > 1) metal->BeginOpaqueMultisampling(count);
            {
                RenderCommand::StateScope restore;
                auto raster = RenderCommand::GetRasterState();
                raster.DepthTest = raster.DepthWrite = true;
                raster.Compare = DepthCompare::Less;
                raster.ColorMask = raster.PickingMask = glm::bvec4(true);
                RenderCommand::SetRasterState(raster);
                Renderer3D::Render(frame,true);
            }
            if (count > 1) metal->EndOpaqueMultisampling();
            auto image = Submit(target);
            Wait(*target,image);
            return image;
        };
        const auto center = edge(1);
        for (unsigned count : {2u,4u}) {
            const auto resolved = edge(count);
            Check(center->Entity == resolved->Entity && center->Depth == resolved->Depth,
                  "Opaque MSAA changed center picking or depth");
            unsigned mixedInside = 0, mixedOutside = 0;
            for (size_t i = 0; i < center->Color.size(); ++i) {
                float coverage = resolved->Color[i].a;
                Check(std::abs(coverage * count - std::round(coverage * count)) < 1e-5f &&
                      glm::length(glm::vec3(resolved->Color[i]) - glm::vec3(material->BaseColor) * coverage) < 1e-5f,
                      "Opaque resolve lost linear coverage");
                if (coverage > 0 && coverage < 1) {
                    if (center->Entity[i] == draw.Picking) ++mixedInside;
                    else ++mixedOutside;
                }
            }
            Check(mixedInside && mixedOutside, "Missing mixed center foreground/background controls");
        }
    }
    if (fx && std::getenv("HAZEL_C4")) {
        auto sky=frame;
        sky.Meshes.clear();
        sky.Environment=CreateRef<PreparedEnvironment>(ReadPreparedEnvironment(project->GetAssetRoot(),"Reference/IBL_v1/Photo.henv"));
        sky.Presentation.Environment.Background=true;
        sky.Camera.Orthographic=false;
        sky.Camera.Position=glm::vec3(0);
        sky.Camera.Projection=glm::perspective(glm::radians(60.f),1.f,.1f,20.f);
        auto surface=Framebuffer::Create(TargetSpecification());
        surface->SetReconstruction(ReconstructionMode::MetalFXTemporal);
        SceneRenderView skyView;
        glm::dmat4 previous(1);
        for (unsigned frameIndex=0;frameIndex<4;++frameIndex) {
            sky.CameraDiscontinuity=frameIndex==3;
            sky.Camera.View=glm::rotate(glm::mat4(1),frameIndex<2 ? 0.f : .02f*frameIndex,glm::vec3(0,1,0));
            sky.Camera.ToCamera=glm::transpose(glm::mat3(sky.Camera.View))*glm::vec3(0,0,1);
            sky.Camera.ViewProjection=sky.Camera.Projection*sky.Camera.View;
            Begin(surface,32,32);
            SceneRenderer::Render(sky,skyView,surface,[]{},[]{});
            const auto& state=skyView.Temporal;
            Check(state.MetalFX && state.ResetHistory==(frameIndex==0 || frameIndex==3),"Sky history eligibility");
            auto world=TemporalPacketCheck::Packet(surface)->World;
            auto jittered=world->SpatialSource->MotionSource;
            auto center=world->MotionSource;
            Check(jittered && center && jittered!=center,"Sky motion producers");
            jittered->Readback=center->Readback=true;
            auto result=Submit(surface);
            Wait(*surface,result);
            auto motion=static_cast<const glm::vec4*>(jittered->Buffers[0]->contents());
            auto stable=static_cast<const glm::vec4*>(center->Buffers[0]->contents());
            glm::dmat4 current(sky.Camera.ViewProjection);
            if (state.ResetHistory) previous=current;
            auto projection=previous*glm::inverse(current);
            double error=0,peak=0;
            for (unsigned i=0;i<1024;++i) {
                glm::dvec2 uv=(glm::dvec2(i%32,i/32)+.5-glm::dvec2(state.Jitter))/32.;
                auto old=projection*glm::dvec4(uv*2.-1.,1.,1.);
                auto expected=(glm::dvec2(old)/old.w*.5+.5-uv)*32.;
                auto delta=glm::length(glm::dvec2(motion[i])*32.-expected);
                Check(std::isfinite(delta) && motion[i].z==1 && stable[i]==glm::vec4(0) &&
                      result->Entity[i]==-1 && result->Depth[i]==1,"Sky clear or displacement");
                peak=std::max(peak,glm::length(expected));
                error=std::max(error,delta);
            }
            Check(error<.01 && (frameIndex!=2 || peak>.5),"Sky displacement exceeded F1 pixel tolerance");
            std::cout<<"C4 sky "<<frameIndex<<" max_error_px="<<error<<" expected_peak_px="<<peak<<'\n';
            previous=current;
        }
        // Same output, different scene extent. Freeze the stale scaler as a
        // recording error so a pointer-only binding check cannot catch it.
        std::string reason;
        auto stale=MetalFXTemporal::Create(backend.Device()->NativeDevice(),24,24,32,32,reason);
        Check(bool(stale),"Missing alternate temporal scaler " + reason);
        Begin(surface,32,32);
        SceneRenderer::Render(sky,skyView,surface,[]{},[]{});
        surface->Unbind();
        auto world=TemporalPacketCheck::Packet(surface)->World;
        Check(world->SpatialSource->FXReset,"Expected a reset independent of temporal history");
        world->SpatialSource->FXTemporal=stale;
        world->Scaling=std::make_unique<const MetalRenderer2DFrame::Scale>(*world);
        const auto before=backend.Observe()->Snapshot().Submitted;
        reason.clear();
        try { TemporalPacketCheck::Prepare(*backend.Device(),surface); }
        catch (const std::invalid_argument& e) { reason=e.what(); }
        Check(reason=="Spatial packet identity" && before==backend.Observe()->Snapshot().Submitted &&
              !skyView.Temporal.Submitted->load(),"Admitted mismatched temporal scaler input extent");
        surface->Cancel();
        world.reset();
        sky.CameraDiscontinuity=false;
        Begin(surface,32,32);
        SceneRenderer::Render(sky,skyView,surface,[]{},[]{});
        Check(skyView.Temporal.ResetHistory,"Rejected scaler advanced temporal history");
        auto recovered=Submit(surface);
        Wait(*surface,recovered);
        std::cout<<"PASS temporal scaler input extent, unchanged output, reset and retry\n";
    }
    if (!spatial && !fx && std::getenv("HAZEL_C4")) {
        SceneRenderView first, second;
        auto left=Framebuffer::Create(TargetSpecification()), right=Framebuffer::Create(TargetSpecification());
        material->Alpha=MaterialAlpha::Mask;
        auto record=[&](const auto& destination,SceneRenderView& state,unsigned index) {
            pose(index);
            Begin(destination,32,32);
            SceneRenderer::Render(frame,state,destination,[]{},[]{});
            destination->Unbind();
            auto world=TemporalPacketCheck::Packet(destination)->World;
            Check(world && world->Temporal && world->MotionSource,"Missing temporal packet");
            return world;
        };
        auto finish=[&](const auto& destination, const auto& world) {
            world->MotionSource->Readback=true;
            world->TemporalSource->Readback=true;
            auto image=destination->Submit();
            Check(bool(image),"Temporal control busy");
            Wait(*destination,image);
            const auto& pass=*world->Temporal;
            auto* source=pass.Constants.Options.y==7 ? world->TemporalSource.get() : world->MotionSource.get();
            const auto* selected=static_cast<const unsigned char*>(source->Buffers[0]->contents());
            const auto* vectors=static_cast<const unsigned char*>(world->MotionSource->Buffers[0]->contents());
            uint64_t hash=14695981039346656037ull;
            auto append=[&](const void* ptr,size_t length) {
                auto* data=static_cast<const unsigned char*>(ptr);
                for (size_t i=0;i<length;++i) hash=(hash^data[i])*1099511628211ull;
            };
            append(image->Color.data(),32*32*16);
            std::cout<<"C4 planes "<<pass.Constants.Options.y<<" "<<pass.Constants.Options.x<<" "<<hash;
            hash=14695981039346656037ull;
            append(vectors,32*32*16);
            std::cout<<" "<<hash;
            for (unsigned plane=0;plane<2;++plane) {
                hash=14695981039346656037ull;
                for (unsigned row=0;row<32;++row) {
                    auto* actual=plane ? static_cast<const void*>(&image->Depth[row*32]) :
                        static_cast<const void*>(&image->Entity[row*32]);
                    auto* expected=selected+32*32*16+(plane*32+row)*256;
                    Check(!std::memcmp(expected,actual,32*4),"Temporal pick planes lost correspondence");
                    append(actual,32*4);
                }
                std::cout<<" "<<hash;
            }
            std::cout<<'\n';
            return pass.Current;
        };
        auto challenge=[&](const char* expected) {
            auto count=backend.Observe()->Snapshot().Submitted;
            std::string reason;
            try { TemporalPacketCheck::Prepare(*backend.Device(),left); }
            catch (const std::invalid_argument& error) { reason=error.what(); }
            Check(reason==expected,"Temporal probe accepted or failed for another reason");
            Check(!first.Temporal.Submitted->load() && backend.Observe()->Snapshot().Submitted==count,"Temporal challenge published");
            left->Cancel();
            std::cout<<"C4 dry "<<expected<<" rejection="<<reason<<" submitted=0\n";
        };
        for (unsigned i=0;i<2;++i) {
            auto a=record(left,first,i);
            auto b=record(right,second,3-i);
            Check(first.Temporal.ResetHistory==!i && second.Temporal.ResetHistory==!i,"Temporal overlap history");
            finish(right,b);
            finish(left,a);
        }
        auto a=record(left,first,2);
        auto b=record(right,second,1);
        a->MotionSource=b->MotionSource;
        challenge("Temporal producer identity");
        right->Cancel();
        a.reset();b.reset();
        auto restart=record(left,first,0);
        Check(first.Temporal.ResetHistory,"After failed temporal preparation");
        finish(left,restart);restart.reset();
        auto abandoned=record(left,first,1);
        auto pending=first.Temporal.Submitted;
        Check(!first.Temporal.ResetHistory,"A not eligible");
        left->Cancel();abandoned.reset();
        auto retry=record(left,first,2);
        Check(!pending->load() && first.Temporal.ResetHistory && !retry->Temporal->Previous,"B became eligible");
        finish(left,retry);retry.reset();
        // C4b. Reuse the physical color and signed ID with a newer writer.
        auto stale=finish(left,record(left,first,3));
        finish(left,record(left,first,3));
        auto newer=finish(left,record(left,first,2));
        auto next=record(left,first,1);
        Check(next->Temporal->Previous==newer && stale!=newer && stale->Color==newer->Color,"Missing history reuse");
        next->Temporal->Previous=stale;
        challenge("Temporal predecessor identity");
        next.reset();
        first.TemporalDebug=7;
        auto debug=record(left,first,0);
        Check(first.Temporal.ResetHistory,"Stale history recovery");
        finish(left,debug);debug.reset();
        first.TemporalDebug=0;
        next=record(left,first,1);
        next->Temporal->Constants.Options.y=7;
        challenge("Temporal pick version");
        next.reset();
        finish(left,record(left,first,0));
        material->Alpha=MaterialAlpha::Opaque;
    }
    auto referenceTarget=Framebuffer::Create(TargetSpecification());SceneRenderView referenceView;
    if (fx) {
        referenceTarget->SetReconstruction(ReconstructionMode::MetalFXTemporal);
        target->SetReconstruction(ReconstructionMode::MetalFXTemporal);
        frame.Presentation.TemporalAA = false;
    }
    referenceView.SpatialReconstruction = spatial;
    referenceView.TemporalGeometryCoverage = geometry;
    std::array<Ref<const FramebufferReadback>,3> expectedFrames;
    pose(0);Begin(referenceTarget,32,32);SceneRenderer::Render(frame,referenceView,referenceTarget,[]{},[]{});
    auto initial=Submit(referenceTarget);Wait(*referenceTarget,initial);
    for(unsigned i=0;i<3;++i){pose(i);Begin(referenceTarget,32,32);SceneRenderer::Render(frame,referenceView,referenceTarget,[]{},[]{});expectedFrames[i]=Submit(referenceTarget);Wait(*referenceTarget,expectedFrames[i]);}
    if (fx) {
        // Hold A unsubmitted while constructing and submitting B in reverse order.
        // Both views then advance continuously, with opposite pose sequences.
        auto otherTarget=Framebuffer::Create(TargetSpecification());
        otherTarget->SetReconstruction(ReconstructionMode::MetalFXTemporal);
        SceneRenderView otherView;
        auto prepare=[&](const Ref<Framebuffer>& destination,SceneRenderView& renderView,unsigned index) {
            pose(index);
            Begin(destination,32,32);
            SceneRenderer::Render(frame,renderView,destination,[]{},[]{});
            destination->Unbind();
        };
        auto control=Framebuffer::Create(TargetSpecification());
        control->SetReconstruction(ReconstructionMode::MetalFXTemporal);
        SceneRenderView controlView;
        std::array<Ref<const FramebufferReadback>,4> reverse;
        for(unsigned i=0;i<4;++i) {
            prepare(control,controlView,3-i);
            reverse[i]=control->Submit();Wait(*control,reverse[i]);
        }
        for(unsigned i=0;i<4;++i) {
            prepare(target,view,i ? i-1 : 0);
            prepare(otherTarget,otherView,3-i);
            auto b=otherTarget->Submit();auto a=target->Submit();
            Wait(*target,a);Wait(*otherTarget,b);
            const auto& expected=i ? expectedFrames[i-1] : initial;
            Check(a->Color==expected->Color && a->Entity==expected->Entity &&
                b->Color==reverse[i]->Color && b->Entity==reverse[i]->Entity,
                "Interleaved temporal views differ from their serialized references");
        }
        view.Reset();
    }
    if (spatial) {
        SceneRenderView centerView;
        auto fineTarget = Framebuffer::Create(TargetSpecification(64, 64));
        frame.Presentation.TemporalAA = false;
        for (unsigned index = 0; index < expectedFrames.size(); ++index) {
            pose(index);
            Begin(referenceTarget, 32, 32);
            SceneRenderer::Render(frame, centerView, referenceTarget, []{}, []{});
            auto center = Submit(referenceTarget);
            Wait(*referenceTarget, center);
            const auto& spatialFrame = *expectedFrames[index];
            Check(center->Entity == spatialFrame.Entity && center->Depth == spatialFrame.Depth,
                "Spatial reconstruction changed authoritative center ID/depth");
            Begin(fineTarget, 64, 64, frame.Presentation.Background);
            {
                RenderCommand::StateScope restore;
                auto raster = RenderCommand::GetRasterState();
                raster.DepthTest = raster.DepthWrite = true;
                raster.Compare = DepthCompare::Less;
                raster.ColorMask = raster.PickingMask = glm::bvec4(true);
                RenderCommand::SetRasterState(raster);
                Renderer3D::Render(frame, true);
            }
            auto fine = Submit(fineTarget);
            Wait(*fineTarget, fine);
            unsigned mixed = 0;
            for (unsigned y = 0; y < 32; ++y) {
                for (unsigned x = 0; x < 32; ++x) {
                    glm::dvec4 sum(0);
                    unsigned covered = 0;
                    for (unsigned sy = 0; sy < 2; ++sy) {
                        for (unsigned sx = 0; sx < 2; ++sx) {
                            const auto sample = size_t(y * 2 + sy) * 64 + x * 2 + sx;
                            sum += glm::dvec4(fine->Color[sample]);
                            covered += fine->Entity[sample] == draw.Picking;
                        }
                    }
                    mixed += covered != 0 && covered != 4;
                    const auto expected = glm::vec4(OracleNeutral(glm::dvec3(sum) * .25), sum.a * .25);
                    Check(glm::length(spatialFrame.Color[size_t(y) * 32 + x] - expected) < 1e-4f,
                        "Spatial HDR or coverage differs from FP64 box integration before tone mapping");
                }
            }
            Check(mixed > 16, "Spatial reconstruction fixture lost mixed coverage");
        }
        frame.Presentation.TemporalAA = true;
    }
    if (samples > 1) {
        pose(0);
        const auto beforeCut = frame.Camera.ViewProjection;
        frame.Camera.ViewProjection = glm::translate(glm::mat4(1), {.2f,0,0}) * beforeCut;
        frame.CameraDiscontinuity = true;
        Begin(referenceTarget,32,32);
        SceneRenderer::Render(frame,referenceView,referenceTarget,[]{},[]{});
        auto cut = Submit(referenceTarget);
        Wait(*referenceTarget,cut);
        Check(referenceView.Temporal.ResetHistory, "MSAA camera cut reused temporal history");
        SceneRenderView freshView;
        Begin(referenceTarget,32,32);
        SceneRenderer::Render(frame,freshView,referenceTarget,[]{},[]{});
        auto fresh = Submit(referenceTarget);
        Wait(*referenceTarget,fresh);
        Check(cut->Color == fresh->Color && cut->Entity == fresh->Entity && cut->Depth == fresh->Depth,
              "MSAA camera cut differs from a fresh view");
        frame.CameraDiscontinuity = false;
        frame.Camera.ViewProjection = beforeCut;
    }
    referenceView.Reset();referenceTarget.reset();pose(0);
    // Warm history first, then gate three pending successors.
    Begin(target,32,32);SceneRenderer::Render(frame,view,target,[]{},[]{});auto warmup=Submit(target);Check(bool(warmup),"Temporal warmup busy");Wait(*target,warmup);
    std::array<Ref<const FramebufferReadback>,3> results;
    struct Release {std::function<void()> Call;~Release(){if(Call)Call();}} gate{backend.GateQueueForTesting()};
    unsigned motionFrame=0;
    for(auto& result:results) {
        pose(motionFrame++);
        Begin(target,32,32);SceneRenderer::Render(frame,view,target,[]{},[]{});
        result=Submit(target);Check(bool(result),"Temporal dependency unexpectedly busy");
        Check(view.Temporal.Submitted->load() && view.Temporal.MetalFX == fx,"Temporal commit did not publish selected history");
    }
    Begin(target,32,32);SceneRenderer::Render(frame,view,target,[]{},[]{});
    Check(!Submit(target)&&!view.Temporal.Submitted->load(),"Busy temporal packet published history");
    target->Cancel();
    if (spatial || geometry) target->Resize(31, 19);
    if (resizePending) {
        target->Resize(48,27);
        if (fx) target->SetOutputSize({80,45});
        Begin(target,48,27);
        const ViewResolution geometry{ViewSurface::Full({48,27}), ViewSurface::Full({80,45})};
        SceneRenderer::Render(frame,view,target,[]{},[]{},&geometry);
        Ref<Framebuffer> composition;
        auto resized = fx ? target->BeginOutputComposition(composition) : target;
        Check(view.Temporal.ResetHistory && !Submit(resized), "Busy resized view reused or published history");
        resized->Cancel();
    }
    view.Reset();target.reset();
    Check(backend.Observe()->Snapshot().InFlight==3,"Temporal history did not retain three slots");
    gate.Call();gate.Call={};
    auto poller=Framebuffer::Create(TargetSpecification(1,1));
    for(unsigned i=0;i<results.size();++i) {
        Wait(*poller,results[i]);const auto& image=*results[i];const size_t pixel=16*32+16;
        const auto& serial=*expectedFrames[i];
        Check(image.Entity==serial.Entity && image.Depth==serial.Depth,"Pending edge history changed IDs/depth");
        for(size_t p=0;p<image.Color.size();++p)Check(glm::length(image.Color[p]-serial.Color[p])<1e-6f,"Three pending edge histories differ from serialized phase/order");
        auto expected=glm::vec3(OracleNeutral({spatial ? 3. + double(i) : .1 + double(i) * .2, .2, .3}));
        Check(image.Entity[pixel]==-2000000003&&(fx ? std::isfinite(image.Color[pixel].r) : glm::length(glm::vec3(image.Color[pixel])-expected)<1e-4f),"Queue-ordered TAA scratch/history overwrote an earlier frame");
    }
    Check(backend.Observe()->Snapshot().Errors==0,"Temporal pending retirement failed");
    if (spatial)
        std::cout << "PASS spatial FP64 HDR resolve, center IDs/depth, three queued frames, resize and cancellation\n";
    else
        std::cout << "PASS temporal three-slot dependencies and serialized diagonal-edge equivalence, busy cancellation and view destruction before completion\n";
}

// Lit moving shadows make atlas read-after-write errors visible. The older
// lifetime probes intentionally use unlit materials and cannot establish this.
void ShadowAtlasLifetime(Hazel::MetalRendererAPI& backend, bool temporal=false, Hazel::ShadowMapKind kind = Hazel::ShadowMapKind::Directional) {
    const bool spot = kind == Hazel::ShadowMapKind::Spot, point = kind == Hazel::ShadowMapKind::Point;
    using namespace Hazel;
    auto project=Project::LoadCandidate(std::filesystem::absolute("examples/RenderingReference/RenderingReference.hproj"));
    SceneSubmission frame;frame.Assets=CreateRef<ProjectAssets>(project->GetAssetRoot());
    auto mesh=frame.Assets->Mesh("Native/Direct_v1/UnitCube.hmesh");Check(bool(mesh.Accepted),mesh.Error);
    auto material=CreateRef<MaterialDefinition>();material->BaseColor={.5f,.5f,.5f,1};material->Roughness=.8f;
    SubmittedMesh ground;ground.Geometry=mesh.Accepted;ground.Materials={material};ground.Identity=11;ground.Picking=11;
    ground.SetWorld(glm::translate(glm::mat4(1),{0,-.05f,0})*glm::scale(glm::mat4(1),{5,.1f,5}));
    SubmittedMesh caster=ground;caster.Identity=12;caster.Picking=12;
    frame.Presentation.SceneReferred=true;frame.Presentation.Shadows.Enabled=true;frame.Presentation.Shadows.Distance=20;
    frame.Presentation.TemporalAA=temporal;frame.Debug=temporal?SurfaceView::Shaded:SurfaceView::Direct;frame.LinearLightingInspection=!temporal;
    frame.Light=SubmittedDirectional{glm::normalize(glm::vec3(1,1,0)),glm::vec3(2)};
    frame.Camera.Orthographic=true;frame.Camera.Position={0,10,0};frame.Camera.ToCamera={0,1,0};
    frame.Camera.ViewProjection=glm::ortho(-2.f,2.f,-2.f,2.f,.1f,20.f)*glm::lookAt(frame.Camera.Position,glm::vec3(0),glm::vec3(0,0,-1));
    if (spot || point) {
        frame.Presentation.Shadows.Enabled = false;
        frame.Light.reset();
        SubmittedLocalLight light;
        light.Direction = glm::normalize(glm::vec3(-1, -1, 0));
        light.Position = {3, 3, 0};
        light.Incident = glm::vec3(16);
        light.InnerCos = std::cos(.4f);
        light.OuterCos = spot ? std::cos(.75f) : -1.f;
        light.CastShadows = true;
        frame.LocalLights = {light};
    }
    auto target=Framebuffer::Create(TargetSpecification(64,64));SceneRenderView view;
    auto render=[&](unsigned index) {
        if (spot || point) {
            frame.LocalLights[0].ShadowResolution = index == 2 ? 256 : point ? 512 : 1024;
            frame.LocalLights[0].Position.z = float(index) * .2f;
            frame.LocalLights[0].Direction = glm::normalize(-frame.LocalLights[0].Position);
        }
        frame.Presentation.Shadows.Resolution=index==2?512:2048;
        caster.SetWorld(glm::translate(glm::mat4(1),{1+float(index)*.4f,1,0})*glm::scale(glm::mat4(1),glm::vec3(.6f)));
        frame.Meshes=frame.ShadowCasters={ground,caster};
        Begin(target,64,64);SceneRenderer::Render(frame,view,target,[]{},[]{});return Submit(target);
    };
    std::array<Ref<const FramebufferReadback>,3> expected,queued;
    for(unsigned i=0;i<3;++i){expected[i]=render(i);Check(bool(expected[i]),"Serialized shadow atlas busy");Wait(*target,expected[i]);}
    double changed=0;for(size_t p=0;p<expected[0]->Color.size();++p)if(expected[0]->Entity[p]==11 && expected[1]->Entity[p]==11)
        changed=std::max(changed,double(glm::length(expected[0]->Color[p]-expected[1]->Color[p])));
    Check(changed>.1,"Atlas lifetime fixture did not move visible lit shadows");
    view.Reset();
    std::weak_ptr<const MetalFramebufferAttachments> first,last;
    struct Release {std::function<void()> Call;~Release(){if(Call)Call();}} gate{backend.GateQueueForTesting()};
    for(unsigned i=0;i<3;++i) {
        queued[i]=render(i);Check(bool(queued[i]),"Queued shadow atlas busy");
        auto snapshot=std::static_pointer_cast<MetalFramebuffer>(spot ? view.SpotShadowDepth : point ? view.PointShadowDepth : view.ShadowDepth)->Snapshot();
        if(i==0)first=snapshot;
        if(i==1)Check(first.lock()==snapshot,"Private Ultra atlas storage was multiplied for queued frames");
        if(i==2)last=snapshot;
    }
    Check(!render(3),"Fourth gated shadow atlas submission was not busy");target->Cancel();view.Reset();
    Check(!first.expired() && !last.expired(),"Queued shadow atlases retired before completion");
    gate.Call();gate.Call={};
    for(unsigned i=0;i<3;++i) {
        Wait(*target,queued[i]);Check(queued[i]->Entity==expected[i]->Entity && queued[i]->Depth==expected[i]->Depth,"Queued shadow camera coverage changed");
        for(size_t p=0;p<queued[i]->Color.size();++p)Check(glm::length(queued[i]->Color[p]-expected[i]->Color[p])<1e-6f,"Queue-ordered atlas overwrote an earlier lit shadow");
    }
    Check(first.expired() && last.expired(),"Completed private shadow atlas generation retained");
    std::cout<<"PASS lit moving-shadow serialized/three-slot equivalence, shared atlas storage, resolution replacement, busy cancellation and view destruction/retirement spot="<<spot<<" point="<<point<<" TAA="<<temporal<<'\n';
}

void ReflectionProbeLifetime(Hazel::MetalRendererAPI &backend)
{
    using namespace Hazel;
    const auto project = Project::LoadCandidate(FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT"));
    auto assets = CreateRef<ProjectAssets>(project->GetAssetRoot());
    auto target = Framebuffer::Create(TargetSpecification(64, 64));
    SceneRenderView view;
    SceneSubmission frame;
    frame.Assets = assets;
    frame.Presentation.SceneReferred = true;
    frame.LinearLightingInspection = true;
    frame.Debug = SurfaceView::SpecularIBL;
    frame.Camera.Orthographic = true;
    frame.Camera.Position = {0, 0, 3};
    frame.Camera.ViewProjection = glm::ortho(-1.f, 1.f, -1.f, 1.f, .1f, 10.f) *
        glm::lookAt(frame.Camera.Position, glm::vec3(0), glm::vec3(0, 1, 0));
    const auto mesh = assets->Mesh("Native/Direct_v1/UnitCube.hmesh").Accepted;
    auto material = CreateRef<MaterialDefinition>();
    material->Metallic = 1;
    material->Roughness = .4f;
    SubmittedMesh draw;
    draw.Geometry = mesh;
    draw.Materials = {material};
    draw.Picking = 301;
    frame.Meshes = {draw};

    const auto warm = assets->Environment("ReflectionStudy/Warm.henv").Accepted;
    const auto cool = assets->Environment("ReflectionStudy/Cool.henv").Accepted;
    Check(bool(mesh && warm && cool), "Missing lifetime fixture");
    {
        auto first=assets->RealizeEnvironment(warm);
        auto second=assets->RealizeEnvironment(cool);
        auto conflict=CreateRef<PreparedEnvironment>(*cool);
        conflict->Identity=warm->Identity;
        conflict->Generation=warm->Generation;
        Check(conflict->Artifacts!=warm->Artifacts,"Distinct environment digests required");
        Reject("reloaded static artifacts under the same key",[&]{assets->RealizeEnvironment(conflict);});
        Check(first==assets->RealizeEnvironment(warm),"Rejected reload displaced accepted lighting");
        RenderCommand::StateScope restore;
        auto lighting=frame;
        lighting.Environment=warm;
        lighting.Presentation.Environment.Background=true;
        lighting.Presentation.Environment.Lighting=true;
        auto record=[&] {
            Begin(target,64,64);
            Renderer3D::Render(lighting,true);
            target->Unbind();
            return TemporalPacketCheck::Packet(target);
        };
        const auto serial=backend.Observe()->Snapshot().Submitted;
        auto original=first->Specular;
        first->Specular=second->Specular;
        record();
        first->Specular=original;
        Reject("foreign static specular",[&]{target->Submit();});
        auto wrongRole=record();
        auto& env=wrongRole->Draws.back().Textures;
        std::swap(env[MaterialTextureCount],env[MaterialTextureCount+1]);
        Reject("reversed cube roles",[&]{target->Submit();});
        auto wrongTable=record();
        wrongTable->Draws.back().Textures[MaterialTextureCount+2]=
            std::static_pointer_cast<MetalTexture2D>(second->BRDF)->Snapshot();
        Reject("same-sized foreign energy table",[&]{target->Submit();});
        auto missing=record();
        missing->Draws.erase(missing->Draws.begin());
        Reject("missing sky draw",[&]{target->Submit();});
        lighting.Meshes.clear();
        auto wrongSky=record();
        wrongSky->Draws.front().Textures[5]=env[MaterialTextureCount];
        Reject("sky-only draw sampling specular",[&]{target->Submit();});
        Check(serial==backend.Observe()->Snapshot().Submitted,"Lighting rejection submitted work");
        record();
        auto good=target->Submit();
        Check(bool(good),"Sky retry busy");
        Wait(*target,good);
        std::cout<<"PASS immutable static environment and standalone sky recovery"<<std::endl;
        // The native test gate is single-use. Exercise each blocked queue
        // in its own process so the original three-probe control stays intact.
        if (std::getenv("HAZEL_TEST_DELAYED_SKY")) {
            lighting.Environment=cool;
            record();
            auto other=target->Submit();
            Check(bool(other),"Second sky busy");
            Wait(*target,other);

            // Two equal-sized views close before their shared queue can run.
            // Retain readbacks only. The project cache must not own the proof.
            lighting.Assets=CreateRef<ProjectAssets>(project->GetAssetRoot());
            std::array<std::weak_ptr<EnvironmentResources>,2> live;
            std::array<Ref<const FramebufferReadback>,2> pending;
            auto resume=backend.GateQueueForTesting();
            try {
                for (unsigned i=0;i<2;++i) {
                    auto output=Framebuffer::Create(TargetSpecification(64,64));
                    lighting.Environment=i ? cool : warm;
                    live[i]=lighting.Assets->RealizeEnvironment(lighting.Environment);
                    Begin(output,64,64);
                    Renderer3D::Render(lighting,true);
                    pending[i]=Submit(output);
                    Check(pending[i] && !pending[i]->Completed,"Expected delayed static sky");
                }
                record();
                target->Cancel();
                lighting.Assets.reset();
                Check(!live[0].expired() && !live[1].expired() && backend.Observe()->Snapshot().InFlight==2,
                      "Abandonment lost a pending static sky");
            } catch (...) { resume(); throw; }
            resume();
            for (unsigned i=0;i<2;++i) {
                Wait(*target,pending[i]);
                Check(pending[i]->Color==(i ? other : good)->Color,"Delayed sky observed replacement");
            }
            target->Poll();
            Check(live[0].expired() && live[1].expired(),"Completed static sky still retained");
            std::cout<<"PASS immutable static environment, delayed views and standalone sky recovery"<<std::endl;
            return;
        }
    }
    const auto before = backend.Device()->NativeDevice()->currentAllocatedSize();
    auto warmGPU = assets->RealizeReflectionProbe(warm), coolGPU = assets->RealizeReflectionProbe(cool);
    const auto allocation = backend.Device()->NativeDevice()->currentAllocatedSize() - before;
    std::array<std::weak_ptr<ReflectionProbeResources>, 2> owners{warmGPU, coolGPU};
    warmGPU.reset();
    coolGPU.reset();

    auto render = [&](unsigned index) {
        frame.ReflectionProbes.clear();
        if (index < 2)
            frame.ReflectionProbes.push_back({index + 1, {0, 0, .5f}, {2, 2, 2}, {0, 0, 0},
                {2, 2, 2}, .5f, index ? cool : warm});
        Begin(target, 64, 64);
        SceneRenderer::Render(frame, view, target, [] {}, [] {});
        return Submit(target);
    };
    std::array<Ref<const FramebufferReadback>, 3> expected, queued;
    for (unsigned i = 0; i < expected.size(); ++i)
    {
        expected[i] = render(i);
        Check(bool(expected[i]), "Serialized probe submission busy");
        Wait(*target, expected[i]);
    }
    auto gate = backend.GateQueueForTesting();
    for (unsigned i = 0; i < queued.size(); ++i)
    {
        queued[i] = render(i);
        Check(queued[i] && !queued[i]->Completed, "Probe frame was not gated");
    }
    view.Reset();
    frame = {};
    assets.reset();
    target->Resize(71, 59);
    for (const auto &owner : owners)
        Check(!owner.expired(), "Probe GPU generation retired before queued draw completed");
    Check(backend.Observe()->Snapshot().InFlight == 3, "Probe lifetime did not exercise all three queues");
    gate();
    for (unsigned i = 0; i < queued.size(); ++i)
    {
        Wait(*target, queued[i]);
        const size_t p = 32 * 64 + 32;
        Check(queued[i]->Entity == expected[i]->Entity && queued[i]->Entity[p] == 301,
              "Queued probe changed picking coverage");
        for (unsigned c = 0; c < 3; ++c)
            Check(std::abs(queued[i]->Color[p][c] - expected[i]->Color[p][c]) < 1e-6f,
                  "Queued probe sampled a replacement generation");
    }
    Check(glm::length(expected[0]->Color[32 * 64 + 32] - expected[1]->Color[32 * 64 + 32]) > .01f &&
          glm::length(glm::vec3(expected[2]->Color[32 * 64 + 32])) < 1e-7f,
          "Local-only environments or disabled fallback were not distinguished");
    for (const auto &owner : owners)
        Check(owner.expired(), "Probe GPU generation was retained after completion");
    std::cout << "REFLECTION_LIFETIME queued=3 allocatedMetalBytes=" << allocation << " finalOwners=0\n";
}

void MeshLifetime(Hazel::MetalRendererAPI& backend, bool ambientOcclusion=false, bool shadows=false)
{
    using namespace Hazel;
    auto wideSpec=Specification();wideSpec.Width=8192;wideSpec.Height=1;
    auto wide=Texture2D::Create(wideSpec);std::vector<uint32_t> widePixels(8192,0xffffffff);
    wide->SetData(widePixels.data(),uint32_t(widePixels.size()*4));
    Check(std::dynamic_pointer_cast<MetalTexture2D>(wide)->Snapshot()->Texture->width()==8192,"Production sampled-texture extent was restricted to the old proof limit");
    auto project=Project::LoadCandidate(std::filesystem::absolute(
        "examples/RenderingReference/RenderingReference-Direct-PerspectivePBR.hproj"));
    auto assets=CreateRef<ProjectAssets>(project->GetAssetRoot());
    auto mesh=assets->Mesh("Native/Direct_v1/UnitCube.hmesh");Check(bool(mesh.Accepted),mesh.Error);
    std::weak_ptr<const MetalSceneSlice> generation;
    auto material=CreateRef<MaterialDefinition>();material->Model=MaterialModel::Unlit;
    auto second=CreateRef<MaterialDefinition>(*material);second->BaseColor={0,0,1,1};
    SceneSubmission frame;frame.Assets=assets;frame.Camera.Orthographic=true;
    frame.Presentation.AmbientOcclusion.Enabled=ambientOcclusion;
    frame.Presentation.Shadows.Enabled=shadows;
    if(shadows)frame.Light=SubmittedDirectional{glm::vec3(0,0,1),glm::vec3(1)};
    frame.Camera.Position={0,0,3};frame.Camera.ViewProjection=glm::ortho(-1.f,1.f,-1.f,1.f,-1.f,1.f);
    SubmittedMesh draw;draw.Geometry=mesh.Accepted;draw.Materials={material};draw.Picking=-2000000003;
    draw.SetWorld(glm::translate(glm::mat4(1),{-.5f,0,0})*glm::scale(glm::mat4(1),{.5f,1,1}));
    frame.Meshes={draw};draw.Materials={second};draw.Picking=2000000003;
    draw.SetWorld(glm::translate(glm::mat4(1),{.5f,0,0})*glm::scale(glm::mat4(1),{.5f,1,1}));frame.Meshes.push_back(draw);
    if(shadows)frame.ShadowCasters=frame.Meshes;
    auto target=Framebuffer::Create(TargetSpecification());SceneRenderView view;
    std::array<Ref<const FramebufferReadback>,3> results;
    struct QueueRelease { std::function<void()> Release; ~QueueRelease(){if(Release)Release();} } gate{backend.GateQueueForTesting()};
    for(size_t i=0;i<results.size();++i) {
        if (i == 1) {
            auto replacement = CreateRef<MeshAsset>(*mesh.Accepted);
            ++replacement->Generation;
            for (auto& vertex : replacement->Geometry.Vertices) vertex.Position.y *= .8f;
            replacement->Geometry.UpdateBounds();
            for (auto& item : frame.Meshes) item.Geometry = replacement;
            if (shadows) frame.ShadowCasters = frame.Meshes;
            draw.Geometry.reset();
            mesh.Accepted.reset();
            assets.reset();
            frame.Assets=CreateRef<ProjectAssets>(project->GetAssetRoot());
        }
        frame.LocalLights.resize(32*(i+1));
        for(size_t l=0;l<frame.LocalLights.size();++l){frame.LocalLights[l].Identity=l+1;frame.LocalLights[l].Incident=glm::vec3(float(i+1));}
        material->BaseColor={i==0?1.f:0.f,i==1?1.f:0.f,i==2?1.f:0.f,1};
        Begin(target,32,32);
        const auto before=RenderCommand::GetDrawSubmissionCount();
        SceneRenderer::Render(frame,view,target,[]{},[]{});
        Check(RenderCommand::GetDrawSubmissionCount()==before+2+(ambientOcclusion?2:0)+(shadows?8:0),"Indexed/prepass draw submissions were counted incorrectly");
        results[i]=Submit(target);Check(bool(results[i]),"Gated mesh submit unexpectedly busy");
        const auto current = backend.Device()->SceneForTesting().VerticesForTesting(frame.Meshes[0].Geometry.get());
        if (!i) generation=current;
        else Check(!generation.expired() && current.lock() != generation.lock(), "Pending geometry was overwritten");
    }
    frame.Meshes.clear();frame.Assets.reset();assets.reset();project.reset();mesh.Accepted.reset();
    Check(!generation.expired(),"Pending mesh generation escaped cache admission accounting");
    if(ambientOcclusion || shadows)view.Reset(); // Pending frames retain AO generations after view destruction.
    Renderer3D::Shutdown(); // Native draws own all shader/texture/uniform versions already captured.
    Check(backend.Observe()->Snapshot().InFlight==3,"Three mesh frames were not held by completion gate");
    gate.Release();gate.Release={};
    for(size_t i=0;i<results.size();++i) {
        Wait(*target,results[i]);
        Pixel(*results[i],8,16,{i==0?1.f:0.f,i==1?1.f:0.f,i==2?1.f:0.f,1},-2000000003,.25f);
        Pixel(*results[i],24,16,{0,0,1,1},2000000003,.25f);
    }
    target->Poll();
    Check(generation.expired(),"Completed mesh page reader did not retire");
    std::cout<<"PASS gated mesh/material/object versions, three pending frames, page retention and retirement\n";
}
}
int main(int argc, char** argv)
{
    try
    {
        Check(argc >= 3 && argc <= 5, "Usage: MetalRenderer2DQuadSmoke resource-root evidence-directory [texture-slots] [runtime-frames]");
        const auto output = std::filesystem::absolute(std::filesystem::u8path(argv[2]));
        std::filesystem::create_directories(output);
        auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
        Hazel::Log::Init();
        const auto root = std::filesystem::absolute(std::filesystem::u8path(argv[1]));
        Hazel::Resources::Configure({root, root, output / "user-data"});
        Hazel::RenderCommand::Configure(Hazel::RendererAPI::API::Metal);
        if (argc == 5 && std::string(argv[3]) == "--cooked-texture") {
            Hazel::RenderCommand::Init(Hazel::RendererSettings{});
            auto& api = static_cast<Hazel::MetalRendererAPI&>(Hazel::RenderCommand::Backend());
            CookedTextureChecks::Run(std::filesystem::absolute(std::filesystem::u8path(argv[4])),
                [&](const Hazel::Ref<Hazel::Texture2D>& texture) {
                auto version = std::static_pointer_cast<Hazel::MetalTexture2D>(texture)->Snapshot();
                auto* device = api.Device()->NativeDevice();
                const auto expected = texture->GetCookedStorage()->Format == Hazel::CookedTextureFormat::BC7 ?
                    (texture->GetSpecification().Encoding == Hazel::TextureEncoding::SRGB ?
                     MTL::PixelFormatBC7_RGBAUnorm_sRGB : MTL::PixelFormatBC7_RGBAUnorm) :
                    (texture->GetSpecification().Encoding == Hazel::TextureEncoding::SRGB ?
                     MTL::PixelFormatRGBA8Unorm_sRGB : MTL::PixelFormatRGBA8Unorm);
                Check(version->Texture->pixelFormat() == expected && version->Texture->mipmapLevelCount() == 5,
                      "Unexpected native Metal format or mip count");
                const char* code = R"(
                    #include <metal_stdlib>
                    using namespace metal;
                    kernel void checkMip(texture2d<float> image [[texture(0)]],
                                         sampler source [[sampler(0)]],
                                         device float4* result [[buffer(0)]],
                                         uint index [[thread_position_in_grid]]) {
                        result[index] = image.sample(source, float2(.5), level(float(index)));
                    })";
                NS::Error* error = nullptr;
                auto library = NS::TransferPtr(device->newLibrary(NS::String::string(code, NS::UTF8StringEncoding),
                                                                  nullptr, &error));
                Check(bool(library), "Cannot build Metal cooked texture probe");
                auto function = NS::TransferPtr(library->newFunction(NS::String::string("checkMip", NS::UTF8StringEncoding)));
                auto pipeline = NS::TransferPtr(device->newComputePipelineState(function.get(), &error));
                auto queue = NS::TransferPtr(device->newCommandQueue());
                std::array<std::array<float,4>,5> values{};
                auto buffer = NS::TransferPtr(device->newBuffer(sizeof(values), MTL::ResourceStorageModeShared));
                Check(pipeline && queue && buffer, "Cannot allocate Metal cooked texture probe");
                auto* command = queue->commandBuffer();
                auto* encoder = command->computeCommandEncoder();
                encoder->setComputePipelineState(pipeline.get());
                encoder->setTexture(version->Texture.get(), 0);
                encoder->setSamplerState(version->Sampler.get(), 0);
                encoder->setBuffer(buffer.get(), 0, 0);
                encoder->dispatchThreads({5, 1, 1}, {5, 1, 1});
                encoder->endEncoding();
                command->commit();
                version.reset(); // The submitted command retains its native resources.
                command->waitUntilCompleted();
                Check(command->status() == MTL::CommandBufferStatusCompleted, "Metal cooked sampling failed");
                std::memcpy(values.data(), buffer->contents(), sizeof(values));
                return values;
            });
            Hazel::RenderCommand::Shutdown();
            return 0;
        }
        const bool offscreenBenchmark = argc == 4 && std::string(argv[3]) == "--xegtao-offscreen-benchmark";
        const bool temporalBenchmark = argc == 4 && std::string(argv[3]) == "--taa-offscreen-benchmark";
        const bool edges = argc == 4 && std::string(argv[3]) == "--taa-edges";
        const bool msaaLifetime = argc == 4 && std::string(argv[3]) == "--opaque-msaa-lifetime";
        const bool fxTemporalLifetime = argc == 4 && std::string(argv[3]) == "--metalfx-temporal-lifetime";
        const bool fxLifetime = argc == 4 && std::string(argv[3]) == "--metalfx-lifetime";
        const bool spatialLifetime = msaaLifetime || fxTemporalLifetime || fxLifetime || (argc == 4 && std::string(argv[3]) == "--spatial-lifetime");
        const bool resolution = argc == 4 && std::string(argv[3]) == "--view-resolution";
        const bool spatial = argc == 4 && std::string(argv[3]) == "--spatial-reconstruction";
        const bool temporal = argc == 4 && std::string(argv[3]) == "--taa";
        const bool ao = argc == 4 && std::string(argv[3]) == "--xegtao";
        const bool compute = argc == 4 && std::string(argv[3]) == "--compute";
        const bool shadowTemporal = argc == 4 && std::string(argv[3]) == "--shadow-temporal-lifetime";
        const bool atlasTemporal = argc == 4 && std::string(argv[3]) == "--shadow-atlas-taa-lifetime";
        const bool atlasLifetime = argc == 4 && std::string(argv[3]) == "--shadow-atlas-lifetime";
        const bool shadows = argc == 4 && std::string(argv[3]) == "--shadows";
        const bool pointShadows = argc == 4 && std::string(argv[3]) == "--point-shadows";
        const bool pointLifetime = argc == 4 && std::string(argv[3]) == "--point-shadow-lifetime";
        const bool pointTemporalLifetime = argc == 4 && std::string(argv[3]) == "--point-shadow-taa-lifetime";
        const bool spotLifetime = argc == 4 && std::string(argv[3]) == "--spot-shadow-lifetime";
        const bool spotTemporalLifetime = argc == 4 && std::string(argv[3]) == "--spot-shadow-taa-lifetime";
        const bool spotShadows = argc == 4 && std::string(argv[3]) == "--spot-shadows";
        const bool localLights = argc == 4 && std::string(argv[3]) == "--local-lights";
        const bool reflectionProbes = argc == 4 && std::string(argv[3]) == "--reflection-probes";
        const bool multiscattering = reflectionProbes || pointShadows || pointLifetime || pointTemporalLifetime || atlasTemporal || atlasLifetime || shadowTemporal || shadows || spotShadows || spotLifetime || spotTemporalLifetime || localLights || (argc == 4 && std::string(argv[3]) == "--ggx-ms");
        const bool renderer3D = argc == 4 && std::string(argv[3]) == "--renderer3d-parity";
        Hazel::RendererSettings settings; settings.TextureSlots = argc >= 4 && !multiscattering && !renderer3D && !compute && !ao && !resolution && !spatial && !spatialLifetime && !temporal && !edges && !temporalBenchmark && !offscreenBenchmark ? uint32_t(std::stoul(argv[3])) : 4;
        Check(settings.TextureSlots == 2 || settings.TextureSlots == 4,"Fixture supports two or four texture slots");
        const auto runtimeFrames=argc==5?std::stoul(argv[4]):80UL;
        Check(runtimeFrames>=80 && runtimeFrames<=6000,"Runtime frame count must be 80..6000");
        const uint32_t firstDraws=settings.TextureSlots == 2 ? 3 : 1;
        Hazel::RenderCommand::Init(settings);
        auto& backend = static_cast<Hazel::MetalRendererAPI&>(Hazel::RenderCommand::Backend());
        auto observer = backend.Observe();
        auto framebuffer = Hazel::Framebuffer::Create(TargetSpecification());
        Check(bool(std::dynamic_pointer_cast<Hazel::MetalFramebuffer>(framebuffer)), "Factory did not return a production Metal framebuffer");
        Hazel::Renderer2D::Init();
        if (spatial) {
            TemporalLifetime(backend, false, bool(std::getenv("HAZEL_C4")), false, !std::getenv("HAZEL_C4"));
            framebuffer.reset();
            Hazel::Renderer2D::Shutdown();
            Hazel::RenderCommand::Shutdown();
            const auto state = observer->Snapshot();
            Check(state.Errors == 0 && state.ResourceBytes == 0 && state.AttachmentGenerations == 0,
                "Spatial reconstruction retirement failed");
            return 0;
        }
        if(ao || resolution || temporal || edges || temporalBenchmark || offscreenBenchmark) {
            const auto check=resolution?ViewResolutionQualification:edges&&std::getenv("HAZEL_F1_SAMPLE_MOTION")?SampleMotionQualification:edges?TemporalEdgeQualification:temporalBenchmark?TemporalAAOffscreenBenchmark:temporal?TemporalAAQualification:offscreenBenchmark?XeGTAOOffscreenBenchmark:XeGTAOQualification;
            check(output,[&](const auto& target) {
                auto result=Submit(target);Check(bool(result),"AO submit busy");Wait(*target,result);return result;
            });
            if(temporal || edges || resolution)TemporalLifetime(backend,false,resolution);
            else MeshLifetime(backend,true);
            framebuffer.reset();Hazel::Renderer2D::Shutdown();Hazel::RenderCommand::Shutdown();
            Check(observer->Snapshot().Errors==0 && observer->Snapshot().ResourceBytes==0 && observer->Snapshot().AttachmentGenerations==0,"AO retirement failed");
            std::cout << "PASS focused native scene qualification and retirement\n";return 0;
        }
        if (spatialLifetime) {
            if (msaaLifetime) TemporalLifetime(backend, false, true, true, false, 4);
            else if (fxTemporalLifetime) TemporalLifetime(backend, false, true, true);
            else SpatialLifetime(backend, fxLifetime);
            if (fxLifetime) SpatialSignals();
            framebuffer.reset(); Hazel::Renderer2D::Shutdown(); Hazel::RenderCommand::Shutdown();
            const auto state=observer->Snapshot();
            Check(!state.Errors && !state.ResourceBytes && !state.AttachmentGenerations,"Scaled frames leaked GPU ownership");
            return 0;
        }
        if (compute) {
            ComputeDependencies(backend, output);
            framebuffer.reset(); Hazel::Renderer2D::Shutdown(); Hazel::RenderCommand::Shutdown();
            const auto state = observer->Snapshot();
            Check(state.Submitted == 3 && state.Completed == 3 && state.ResourceBytes == 0 && state.Errors == 0 && state.AttachmentGenerations == 0, "Compute shutdown did not retire production resources");
            return 0;
        }
        if (multiscattering) {
            const auto lane = Hazel::FileSystem::GetEnvironmentPath("HAZEL_RAW_FORWARD");
            if (reflectionProbes && (lane == "lifetime" || lane == "msaa-lifetime"))
                RawPavilionLifetime(backend, output, lane == "msaa-lifetime");
            else if(atlasLifetime || atlasTemporal)ShadowAtlasLifetime(backend,atlasTemporal);
            else if (spotLifetime || spotTemporalLifetime) ShadowAtlasLifetime(backend, spotTemporalLifetime, Hazel::ShadowMapKind::Spot);
            else if (pointLifetime || pointTemporalLifetime) ShadowAtlasLifetime(backend, pointTemporalLifetime, Hazel::ShadowMapKind::Point);
            else if(shadowTemporal)TemporalLifetime(backend,true);
            else {
            (reflectionProbes?ReflectionProbeQualification:pointShadows?PointShadowQualification:spotShadows?SpotShadowQualification:shadows?DirectionalShadowQualification:localLights?LocalLightingQualification:MultiscatteringQualification)(output, [&](const auto& target) {
                const auto lane = Hazel::FileSystem::GetEnvironmentPath("HAZEL_RAW_FORWARD");
                if (lane == "timing" || lane == "basis-timing") {
                    target->Unbind();
                    auto result = std::static_pointer_cast<Hazel::MetalFramebuffer>(target)->SubmitForTiming();
                    Check(bool(result), "Raw forward timing submit busy");
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                    while (observer->Snapshot().InFlight) {
                        target->Poll();
                        Check(std::chrono::steady_clock::now() < deadline, "Raw forward timing completion timeout");
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    Check(observer->Snapshot().Errors == 0 && result->Color.empty(),
                        "Raw forward timing submission failed or read back color");
                    return result;
                }
                auto result = Submit(target);
                Check(bool(result), "3D submit busy");
                Wait(*target, result);
                return result;
            });
            if (reflectionProbes && Hazel::FileSystem::GetEnvironmentPath("HAZEL_REFLECTION_BENCHMARK") == "1")
            {
                using namespace Hazel;
                auto project = Project::LoadCandidate(FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT"));
                auto assets = CreateRef<ProjectAssets>(project->GetAssetRoot());
                const auto warm = assets->Environment("ReflectionStudy/Warm.henv").Accepted;
                const auto cool = assets->Environment("ReflectionStudy/Cool.henv").Accepted;
                Check(warm && cool, "Probe allocation fixture is missing");
                const auto device = backend.Device()->NativeDevice();
                const auto before = device->currentAllocatedSize();
                assets->RealizeReflectionProbe(warm);
                assets->RealizeReflectionProbe(cool);
                const auto after = device->currentAllocatedSize();
                Check(after > before, "No physical Metal probe allocation recorded");
                std::cout << "REFLECTION_ALLOCATION side=" << warm->Specular.Side
                          << " twoProbeMetalBytes=" << after - before << '\n';
            }
            if (reflectionProbes && Hazel::FileSystem::GetEnvironmentPath("HAZEL_REFLECTION_BENCHMARK").empty() &&
                Hazel::FileSystem::GetEnvironmentPath("HAZEL_REFLECTION_DIAGNOSTIC").empty())
                ReflectionProbeLifetime(backend);
            if (!spotShadows && !pointShadows && !reflectionProbes) MeshLifetime(backend,true,shadows);
            }
            framebuffer.reset();Hazel::Renderer2D::Shutdown();Hazel::RenderCommand::Shutdown();
            Check(observer->Snapshot().Errors==0 && observer->Snapshot().ResourceBytes==0 && observer->Snapshot().AttachmentGenerations==0,"GGX retirement failed");
            if (spotShadows || spotLifetime || spotTemporalLifetime) std::cout << "SPOT_RESOURCES peak=" << observer->Snapshot().PeakResourceBytes
                << " attachments=" << observer->Snapshot().PeakAttachmentBytes << " final=" << observer->Snapshot().ResourceBytes << '\n';
            if (pointShadows || pointLifetime || pointTemporalLifetime) std::cout << "POINT_RESOURCES peak=" << observer->Snapshot().PeakResourceBytes
                << " attachments=" << observer->Snapshot().PeakAttachmentBytes << " final=" << observer->Snapshot().ResourceBytes << '\n';
            if(shadows)std::cout<<"CSM_RESOURCES peak="<<observer->Snapshot().PeakResourceBytes<<" attachments="<<observer->Snapshot().PeakAttachmentBytes<<" final="<<observer->Snapshot().ResourceBytes<<'\n';
            return 0;
        }
        if (renderer3D) {
            Renderer3DParity(output, [&](const auto& target) {
                auto result = Submit(target); Check(bool(result), "3D submit busy"); Wait(*target, result); return result;
            });
            MeshLifetime(backend);
            framebuffer.reset();
            auto stoppedShader=backend.LoadShader("ForwardPBR");
            Hazel::Renderer2D::Shutdown(); Hazel::RenderCommand::Shutdown();
            Reject("shader binding after shutdown",[&]{stoppedShader->Bind();});stoppedShader.reset();
            Reject("vertex factory after shutdown",[]{Hazel::VertexBuffer::Create(64);});
            uint32_t index=0;
            Reject("index factory after shutdown",[&]{Hazel::IndexBuffer::Create(&index,1);});
            Reject("uniform factory after shutdown",[]{Hazel::UniformBuffer::Create(16,2);});
            Hazel::LightingImage cube;cube.Kind=Hazel::LightingImageKind::Background;cube.Side=1;cube.Mips={std::vector<float>(18,0)};
            Reject("cube factory after shutdown",[&]{Hazel::TextureCube::Create(cube);});
            Check(observer->Snapshot().Errors == 0 && observer->Snapshot().ResourceBytes == 0 && observer->Snapshot().AttachmentGenerations == 0, "3D retirement failed");
            std::cout << "PASS production Renderer3D captures, completion and retirement\n"; return 0;
        }
        Reject("duplicate quad initialization", [] { Hazel::Renderer2D::Init(); });
        Reject("unsupported attachment extent", [&] { Hazel::Framebuffer::Create(TargetSpecification(4097, 32)); });
        auto badProfile = TargetSpecification(); badProfile.Samples = 2;
        Reject("multisample framebuffer", [&] { Hazel::Framebuffer::Create(badProfile); });
        badProfile = TargetSpecification(); badProfile.SwapChainTarget = true;
        Reject("swapchain framebuffer", [&] { Hazel::Framebuffer::Create(badProfile); });
        badProfile = TargetSpecification(); badProfile.Attachments.Attachments[2].TextureFormat = Hazel::FramebufferTextureFormat::DEPTH24STENCIL8;
        Reject("unqualified depth format", [&] { Hazel::Framebuffer::Create(badProfile); });
        badProfile = TargetSpecification(); badProfile.Attachments.Attachments[0].TextureFormat = Hazel::FramebufferTextureFormat::RGBA16F;
        Reject("unqualified color format", [&] { Hazel::Framebuffer::Create(badProfile); });
        Reject("scene without target", [] { Hazel::Renderer2D::BeginScene(glm::mat4(1)); });
        auto texture = Hazel::Texture2D::Create(Specification());
        const std::array<uint32_t, 4> imageA{0xff0000ff, 0xff00ff00, 0xffff0000, 0xffffffff};
        const std::array<uint32_t, 4> imageB{0xffffff00, 0xffff00ff, 0xff00ffff, 0xff000000};
        const std::array<glm::vec4, 4> colorsA{{{1,0,0,1}, {0,1,0,1}, {0,0,1,1}, {1,1,1,1}}};
        const std::array<glm::vec4, 4> colorsB{{{0,1,1,1}, {1,0,1,1}, {1,1,0,1}, {0,0,0,1}}};
        auto transparent = imageA; transparent[0] = 0x000000ff;
        texture->SetData(transparent.data(), sizeof(transparent));
        texture->SetData(imageA.data(), sizeof(imageA));
        auto native = std::dynamic_pointer_cast<Hazel::MetalTexture2D>(texture);
        std::weak_ptr<const Hazel::MetalTextureVersion> oldA = native->Snapshot();
        const auto projection = glm::ortho(-2.f, 2.f, -2.f, 2.f, -1.f, 1.f);
        const auto cameraA = projection * glm::translate(glm::mat4(1), {-.5f, 0, 0});
        const auto cameraB = projection * glm::translate(glm::mat4(1), {.5f, 0, 0});
        const glm::vec4 tintA{2,.5f,.25f,1}, tintB{.5f,1,2,1}, clear{.125f,.25f,.5f,1};
        Begin(framebuffer, 32, 32, clear);
        Hazel::Renderer2D::BeginScene(cameraA);
        Hazel::Renderer2D::DrawQuad(Transform(-.5f, .5f), texture, 1, tintA, -123456789);
        Hazel::Renderer2D::EndScene();
        texture->SetData(imageB.data(), sizeof(imageB));
        std::weak_ptr<const Hazel::MetalTextureVersion> oldB = native->Snapshot();
        Hazel::Renderer2D::BeginScene(cameraB);
        Hazel::Renderer2D::DrawQuad(Transform(.5f, .5f), texture, 1, tintB, 123456789);
        Hazel::Renderer2D::EndScene();
        Hazel::Renderer2D::BeginScene(cameraA);
        Hazel::Renderer2D::DrawQuad(Transform(-.5f, -.5f), texture, 1, glm::vec4(1), 42); // Farther, rejected by depth.
        Hazel::Renderer2D::DrawQuad(Transform(-.5f, 2.f), texture, 1, glm::vec4(1), 43); // Before near plane, clipped.
        Hazel::Renderer2D::EndScene();
        texture->SetData(imageA.data(), sizeof(imageA)); // Must not replace either captured version.
        Check(!oldA.expired() && !oldB.expired(), "Captured texture versions retired before submission");
        auto numeric = Submit(framebuffer);
        Wait(*framebuffer, numeric);
        for (size_t y = 0; y < 32; ++y) for (size_t x = 0; x < 32; ++x)
        {
            if (y >= 4 && y < 28 && ((x >= 2 && x < 14) || (x >= 18 && x < 30)))
            {
                const bool left = x < 14;
                const auto local = x - (left ? 2 : 18);
                const size_t col = local < 6 ? 0 : 1, row = y < 16 ? 1 : 0;
                Pixel(*numeric, x, y, (left ? colorsA : colorsB)[row * 2 + col] * (left ? tintA : tintB), left ? -123456789 : 123456789, .25f);
            }
            else Pixel(*numeric, x, y, clear, -1, 1);
        }
        Check(framebuffer->ReadPixel(1, 3, 5) == -123456789 && framebuffer->ReadDepthPixel(3, 5) == .25f &&
            framebuffer->ReadColorPixel(0, 0, 0) == clear, "Factory virtual readback mismatch");
        Reject("integer attachment as color", [&] { framebuffer->ReadColorPixel(1, 0, 0); });
        Reject("negative readback coordinate", [&] { framebuffer->ReadPixel(1, -1, 0); });
        Reject("out-of-range readback coordinate", [&] { framebuffer->ReadDepthPixel(32, 0); });
        Reject("output encoding", [&] { framebuffer->EncodeOutput(); });
        Reject("compositing", [&] { framebuffer->CompositeWorldTo({}, 1); });
        Reject("outline", [&] { framebuffer->DrawEntityOutlineTo({}, 1, 1, glm::vec4(1)); });
        Check(oldA.expired() && oldB.expired(), "Completed draw versions were not retired");
        Save(*numeric, output / "nearest-camera-versions.bin");
        std::cout << "PASS nearest/camera/version/depth: 1024 pixels, two cameras and texture versions, exact signed IDs, HDR, far/near rejection\n";

        // Empty flush/end must not manufacture draws. Empty submission proves attachment clears.
        Hazel::Renderer2D::ResetStats();
        Hazel::Renderer2D::Flush();
        Begin(framebuffer, 32, 32, clear);
        Hazel::Renderer2D::BeginScene(glm::mat4(1));
        Hazel::Renderer2D::Flush(); Hazel::Renderer2D::EndScene();
        auto empty = Submit(framebuffer); Wait(*framebuffer, empty);
        for (size_t y = 0; y < 32; ++y) for (size_t x = 0; x < 32; ++x) Pixel(*empty, x, y, clear, -1, 1);
        Check(Hazel::Renderer2D::GetStats().DrawCalls == 0 && Hazel::Renderer2D::GetStats().UploadedBytes == 0,
            "Empty flush changed draw/upload statistics");

        auto second = Hazel::Texture2D::Create(Specification()); second->SetData(imageB.data(), sizeof(imageB));
        Begin(framebuffer, 32, 32);
        Hazel::Renderer2D::BeginOrderedScene(Hazel::Camera{}, glm::mat4(1));
        Reject("nested scene", [] { Hazel::Renderer2D::BeginScene(glm::mat4(1)); });
        auto invalid = glm::mat4(1); invalid[0][0] = std::numeric_limits<float>::quiet_NaN();
        Hazel::Renderer2D::DrawQuad(invalid, texture);
        Reject("invalid chunk flush", [] { Hazel::Renderer2D::Flush(); });
        Hazel::Renderer2D::DrawQuad(Transform(0,.9f,4,4),glm::vec4(1,0,1,1),876);
        Hazel::Renderer2D::DrawCircle(invalid,glm::vec4(1),1,.005f,877);
        Reject("atomic mixed chunk failure", [] { Hazel::Renderer2D::Flush(); });
        Hazel::Renderer2D::ResetStats();
        Hazel::Renderer2D::DrawQuad(Transform(-.5f, 0, 1, 1), texture, 1, glm::vec4(1), -2000000001);
        texture->SetData(imageB.data(), sizeof(imageB));
        Hazel::Renderer2D::DrawQuad(Transform(.5f, 0, 1, 1), texture, 1, glm::vec4(1), 2000000001);
        texture->SetData(imageA.data(), sizeof(imageA)); // both pending versions must survive until flush/completion
        // Equal-depth overlap: first submitted quad wins with LESS. Texture slot one is reused.
        Hazel::Renderer2D::DrawQuad(Transform(-.5f, 0, 1, 1), texture, 1, glm::vec4(.5f,.5f,.5f,1), 99);
        Hazel::Renderer2D::Flush(); Hazel::Renderer2D::Flush();
        auto stats = Hazel::Renderer2D::GetStats();
        Check(stats.QuadCount == 3 && stats.GeometryCount == 3 && stats.DrawCalls == firstDraws && stats.UploadedBytes == 768 &&
            stats.Flushes[size_t(Hazel::Renderer2D::FlushReason::External)] == 1,
            "Shared quad run did not coalesce, consume once, or account correctly");
        // A second run in the same scene must keep the earlier immutable vertex/camera/descriptor data.
        second->SetData(imageA.data(), sizeof(imageA)); // earlier right-hand run must still sample B
        Hazel::Renderer2D::DrawQuad(Transform(-.5f, .5f, 1, 1), second, 1, glm::vec4(1), 98);
        Hazel::Renderer2D::EndScene();
        stats = Hazel::Renderer2D::GetStats();
        Check(stats.QuadCount == 4 && stats.DrawCalls == firstDraws + 1 && stats.UploadedBytes == 1024 &&
            stats.Flushes[size_t(Hazel::Renderer2D::FlushReason::End)] == 1, "Second shared flush statistics mismatch");
        auto ordered = Submit(framebuffer); Wait(*framebuffer, ordered);
        for (size_t y = 0; y < 32; ++y) for (size_t x = 0; x < 32; ++x)
        {
            if (y >= 8 && y < 24)
            {
                const bool left = x < 16;
                const size_t col = (x % 16) < 8 ? 0 : 1, row = y < 16 ? 1 : 0;
                Pixel(*ordered, x, y, (left ? colorsA : colorsB)[row * 2 + col], left ? -2000000001 : 2000000001, .5f);
            }
            else Pixel(*ordered, x, y, glm::vec4(0), -1, 1);
        }
        Save(*ordered, output / "ordered-run.bin");
        std::cout << "PASS shared ordered runs: four quads, " << stats.DrawCalls << " draws/flushes, 1024 vertex bytes, equal-depth ordering; empty clears and rejected chunk recovery\n";
        // CPU shutdown discards unflushed work; reinitialization needs no font service.
        Begin(framebuffer, 32, 32);
        Hazel::Renderer2D::BeginScene(glm::mat4(1));
        Hazel::Renderer2D::DrawQuad(glm::mat4(1), texture);
        Hazel::Renderer2D::Shutdown(); framebuffer->Cancel();
        Reject("draw after shutdown", [&] { Hazel::Renderer2D::DrawQuad(glm::mat4(1), texture); });
        Hazel::Renderer2D::Init();

        // Full bounded chunk: automatic capacity flush uses all 32 vertices / 48 indices.
        Hazel::Renderer2D::ResetStats();
        Begin(framebuffer, 32, 32);
        Hazel::Renderer2D::BeginScene(glm::mat4(1));
        for (int q = 0; q < 8; ++q)
            Hazel::Renderer2D::DrawQuad(Transform(-.875f + q * .25f, 0, .25f, 1), texture, 1, glm::vec4(1), q % 2 ? -100-q : 100+q);
        for (int q = 8; q < 20001; ++q)
            Hazel::Renderer2D::DrawQuad(Transform(1000, 0, 1, 1), texture);
        Hazel::Renderer2D::EndScene();
        const auto capacityStats = Hazel::Renderer2D::GetStats();
        Check(capacityStats.DrawCalls == 2 && capacityStats.QuadCount == 20001 && capacityStats.UploadedBytes == 20001 * 256 &&
            capacityStats.Flushes[size_t(Hazel::Renderer2D::FlushReason::Capacity)] == 1, "Capacity flush/recovery statistics mismatch");
        auto capacity = Submit(framebuffer); Wait(*framebuffer, capacity);
        for (size_t y = 0; y < 32; ++y) for (size_t x = 0; x < 32; ++x)
        {
            if (y >= 8 && y < 24)
            {
                const int q = int(x / 4);
                Pixel(*capacity, x, y, colorsA[(y < 16 ? 2 : 0) + (x % 4 >= 2 ? 1 : 0)], q % 2 ? -100-q : 100+q, .5f);
            }
            else Pixel(*capacity, x, y, glm::vec4(0), -1, 1);
        }
        Save(*capacity, output / "capacity-run.bin");
        std::cout << "PASS full capacity run: 20001 quads, two draws, capacity flush preserves visible reference\n";

        // Nonconstant 2x2 texture with linear filtering: CPU bilinear oracle at pixel centers.
        auto linearSpec = Specification(true); linearSpec.Format = Hazel::ImageFormat::RGBA32F;
        auto linear = Hazel::Texture2D::Create(linearSpec); linear->SetData(colorsA.data(), sizeof(colorsA));
        Begin(framebuffer, 32, 32);
        Hazel::Renderer2D::BeginScene(glm::mat4(1));
        Hazel::Renderer2D::DrawQuad(Transform(0, 0, 1, 1), linear, 1, glm::vec4(1), -987654321);
        Hazel::Renderer2D::EndScene(); auto filtered = Submit(framebuffer); Wait(*framebuffer, filtered);
        Save(*filtered, output / "linear.bin");
        for (size_t y = 8; y < 24; ++y) for (size_t x = 8; x < 24; ++x)
        {
            const float u = (float(x) + .5f - 8) / 16, v = 1 - (float(y) + .5f - 8) / 16;
            const float a = std::clamp(u * 2 - .5f, 0.f, 1.f), b = std::clamp(v * 2 - .5f, 0.f, 1.f);
            const auto expected = glm::mix(glm::mix(colorsA[0], colorsA[1], a), glm::mix(colorsA[2], colorsA[3], a), b);
            Pixel(*filtered, x, y, expected, -987654321, .5f);
        }
        Save(*filtered, output / "linear.bin");
        std::cout << "PASS linear sampling: 256 pixels, clamp bilinear oracle\n";
        auto repeatSpec = Specification(); repeatSpec.WrapS = repeatSpec.WrapT = Hazel::TextureWrap::Repeat;
        auto repeat = Hazel::Texture2D::Create(repeatSpec); repeat->SetData(imageA.data(), sizeof(imageA));
        Begin(framebuffer, 32, 32);
        Hazel::Renderer2D::BeginScene(glm::mat4(1));
        Hazel::Renderer2D::DrawQuad(Transform(0, 0, 1, 1), repeat, 2, glm::vec4(1), -135791113);
        Hazel::Renderer2D::EndScene(); auto tiled = Submit(framebuffer); Wait(*framebuffer, tiled);
        for (size_t y = 8; y < 24; ++y) for (size_t x = 8; x < 24; ++x)
        {
            const float u = (float(x) + .5f - 8) / 8, v = 2 - (float(y) + .5f - 8) / 8;
            const size_t col = (u - std::floor(u)) < .5f ? 0 : 1, row = (v - std::floor(v)) < .5f ? 0 : 1;
            Pixel(*tiled, x, y, colorsA[row * 2 + col], -135791113, .5f);
        }
        Save(*tiled, output / "repeat.bin");
        std::cout << "PASS repeat sampling: 256 pixels, tiling factor two and repeat addressing\n";
        for (int frame = 0; frame < 12; ++frame)
        {
            Begin(framebuffer, 32, 32);
            Hazel::Renderer2D::BeginScene(glm::mat4(1));
            Hazel::Renderer2D::DrawQuad(Transform(0, 0, frame % 2 ? -1.f : 1.f, 1), texture, 1, glm::vec4(1), 1000 + frame);
            Hazel::Renderer2D::EndScene(); auto result = Submit(framebuffer); Wait(*framebuffer, result);
            Pixel(*result, 12, 12, colorsA[frame % 2 ? 3 : 2], 1000 + frame, .5f);
            Pixel(*result, 0, 0, glm::vec4(0), -1, 1);
        }
        Save(*numeric, output / "nearest-after-reuse.bin");
        // Production Scene -> SceneRenderer -> Renderer2D, using the same framebuffer factory.
        // Large asymmetric target crosses the old 32-pixel scalar-row limit.
        {
            auto scene = Hazel::CreateRef<Hazel::Scene>();
            scene->OnViewportResize(96, 64);
            auto camera = scene->CreateEntity("Integrated camera");
            camera.AddComponent<Hazel::CameraComponent>().Camera.SetOrthographic(2, -1, 1);
            auto entity = scene->CreateEntity("Integrated quad");
            auto& sprite = entity.AddComponent<Hazel::SpriteRendererComponent>();
            sprite.Source = Hazel::TextureSpriteSource{{}, 1, texture};
            texture->SetData(imageA.data(), sizeof(imageA));
            auto display = Hazel::Framebuffer::Create(TargetSpecification(96, 64));
            Hazel::SceneRenderView view;
            scene->OnRuntimeStart();
            auto renderScene = [&] {
                display->Bind(); display->Clear({.125f,.25f,.5f,1});
                scene->OnUpdateRuntime(0, &view, display);

                auto result = Submit(display); Wait(*display, result); return result;
            };
            auto first = renderScene();
            Check(first->Entity[32 * 96 + 48] == int(entity), "Integrated Scene lost signed entity identity");
            Check(first->Depth[32 * 96 + 48] == .5f, "Integrated Scene depth differs");
            camera.GetComponent<Hazel::TransformComponent>().Translation.x = .5f;
            texture->SetData(imageB.data(), sizeof(imageB));
            auto changed = renderScene();
            Check(first->Color != changed->Color && first->Entity != changed->Entity,
                "Camera/texture changes failed to reach Scene submission");
            scene->Presentation().SceneReferred = true;
            scene->Presentation().Exposure.CompensationStops = 1;
            auto hdr = renderScene();
            const auto center = 32 * 96 + 32;
            Check(hdr->Entity[center] == int(entity) && hdr->Depth[center] == changed->Depth[center],
                "World presentation must preserve exact IDs and world depth");
            // At this coordinate image B is yellow; exposure doubles linear radiance.
            auto neutral = [](glm::vec3 value) {
                float minimum = std::min(value.x, std::min(value.y, value.z));
                value -= minimum < .08f ? minimum - 6.25f * minimum * minimum : .04f;
                float maximum = std::max(value.x, std::max(value.y, value.z));
                if (maximum < .76f) return value;
                float compressed = 1 - .0576f / (maximum - .52f);
                return glm::mix(value * (compressed / maximum), glm::vec3(compressed), 1 - 1 / (1 + .15f * (maximum - compressed)));
            };
            const auto expected = neutral(glm::vec3(changed->Color[center]) * 2.f);
            for (int c = 0; c < 3; ++c) Check(std::abs(hdr->Color[center][c] - expected[c]) <= 1e-6f, "Integrated Neutral/exposure conversion differs");
            entity.AddComponent<Hazel::MeshRendererComponent>();
            scene->ValidateRendering(); // Empty optional mesh follows the shared scene contract.
            scene->OnRuntimeStop();
            std::cout << "PASS production Scene: camera/texture changes, 96x64, signed IDs, depth, Neutral exposure, shared optional mesh admission\n";
        }
        std::vector<Hazel::FramebufferReadback> metalParity;
        auto parityTarget = Hazel::Framebuffer::Create(TargetSpecification(128,128));
        for (unsigned phase = 0; phase < 4; ++phase) {
            Begin(parityTarget,128,128);
            Hazel::Renderer2D::ResetStats(); DrawRenderer2DParity(phase);
            auto result = Submit(parityTarget); Wait(*parityTarget,result);
            Save(*result,output / ("mixed-metal-" + std::to_string(phase) + ".bin"));
            metalParity.push_back(*result);
            if (phase < 3) {
            Pixel(*result,4,4,{.05f,.1f,.15f,.25f},-2147483647,1);
            Pixel(*result,16,20,{.525f,.05f,.075f,.625f},2147483647,1);
            Pixel(*result,17,19,{.2625f,.025f,.5375f,.8125f},2147483647,1);
            Pixel(*result,18,46,{.525f,.05f,.075f,.625f},2147483647,1);
            Pixel(*result,68,42,{.2625f,.525f,.0375f,.8125f},-2000000001,1);
            Pixel(*result,82,42,{.025f,.55f,.075f,.625f},-2000000001,1);
            } else Pixel(*result,64,64,{.25f,0,.5f,.75f},-2000000001,1);
            const auto measured = Hazel::Renderer2D::GetStats();
            Check(phase == 3 || measured.PrimitiveTransitions >= 4, "Mixed primitive order did not reach native runs");
            if (phase == 2) Check(measured.Flushes[size_t(Hazel::Renderer2D::FlushReason::Textures)] >= 2,
                "Reduced texture slots did not flush");
        }
        {
            const auto cases=Renderer2DLineCases();
            std::ofstream metadata(output/"line-cases.json");WriteRenderer2DLineCases(metadata,cases);
            Check(bool(metadata),"Cannot save native line metadata");
            for(size_t index=0;index<cases.size();++index) {
                const auto& c=cases[index];Begin(parityTarget,c.Extent,c.Extent);
                DrawRenderer2DLineCase(c);
                auto result=Submit(parityTarget);Wait(*parityTarget,result);
                Save(*result,output/("line-"+std::to_string(index)+".bin"));
            }
            std::cout<<"PASS native deterministic line captures: "<<cases.size()<<" (oracle is separate)\n";
        }
        parityTarget.reset();
        {
            auto project=Hazel::Project::LoadCandidate(std::filesystem::absolute("tests/fixtures/Renderer2D/Renderer2D.hproj"));
            Hazel::RuntimeSession session;
            session.Start(project,project->LoadScene(project->GetConfig().StartScene));
            Hazel::SceneRenderView runtimeView;
            std::ofstream timings(output/"runtime-cpu.csv");
            timings<<"width,height,frame,runtime_ms,submit_ms,draws,batches,geometry,upload_bytes,attachment_allocations,attachment_reuses,attachment_bytes,buffer_allocations,buffer_reuses,retained_buffer_bytes,serial\n";
            for(const auto extent : {glm::uvec2(1280,720),glm::uvec2(1920,1080)}) {
                auto display=Hazel::Framebuffer::Create(TargetSpecification(extent.x,extent.y));
                session.Resize(extent.x,extent.y);session.ResizeFramebuffer(extent.x,extent.y);
                session.SetRenderTarget(display);session.SetInput({-1,-1},false);
                for(unsigned frame=0;frame<runtimeFrames;++frame) {
                    display->Bind();display->Clear(session.GetScene()->Presentation().Background);
                    Hazel::Renderer2D::ResetStats();
                    const auto start=std::chrono::steady_clock::now();
                    // Headless fixture supplies device samples; real Application/Session::Update is qualified by MetalM1Smoke.
                    session.RouteUIInput(Hazel::GameUI::DeviceSample{},1.f/60,false);
                    session.GetScene()->OnUpdateRuntime(Hazel::Timestep(1.f/60),&runtimeView,display);
                    const auto encoded=std::chrono::steady_clock::now();
                    auto result=Submit(display);
                    const auto submitted=std::chrono::steady_clock::now();
                    Check(bool(result),"Serial runtime offscreen submission unexpectedly busy");
                    Wait(*display,result);
                    const auto counts=Hazel::Renderer2D::GetStats();const auto resources=observer->Snapshot();
                    uint32_t batches=0;for(auto count:counts.Flushes)batches+=count;
                    timings<<extent.x<<','<<extent.y<<','<<frame<<','
                        <<std::chrono::duration<double,std::milli>(encoded-start).count()<<','
                        <<std::chrono::duration<double,std::milli>(submitted-encoded).count()<<','
                        <<counts.DrawCalls<<','<<batches<<','<<counts.GeometryCount<<','<<counts.UploadedBytes<<','
                        <<resources.AttachmentAllocations<<','<<resources.AttachmentReuses<<','<<resources.AttachmentBytes<<','
                        <<resources.BufferAllocations<<','<<resources.BufferReuses<<','<<resources.ResourceBytes<<','<<result->Serial<<'\n';
                    if(frame+1==runtimeFrames)Save(*result,output/("runtime-"+std::to_string(extent.x)+"x"+std::to_string(extent.y)+".bin"));
                }
                FocusRenderer2DRuntimeUI(session);
                display->Bind();display->Clear(session.GetScene()->Presentation().Background);
                session.GetScene()->OnUpdateRuntime(Hazel::Timestep(0),&runtimeView,display);
                auto focused=Submit(display);Wait(*display,focused);
                Save(*focused,output/("runtime-focus-"+std::to_string(extent.x)+"x"+std::to_string(extent.y)+".bin"));
                session.CancelUIGestures();session.SetInput({-1,-1},false);
                session.SetRenderTarget({});
            }
            session.Stop();
        }

        {
            Hazel::SceneSubmission submission;
            submission.Presentation.SceneReferred=true;
            Hazel::SceneRenderView view;
            auto target=Hazel::Framebuffer::Create(TargetSpecification());
            target->Bind();target->Clear(glm::vec4(0));
            Reject("failed production pass",[&] {
                Hazel::SceneRenderer::Render(submission,view,target,[&] {
                    Hazel::Renderer2D::BeginScene(glm::mat4(1));
                    auto invalid=glm::mat4(1);invalid[0][0]=std::numeric_limits<float>::quiet_NaN();
                    Hazel::Renderer2D::DrawCircle(invalid,glm::vec4(1));
                    Hazel::Renderer2D::EndScene();
                },[] {});
            });
            Begin(target,32,32);
            Hazel::Renderer2D::BeginScene(glm::mat4(1));
            Hazel::Renderer2D::DrawQuad(glm::mat4(1),glm::vec4(1),-2147483647);
            Hazel::Renderer2D::EndScene();auto recovered=Submit(target);Wait(*target,recovered);
            Pixel(*recovered,16,16,glm::vec4(1),-2147483647,.5f);
        }
        texture->SetData(imageA.data(), sizeof(imageA));
        auto lifecycleGate = backend.GateQueueForTesting();
        std::array<std::weak_ptr<const Hazel::MetalTextureVersion>, 3> lifecycleVersions;
        lifecycleVersions[0] = native->Snapshot();
        auto resized = Hazel::Framebuffer::Create(TargetSpecification(32, 16));
        auto metalResized = std::dynamic_pointer_cast<Hazel::MetalFramebuffer>(resized);
        std::weak_ptr<const Hazel::MetalFramebufferAttachments> generationA = metalResized->Snapshot();
        Begin(resized, 32, 16, glm::vec4(.25f,.5f,2,1));
        resized->ClearAttachment(1, -2000000003);
        Reject("ambient offscreen clear", [] { Hazel::RenderCommand::Clear(); });
        Reject("ambient offscreen clear color", [] { Hazel::RenderCommand::SetClearColor(glm::vec4(1)); });
        Reject("ambient offscreen viewport", [] { Hazel::RenderCommand::SetViewport(0, 0, 1, 1); });
        Reject("resize during captured pass", [&] { resized->Resize(16, 32); });
        Reject("another framebuffer bind", [&] { framebuffer->Bind(); });
        Hazel::Renderer2D::BeginScene(glm::mat4(1));
        Reject("clear during active scene", [&] { resized->Clear(glm::vec4(1)); });
        Reject("unbind during active scene", [&] { resized->Unbind(); });
        Reject("cancel during active scene", [&] { resized->Cancel(); });
        Hazel::Renderer2D::DrawQuad(Transform(0, 0, 1, 1), texture, 1, glm::vec4(1), -2147483647);
        Hazel::Renderer2D::EndScene();
        Reject("clear after captured draws", [&] { resized->Clear(glm::vec4(1)); });
        resized->Unbind();
        framebuffer->Bind();
        Reject("prior generation read after bind", [&] { framebuffer->ReadPixel(1, 0, 0); });
        framebuffer->Unbind(); // two resource-owned CPU packets can coexist
        auto resizedA = resized->Submit(); framebuffer->Cancel();
        Reject("pending framebuffer read", [&] { resized->ReadPixel(1, 0, 0); });
        resized->Resize(16, 32); // gate remains closed: no global wait can be used here
        Check(!generationA.expired(), "Resize released a submitted attachment generation");
        Begin(resized, 16, 32, glm::vec4(2,.5f,.25f,1));
        resized->ClearAttachment(1, 2000000003);
        std::weak_ptr<const Hazel::MetalFramebufferAttachments> generationB = metalResized->Snapshot();
        texture->SetData(imageB.data(), sizeof(imageB));
        lifecycleVersions[1] = native->Snapshot();
        Hazel::Renderer2D::BeginScene(glm::mat4(1));
        Hazel::Renderer2D::DrawQuad(Transform(0, 0, 1, 1), texture, 1, glm::vec4(1), 2147483647);
        Hazel::Renderer2D::EndScene(); auto resizedB = Submit(resized);
        // A submitted generation is replaced on Bind; cancel this new unsubmitted pass.
        resized->Bind(); resized->Cancel();
        resized->Resize(8, 8); resized->Cancel();
        Reject("invalid resize", [&] { resized->Resize(0, 8); });
        Check(resized->GetSpecification().Width == 8 && resized->GetSpecification().Height == 8,
            "Failed resize changed the published specification");
        metalResized.reset(); resized.reset(); // destroy framebuffer with both old generations pending
        auto destroyed = Hazel::Framebuffer::Create(TargetSpecification(8, 8));
        auto metalDestroyed = std::dynamic_pointer_cast<Hazel::MetalFramebuffer>(destroyed);
        std::weak_ptr<const Hazel::MetalFramebufferAttachments> generationC = metalDestroyed->Snapshot();
        Begin(destroyed, 8, 8, glm::vec4(.125f,.25f,.5f,1));
        destroyed->ClearAttachment(1, std::numeric_limits<int32_t>::min());
        auto transient = Hazel::Texture2D::Create(Specification()); transient->SetData(imageA.data(), sizeof(imageA));
        lifecycleVersions[2] = std::dynamic_pointer_cast<Hazel::MetalTexture2D>(transient)->Snapshot();
        Hazel::Renderer2D::BeginScene(glm::mat4(1));
        Hazel::Renderer2D::DrawQuad(Transform(0, 0, 1, 1), transient, 1, glm::vec4(1), 2002);
        Hazel::Renderer2D::EndScene();
        auto destroyedResult = Submit(destroyed); transient.reset();
        metalDestroyed.reset(); destroyed.reset();
        Check(!generationA.expired() && !generationB.expired() && !generationC.expired(),
            "Framebuffer replacement/destruction released pending attachments");
        auto cancelled = Hazel::Framebuffer::Create(TargetSpecification(8, 8));
        std::weak_ptr<const Hazel::MetalFramebufferAttachments> cancelledGeneration =
            std::dynamic_pointer_cast<Hazel::MetalFramebuffer>(cancelled)->Snapshot();
        cancelled->Bind(); cancelled->Unbind();
        Check(!cancelled->Submit(), "Busy allocator unexpectedly reused by framebuffer");
        cancelled->Cancel(); cancelled.reset();
        Check(cancelledGeneration.expired(), "Cancelled unsubmitted attachments leaked");
        auto retry = Hazel::Framebuffer::Create(TargetSpecification(8, 8));
        Begin(retry, 8, 8, glm::vec4(.5f,.25f,.125f,1)); retry->ClearAttachment(1, -1900000001);
        retry->Unbind();
        Check(!retry->Submit(), "Expected a retained busy retry packet");
        Check(!resizedA->Completed && !resizedB->Completed && !destroyedResult->Completed,
            "Queue gate did not cover framebuffer lifecycle mutations");
        texture->SetData(imageA.data(), sizeof(imageA)); // release the mutable owner's B version
        for (const auto& version : lifecycleVersions) Check(!version.expired(), "Pending texture version released before completion");
        Check(observer->Snapshot().InFlight == 3, "Failed to gate all three M1 allocator slots");
        lifecycleGate();
        Wait(*framebuffer, resizedA); Wait(*framebuffer, resizedB); Wait(*framebuffer, destroyedResult);
        auto retried = retry->Submit();
        Check(bool(retried) && !retried->Completed, "Busy framebuffer packet could not be retried unchanged");
        std::weak_ptr<const Hazel::MetalFramebufferAttachments> retryGeneration =
            std::dynamic_pointer_cast<Hazel::MetalFramebuffer>(retry)->Snapshot();
        retry.reset();
        Check(!retryGeneration.expired(), "Destroying retried framebuffer released unretired attachments");
        auto shader = backend.LoadShader("Renderer2D_Quad"); std::weak_ptr<Hazel::Shader> shaderLifetime = shader; shader.reset();
        Hazel::Renderer2D::Shutdown();
        Hazel::RenderCommand::Shutdown();
        Check(retried->Completed && retryGeneration.expired(), "Shutdown failed to retire retried framebuffer");
        for (const auto& version : lifecycleVersions) Check(version.expired(), "Shutdown did not retire pending texture versions");
        Check(shaderLifetime.expired(), "Shader outlived completed backend cache shutdown");
        Reject("framebuffer factory after shutdown", [&] { Hazel::Framebuffer::Create(TargetSpecification()); });
        Reject("framebuffer resize after shutdown", [&] { framebuffer->Resize(8, 8); });
        Reject("framebuffer bind after shutdown", [&] { framebuffer->Bind(); });
        for (uint32_t y = 0; y < 8; ++y) for (uint32_t x = 0; x < 8; ++x)
            Pixel(*retried, x, y, glm::vec4(.5f,.25f,.125f,1), -1900000001, 1);
        Save(*retried, output / "busy-retry.bin");
        for (const auto& result : {resizedA, resizedB})
            for (uint32_t y = 0; y < result->Height; ++y) for (uint32_t x = 0; x < result->Width; ++x)
            {
                const bool first = result == resizedA;
                if (x >= result->Width / 4 && x < result->Width * 3 / 4 &&
                    y >= result->Height / 4 && y < result->Height * 3 / 4)
                    Pixel(*result, x, y, (first ? colorsA : colorsB)[(y < result->Height / 2 ? 2 : 0) + (x >= result->Width / 2 ? 1 : 0)],
                        first ? -2147483647 : 2147483647, .5f);
                else Pixel(*result, x, y, first ? glm::vec4(.25f,.5f,2,1) : glm::vec4(2,.5f,.25f,1),
                    first ? -2000000003 : 2000000003, 1);
            }
        for (uint32_t y = 0; y < 8; ++y) for (uint32_t x = 0; x < 8; ++x)
        {
            if (x >= 2 && x < 6 && y >= 2 && y < 6)
                Pixel(*destroyedResult, x, y, colorsA[(y < 4 ? 2 : 0) + (x >= 4 ? 1 : 0)], 2002, .5f);
            else Pixel(*destroyedResult, x, y, glm::vec4(.125f,.25f,.5f,1), std::numeric_limits<int32_t>::min(), 1);
        }
        Check(generationA.expired() && generationB.expired() && generationC.expired(),
            "Completed framebuffer generations did not retire");
        Save(*resizedA, output / "resize-a.bin"); Save(*resizedB, output / "resize-b.bin");
        Save(*destroyedResult, output / "destroyed-clear.bin");
        std::cout << "PASS factory framebuffer generations: gated resize/replacement/destruction/cancel, busy retry packet, asymmetric extents and signed clears\n";

        const auto final = observer->Snapshot();
        Check(final.BufferReuses > 100 && final.Errors == 0 && final.InFlight == 0 && final.Submitted == 32 + Renderer2DLineCases().size() + 2 * runtimeFrames && final.Completed == final.Submitted && final.PendingAtShutdown == 1 &&
            final.SlotReuses >= 22 && final.ResourceBytes == 0 && final.PeakResourceBytes <= 320 * 1024 * 1024 && final.PeakAllocatorBytes <= 16 * 1024 * 1024,
            "Frame retirement/reuse/accounting failed");
        std::ofstream metrics(output / "metrics.json");
        metrics << "{\"submitted\":" << final.Submitted << ",\"completed\":" << final.Completed << ",\"slotReuses\":" << final.SlotReuses
            << ",\"orderedQuads\":" << stats.QuadCount << ",\"orderedDraws\":" << stats.DrawCalls << ",\"orderedVertexBytes\":" << stats.UploadedBytes
            << ",\"peakInFlight\":" << final.PeakInFlight << ",\"pendingShutdown\":" << final.PendingAtShutdown << ",\"frameBytes\":" << final.ResourceBytes
            << ",\"peakFrameBytes\":" << final.PeakResourceBytes << ",\"bufferAllocations\":" << final.BufferAllocations << ",\"bufferReuses\":" << final.BufferReuses
            << ",\"peakAllocatorBytes\":" << final.PeakAllocatorBytes << ",\"errors\":" << final.Errors << "}\n";
        std::cout << "PASS: initialized shared Renderer2D quad flush, completed frames including independent line cases and authored world/UI and failure recovery, 12 successive submissions, one unretired shutdown and three gated lifecycle submissions, busy-slot rejection and exact CPU readback\n";
        return 0;
    }
    catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
}
