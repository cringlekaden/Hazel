#pragma once
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Renderer/Drawing/Renderer3D.h"

// Freeze the live controller pose once and replay its actual submitted draw data.
static int CharacterSilhouetteChecks(const std::filesystem::path &output, const std::filesystem::path &descriptor)
{
    using namespace Hazel;
    Log::Init();
    auto spec = Specification(output);
    spec.Resources.Root = FileSystem::GetEnvironmentPath("HAZEL_RESOURCES");
    const bool gl = std::getenv("HAZEL_CHARACTER_OPENGL") != nullptr;
    if (gl)
        spec.GraphicsAPI = RendererAPI::API::OpenGL;
    spec.RendererMode = RendererInitialization::Drawing;
    Application app(spec);
    const auto project = Project::LoadCandidate(descriptor);
    const auto scene = project->LoadScene(project->GetConfig().StartScene);
    ScriptEngine::Init(Project::ResolveAssetPath(project->GetAssetRoot(), project->GetConfig().ScriptModulePath));
    Project::SetActive(project);
    RuntimeSession session;
    session.Resize(960, 540);
    const bool directional = std::getenv("HAZEL_DIRECTIONAL_POSE") != nullptr;
    if (directional)
        for (auto id : {120,121}) scene->GetEntityByUUID(id).RemoveComponent<ScriptComponent>();
    session.Start(project, scene);
    FramebufferSpecification fs;
    fs.Width = 960;
    fs.Height = 540;
    fs.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
                      gl ? FramebufferTextureFormat::Depth : FramebufferTextureFormat::DEPTH32F};
    const auto target = Framebuffer::Create(fs);
    session.SetRenderTarget(target);
    const auto begin = [&](glm::vec4 background) {
        target->Bind();
        if (gl)
        {
            RenderCommand::SetClearColor(background);
            RenderCommand::Clear();
        }
        else
            target->Clear(background);
        target->ClearAttachment(1, -1);
    };
    auto finish = [&]() -> Ref<const FramebufferReadback> {
        if (gl)
        {
            auto image = CreateRef<FramebufferReadback>();
            const auto pixels = size_t(fs.Width) * fs.Height;
            image->Color.resize(pixels);
            image->Entity.resize(pixels);
            image->Depth.resize(pixels);
            glReadBuffer(GL_COLOR_ATTACHMENT0);
            glReadPixels(0, 0, fs.Width, fs.Height, GL_RGBA, GL_FLOAT, image->Color.data());
            glReadBuffer(GL_COLOR_ATTACHMENT1);
            glReadPixels(0, 0, fs.Width, fs.Height, GL_RED_INTEGER, GL_INT, image->Entity.data());
            glReadPixels(0, 0, fs.Width, fs.Height, GL_DEPTH_COMPONENT, GL_FLOAT, image->Depth.data());
            glReadBuffer(GL_COLOR_ATTACHMENT0);
            target->Unbind();
            Check(glGetError() == GL_NO_ERROR, "OpenGL course readback failed");
            return image;
        }
        target->Unbind();
        const auto image = target->Submit();
        Check(bool(image), "Course submission was busy");
        const auto deadline = Clock::now() + std::chrono::seconds(20);
        while (!image->Completed && Clock::now() < deadline)
            target->Poll();
        Check(image->Completed && image->Error.empty(), "Course readback failed");
        return image;
    };
    auto live = session.GetScene();
    if (directional)
    {
        for (auto id : {123,124})
        {
            auto rig = live->GetEntityByUUID(id);
            Check(live->SetAnimationGraphFloat(rig,"Side",id == 123 ? .5f : -.5f) &&
                  live->SetAnimationGraphFloat(rig,"Forward",.5f) &&
                  live->SetAnimationGraphParameter(rig,"Moving",GraphParameterType::Boolean,1),"Directional GPU inputs failed");
        }
    }
    auto collect = [&]() {
        auto entity = live->GetPrimaryCameraEntity();
        const auto world = live->GetWorldTransform(entity);
        const auto &camera = entity.GetComponent<CameraComponent>().Camera;
        SceneCameraView view;
        view.View = glm::inverse(world);
        view.Projection = camera.GetProjection();
        view.ViewProjection = view.Projection * view.View;
        view.Position = world[3];
        view.ToCamera = glm::normalize(glm::vec3(world[2]));
        view.Physical = camera.GetPhysicalCamera();
        view.Identity = entity.GetUUID();
        return SceneRenderer::Collect(*live, view, {960, 540});
    };
    const bool checkPasses = std::getenv("HAZEL_CHARACTER_PASSES") != nullptr;
    SceneSubmission previous;
    const char *ticks = std::getenv("HAZEL_CHARACTER_POSE_TICKS");
    const unsigned poseTicks = ticks ? unsigned(std::stoul(ticks)) : 17;
    Check(!checkPasses || poseTicks >= 2, "Two simulation ticks required for motion correspondence");
    const bool benchmark = std::getenv("HAZEL_ANIMATION_BENCHMARK") != nullptr;
    for (unsigned i = 0; i < poseTicks; ++i)
    {
        const auto start = Clock::now();
        if (benchmark) std::printf("POSE_FRAME %u\n",i);
        begin({0, 0, 0, 1});
        session.Update(1.f / 60);
        finish();
        if (benchmark)
            std::printf("POSE_READBACK_FRAME ms=%.6f\n",std::chrono::duration<double,std::milli>(Clock::now()-start).count());
        if (checkPasses && i + 2 == poseTicks)
            previous = collect();
    }
    if (benchmark)
    {
        session.Stop();
        ScriptEngine::Shutdown();
        return 0;
    }
    const auto frozen = collect();
    auto player = live->FindEntityByName("Player rig");
    std::ofstream metadata(output / "meshes.txt");
    for (const auto &draw : frozen.Meshes)
        metadata << draw.Identity << ' ' << draw.Picking << ' ' << bool(draw.Posed) << '\n';
    Check(bool(player), "Player rig missing");
    if (frozen.Light)
        metadata << "light " << frozen.Light->ToLight.x << ' ' << frozen.Light->ToLight.y << ' '
                 << frozen.Light->ToLight.z << '\n';
    if (checkPasses)
    {
        // Select real submitted casters and use the production cascade fits and depth shader.
        const bool authoredShadows = live->Presentation().Shadows.Enabled;
        live->Presentation().Shadows.Enabled = true;
        auto shadow = collect();
        live->Presentation().Shadows.Enabled = authoredShadows;
        const auto cascades = FitDirectionalShadows(shadow);
        shadow.Meshes.clear();
        for (const auto &caster : shadow.ShadowCasters)
            if (caster.Identity == uint64_t(player.GetUUID()))
                shadow.Meshes.push_back(caster);
        Check(shadow.Meshes.size() == 1 && shadow.Meshes.front().Posed, "Animated shadow caster missing");
        auto bakedFrame = shadow;
        auto &mesh = bakedFrame.Meshes.front();
        auto baked = CreateRef<MeshAsset>(*mesh.Geometry);
        baked->Generation = UINT64_MAX - uint32_t(mesh.Picking);
        baked->Geometry = *mesh.Posed;
        mesh.Geometry = baked;
        mesh.Posed.reset();
        size_t covered = 0;
        for (const auto &vp : cascades.VP)
        {
            const auto raster = [&](SceneSubmission &packet) {
                packet.Camera.ViewProjection = vp;
                begin({0, 0, 0, 1});
                Renderer3D::Render(packet, false, true, false, nullptr, false, Renderer3D::MaterialPass::Opaque);
                return finish();
            };
            auto skinDepth = raster(shadow), staticDepth = raster(bakedFrame);
            Check(skinDepth->Depth == staticDepth->Depth, "Baked and animated shadow depths differ");
            covered +=
                std::count_if(skinDepth->Depth.begin(), skinDepth->Depth.end(), [](float z) { return z < 1; });
        }
        Check(covered > 0, "Character missed every shadow cascade");
        metadata << "shadow_depth_matches " << covered << '\n';
    }
    if (std::getenv("HAZEL_CHARACTER_REFERENCE"))
    {
        std::ofstream file(output / "footprint.csv");
        file << "phase,x,y,id,depth,r,g,b\n" << std::setprecision(10);
        std::vector<glm::dvec3> sum(126 * 215);
        constexpr unsigned side = 16;
        for (unsigned phase = 0; phase < side * side; ++phase)
        {
            SceneSubmission packet = frozen;
            packet.Presentation.TemporalAA = false;
            packet.TemporalPhase = 1;
            glm::mat4 delta(1);
            delta[3][0] = 2 * ((phase % side + .5f) / side - .5f) / fs.Width;
            delta[3][1] = 2 * ((phase / side + .5f) / side - .5f) / fs.Height;
            packet.Camera.ViewProjection = delta * frozen.Camera.ViewProjection;
            SceneRenderView state;
            begin(packet.Presentation.Background);
            SceneRenderer::Render(packet, state, target, [] {}, [] {});
            const auto image = finish();
            for (unsigned y = 0; y < 215; ++y)
                for (unsigned x = 0; x < 126; ++x)
                    sum[y * 126 + x] += glm::dvec3(image->Color[(539 - 175 - y) * 960 + 414 + x]);
            for (auto p : std::array<glm::uvec2, 9>{{{473, 216},
                                                     {472, 226},
                                                     {463, 231},
                                                     {446, 257},
                                                     {443, 267},
                                                     {497, 274},
                                                     {502, 289},
                                                     {458, 333},
                                                     {490, 210}}})
            {
                const auto i = (539 - p.y) * 960 + p.x;
                const auto c = image->Color[i];
                file << phase << ',' << p.x << ',' << p.y << ',' << image->Entity[i] << ',' << image->Depth[i]
                     << ',' << c.r << ',' << c.g << ',' << c.b << '\n';
            }
        }
        std::ofstream integrated(output / "pose-reference.rgb32f", std::ios::binary);
        for (auto color : sum)
        {
            glm::vec3 average = color / double(side * side);
            integrated.write(reinterpret_cast<const char *>(&average.x), 12);
        }
        Check(bool(integrated), "Failed to write pose reference");
    }
    std::vector<std::string> lanes = {"full",  "repeat", "reverse-light", "baked",       "unlit", "no-shadow",
                                      "no-ao", "normal", "horizon",       "diffuse-ibl", "direct"};
    if (checkPasses)
        lanes.insert(lanes.end(), {"depth", "motion", "previous", "previous-depth"});
    for (const auto &mode : lanes)
    {
        auto frame = (mode == "previous" || mode == "previous-depth") ? previous : frozen;
        frame.Presentation.TemporalAA = false;
        if (mode == "motion")
        {
            frame.PreviousViewProjection = previous.Camera.ViewProjection;
            for (auto &mesh : frame.Meshes)
            {
                auto last = std::find_if(previous.Meshes.begin(), previous.Meshes.end(), [&](const auto &old) {
                    return old.Identity == mesh.Identity && old.Picking == mesh.Picking;
                });
                if (last == previous.Meshes.end())
                    continue;
                mesh.PreviousWorld = last->World;
                mesh.PreviousPose = last->Posed;
                mesh.PreviousValid = true;
                if (mesh.Identity != uint64_t(player.GetUUID()))
                    continue;
                const auto &geometry = mesh.GeometryForDraw();
                const auto &before = last->GeometryForDraw();
                Check(geometry.Vertices.size() == before.Vertices.size(), "Animated topology changed");
                std::ofstream vertices(output / "pose-triangles.bin", std::ios::binary);
                for (auto index : geometry.Indices)
                {
                    auto now =
                        frame.Camera.ViewProjection * mesh.World * glm::vec4(geometry.Vertices[index].Position, 1);
                    auto old = previous.Camera.ViewProjection * last->World *
                               glm::vec4(before.Vertices[index].Position, 1);
                    vertices.write(reinterpret_cast<const char *>(&now), 16);
                    vertices.write(reinterpret_cast<const char *>(&old), 16);
                }
            }
        }
        if (mode == "reverse-light" && frame.Light)
            frame.Light->ToLight = -frame.Light->ToLight;
        if (mode == "no-shadow")
            frame.Presentation.Shadows.Enabled = false;
        if (mode == "no-ao")
            frame.Presentation.AmbientOcclusion.Enabled = false;
        if (mode == "normal")
            frame.Debug = SurfaceView::BaseNormal;
        if (mode == "horizon")
            frame.Debug = SurfaceView::NormalHorizon;
        if (mode == "diffuse-ibl")
            frame.Debug = SurfaceView::DiffuseIBL;
        if (mode == "direct")
            frame.Debug = SurfaceView::Direct;
        for (auto *list : {&frame.Meshes, &frame.ShadowCasters})
            for (auto &mesh : *list)
                if (mesh.Posed)
                {
                    if (mode == "baked")
                    {
                        auto baked = CreateRef<MeshAsset>(*mesh.Geometry);
                        baked->Generation = UINT64_MAX - uint32_t(mesh.Picking);
                        baked->Geometry = *mesh.Posed;
                        mesh.Geometry = baked;
                        mesh.Posed.reset();
                        mesh.PreviousPose.reset();
                    }
                    if (mode == "unlit")
                        for (auto &material : mesh.Materials)
                        {
                            auto flat = CreateRef<MaterialDefinition>();
                            flat->Model = MaterialModel::Unlit;
                            flat->BaseColor = {.5, .5, .5, 1};
                            material = flat;
                        }
                }
        SceneRenderView state;
        begin(frame.Presentation.Background);
        if (mode == "depth" || mode == "previous-depth" || mode == "motion")
            Renderer3D::Render(frame, false, mode != "motion", mode == "motion");
        else
            SceneRenderer::Render(frame, state, target, [] {}, [] {});
        const auto image = finish();
        if (directional && (mode == "motion" || mode == "depth" || mode == "full"))
        {
            for (auto* list : {&frame.Meshes,&frame.ShadowCasters})
                for (auto& draw : *list) draw.PosedBuffers.reset();
            begin(frame.Presentation.Background);
            if (mode == "full")
            {
                SceneRenderView uncached;
                SceneRenderer::Render(frame,uncached,target,[] {},[] {});
            }
            else Renderer3D::Render(frame,false,mode == "depth",mode == "motion");
            auto reference = finish();
            Check(reference->Depth == image->Depth && reference->Entity == image->Entity &&
                  reference->Color == image->Color,"Shared posed buffers changed pixels, depth or picking");
            std::cout << "Posed upload parity " << mode << " " << image->Entity.size() << " pixels\n";
        }
        std::ofstream file(output / (mode + ".bin"), std::ios::binary);
        for (unsigned y = 175; y < 390; ++y)
            for (unsigned x = 414; x < 540; ++x)
            {
                const auto i = (539 - y) * 960 + x;
                file.write(reinterpret_cast<const char *>(&image->Color[i]), 16);
                file.write(reinterpret_cast<const char *>(&image->Depth[i]), 4);
                file.write(reinterpret_cast<const char *>(&image->Entity[i]), 4);
            }
        Check(bool(file), "Failed to write character diagnostic crop");
    }
    session.Stop();
    ScriptEngine::Shutdown();
    return 0;
}
