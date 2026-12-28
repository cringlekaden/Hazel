// Full target scene consumers on the native Metal renderer.
#include "Hazel.h"
#ifdef HZ_PLATFORM_MACOS
#include "Platform/macOS/Metal/MetalRendererAPI.h"
#include "Platform/macOS/Metal/MetalFramebuffer.h"
#include "Platform/macOS/Metal/MetalExposureMeter.h"
#include "Platform/macOS/Metal/MetalDevice.h"
#include "Platform/macOS/Metal/MetalScene.h"
#include "Platform/macOS/Metal/MetalEdgeProbe.h"
#include "Hazel/Renderer/Drawing/Renderer3D.h"
#include "Hazel/Renderer/RenderCommand.h"
#endif
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Core/OperationProgress.h"
#include <future>
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Assets/AssetData.h"
#include "Hazel/Scene/Scene.h"
#include "Hazel/Scene/Entity.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "Hazel/Renderer/Scene/ReflectionProbeCapture.h"
#include "Hazel/Renderer/Scene/RenderRevision.h"
#include <cstdlib>
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Project/Project.h"
#include <GLFW/glfw3.h>
#include <box2d/b2_body.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>
using namespace Hazel;
static void Check(bool value,const char* message) { if(!value) throw std::runtime_error(message); }
struct Fixture {
    std::filesystem::path Previous=std::filesystem::current_path();
    std::filesystem::path Directory=std::filesystem::temp_directory_path()/std::filesystem::u8path("hazel-scene-gpu-é-"+std::to_string(std::random_device{}()));
    Fixture() {
        Check(std::filesystem::create_directory(Directory),"Scene GPU isolation failed");
        std::filesystem::copy("assets",Directory/"assets",std::filesystem::copy_options::recursive);
    }
    ~Fixture() { std::error_code e; std::filesystem::current_path(Previous,e); std::filesystem::remove_all(Directory,e); }
};
static Ref<Framebuffer> SceneTarget()
{
    FramebufferSpecification spec;
    spec.Width = spec.Height = 256;
    spec.Attachments = {FramebufferTextureFormat::RGBA32F,
        FramebufferTextureFormat::RED_INTEGER, FramebufferTextureFormat::DEPTH32F};
    return Framebuffer::Create(spec);
}

static void Begin(const Ref<Framebuffer>& framebuffer)
{
    framebuffer->Bind();
    framebuffer->Clear({0, 0, 0, 0});
    framebuffer->ClearAttachment(1, -1);
}

static Ref<const FramebufferReadback> Finish(const Ref<Framebuffer>& target, const Scene& scene)
{
    Check(scene.RenderError().empty(), scene.RenderError().c_str());
    target->Unbind();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    Ref<const FramebufferReadback> frame;
    do {
        target->Poll();
        if (!frame) frame = target->Submit();
        if (frame && frame->Completed) break;
        std::this_thread::yield();
    } while (std::chrono::steady_clock::now() < deadline);
    Check(frame && frame->Completed, "Native scene readback timed out");
    Check(frame->Error.empty(), frame->Error.c_str());
    const auto pixels = size_t(frame->Width) * frame->Height;
    Check(frame->Width == 256 && frame->Height == 256 && frame->Entity.size() == pixels &&
        frame->Color.size() == pixels && frame->Depth.size() == pixels, "Incomplete scene attachments");
    return frame;
}

static void CheckScenePixels(const Ref<Scene>& scene, const FramebufferReadback& frame)
{
    Check(std::count(frame.Entity.begin(), frame.Entity.end(), -1) > 20, "Signed background ID missing");
    for (uint64_t uuid : {11, 12, 13})
    {
        const int entity = static_cast<uint32_t>(scene->GetEntityByUUID(uuid));
        Check(std::count(frame.Entity.begin(), frame.Entity.end(), entity) > 20,
            "Scene sprite/circle/text picking output missing");
        size_t colored = 0;
        const int channel = uuid == 11 ? 0 : uuid == 12 ? 2 : 1;
        for (size_t i = 0; i < frame.Entity.size(); ++i)
            if (frame.Entity[i] == entity && frame.Color[i][channel] > 20.f / 255.f &&
                frame.Color[i][channel] > frame.Color[i][(channel + 1) % 3])
                ++colored;
        Check(colored > 20, "Scene sprite/circle/text color output missing");
    }
}
static Ref<Scene> MakeScene(const std::filesystem::path& directory) {
    auto scene=CreateRef<Scene>(); scene->OnViewportResize(256,256);
    auto camera=scene->CreateEntityWithUUID(10,"Camera"); camera.AddComponent<CameraComponent>().Camera.SetOrthographic(4,-1,1);
    auto sprite=scene->CreateEntityWithUUID(11,u8"carré-é"); sprite.GetComponent<TransformComponent>().Translation={-1,0,0};
    auto& src=sprite.AddComponent<SpriteRendererComponent>(); src.Color={1,0,0,1};
    const auto texture=directory/"assets/textures"/std::filesystem::u8path("damier-é.png");
    std::filesystem::copy_file(directory/"assets/textures/Checkerboard.png",texture);
    const auto previous=std::filesystem::current_path();
    std::filesystem::current_path(directory/"assets");
    try { src.SetTexture(Texture2D::Create(std::filesystem::relative(texture,directory/"assets").generic_u8string()),2); }
    catch(...) { std::filesystem::current_path(previous); throw; }
    std::filesystem::current_path(previous);
    auto disk=scene->CreateEntityWithUUID(12,"Circle"); disk.GetComponent<TransformComponent>().Translation={1,0,0};
    disk.AddComponent<CircleRendererComponent>().Color={0,0,1,1};
    disk.AddComponent<Rigidbody2DComponent>().Type=Rigidbody2DComponent::BodyType::Dynamic;
    disk.AddComponent<CircleCollider2DComponent>();
    auto text=scene->CreateEntityWithUUID(13,"Text"); text.GetComponent<TransformComponent>().Translation={-0.6f,1,0};
    text.GetComponent<TransformComponent>().Scale={0.6f,0.6f,1};
    auto& tc=text.AddComponent<TextComponent>(); tc.TextString=u8"Hazel é"; tc.Kerning=0.1f; tc.LineSpacing=0.2f; tc.Color={0,1,0,1};
    return scene;
}
#ifdef HZ_PLATFORM_MACOS
// Digest complete readbacks, including signed identity and depth, across private builds.
static void C1Pixels(const char* label, const FramebufferReadback& frame)
{
    auto digest=[](const auto& pixels) {
        uint64_t h=14695981039346656037ull;
        const auto* bytes=reinterpret_cast<const unsigned char*>(pixels.data());
        for (size_t i=0; i<pixels.size()*sizeof(pixels[0]); ++i)
            h=(h^bytes[i])*1099511628211ull;
        return h;
    };
    std::cout<<"C1PIX "<<label<<" "<<std::hex<<digest(frame.Color)<<" "<<digest(frame.Entity)
             <<" "<<digest(frame.Depth)<<std::dec<<std::endl;
}
#endif

#ifdef HZ_PLATFORM_MACOS
static MetalRenderer2DFrame* C1Packet(const Ref<Framebuffer>&);
#endif
static void HierarchyPixels(const Ref<Framebuffer>& framebuffer) {
    auto scene=CreateRef<Scene>();scene->OnViewportResize(256,256);
    auto rig=scene->CreateEntityWithUUID(800,"Camera rig");rig.GetComponent<TransformComponent>().Translation={1,0,0};
    auto camera=scene->CreateEntityWithUUID(801,"Nested camera");camera.AddComponent<CameraComponent>().Camera.SetOrthographic(4,-1,1);
    scene->Reparent(camera,rig,TransformPolicy::KeepLocal);
    auto parent=scene->CreateEntityWithUUID(802,"Visual parent");parent.GetComponent<TransformComponent>().Translation={1.5f,0,0};
    auto child=scene->CreateEntityWithUUID(803,"Nested sprite");child.AddComponent<SpriteRendererComponent>().Color={1,0,0,1};child.GetComponent<TransformComponent>().Translation={.5f,0,0};
    scene->Reparent(child,parent,TransformPolicy::KeepLocal);scene->OnRuntimeStart();Begin(framebuffer);scene->OnUpdateRuntime(0, nullptr, framebuffer); Finish(framebuffer, *scene);
    Check(framebuffer->ReadPixel(1,192,128)==int(uint32_t(child)) && framebuffer->ReadPixel(1,128,128)==-1,"Nested sprite/camera world rendering or picking used local transforms");
    scene->OnRuntimeStop();
    auto body=scene->CreateEntityWithUUID(804,"Moving root body");body.AddComponent<Rigidbody2DComponent>().Type=Rigidbody2DComponent::BodyType::Dynamic;body.GetComponent<Rigidbody2DComponent>().GravityScale=0;
    auto follow=scene->CreateEntityWithUUID(805,"Visual follower");follow.AddComponent<SpriteRendererComponent>();follow.GetComponent<TransformComponent>().Translation={0,.75f,0};
    scene->Reparent(follow,body,TransformPolicy::KeepLocal);scene->OnRuntimeStart();
    static_cast<b2Body*>(body.GetComponent<Rigidbody2DComponent>().RuntimeBody)->SetLinearVelocity({2,0});
    Begin(framebuffer);scene->OnUpdateRuntime(.25f, nullptr, framebuffer);
    Ref<const FramebufferReadback> seed;
#ifdef HZ_PLATFORM_MACOS
    auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    std::weak_ptr<const MetalFramebufferAttachments> prior=C1Packet(framebuffer)->Attachments;
    {
        C1::Probe probe("seed",C1Packet(framebuffer));
        seed=Finish(framebuffer,*scene);
        probe.Finish();
    }
#else
    seed=Finish(framebuffer,*scene);
#endif
    Check(std::abs(glm::vec3(scene->GetWorldTransform(follow)[3]).x-.5f)<1e-4f && framebuffer->ReadPixel(1,96,176)==int(uint32_t(follow)),"Root Box2D motion did not propagate to visual descendant rendering");
    scene->OnRuntimeStop();
#ifdef HZ_PLATFORM_MACOS
    if (std::getenv("HAZEL_C1")) {
        C1Pixels("seed",*seed);
        const auto at=176u*256+96;
        Check(seed->Entity.at(at)>=0 && seed->Color.at(at).r>0 && seed->Depth.at(at)<1,"Missing prior sprite");
        const glm::vec4 clear{.125f,.25f,.75f,.5f};
        auto record=[&] {
            framebuffer->Bind();
            framebuffer->Clear(clear);
            framebuffer->ClearAttachment(1,-1);
        };
        if (std::getenv("HAZEL_C1_TRACE")) {
            record();
            const auto before=api.Observe()->Snapshot().Submitted;
            C1::Probe bad("discard",C1Packet(framebuffer),0,nullptr,true);
            framebuffer->Unbind();
            bool refused=false;
            try { framebuffer->Submit(); }
            catch (const std::invalid_argument& e) { refused=std::string(e.what())=="discarded-depth"; }
            Check(before==api.Observe()->Snapshot().Submitted,"Discard submitted");
            if (!refused) throw std::runtime_error(bad.failure ? bad.failure : "Expected discarded-depth");
        }
        record();
        Check(prior.lock()==C1Packet(framebuffer)->Attachments,"R01 needs actual attachment reuse");
        const auto priorStats=api.GraphStats();
        C1::Probe probe("clear",C1Packet(framebuffer));
        Ref<const FramebufferReadback> empty;
        if (std::getenv("HAZEL_C1_RESIZE")) {
            framebuffer->Unbind();
            empty=framebuffer->Submit();
            Check(empty && !empty->Completed,"Expected pending R01 reader");
            framebuffer->Resize(128,128);
            Check(!prior.expired(),"R01 released before Poll");
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
            while (!empty->Completed && std::chrono::steady_clock::now()<deadline) framebuffer->Poll();
            Check(empty->Completed && empty->Error.empty() && empty->Width==256 && empty->Height==256 &&
                  empty->Color.size()==65536 && empty->Depth.size()==65536 && empty->Entity.size()==65536 &&
                  prior.expired(),"R01 resize retirement");
            framebuffer->Resize(256,256);
            std::cout<<"PASS R01 generation survived resize and expired after Poll"<<std::endl;
        } else empty=Finish(framebuffer,*scene);
        probe.Finish();
        Check(empty->Serial==seed->Serial+1,"Abandoned frame advanced publication");
        for (size_t i=0; i<empty->Color.size(); ++i)
            Check(empty->Color[i]==clear && empty->Entity[i]==-1 && empty->Depth[i]==1.f,"R01 stale plane");
        C1Pixels("clear",*empty);
        const auto stats=api.GraphStats();
        Check(stats.Passes==priorStats.Passes+2 && stats.Edges==priorStats.Edges+3,
              "Missing clear readback graph dependencies");
        if (!C1::active) {
            record();
            framebuffer->Unbind();
            auto result=std::static_pointer_cast<MetalFramebuffer>(framebuffer)->SubmitForTiming();
            Check(result && api.GraphStats().Passes==stats.Passes+1 && api.GraphStats().Edges==stats.Edges,
                  "Empty frame should store without copying");
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
            while (api.Observe()->Snapshot().InFlight && std::chrono::steady_clock::now()<deadline)
                framebuffer->Poll();
            Check(result->Completed && !api.Observe()->Snapshot().InFlight && result->Color.empty() && result->Entity.empty() &&
                  result->Depth.empty(),"Unexpected empty-frame readback");
        }
    }
#endif
    std::cout<<"PASS: actual nested sprite/camera world position and picking, root physics motion/visual-child propagation\n";
}

static void WriteSolidTGA(const std::filesystem::path& path, uint8_t red, uint8_t blue)
{
    FileSystem::WriteFileAtomically(path, [red, blue](std::ostream& out) {
        const uint8_t header[] = {0,0,2,0,0,0,0,0,0,0,0,0,0,2,0,2,32,40};
        const std::vector<std::array<uint8_t, 4>> pixels(512 * 512, {blue, 0, red, 255});
        out.write(reinterpret_cast<const char*>(header), sizeof(header));
        out.write(reinterpret_cast<const char*>(pixels.data()), pixels.size() * 4);
    });
}

static void RetainedImagePixels(const Ref<ProjectAssets>& assets)
{
    // Copy only the diagnostic cube into the isolated project. The old
    // revision has never been realized when its source pixels are replaced.
    const auto reference = FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT");
    const auto native = assets->Root() / "Native";
    std::filesystem::create_directories(native);
    std::filesystem::copy(reference.parent_path() / "Assets/Native/Direct_v1", native / "Direct_v1",
                          std::filesystem::copy_options::recursive);
    auto scene = CreateRef<Scene>();
    scene->SetAssets(assets);
    auto cube = scene->CreateEntity();
    auto &binding = cube.AddComponent<MeshRendererComponent>();
    binding.Mesh = "Native/Direct_v1/UnitCube.hmesh";
    binding.Materials[7] = "color.hmat";
    MaterialDefinition color;
    color.Model = MaterialModel::Unlit;
    color.Textures[0].Image = "color.tga";
    FileSystem::WriteFileAtomically(assets->Root() / "color.hmat", [&](auto &out) { out << WriteMaterialText(color); });
    // Minification at the center of the 256px view must consume generated levels.
    static constexpr size_t imageLimit = 2 * 1024 * 1024;
    const auto publish = [&](uint8_t red, uint8_t blue) {
        WriteSolidTGA(assets->Root() / "source.tga", red, blue);
        const auto path = assets->Root() / "color.tga";
        const auto expected = std::filesystem::exists(path) ? AssetHash(ReadAssetBytes(path, imageLimit)) : std::string{};
        assets->ImportTexture(assets->Root() / "source.tga", "color.tga", expected);
        return scene->SealRenderScene();
    };
    auto first = publish(255, 0);
    const auto oldBytes = ReadAssetBytes(assets->Root() / "color.tga",imageLimit);
    const auto epoch = assets->Epoch();
    bool canceled = false, excluded = false;
    {
        OperationProgress::Scope cancel([&](const std::string& stage, size_t, size_t) {
            if (stage != "Publishing validated texture") return;
            // A competing project instance cannot publish through the active lease.
            auto writer = std::async(std::launch::async,[root = assets->Root()] {
                try {
                    ProjectAssets other(root);
                    other.ImportTexture(root / "source.tga","color.tga",AssetHash(ReadAssetBytes(root / "color.tga",imageLimit)));
                } catch (const std::exception& e) {
                    return std::string(e.what()).find("Another import") != std::string::npos;
                }
                return false;
            });
            excluded = writer.get();
            throw std::runtime_error("Cancel image publication");
        });
        try { publish(0,255); }
        catch (const std::runtime_error& e) { canceled = std::string(e.what()) == "Cancel image publication"; }
    }
    Check(excluded && canceled && assets->Epoch() == epoch &&
          ReadAssetBytes(assets->Root() / "color.tga",imageLimit) == oldBytes &&
          scene->SealRenderScene()->Images.at("color.tga").Value == first->Images.at("color.tga").Value,
          "Competing publication or cancellation mutated the accepted image");
    auto second = publish(0, 255);
    const auto& pinned = second->Images.at("color.tga").Value;
    const auto pendingSnapshot = pinned->Snapshot;
    Check(scene->SealRenderScene()->Images.at("color.tga").Value == pinned, "Repeated image snapshot");
    std::filesystem::path fallback;
    {
        AcceptedImage copy(pinned->Snapshot, 1, false);
        fallback = copy.Snapshot;
        Check(!copy.Cloned && ReadAssetBytes(fallback,imageLimit) == ReadAssetBytes(pinned->Snapshot,imageLimit),
              "Full snapshot copy changed bytes");
        std::cout << "Snapshot clone=" << pinned->Cloned << " logical=" << pinned->Bytes
                  << " fallback=" << copy.Bytes << '\n';
    }
    Check(!std::filesystem::exists(fallback.parent_path()), "Snapshot fallback directory leaked");
    Check(first->Images.at("color.tga").Handle == second->Images.at("color.tga").Handle &&
          first->Instances.front()->Draw.Appearance != second->Instances.front()->Draw.Appearance,
          "Image replacement lost logical identity or reused appearance history");
    const auto snapshot = first->Images.at("color.tga").Value->Snapshot;
    auto target = SceneTarget();
    SceneRenderView view;
    const auto record = [&](const Ref<const RenderRevision> &root) {
        SceneCameraView camera;
        camera.Position = {0, 0, 3};
        camera.View = glm::translate(glm::mat4(1), -camera.Position);
        camera.Projection = glm::perspective(glm::radians(45.f), 1.f, .1f, 10.f);
        camera.ViewProjection = camera.Projection * camera.View;
        Begin(target);
        SceneRenderer::Render(SceneRenderer::ProjectView(root, camera, {256,256}), view, target, [] {}, [] {});
    };
    const auto render = [&](const Ref<const RenderRevision> &root) {
        record(root);
        const auto frame = Finish(target, *scene);
        Check(frame->Entity[128*256+128] == int(entt::entity(cube)), "Wrong versioned cube pick");
        return frame->Color[128*256+128];
    };
#ifdef HZ_PLATFORM_MACOS
    auto& backend = static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    const auto before = backend.GraphStats();
    record(second);
    target->Cancel();
    Check(backend.GraphStats().MipWrites == before.MipWrites, "Canceled producer escaped");
#endif
    const auto blue = render(second), red = render(first);
    Check(red.r > .9f && red.b < .01f && blue.b > .9f && blue.r < .01f, "Mixed image versions");
    first.reset();
    Check(!std::filesystem::exists(snapshot), "Released revision retained private image file");
#ifdef HZ_PLATFORM_MACOS
    target->Poll();
    const auto idle = backend.GraphStats();
    Check(idle.CreatedImages == before.CreatedImages + 2 && idle.MipWrites == before.MipWrites + 2 &&
          idle.Edges >= before.Edges + 2 && idle.Barriers >= before.Barriers + 2,
          "Missing graph producer or duplicate realization");
    auto resume = backend.GateQueueForTesting();
    std::array<Ref<const FramebufferReadback>,3> readers;
    Ref<const RenderRevision> third;
    try {
        for (auto& reader : readers) {
            record(second);
            target->Unbind();
            reader = target->Submit();
            Check(bool(reader) && !reader->Completed, "Expected three pending scene submissions");
        }
        third = publish(255,0);
        second.reset();
        Check(!std::filesystem::exists(pendingSnapshot), "GPU readers retained CPU image snapshots");
        record(third);
        target->Unbind();
        Check(!target->Submit(), "Busy slot reused");
        target->Cancel(); // committed prefix survives cancellation of the new packet
        target->Poll();
        Check(backend.GraphStats().LiveImages > idle.LiveImages && backend.GraphStats().CreatedImages == idle.CreatedImages + 1,
              "Lost old version or duplicated pending texture");
    } catch (...) { resume(); throw; }
    resume();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for (const auto& reader : readers) {
        while (!reader->Completed && std::chrono::steady_clock::now() < deadline) target->Poll();
        Check(reader->Completed && reader->Error.empty() && reader->Color.at(128*256+128).b > .9f,
              "Pending image reader observed replacement");
    }
    Check(render(third).r > .9f && readers[0]->Color.at(128*256+128).b > .9f,
          "Completed slot reuse invalidated CPU readback");
    const auto capturePath = third->Images.at("color.tga").Value->Snapshot;
    third.reset();
    scene->Presentation().SceneReferred = true;
    auto capture = CreateScope<ReflectionProbeCapture>(scene, glm::vec3(0,0,3), 128);
    scene->SetAssets(CreateRef<ProjectAssets>(assets->Root()));
    target->Poll();
    const auto captureBytes = backend.GraphStats().LiveImages - before.LiveImages;
    Check(captureBytes == idle.LiveImages - before.LiveImages && std::filesystem::exists(capturePath),
          "Extended capture lost its image");
    capture.reset();
    target->Poll();
    Check(!std::filesystem::exists(capturePath), "Canceled capture retained an image");
    const auto stats = backend.GraphStats();
    Check(stats.LiveImages == before.LiveImages && backend.Observe()->Snapshot().InFlight == 0,
          "Orphaned image realization or submission");
    std::cout << "PASS image graph pending=3 canceled=2 live=" << stats.LiveImages << " peak=" << stats.Peak
              << " capture=" << captureBytes << " created=" << stats.CreatedImages-before.CreatedImages << " hits=" << stats.Reused-before.Reused
              << " uploaded=" << stats.Uploaded-before.Uploaded << " passes=" << stats.Passes-before.Passes
              << " resources=" << stats.Resources-before.Resources << " edges=" << stats.Edges-before.Edges
              << " barriers=" << stats.Barriers-before.Barriers << " registration_us=" << stats.RegisterUS-before.RegisterUS
              << " compile_us=" << stats.CompileUS-before.CompileUS << " lower_us=" << stats.LowerUS-before.LowerUS << " lookup_us=" << stats.LookupUS-before.LookupUS
              << " realization_us=" << stats.RealizeUS-before.RealizeUS << '\n';
#endif
    std::cout << "PASS: late Metal realization of replaced image, signed pick and snapshot release\n";
}

static void RevisionViews(const Ref<ProjectAssets>& assets)
{
    auto scene = CreateRef<Scene>();
    scene->SetAssets(assets);
    auto &settings = scene->Presentation();
    settings.SceneReferred = settings.TemporalAA = true;
    settings.Background = {.25f, .125f, .5f, 1.f};
    const auto root = scene->SealRenderScene();
    SceneRenderView views[2];
    auto target = SceneTarget();
    auto record = [&](unsigned i) {
        SceneCameraView camera;
        camera.Identity = i + 1;
        auto frame = SceneRenderer::ProjectView(root, camera, {256, 256});
        Begin(target);
        SceneRenderer::Render(frame, views[i], target, [] {}, [] {});
    };
    record(0);
    Finish(target, *scene);
    const auto submitted = views[0].Temporal.Submitted;
    Check(submitted && submitted->load(), "First view missing committed history");
    record(1);
    target->Cancel();
    Check(views[1].Temporal.Submitted && !views[1].Temporal.Submitted->load() &&
          views[0].Temporal.Submitted == submitted && views[0].Temporal.Phase == 1,
          "Canceled view published history or changed its sibling");
    record(1);
    Finish(target, *scene);
    Check(views[1].Temporal.Phase == 1 && views[1].Temporal.ResetHistory &&
          views[1].Temporal.Submitted->load() && views[0].Temporal.Submitted == submitted &&
          scene->PublishedRenderScene() == root, "Independent view lineage failure");

    ReflectionProbeCapture capture(scene, {}, 128);
    bool changed = false;
    while (!capture.Advance()) {
        if (capture.FacesComplete() && !changed) {
            settings.Background = {1, 0, 0, 1};
            scene->SealRenderScene();
            changed = true;
        }
        std::this_thread::yield();
    }
    const auto &pixels = capture.Image().Mips.front();
    Check(changed && pixels.size() == 6 * 128 * 128 * 3, "Incomplete capture");
    for (size_t i = 0; i < pixels.size(); ++i)
        Check(pixels[i] == root->Presentation.Background[i % 3], "Live edit leaked into a capture face");
    std::cout << "PASS: independent committed/canceled views and six pinned HDR faces\n";
}

static void SkeletalPixels(const char *path)
{
    auto framebuffer = SceneTarget();
    auto project = Project::LoadCandidate(std::filesystem::u8path(path));
    Check(bool(project), "Could not load skeletal fixture project");
    auto scene = project->LoadScene(project->GetConfig().StartScene);
    scene->OnViewportResize(256, 256);
    // Freeze raster sample positions for the stationary actor comparison.
    scene->Presentation().TemporalAA = false;
    scene->OnRuntimeStart();
    SceneRenderView view;
    auto first = scene->GetEntityByUUID(105), second = scene->GetEntityByUUID(205);
    Check(first && second, "Skeletal fixture requires two analytic strips");
    auto &firstClock = scene->AnimationTransport(first);
    auto &secondClock = scene->AnimationTransport(second);
    firstClock.Playing = false;
    secondClock.Playing = false;
    const auto visibleCoverage = [](const FramebufferReadback& frame, int expectedID) {
        size_t visible = 0;
        for (size_t i = 0; i < frame.Entity.size(); ++i)
            if (frame.Entity[i] == expectedID && frame.Depth[i] >= 0.f && frame.Depth[i] < 1.f &&
                frame.Color[i].r > frame.Color[i].g)
                ++visible;
        return visible;
    };
    const auto draw = [&] {
        Begin(framebuffer);
        scene->OnUpdateRuntime(0.f, &view, framebuffer);
        const auto frame = Finish(framebuffer, *scene);
        const int id = static_cast<uint32_t>(first);
        Check(visibleCoverage(*frame, id) > 50, "Skeletal depth, color and signed ID coverage did not agree");
        Check(std::count(frame->Entity.begin(), frame->Entity.end(), -1) > 50, "Skeletal signed clear ID missing");
        auto invalid = *frame;
        for (size_t i = 0; i < invalid.Entity.size(); ++i)
            if (invalid.Entity[i] == id) invalid.Depth[i] = 1.f;
        Check(visibleCoverage(invalid, id) == 0, "Coverage accepted cleared depth for selected pixels");
        std::replace(invalid.Entity.begin(), invalid.Entity.end(), id, -1);
        invalid.Depth = frame->Depth;
        Check(visibleCoverage(invalid, id) == 0, "Coverage accepted clear IDs for deformed pixels");
        return frame->Entity;
    };
    auto a = draw();
    const auto retained = scene->PublishedRenderScene();
    firstClock.Time = .75;
    ++firstClock.Discontinuity;
    auto b = draw();
    const auto current = scene->PublishedRenderScene();
    for (const auto &actor : retained->Instances) {
        if (actor->Draw.Identity != 105 && actor->Draw.Identity != 205) continue;
        auto updated = current->Resolve(actor->Draw.Instance);
        Check(updated && (actor->Draw.Identity == 105 ?
            updated->Draw.Posed != actor->Draw.Posed : updated->Draw.Posed == actor->Draw.Posed),
            "Published pose isolation failed");
    }
    const auto firstID = static_cast<int>(static_cast<uint32_t>(first));
    const auto secondID = static_cast<int>(static_cast<uint32_t>(second));
    size_t moving = 0, stationary = 0;
    for (size_t i = 0; i < a.size(); ++i)
    {
        if ((a[i] == firstID) != (b[i] == firstID))
            ++moving;
        if (a[i] == secondID)
        {
            Check(b[i] == secondID, "Second character changed pose with the first");
            ++stationary;
        }
    }
    Check(moving > 50 && stationary > 50, "Skeletal positions and signed picking coverage did not render");
    scene->OnRuntimeStop();
    Check(!scene->PublishedRenderScene() && scene->RenderEpoch() != current->SceneIdentity,
          "Stop retained a live renderer incarnation");
    std::cout << "PASS: skeletal Metal picking coverage changed " << moving
              << " pixels; second character retained " << stationary << " pixels\n";
}

class ReloadLayer : public Layer {
public:
    ReloadLayer(const std::filesystem::path& app,const std::filesystem::path& target,bool& detached,Ref<ScriptClass>& external)
        : m_App(app),m_Target(target),m_Detached(detached),m_External(external) {}
    void OnAttach() override {
        m_Scene=CreateRef<Scene>(); auto entity=m_Scene->CreateEntityWithUUID(300,"Reload");
        entity.AddComponent<ScriptComponent>().ClassName="Migration.SceneProbe";
        m_Scene->OnRuntimeStart(); m_Previous=ScriptEngine::GetEntityScriptInstance(300);
        m_Previous->SetFieldValue<double>("Precise",17.5);
        // Atomic replacement exercises the real watcher -> Application queue flow.
        auto replacement=m_Target; replacement += ".tmp";
        std::filesystem::copy_file(m_App,replacement);
        std::filesystem::rename(replacement,m_Target);
        m_Started=std::chrono::steady_clock::now();
    }
    void OnUpdate(Timestep) override {
        m_Scene->OnUpdateRuntime(0);
        if(!m_Previous->IsValid()) {
            auto current=ScriptEngine::GetEntityScriptInstance(300);
            Check(current && current->GetFieldValue<double>("Precise")==17.5,"Queued assembly reload lost live fields");
            m_External=current->GetScriptClass();
            Application::Get().Close();
        } else Check(std::chrono::steady_clock::now()-m_Started<std::chrono::seconds(5),"Automatic queued assembly reload timed out");
    }
    void OnDetach() override {
        Check(ScriptEngine::IsInitialized(),"Application destroyed CoreCLR before scene-owning layers");
        m_Scene->OnRuntimeStop(); m_Scene.reset(); m_Previous.reset(); m_Detached=true;
    }
private:
    std::filesystem::path m_App,m_Target;
    bool& m_Detached;
    Ref<ScriptClass>& m_External;
    Ref<Scene> m_Scene;
    Ref<ScriptInstance> m_Previous;
    std::chrono::steady_clock::time_point m_Started;
};
#ifdef HZ_PLATFORM_MACOS
#include "../fixtures/ShaderEvaluation/Metal.h"

#include "RayChecks.h"
#include "StillJobChecks.h"
#include "PathChecks.h"
#include "ScenePopulation.h"
#include "ShadowRevisionChecks.h"
static MetalRenderer2DFrame* C1Packet(const Ref<Framebuffer>& target)
{
    return ShadowPacketCheck::Recorded(target).get();
}

static void PosedShadowRevisions(const std::filesystem::path& directory)
{
    const auto project = FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT");
    const auto folder = directory / "PosedShadow";
    // The analytic strip has no UV chart. Put its two-joint animation on
    // the textured witness triangle in the private fixture before sealing.
    ShaderEval::Fixture fixture(folder, project.parent_path()/"Assets/Native/Direct_v1", [](GeometryData& g) {
        const auto assets = FileSystem::GetEnvironmentPath("HAZEL_TEST_SKELETAL_PROJECT").parent_path()/"Assets";
        const auto manifest = ReadImport(assets/"Characters/Analytic/Import.himport");
        for (const auto& mesh : manifest.Meshes) {
            auto rig = ReadGeometry(assets/mesh.Geometry);
            if (!rig.Skeleton) continue;
            g.SkeletalBytes = std::move(rig.SkeletalBytes);
            g.LoadSkeletalPayload();
            break;
        }
        Check(g.Skeleton && g.Skeleton->Info().Joints.size()==2, "Missing analytic two-joint clip");
        for (auto& v : g.Vertices) {
            v.Joints.x = v.UV.x > .5f ? 0u : 1u;
            v.Weights.x = 1;
        }
    });
    auto& scene = *fixture.SceneData;
    scene.DestroyEntity(scene.GetEntityByUUID(102));
    auto actor = scene.GetEntityByUUID(101);
    actor.GetComponent<TransformComponent>().Scale = {-1,.85f,1};
    scene.Presentation().Shadows.Enabled = true;
    scene.Presentation().Shadows.Resolution = 256;
    scene.CreateEntity("Sun").AddComponent<DirectionalLightComponent>().Intensity = 4;
    SceneCameraView camera;
    camera.Position = {0,0,3};
    camera.Orthographic = true;
    camera.View = glm::translate(glm::mat4(1),-camera.Position);
    camera.Projection = glm::ortho(-2.5f,2.5f,-2.5f,2.5f,.1f,6.f);
    camera.ViewProjection = camera.Projection * camera.View;
    auto& api = static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    auto target = SceneTarget();
    struct Sample {
        MetalImageLease Image;
        SceneSlice Vertices;
        Ref<const FramebufferReadback> Forward, Atlas;
    };
    std::shared_ptr<const MetalFramebufferAttachments> previous;
    auto render = [&](const ShaderEval::Root& root, bool right, const char* label, bool inject=false, bool redirect=false) {
        const auto& mesh = ShaderEval::Draw(root,0);
        const auto& image = *root->Images.at("front.tga").Value;
        auto frame = SceneRenderer::ProjectView(root,camera,{256,256});
        frame.Debug = SurfaceView::Direct;
        frame.LinearLightingInspection = true;
        SceneRenderView view;
        Begin(target);
        SceneRenderer::Render(frame,view,target,[]{},[]{});
        auto parent = ShadowPacketCheck::Recorded(target);
        auto shadow = parent->ShadowSource;
        Check(mesh.Posed && parent->Draws.size()==1 && shadow && shadow->Draws.size()==4,
              "Expected one posed receiver and four caster draws");
        shadow->Readback = true;
        shadow->Result = std::make_shared<FramebufferReadback>();
        shadow->Result->Width = shadow->Width;
        shadow->Result->Height = shadow->Height;
        shadow->CompletedDepth.resize(shadow->Width * shadow->Height);
        C1::Probe probe(label,parent.get(),root->Serial,inject?previous.get():nullptr);
        if (redirect) {
            // Keep the draw count and generation, but lose the third required tile.
            shadow->Draws[2].Raster.Viewport = shadow->Draws[1].Raster.Viewport;
            const auto before = api.Observe()->Snapshot().Submitted;
            target->Unbind();
            bool refused = false;
            try { target->Submit(); }
            catch (const std::invalid_argument& e) { refused = std::string(e.what()) == "Directional cascade coverage"; }
            Check(refused && before == api.Observe()->Snapshot().Submitted,"Missing cascade submitted");
            std::cout << "PASS missing directional tile rejected before commit" << std::endl;
            return Sample{};
        }
        if (inject) {
            Check(previous && previous!=shadow->Attachments && previous->Width==shadow->Width &&
                  previous->Height==shadow->Height && previous->DepthRecording,"Need distinct retained atlas");
            const auto before=api.Observe()->Snapshot().Submitted;
            target->Unbind();
            bool refused=false;
            try { target->Submit(); }
            catch (const std::invalid_argument& e) { refused=std::string(e.what())=="Directional atlas binding"; }
            Check(refused && before==api.Observe()->Snapshot().Submitted,"Stale atlas submitted");
            return Sample{};
        }
        auto forward = Finish(target,scene);
        probe.Finish();
        if (previous && !C1::active) {
            bool refused = false;
            try { (void)parent->DirectionalBinding(previous->Targets[2].get()); }
            catch (const std::invalid_argument& e) { refused = std::string(e.what()) == "Directional atlas binding"; }
            Check(refused && previous->Width == shadow->Width && previous->Height == shadow->Height &&
                  previous->DepthRecording,"Accepted stale directional binding");
        }
        previous=shadow->Attachments;
        shadow->Complete();
        if (C1::active) probe.Log("atlasCPU","depthPixels=%zu",shadow->Result->Depth.size());
        PathChecks::SkinVertices(api,root);
        auto stream = api.Device()->SceneForTesting().VerticesForTesting(mesh.Posed.get()).lock();
        const auto& binding = parent->Draws.front().Textures[0];
        Check(binding && binding->Image && binding->Image->ID.Scope==image.Scope &&
              binding->Image->ID.Slot==image.Slot && binding->Image->ID.Content==image.Version,
              "Forward did not bind the accepted mask");
        auto checkDraw = [&](const MetalRenderer2DDraw& draw) {
            const auto& texture = draw.Textures[0];
            Check(texture && texture->Image==binding->Image && texture->Texture.get()==binding->Image->Backing &&
                  draw.Scene.Instance.lock().get()==root->Resolve(mesh.Instance) && draw.Scene.Vertices==stream &&
                  draw.MeshVertices.get()==stream->Storage->Backing && draw.Scene.Indices==parent->Draws.front().Scene.Indices,
                  "Posed shadow lost the accepted mask, instance or geometry backing");
        };
        checkDraw(parent->Draws.front());
        for (const auto& draw : shadow->Draws) checkDraw(draw);

        // The two UV interiors exchange coverage on replacement. Project
        // the CPU pose into the forward target and each independent tile.
        const auto& vertices = mesh.GeometryForDraw().Vertices;
        const auto cascades = FitDirectionalShadows(frame);
        for (float u : {.2f,.65f}) {
            const bool covered = (u>.5f)==right;
            const auto p = mesh.World * glm::vec4((.85f-u)*vertices[0].Position +
                u*vertices[1].Position + .15f*vertices[2].Position,1);
            auto sample = [&](const FramebufferReadback& pixels, const glm::mat4& vp, unsigned tile) {
                const auto clip = vp*p;
                const auto uvz = glm::vec3(clip)/clip.w*.5f+.5f;
                const auto x = (tile%2)*256 + unsigned(uvz.x*256);
                const auto y = (tile/2)*256 + unsigned(uvz.y*256);
                const auto depth = pixels.Depth.at(y*pixels.Width+x);
                if (C1::active && tile==0 && pixels.Width==512)
                    probe.Log("depth","tile=0 x=%u y=%u covered=%d actual=%.9g projected=%.9g",x,y,int(covered),depth,uvz.z);
                Check(covered ? std::abs(depth-uvz.z)<.0001f : depth==1.f, "Posed mask depth mismatch");
            };
            sample(*forward,camera.ViewProjection,0);
            for (unsigned i=0; i<4; ++i) sample(*shadow->Result,cascades.VP[i],i);
        }
        std::cout << "Posed shadow mask=" << image.Version << " image=" << binding->Image->Physical
                  << " vertices=" << stream->Storage->Physical << " cascades=4" << std::endl;
        return Sample{binding->Image,stream,forward,shadow->Result};
    };
    const auto a = scene.SealRenderScene();
    const auto first = render(a,true,"first");
    FileSystem::WriteFileAtomically(folder/"left.tga",[](auto& out) {
        const unsigned char header[] = {0,0,2,0,0,0,0,0,0,0,0,0,16,0,16,0,32,40};
        out.write(reinterpret_cast<const char*>(header),18);
        for (int i=0; i<256; ++i) {
            out.put(char(255)); out.put(char(255)); out.put(char(255));
            out.put(char(i%16<8 ? 255 : 0));
        }
    });
    fixture.Assets->ImportTexture(folder/"left.tga","front.tga",AssetHash(ReadAssetBytes(folder/"front.tga",4096)));
    const auto b = scene.SealRenderScene();
    scene.AnimationTransport(actor).Time = .75;
    const auto c = scene.SealRenderScene();
    std::filesystem::remove(folder/"front.tga");
    const auto changed = render(b,false,"mask");
    if (std::getenv("HAZEL_C1") && std::getenv("HAZEL_C1_TRACE")) render(c,false,"stale",true);
    else render(c,false,"redirect",false,true);
    const auto moved = render(c,false,"moved");
    const auto replay = render(a,true,"replay");
    if (std::getenv("HAZEL_C1"))
        for (auto* sample : {&first,&changed,&moved,&replay}) {
            C1Pixels("atlas",*sample->Atlas);
            C1Pixels("forward",*sample->Forward);
        }
    Check(first.Image!=changed.Image && first.Vertices==changed.Vertices &&
          changed.Image==moved.Image && changed.Vertices!=moved.Vertices &&
          first.Atlas->Depth!=changed.Atlas->Depth && changed.Atlas->Depth!=moved.Atlas->Depth &&
          first.Forward->Entity!=changed.Forward->Entity && changed.Forward->Entity!=moved.Forward->Entity,
          "Mask and pose controls failed to vary independently");
    Check(replay.Image==first.Image && replay.Vertices==first.Vertices && replay.Atlas->Depth==first.Atlas->Depth &&
          replay.Forward->Entity==first.Forward->Entity && replay.Forward->Depth==first.Forward->Depth,
          "Retained posed mask changed after replacement");
    std::cout << "PASS posed shadow mask replacement, independent pose and retained replay after unlink\n";
}

static void MaskedReference(const std::filesystem::path& directory)
{
    auto reference=FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT");
    ShaderEval::Fixture fixture(directory/"Mask",reference.parent_path()/"Assets/Native/Direct_v1");
    SceneCameraView camera;
    camera.Position={0,0,3};
    camera.Orthographic=true;
    camera.View=glm::translate(glm::mat4(1),-camera.Position);
    camera.Projection=glm::ortho(-1.f,1.f,-1.f,1.f,.1f,10.f);
    camera.ViewProjection=camera.Projection*camera.View;
    auto target=SceneTarget();
    SceneRenderView view;
    auto& backend = static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    FramebufferSpecification spec;
    spec.Width = spec.Height = 256;
    spec.Attachments = {FramebufferTextureFormat::DEPTH32F};
    auto depth = std::dynamic_pointer_cast<MetalFramebuffer>(Framebuffer::Create(spec));
    const auto initial = backend.GraphStats();
    for(bool edit : {false,true}) {
        if(edit) fixture.Publish(1,true);
        auto root=fixture.SceneData->SealRenderScene();
        Begin(target);
        auto submission=SceneRenderer::ProjectView(root,camera,{256,256});
        submission.Debug=SurfaceView::BaseColor;
        if (!edit) {
            target->Cancel();
            for (int fault=0; fault<3; ++fault) {
                auto stale = submission;
                auto& mesh = stale.Meshes.at(0);
                if (fault==0) ++mesh.Instance.Generation;
                if (fault==1) ++mesh.Bindings.at(0).Slot;
                if (fault==2) ++mesh.Topology.Content;
                Begin(target);
                bool rejected=false;
                try { Renderer3D::Render(stale,false,false,true); }
                catch (const std::invalid_argument&) { rejected=true; }
                target->Cancel();
                Check(rejected,"Stale scene correspondence reached encoding");
            }
            Begin(target);
            Renderer3D::Render(submission,false,false,true);
            target->Unbind();
            const auto serial = backend.Observe()->Snapshot().Submitted;
            backend.Device()->SetCriticalMemoryPressureForTesting(true);
            bool rejected=false;
            try { target->Submit(); }
            catch (const MetalMemoryAdmissionError&) { rejected=true; }
            backend.Device()->SetCriticalMemoryPressureForTesting(false);
            Check(rejected && serial==backend.Observe()->Snapshot().Submitted,"Incomplete scene page was submitted");
            std::cout << "PASS stale instance, material slot, topology and pressure rejection before commit\n";
            Begin(target);
        }
        SceneRenderer::Render(submission,view,target,[]{},[]{});
        auto frame=Finish(target,*fixture.SceneData);
        if (!edit) {
            auto& api = RenderCommand::Backend();
            RayRequest inspection;
            inspection.Revision = root;
            inspection.Domain = RayDomain::GeometryOnly;
            inspection.Rays.push_back({{-.375,-.75,1},{0,0,-1},0,4});
            auto batch = api.InspectRays(inspection);
            RayChecks::Wait(api,batch,"after-raster-geometry-only");
            Check(!batch->Metrics.UploadedBytes && batch->Resolve(0,*root).Instance.Draw.Identity==101,
                  "Ray consumer duplicated raster streams or confused geometric and masked hits");
            api.ReleaseAcceleration();
        }
        RayRequest surface;
        surface.Domain=RayDomain::Surface;
        surface.Revision=root;
        for (int x : {80,176})
            surface.Rays.push_back({{(x+.5)/128-1,32.5/128-1,3},{0,0,-1},.1f,10,255,RayMode::Closest,{1.f/128,0,-1}});
        auto result=backend.InspectRays(surface);
        RayChecks::Wait(backend,result,"raster-mask-surface");
        Check(!result->Metrics.UploadedBytes && !result->Metrics.ImageUploads && !result->Metrics.MaterialUploads,
              "Ray inspection duplicated raster records");
        for (unsigned i=0;i<2;++i) {
            const auto pixel=32*256+80+i*96;
            Check(result->Resolve(i,*root).Instance.Draw.Picking==frame->Entity.at(pixel) &&
                  glm::length(glm::vec3(result->Surfaces[i].Base)-glm::vec3(frame->Color.at(pixel)))<.001f,
                  "Matched raster/ray masked base or pick mismatch");
        }
        backend.ReleaseAcceleration();
        const int y=32;
        Check(frame->Entity.at(y*256+80)==ShaderEval::Draw(root,1).Picking &&
              frame->Entity.at(y*256+176)==ShaderEval::Draw(root,0).Picking &&
              frame->Entity.at(224*256+128)==-1,"Qualified renderer masked override picks");
        Check(std::abs(frame->Color.at(y*256+80).r-ShaderEval::Red(1,edit))<.001f &&
              frame->Color.at(y*256+176).r==1.f,"Qualified renderer masked base colors");
        Begin(target);
        Renderer3D::Render(submission, false, false, true);
        const auto motion = Finish(target, *fixture.SceneData);
        Check(motion->Entity == frame->Entity && motion->Depth == frame->Depth,
              "MotionPBR masked UV1 coverage, signed IDs or depth differ from ForwardPBR");
        depth->Bind();
        depth->Clear({});
        Renderer3D::Render(submission,false,true);
        depth->Unbind();
        auto pixels = depth->SubmitDepthForTesting();
        const auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while (pixels && !pixels->Completed && std::chrono::steady_clock::now()<deadline) depth->Poll();
        Check(pixels && pixels->Completed && pixels->Error.empty() && pixels->Depth == frame->Depth,
              "DepthPBR masked UV and depth differ from ForwardPBR");
        auto stats = backend.GraphStats();
        Check(stats.Streams == initial.Streams+2 && stats.GeometryHits >= initial.GeometryHits+10,
              "Masked override duplicated geometry between consumers");
        std::cout << "Scene geometry=" << stats.GeometryBytes-initial.GeometryBytes
                  << " hits=" << stats.GeometryHits-initial.GeometryHits << " records=" << stats.Records-initial.Records
                  << " kept=" << stats.RecordHits-initial.RecordHits << " bytes=" << stats.RecordBytes-initial.RecordBytes
                  << " descriptors=" << stats.DescriptorBytes-initial.DescriptorBytes
                  << " images=" << stats.Images-initial.Images << " samplers=" << stats.Samplers-initial.Samplers
                  << " registration_us=" << stats.RegisterUS-initial.RegisterUS << " compile_us=" << stats.CompileUS-initial.CompileUS
                  << " scene_us=" << stats.SceneUS-initial.SceneUS << " encoding_us=" << stats.EncodeUS-initial.EncodeUS << '\n';
        std::cout << "Masked reference red=" << frame->Color.at(y*256+80).r << "/" << frame->Color.at(y*256+176).r << '\n';
    }
    MetalCoverageTable table{};
    table.Images[0] = MTL::ResourceID{7};
    table.Samplers[0] = MTL::ResourceID{9};
    for (int fault=0; fault<4; ++fault) {
        glm::ivec4 indices(0);
        if (fault<3) indices[fault]=1;
        bool rejected=false;
        try { table.Validate(indices,0,1,1,MTL::ResourceID{7},MTL::ResourceID{fault==3 ? 8ull : 9ull}); }
        catch (const std::invalid_argument&) { rejected=true; }
        Check(rejected,"Wrong row, image, sampler index or physical binding admitted");
    }
    // One physical image under two independent sampling states. UV1 maps
    // outside the unit square. Clamp sees the opaque edge, repeat sees a hole.
    for (bool clamp : {true,false}) {
        auto back = ReadMaterial(fixture.Assets->Root()/"back.hmat");
        back.Textures[0].Image = "front.tga";
        back.Textures[0].Coordinates.Offset.x = .5f;
        back.Textures[0].S = clamp ? TextureWrap::ClampToEdge : TextureWrap::Repeat;
        FileSystem::WriteFileAtomically(fixture.Assets->Root()/"back.hmat",[&](auto& out){ out << WriteMaterialText(back); });
        fixture.Assets->Reload("back.hmat");
        auto root = fixture.SceneData->SealRenderScene();
        const auto before = backend.GraphStats();
        Begin(target);
        Renderer3D::Render(SceneRenderer::ProjectView(root,camera,{256,256}),false,false,true);
        auto result = Finish(target,*fixture.SceneData);
        const auto s = backend.GraphStats();
        Check(s.Images-before.Images==1 && s.Samplers-before.Samplers==(clamp ? 2u : 1u) &&
              result->Entity.at(32*256+80)==(clamp ? ShaderEval::Draw(root,1).Picking : -1),
              "Independent image/sampler lookup failed");
        auto vertices = backend.Device()->SceneForTesting().VerticesForTesting(root->Instances.front()->Draw.Geometry.get()).lock();
        Check(bool(vertices),"Published scene page expired");
        GPU::Graph graph;
        graph.Resources.push_back({vertices->Storage,GPU::Origin::Host,vertices->Storage->Native->length()});
        graph.Resources.back().References.push_back(1);
        graph.Passes.push_back({"incomplete reach",GPU::Operation::Graphics,
            {{0,{vertices->Offset,vertices->Bytes},GPU::Access::Read,GPU::Stage::Vertex,GPU::Usage::Vertex}}, {}, true});
        bool rejected=false;
        try { std::move(graph).Compile(vertices->Storage->Device,0); }
        catch (const std::invalid_argument& e) { rejected=std::string(e.what()).find("undeclared indirect")!=std::string::npos; }
        Check(rejected,"Missing indirect target escaped graph validation");
    }
    auto& transform = fixture.SceneData->GetEntityByUUID(101).GetComponent<TransformComponent>();
    const auto start = backend.GraphStats();
    SceneRenderView views[2];
    for (int step=0; step<4; ++step) {
        transform.Translation.x = .05f*step;
        auto root = fixture.SceneData->SealRenderScene();
        if (step==2) continue;
        for (int index=0; index<2; ++index) {
            if (index==1 && step==1) continue;
            camera.Identity = index+1;
            auto submission=SceneRenderer::ProjectView(root,camera,{256,256});
            submission.Presentation.TemporalAA=true;
            auto& history=views[index].Temporal;
            if (step==3) {
                const auto& draws=history.Previous.Meshes;
                auto last=std::find_if(draws.begin(),draws.end(),[](auto& item){return item.Identity==101;});
                Check(last!=draws.end() && last->World[3].x==(index ? 0.f : .05f),"Skipped view lost correspondence");
            }
            Begin(target);
            SceneRenderer::Render(submission,views[index],target,[]{},[]{});
            Finish(target,*fixture.SceneData);
            Check(history.Submitted && history.Submitted->load(),"Moving view not committed");
        }
    }
    auto end=backend.GraphStats();
    Check(end.Streams==start.Streams && end.CreatedImages==start.CreatedImages,"Transform edit rebuilt geometry or images");
    std::cout << "PASS independent sampler, graph rejection, views=2 skipped=1 moving_records=" << end.Records-start.Records
              << " kept=" << end.RecordHits-start.RecordHits << " upload=" << end.RecordBytes-start.RecordBytes
              << " scene_us=" << end.SceneUS-start.SceneUS << " encode_us=" << end.EncodeUS-start.EncodeUS << '\n';
    // Force a page break in a draw with two independent maps. At each
    // pixel, R identifies the image, G distinguishes clamp from repeat.
    auto grid = CreateRef<Scene>();
    grid->SetAssets(fixture.Assets);
    grid->Presentation().SceneReferred = true;
    const auto mesh = fixture.SceneData->GetEntityByUUID(101).GetComponent<MeshRendererComponent>().Mesh;
    const auto folder = fixture.Assets->Root();
    std::array<int,40> ids;
    for (int i=0; i<40; ++i) {
        auto entity = grid->CreateEntityWithUUID(200+i,"page");
        ids[i] = int(entt::entity(entity));
        auto& pose = entity.GetComponent<TransformComponent>();
        pose.Scale = {.125f,.125f,1};
        pose.Translation = {-.875f+.25f*(i%8),-.875f+.25f*(i/8),0};
        MaterialDefinition material;
        const auto stem = "page"+std::to_string(i);
        for (int role : {0,4}) {
            auto& map = material.Textures[role];
            map.Image = stem+"-"+std::to_string(role)+".tga";
            map.Min = map.Mag = TextureFilter::Nearest;
            map.S = (i+role/4)%2 ? TextureWrap::ClampToEdge : TextureWrap::Repeat;
            map.Coordinates.Offset.x = 1;
            FileSystem::WriteFileAtomically(folder/"pixel.tga",[&](auto& out){
                const unsigned char header[] = {0,0,2,0,0,0,0,0,0,0,0,0,2,0,1,0,32,40};
                out.write(reinterpret_cast<const char*>(header),18);
                for (int texel : {0,1}) {
                    out.put(char(role ? 255 : 0));
                    out.put(char(255*texel));
                    out.put(char(50+5*i));
                    out.put(char(255));
                }
            });
            fixture.Assets->ImportTexture(folder/"pixel.tga",map.Image,"");
        }
        auto& binding = entity.AddComponent<MeshRendererComponent>();
        binding.Mesh = mesh;
        binding.Materials[7] = stem+".hmat";
        FileSystem::WriteFileAtomically(folder/binding.Materials[7],[&](auto& out){ out << WriteMaterialText(material); });
    }
    auto batch = SceneRenderer::ProjectView(grid->SealRenderScene(),camera,{256,256});
    batch.Debug = SurfaceView::BaseColor;
    const auto beforeGrid = backend.GraphStats();
    Begin(target);
    Renderer3D::Render(batch,false);
    auto pixels = Finish(target,*grid);
    auto afterGrid = backend.GraphStats();
    Check(afterGrid.DescriptorPages-beforeGrid.DescriptorPages == 3 &&
          afterGrid.Images-beforeGrid.Images == 83 && afterGrid.Samplers-beforeGrid.Samplers >= 6,
          "Incomplete forward descriptor reach across overflow");
    for (int i=0; i<40; ++i) {
        const auto pixel = (32*(i/8)+8)*256+32*(i%8)+8;
        const float red = std::pow(((50+5*i)/255.f+.055f)/1.055f,2.4f);
        auto color = pixels->Color.at(pixel);
        Check(pixels->Entity.at(pixel)==ids[i] && std::abs(color.r-red)<.002f && color.g==float(i%2) && !color.b,
              "Image or sampler remapped across a forward page boundary");
    }
    std::cout << "PASS 40 forward overrides, 80 images, alternating wrap, 3 pages, 2 switches\n";
    std::cout << "PASS qualified masked scene overrides and replacement\n";
}
#endif
#ifdef HZ_PLATFORM_MACOS
#include "DaylightGraphChecks.h"
#include "AmbientGraphChecks.h"

static int CameraGraphChecks()
{
    auto& api = static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    auto target = SceneTarget();
    target->Resize(321,183);
    SceneSubmission scene;
    scene.Assets = CreateRef<ProjectAssets>(
        FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT").parent_path()/"Assets");
    const auto cube = scene.Assets->Mesh("Native/Direct_v1/UnitCube.hmesh");
    Check(bool(cube.Accepted),"Missing camera mesh");
    auto light = CreateRef<MaterialDefinition>();
    light->BaseColor = {0,0,0,1};
    light->Emissive = glm::vec3(1);
    SubmittedMesh card;
    card.Geometry = cube.Accepted;
    card.Materials = {light};
    card.Identity = card.Picking = 7;
    scene.Meshes = {card};
    scene.FrameSeconds = 1.f/60;
    scene.Presentation.SceneReferred = true;
    scene.Presentation.TemporalAA = false;
    scene.Presentation.AmbientOcclusion.Enabled = false;
    scene.Presentation.ScreenReflections.Enabled = false;
    scene.Presentation.Bloom.Enabled = false;
    scene.Presentation.Exposure.Mode = ExposureMode::Automatic;
    scene.Presentation.Exposure.IncludeSky = false;
    scene.Camera.Physical = PhysicalCamera{};
    scene.Camera.Physical->FocusDistance = 1;
    scene.Camera.Physical->Aperture = 1.8f;
    scene.Camera.Projection = glm::perspective(glm::radians(40.f),321.f/183.f,.1f,50.f);
    scene.Camera.ViewProjection = scene.Camera.Projection;
    scene.Camera.DepthOfField.Enabled = true;
    scene.Camera.MotionBlur = {true,MotionShutterMode::Angle,270,MotionBlurQuality::Cinematic};
    auto record = [&](SceneRenderView& view, float x, float strength) {
        scene.Meshes[0].SetWorld(glm::scale(glm::translate(glm::mat4(1),{x,0,-3}),{1,1,.1f}));
        light->EmissiveStrength = strength;
        Begin(target);
        SceneRenderer::Render(scene,view,target,[]{},[]{});
        target->Unbind();
        return ShadowPacketCheck::Recorded(target);
    };
    auto finish = [&](const char* label) {
        auto result = target->Submit();
        auto until = std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while (result && !result->Completed && std::chrono::steady_clock::now()<until) target->Poll();
        Check(result && result->Completed && result->Error.empty(),"Camera completion");
        C1Pixels(label,*result);
        return result;
    };
    SceneRenderView a,b;
    auto initial = record(a,0,.071f);
    Check(initial->ExposureMeter && initial->Defocus && !initial->Shutter,"Camera first frame");
    auto first = finish("camera-A");
    auto token = a.Exposure.Submitted;
    const auto stale = initial->ExposureMeter->Current->GainReceipt;
    auto other = record(b,0,.29f);
    finish("camera-B");
    auto adapted = record(a,.25f,.29f);
    Check(adapted->ExposureMeter->Parameters.Step.z==1 && adapted->Shutter &&
          initial->ExposureMeter->Current==adapted->ExposureMeter->Previous &&
          initial->Defocus->Layers==adapted->Defocus->Layers &&
          initial->ExposureMeter->Current!=other->ExposureMeter->Current,"Camera history ownership");
    auto motion = finish("camera-moving");
    const auto wrapped = initial->ExposureMeter->Current;
    initial.reset();
    other.reset();
    adapted.reset();
    record(a,.25f,.29f);
    auto settled = finish("camera-still");
    Check(motion->Color!=settled->Color && motion->Entity==settled->Entity && motion->Depth==settled->Depth,
          "Camera effects did not contribute");
    auto alternate = record(b,-.25f,.29f);
    finish("camera-other");
    Check(alternate->Shutter && alternate->Defocus,"Alternate camera scratch");
    for (unsigned fault=0; fault<5; ++fault) {
        // The third frame overwrote the same gain backing with a newer version.
        if (!fault) a.Exposure.Submitted = token;
        const auto writer = wrapped->GainReceipt;
        if (fault==4) {
            Check(stale && writer && stale->Device==writer->Device && stale->Serial<writer->Serial,
                  "Expected an older genuine receipt from the same queue");
            wrapped->GainReceipt = stale; // Preserve the current view token and the actual texture.
        }
        auto q = record(a,.1f,.29f);
        Check(q->Shutter && q->ExposureMeter->Parameters.Step.z==1,"Missing camera history");
        if (!fault || fault==4) Check(q->ExposureMeter->Previous==wrapped,"Gain storage did not wrap");
        if (fault==1) q->ExposureMeter->Previous = alternate->ExposureMeter->Current;
        if (fault==2) q->Shutter->TileMax = alternate->Shutter->TileMax;
        if (fault==3) q->Defocus->DilatedTiles = alternate->Defocus->DilatedTiles;
        const auto serial = api.Observe()->Snapshot().Submitted;
        std::string reason;
        try { target->Submit(); } catch (const std::invalid_argument& e) { reason=e.what(); }
        if (fault==4) wrapped->GainReceipt = writer;
        std::cout << "Camera fault=" << fault << " reason=" << reason << " submitted=" << serial
                  << " after=" << api.Observe()->Snapshot().Submitted << std::endl;
        Check(reason=="Camera packet identity" && serial==api.Observe()->Snapshot().Submitted &&
              !a.Exposure.Submitted->load(),"Unexpected camera admission");
        auto retry = record(a,0,.071f);
        Check(!retry->Shutter && !retry->ExposureMeter->Parameters.Step.z,"Failed camera history reused");
        auto recovered = finish("camera-retry");
        Check(first->Color==recovered->Color && first->Depth==recovered->Depth &&
              first->Entity==recovered->Entity,"Camera recovery differs");
    }
    alternate.reset();
    auto dropped = record(a,.15f,.29f);
    target->Cancel();
    auto resized = record(a,0,.071f);
    Check(!dropped->ExposureMeter->Submitted->load() && !resized->Shutter &&
          !resized->ExposureMeter->Parameters.Step.z,"Abandoned camera history reused");
    finish("camera-reset");
    dropped.reset();
    resized.reset();
    target->Resize(213,127);
    auto small = record(a,0,.071f);
    Check(!small->Shutter && !small->ExposureMeter->Parameters.Step.z &&
          small->Defocus->Layers->Width==107 && small->Defocus->Layers->Height==64,"Camera resize");
    finish("camera-resize");
    scene.Camera.MotionBlur.Enabled = false;
    scene.Camera.DepthOfField.Enabled = false;
    scene.Presentation.Exposure.Mode = ExposureMode::ManualPhysical;
    auto manual = record(a,0,.071f);
    Check(!manual->ExposureMeter && !manual->Shutter && !manual->Defocus,"Disabled camera stages");
    const auto expected=finish("camera-manual");
    auto wrong=record(b,0,.071f);
    target->Cancel();
    auto replaced=record(a,0,.071f);
    replaced->World=wrong->World;
    const auto before=api.Observe()->Snapshot().Submitted;
    std::string failure;
    try { target->Submit(); }
    catch (const std::invalid_argument& e) { failure=e.what(); }
    Check(failure=="World packet identity" && api.Observe()->Snapshot().Submitted==before,"Stale sharp world");
    replaced.reset();
    wrong.reset();
    manual.reset();
    record(a,0,.071f);
    auto replay=finish("world-recovery");
    Check(expected->Color==replay->Color && expected->Entity==replay->Entity && expected->Depth==replay->Depth,
          "World retry");
    std::cout << "PASS camera controls, stale versions, two views, cancellation, retry and resize" << std::endl;
    return 0;
}

static int BloomGraphChecks()
{
    auto& api = static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    SceneSubmission frame;
    frame.Assets = CreateRef<ProjectAssets>(
        FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT").parent_path()/"Assets");
    auto cube = frame.Assets->Mesh("Native/Direct_v1/UnitCube.hmesh");
    Check(bool(cube.Accepted),"Missing highlight mesh");
    auto bright = CreateRef<MaterialDefinition>();
    bright->BaseColor = {0,0,0,1};
    bright->Emissive = {1,.8f,.6f};
    bright->EmissiveStrength = 48;
    SubmittedMesh source;
    source.Geometry = cube.Accepted;
    source.Identity = source.Picking = 7;
    source.Materials = {bright};
    auto& camera = frame.Camera;
    camera.Orthographic = true;
    camera.Position = {0,0,2};
    camera.View = glm::lookAt(camera.Position,glm::vec3(0),glm::vec3(0,1,0));
    camera.Projection = glm::ortho(-1.f,1.f,-1.f,1.f,.1f,20.f);
    camera.ViewProjection = camera.Projection * camera.View;
    frame.Presentation.SceneReferred = true;
    frame.Presentation.Background = {0,0,0,1};
    frame.Presentation.TemporalAA = false;
    frame.Presentation.AmbientOcclusion.Enabled = false;
    frame.Presentation.ScreenReflections.Enabled = false;
    frame.Presentation.OpaqueSamples = 1;
    auto target = SceneTarget();
    target->Resize(321,183);
    SceneRenderView view;
    std::vector<SubmittedMesh> emitters;
    auto record = [&](bool bloom, int style, float x=.4f) {
        frame.Presentation.Bloom = {bloom,.12f,.6f};
        camera.LensEffects.FlareStrength = style<0 ? 0.f : .4f;
        camera.LensEffects.Style = FlareStyle(std::max(style,0));
        source.SetWorld(glm::scale(glm::translate(glm::mat4(1),{x,.1f,0}),{.08f,.12f,.05f}));
        frame.Meshes = emitters;
        if (frame.Meshes.empty()) frame.Meshes.push_back(source);
        if (x>1) frame.Meshes.clear();
        Begin(target);
        SceneRenderer::Render(frame,view,target,[]{},[]{});
        target->Unbind();
        auto root = ShadowPacketCheck::Recorded(target);
        const auto levels = view.Bloom.Levels.size();
        Check(root->World && root->BloomPasses().size()==(bloom ? levels*2-1 : levels) &&
              bool(root->Lens && root->Lens->Flare)==(style>=0),"Unexpected glare route");
        return root;
    };
    auto retire = [&](const Ref<const FramebufferReadback>& image) {
        auto until = std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while (image && !image->Completed && std::chrono::steady_clock::now()<until) target->Poll();
        Check(image && image->Completed && image->Error.empty(),"Glare completion");
        return image;
    };
    auto render = [&](bool bloom, int style, float x=.4f) {
        auto q = record(bloom,style,x);
        auto result = retire(target->Submit());
        std::cout << "C5B bloom=" << bloom << " lights=" << emitters.size() << " style=" << style << " x=" << x
                  << " filters=" << q->BloomPasses().size() << " extent=" << result->Width << 'x' << result->Height << std::endl;
        C1Pixels("glare",*result);
        return result;
    };
    auto off = render(false,-1);
    auto glow = render(true,-1);
    Check(off->Color!=glow->Color,"No bloom contribution");
    for (int style : {0,1,2}) {
        auto flare = render(false,style);
        Check(off->Color!=flare->Color && off->Entity==flare->Entity && off->Depth==flare->Depth,
              "Missing flare or changed coverage");
        auto both = render(true,style);
        Check(both->Color!=glow->Color && off->Entity==both->Entity && off->Depth==both->Depth,
              "Glare composition");
        render(true,style,.31f);
        render(true,style,.22f);
    }
    // Compact Camera Walk daylight and gallery controls. Keep its authored
    // scene-linear sun and alternating beacon colors, with fixed projection.
    for (int count : {1,7}) {
        frame.Presentation.Background = count==1 ? glm::vec4(.3f,.5f,.8f,1) : glm::vec4(.006f,.009f,.025f,1);
        for (int i=0; i<count; ++i) {
            const auto rgb = count==1 ? glm::vec3(55,36,16) :
                (i%2 ? glm::vec3(26,7,1) : glm::vec3(2,16,34));
            auto material = CreateRef<MaterialDefinition>();
            material->BaseColor = {0,0,0,1};
            material->EmissiveStrength = std::max({rgb.r,rgb.g,rgb.b});
            material->Emissive = rgb/material->EmissiveStrength;
            auto lamp = source;
            lamp.Identity = lamp.Picking = i+11;
            lamp.Materials = {material};
            lamp.SetWorld(glm::scale(glm::translate(glm::mat4(1),
                {count==1 ? -.36f : .22f*(i-3),.16f+.2f*(i%2),0}),{.08f,.12f,.05f}));
            emitters.push_back(lamp);
        }
        auto noLens = render(true,-1);
        for (int style : {0,1,2}) {
            auto lens = render(true,style);
            Check(lens->Color!=noLens->Color && lens->Entity==noLens->Entity && lens->Depth==noLens->Depth,
                  "Day or gallery lens contribution");
        }
        emitters.clear();
    }
    frame.Presentation.Background = {0,0,0,1};
    auto dark = render(true,2,2);
    Check(dark->Color==render(false,-1,2)->Color,"Flare retained stale highlights");
    auto reference = render(true,0);
    auto priorTerminal = static_cast<MetalFramebuffer&>(*view.Bloom.Levels.front().Up).Snapshot();
    const auto before = api.Observe()->Snapshot().Submitted;
    auto q = record(true,0);
    // The preceding recording stored the terminal on this same backing.
    // A truncated sequence cannot publish its penultimate result instead.
    Check(q->BloomPasses().back().Output==priorTerminal,"Bloom backing did not repeat");
    priorTerminal.reset();
    auto truncated = std::make_unique<MetalBloomProgram>(*q->Glare);
    truncated->Steps.pop_back();
    q->Glare = std::move(truncated);
    std::string reason;
    try { target->Submit(); } catch (const std::invalid_argument& e) { reason=e.what(); }
    std::cout << "C5B fault=" << reason << " submitted=" << before
              << " after=" << api.Observe()->Snapshot().Submitted << std::endl;
    Check(reason=="Bloom terminal producer" && before==api.Observe()->Snapshot().Submitted,"Missing glare rejection");
    q.reset();
    auto retry = render(true,0);
    Check(reference->Color==retry->Color && reference->Entity==retry->Entity && reference->Depth==retry->Depth,
          "Glare retry drift");

    // Same extent, wrong version. Use the reconstructed level in place of
    // the third downsample at the real lens argument setter.
    q = record(true,0);
    q->Lens->HighlightSource = q->BloomPasses().at(4).Output;
    const auto submitted = api.Observe()->Snapshot().Submitted;
    reason.clear();
    try { target->Submit(); } catch (const std::invalid_argument& e) { reason=e.what(); }
    Check(reason=="Glare texture binding" && submitted==api.Observe()->Snapshot().Submitted,
          "Flare accepted the wrong highlight");
    q.reset();
    record(true,0);
    Check(retire(target->Submit())->Color==reference->Color,"Highlight recovery drift");

    std::weak_ptr<const MetalFramebufferAttachments> prior;
    Ref<const FramebufferReadback> pending;
    auto release = api.GateQueueForTesting();
    try {
        prior = record(true,0)->BloomPasses().back().Output;
        pending = target->Submit();
        target->Cancel();
        target->Resize(7,5);
        Check(record(true,-1)->BloomPasses().size()==5,"Unexpected short chain");
        target->Cancel();
        Check(pending && !pending->Completed && !prior.expired(),"Lost queued bloom");
    } catch (...) { release(); throw; }
    release();
    Check(retire(pending)->Color==reference->Color,"Queued bloom drift");
    render(true,-1);
    Check(prior.expired(),"Bloom retained retired scratch");
    std::cout << "PASS C5B filters, three flare styles, empty highlights, retry and gated resize" << std::endl;
    return 0;
}

static int TransmissionGraphChecks()
{
    auto& api = static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    SceneSubmission frame;
    frame.Assets = CreateRef<ProjectAssets>(
        FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT").parent_path()/"Assets");
    auto cube = frame.Assets->Mesh("Native/Direct_v1/UnitCube.hmesh");
    Check(bool(cube.Accepted),"Missing optical mesh");
    auto field = CreateRef<MaterialDefinition>();
    field->Model = MaterialModel::Unlit;
    field->BaseColor = {.25f,.5f,.75f,1};
    auto glass = CreateRef<MaterialDefinition>();
    glass->TransmissionFactor = 1;
    glass->Roughness = 0;
    SubmittedMesh back;
    back.Geometry = cube.Accepted;
    back.Materials = {field};
    back.Picking = 100;
    back.SetWorld(glm::scale(glm::translate(glm::mat4(1),{0,0,-.5f}),{1.8f,1.8f,.1f}));
    auto front = back;
    front.Picking = -123456789;
    front.Materials = {glass};
    front.SetWorld(glm::scale(glm::translate(glm::mat4(1),{0,0,.2f}),{1,1,.1f}));
    frame.Meshes = {back,front};
    frame.ShadowCasters = {back};
    SubmittedLocalLight light;
    light.Position = {0,0,2};
    light.Incident = glm::vec3(1);
    light.CastShadows = true;
    light.ShadowResolution = 256;
    frame.LocalLights = {light};
    frame.Camera.Orthographic = true;
    frame.Camera.Position = {0,0,3};
    frame.Camera.View = glm::lookAt(frame.Camera.Position,glm::vec3(0),glm::vec3(0,1,0));
    frame.Camera.Projection = glm::ortho(-1.f,1.f,-1.f,1.f,.1f,10.f);
    frame.Camera.ViewProjection = frame.Camera.Projection * frame.Camera.View;
    frame.Presentation.SceneReferred = true;
    frame.Presentation.TemporalAA = false;
    frame.Presentation.AmbientOcclusion.Enabled = false;
    frame.Presentation.ScreenReflections.Enabled = false;
    auto target = SceneTarget();
    target->Resize(96,64);
    SceneRenderView first, second;
    auto record = [&](SceneRenderView& view, unsigned samples) {
        frame.Presentation.OpaqueSamples = samples;
        Begin(target);
        SceneRenderer::Render(frame,view,target,[]{},[]{});
        target->Unbind();
        auto root = ShadowPacketCheck::Recorded(target);
        auto q = root->World;
        Check(q && q->Optical && q->TransmissionLighting->ShadowInputs[2].Borrowed &&
              (samples==1 || q->OpaqueBeforeTransmission->OpaqueDrawCount),"Missing optical route");
        return q;
    };
    auto finish = [&] {
        auto result = target->Submit();
        auto until = std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while (result && !result->Completed && std::chrono::steady_clock::now()<until) target->Poll();
        Check(result && result->Completed && result->Error.empty(),"Optical completion");
        return result;
    };
    auto prior = record(first,1);
    auto reference = finish();
    const auto serial = api.Observe()->Snapshot().Submitted;
    record(second,1);
    target->Cancel();
    Check(serial==api.Observe()->Snapshot().Submitted,"Cancelled optical view submitted");
    for (unsigned fault=0; fault<3; ++fault) {
        auto q = record(second,1);
        Check(q->TransmissionSnapshot!=prior->TransmissionSnapshot,"Expected distinct optical views");
        if (fault==0) q->TransmissionSnapshot = prior->TransmissionSnapshot;
        if (fault==1) q->TransmissionLighting = prior->TransmissionLighting;
        if (fault==2) q->TransmissionLighting->ShadowInputs[2] = prior->TransmissionLighting->ShadowInputs[2];
        const auto before = api.Observe()->Snapshot().Submitted;
        std::string reason;
        try { target->Submit(); } catch (const std::invalid_argument& e) { reason=e.what(); }
        std::cout << "Optical fault=" << fault << " reason=" << reason << " submitted=" << before
                  << " after=" << api.Observe()->Snapshot().Submitted << std::endl;
        Check(reason=="Transmission packet identity" && before==api.Observe()->Snapshot().Submitted,
              "Stale optical view submitted");
        record(second,1);
        auto retry = finish();
        Check(retry->Color==reference->Color && retry->Entity==reference->Entity && retry->Depth==reference->Depth,
              "Optical retry drift");
    }
    for (unsigned samples : {2u,4u}) {
        target->Resize(97+samples,65);
        auto q = record(second,samples);
        const auto& opaque = q->OpaqueBeforeTransmission;
        auto result = finish();
        Check(opaque->OpaqueSamples==samples && opaque->OpaqueAttachments[1].get()!=opaque->Attachments->Targets[2].get() &&
              result->Width==97+samples && result->Entity.at(32*result->Width+result->Width/2)==front.Picking,
              "Transmission MSAA identity");
    }
    std::cout << "PASS optical stale view, borrow, cancel, retry, 2x/4x resolve and resize" << std::endl;

    // With no transmission, a world annotation follows the MSAA prefix in
    // the same packet. Its signed ID and the opaque center must both survive.
    frame.Meshes = {back};
    auto continuation = [&](unsigned samples) {
        frame.Presentation.OpaqueSamples = samples;
        Begin(target);
        SceneRenderer::Render(frame,second,target,[]{
            Renderer2D::BeginScene(glm::mat4(1));
            Renderer2D::DrawQuad(glm::translate(glm::mat4(1),{0,0,-.9f}),glm::vec4(1),-987654321);
            Renderer2D::EndScene();
        },[]{});
        target->Unbind();
        auto q = ShadowPacketCheck::Recorded(target)->World;
        Check(q && q->OpaqueDrawCount<q->Draws.size(),"Missing world continuation");
        return q;
    };
    continuation(1);
    auto center=finish();
    Check(std::count(center->Entity.begin(),center->Entity.end(),-987654321)>0 &&
          std::count(center->Entity.begin(),center->Entity.end(),back.Picking)>0,"Missing world IDs");
    for (unsigned fault=0; fault<2; ++fault) {
        auto q=continuation(2);
        Check(q->OpaqueDrawCount && q->Draws.front().MultisampleShader,"Missing MSAA prefix");
        if (fault==0) q->OpaqueDrawCount=0;
        else q->OpaqueSamples=4;
        const auto before=api.Observe()->Snapshot().Submitted;
        std::string reason;
        try { target->Submit(); } catch (const std::invalid_argument& e) { reason=e.what(); }
        Check(reason==(fault ? "Opaque raster variant" : "Opaque raster scope") &&
              api.Observe()->Snapshot().Submitted==before,"Incorrect MSAA segment submitted");
        auto retry=continuation(fault ? 4 : 2);
        auto result=finish();
        Check(retry->Opaque && retry->OpaqueAdmitted==retry->Opaque.get() && retry->Opaque->Count==3 &&
              retry->Opaque->Recording==retry->StoredReceiver &&
              result->Entity==center->Entity && result->Depth==center->Depth,"MSAA continuation drift");
    }
    std::cout << "PASS opaque split, wrong sample count, MSAA load continuation and retry" << std::endl;
    return 0;
}
#endif
int main(int argc,char** argv) {
    try {
        Log::Init();
#ifdef HZ_PLATFORM_MACOS
        if (argc==3 && std::string(argv[1])=="--rays") return RayChecks::Run(argv[2]);
        if (argc==3 && std::string(argv[1])=="--paths") return PathChecks::Run(argv[2]);
        if (argc==5 && std::string(argv[1])=="--shader-eval")
            return ShaderEval::Run(argv[2],argv[3],argv[4]);
#endif
        Check(argc==3,"Usage: SceneGPUSmoke Core.dll Fixture.dll");
        const auto core=std::filesystem::absolute(std::filesystem::u8path(argv[1]));
        const auto app=std::filesystem::absolute(std::filesystem::u8path(argv[2])); Fixture fixture;
        std::filesystem::create_directories(fixture.Directory/"assets/Scripts");
        std::filesystem::copy_file(core,fixture.Directory/"assets/Scripts/Hazel-ScriptCore.dll");
        const auto target=fixture.Directory/std::filesystem::u8path("Fixture-é.dll"); std::filesystem::copy_file(app,target);
        bool detached=false; Ref<ScriptClass> externalClass;
        {
            ApplicationSpecification spec; spec.Name="Migration Scene"; spec.Resources.Root=fixture.Directory/"assets"; std::filesystem::current_path(fixture.Directory);
            if (std::getenv("HAZEL_DIRECTIONAL_PENDING")) spec.EnableImGui=false;
            Application application(spec); glfwHideWindow(static_cast<GLFWwindow*>(application.GetWindow().GetNativeWindow()));

#ifdef HZ_PLATFORM_MACOS
            if (std::getenv("HAZEL_C5A")) return CameraGraphChecks();
            if (std::getenv("HAZEL_C5B")) return BloomGraphChecks();
            if (std::getenv("HAZEL_C3C")) return TransmissionGraphChecks();
            if (std::getenv("HAZEL_C2")) return AmbientGraphChecks(fixture.Previous);
            if (auto project=FileSystem::GetEnvironmentPath("HAZEL_TEST_DAYLIGHT_PROJECT"); !project.empty())
                return DaylightGraphChecks::Run(project.parent_path()/"Assets",fixture.Previous/"linear");
#endif
            auto project=Project::New(); project->GetConfig().AssetDirectory="assets";
            project->GetConfig().ScriptModulePath=std::filesystem::relative(target,fixture.Directory/"assets");
            Check(Project::SaveActive(fixture.Directory/"Scene.hproj"),"GPU scene project setup failed");
            ScriptEngine::Init();
            auto framebuffer=SceneTarget();
            HierarchyPixels(framebuffer);
            RevisionViews(project->GetAssets());
            if (!std::getenv("HAZEL_SHADOW_PENDING")) RetainedImagePixels(project->GetAssets());
#ifdef HZ_PLATFORM_MACOS
            ShadowRevisions(fixture.Directory);
            if (std::getenv("HAZEL_TEST_SKELETAL_PROJECT")) PosedShadowRevisions(fixture.Directory);
            MaskedReference(fixture.Directory);
            if (auto path = std::getenv("HAZEL_TEST_SPONZA_PROJECT")) ScenePopulation(path);
#endif
            if (const auto *skeletal = std::getenv("HAZEL_TEST_SKELETAL_PROJECT"))
                SkeletalPixels(skeletal);
            auto source=MakeScene(fixture.Directory);
            const auto file=fixture.Directory/std::filesystem::u8path("scène-é.hazel"); SceneSerializer(source).Serialize(file.generic_u8string());
            auto loaded=CreateRef<Scene>(); loaded->OnViewportResize(256,256);
            Check(SceneSerializer(loaded).Deserialize(file.generic_u8string()),"GPU scene/texture/text YAML round trip failed");
            Check(loaded->GetEntityByUUID(11).GetComponent<SpriteRendererComponent>().Resolved.Data->Texture->IsLoaded(),"Serialized UTF-8 texture not loaded");
            const auto& text=loaded->GetEntityByUUID(13).GetComponent<TextComponent>();
            Check(text.TextString==u8"Hazel é" && text.Kerning==0.1f && text.LineSpacing==0.2f && text.Color==glm::vec4(0,1,0,1),"Text component serialization failed");
            NavigationCamera editor(45,1,0.1f,100); editor.SetViewportSize(256,256);
            Begin(framebuffer); loaded->OnUpdateEditor(0,editor,nullptr,framebuffer); CheckScenePixels(loaded,*Finish(framebuffer,*loaded));
            auto runtime=Scene::Copy(loaded); runtime->OnRuntimeStart(); Begin(framebuffer); runtime->OnUpdateRuntime(1.0f/60,nullptr,framebuffer); CheckScenePixels(runtime,*Finish(framebuffer,*runtime));
            const auto camera=runtime->GetEntityByUUID(10).GetComponent<CameraComponent>().Camera.GetProjection();
            runtime->OnViewportResize(0,0); Check(runtime->GetEntityByUUID(10).GetComponent<CameraComponent>().Camera.GetProjection()==camera,"Minimized scene damaged camera projection");
            Check(framebuffer->ReadPixel(1,192,128)==static_cast<int>(static_cast<uint32_t>(runtime->GetEntityByUUID(12))),"Runtime primary-camera circle picking failed");
            runtime->OnRuntimeStop(); runtime->OnSimulationStart(); Begin(framebuffer); runtime->OnUpdateSimulation(1.0f/60,editor,nullptr,framebuffer); CheckScenePixels(runtime,*Finish(framebuffer,*runtime)); runtime->OnSimulationStop();
            framebuffer.reset(); source.reset(); loaded.reset(); runtime.reset();
            // Exercise the intentional Player/Camera fixtures and every published
            // managed component call in a real Application/input/physics context.
            auto scripts=CreateRef<Scene>();
            auto player=scripts->CreateEntityWithUUID(501,"Player");
            player.AddComponent<Rigidbody2DComponent>().Type=Rigidbody2DComponent::BodyType::Dynamic;
            player.AddComponent<BoxCollider2DComponent>();
            player.AddComponent<ScriptComponent>().ClassName="Regression.Player";
            auto cameraEntity=scripts->CreateEntityWithUUID(500,"Camera");
            cameraEntity.AddComponent<ScriptComponent>().ClassName="Regression.Camera";
            auto probe=scripts->CreateEntityWithUUID(502,"Component probe");
            probe.AddComponent<Rigidbody2DComponent>().Type=Rigidbody2DComponent::BodyType::Dynamic;
            probe.AddComponent<BoxCollider2DComponent>(); probe.AddComponent<TextComponent>();
            probe.AddComponent<ScriptComponent>().ClassName="Migration.ComponentProbe";
            scripts->OnRuntimeStart();
            Check(ScriptEngine::GetEntityScriptInstance(502)->GetFieldValue<bool>("Passed"),"Managed component internal calls failed");
            scripts->OnUpdateRuntime(0.125f);
            Check(ScriptEngine::GetEntityScriptInstance(501)->GetFieldValue<float>("Time")==0.125f,"Regression Player.OnUpdate failed");
            Check(cameraEntity.GetComponent<TransformComponent>().Translation.z==5.0f,"Regression Camera/entity script cast failed");
            Check(probe.GetComponent<TextComponent>().TextString==u8"Hazel é λ", "Managed UTF-8 text setter failed");
            scripts->OnRuntimeStop(); scripts->OnRuntimeStart();
            Check(ScriptEngine::GetEntityScriptInstance(502)->GetFieldValue<bool>("Passed"),"Managed component restart failed");
            scripts->OnRuntimeStop(); scripts.reset();
            externalClass=ScriptEngine::GetEntityClass("Migration.SceneProbe");
            application.PushLayer(CreateScope<ReloadLayer>(app,target,detached,externalClass)); application.Run();
        }
        Check(detached && !Application::TryGet() && !ScriptEngine::IsInitialized() && !externalClass->IsValid(),"Application scripting/layer shutdown left stale resources");
        std::cout<<"PASS: full scene editor/runtime/simulation rendering and picking, UTF-8 texture/text serialization, minimized camera, automatic atomic assembly reload and layer/CoreCLR/context shutdown\n";
        return 0;
    } catch(const std::exception& error) { std::cerr<<"FAIL: "<<error.what()<<'\n'; return 1; }
}
