#pragma once

#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "Hazel/Scene/Entity.h"
#include "Hazel/Scene/RuntimeCameraTour.h"
#include "Hazel/Scene/SceneSerializer.h"
#include <glad/glad.h>
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <thread>
#ifdef HZ_PLATFORM_MACOS
#include "Platform/macOS/Metal/MetalRendererAPI.h"
#endif

namespace ReflectionPhase0
{
using namespace Hazel;
using Capture = std::function<Ref<const FramebufferReadback>(const Ref<Framebuffer>&)>;

inline void Save(const std::filesystem::path& path, const FramebufferReadback& image)
{
    std::ofstream file(path, std::ios::binary);
    for (size_t i = 0; i < image.Color.size(); ++i) {
        file.write(reinterpret_cast<const char*>(&image.Color[i]), 16);
        file.write(reinterpret_cast<const char*>(&image.Entity[i]), 4);
        file.write(reinterpret_cast<const char*>(&image.Depth[i]), 4);
    }
    if (!file) throw std::runtime_error("Could not write reflection Phase 0 capture");
}

inline void SaveDisplay(const std::filesystem::path& path, const FramebufferReadback& image,
                        bool linearLighting)
{
    std::ofstream file(path, std::ios::binary);
    file << "P6\n" << image.Width << ' ' << image.Height << "\n255\n";
    for (unsigned y=image.Height; y-- > 0;)
        for (unsigned x=0; x<image.Width; ++x) {
            const auto color = image.Color[size_t(y)*image.Width+x];
            for (unsigned c=0;c<3;++c) {
                if (!std::isfinite(color[c]))
                    throw std::runtime_error("Nonfinite reflection study color");
                const float v = glm::clamp(color[c] * (linearLighting ? .5f : 1.f), 0.f, 1.f);
                const float srgb = v <= .0031308f ? 12.92f*v : 1.055f*std::pow(v, 1.f/2.4f)-.055f;
                file.put(static_cast<char>(std::lround(255*srgb)));
            }
        }
    if (!file) throw std::runtime_error("Could not write reflection Phase 0 display capture");
}

inline void Run(const std::filesystem::path& output, const Ref<Project>& project,
                const Ref<ProjectAssets>& assets, const Capture& capture,
                const std::string& selection)
{
    const bool metal = RendererAPI::GetAPI() == RendererAPI::API::Metal;
    const bool fixture = selection == "fixture";
    const bool timing = selection == "timing";
    auto scene = CreateRef<Scene>();
    SceneSerializer serializer(scene, assets->Root(), false, assets);
    if (!fixture && !serializer.DeserializeText(FileDocument::Read(Project::ResolveOwnedAsset(
            assets->Root(), project->GetConfig().StartScene)), false))
        throw std::runtime_error(serializer.Report().Error);

    FramebufferSpecification spec;
    spec.Width = fixture ? 320 : timing ? 1920 : 960;
    spec.Height = spec.Width * 9 / 16;
    spec.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
        metal ? FramebufferTextureFormat::DEPTH32F : FramebufferTextureFormat::Depth};
    const auto target = Framebuffer::Create(spec);
    struct Elapsed {
        GLuint ID = 0;
        ~Elapsed() { if (ID) glDeleteQueries(1, &ID); }
    } elapsed;
    if (timing && !metal) glGenQueries(1, &elapsed.ID);
    const auto record = [&](const SceneSubmission& frame, SceneRenderView& view) {
        target->Bind();
        if (metal) target->Clear(frame.Presentation.Background);
        else {
            RenderCommand::SetClearColor(frame.Presentation.Background);
            RenderCommand::Clear();
        }
        target->ClearAttachment(1, -1);
        if (elapsed.ID) glBeginQuery(GL_TIME_ELAPSED, elapsed.ID);
        SceneRenderer::Render(frame, view, target, [] {}, [] {}, nullptr, scene.get());
        if (elapsed.ID) glEndQuery(GL_TIME_ELAPSED);
    };
    const auto draw = [&](const SceneSubmission& frame, SceneRenderView& view, GLuint64& ns, double& recordMs) {
        const auto start = std::chrono::steady_clock::now();
        record(frame, view);
        recordMs = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        const auto image = capture(target);
        if (elapsed.ID) {
            glGetQueryObjectui64v(elapsed.ID, GL_QUERY_RESULT, &ns);
            if (!ns || glGetError() != GL_NO_ERROR)
                throw std::runtime_error("Invalid planar GL elapsed query");
        }
        if (!image || !image->Completed || !image->Error.empty() || image->Color.size() != size_t(spec.Width)*spec.Height)
            throw std::runtime_error("Incomplete reflection Phase 0 readback");
        return image;
    };
    const auto compareCoverage = [](const auto& a, const auto& b) {
        if (a.Entity != b.Entity || a.Depth != b.Depth)
            throw std::runtime_error("Reflection Phase 0 changed opaque ID or depth");
    };

    std::ofstream metadata(output / "frames.csv");
    metadata << "clip,frame,mode,serial,draws,gpu_gl_ns,cpu_record_wait_ms,cpu_record_ms,taa_phase";
    for (int c=0;c<4;++c) for (int r=0;r<4;++r) metadata << ",vp" << c << r;
    metadata << '\n' << std::setprecision(10);
    const auto emit = [&](const SceneSubmission& frame, SceneRenderView& view, const std::string& clip,
                          int index, const std::string& mode, bool save) {
        GLuint64 ns = 0;
        const auto draws = RenderCommand::GetDrawSubmissionCount();
        const auto start = std::chrono::steady_clock::now();
        double recordMs = 0;
        const auto image = draw(frame, view, ns, recordMs);
        const double milliseconds = std::chrono::duration<double,std::milli>(
            std::chrono::steady_clock::now() - start).count();
        metadata << clip << ',' << index << ',' << mode << ',' << image->Serial << ','
                 << RenderCommand::GetDrawSubmissionCount() - draws << ',' << ns << ',' << milliseconds << ',' << recordMs << ',' << view.Temporal.Phase;
        for (int c=0;c<4;++c) for (int r=0;r<4;++r) metadata << ',' << frame.Camera.ViewProjection[c][r];
        metadata << '\n';
        if (save) {
            const auto stem = clip + "-" + std::to_string(1000 + index) + "-" + mode;
            if (fixture || mode.compare(0, 5, "trace") == 0) Save(output / (stem + ".bin"), *image);
            else SaveDisplay(output / (stem + ".ppm"), *image, mode == "direct");
        }
        return image;
    };
    const auto runPose = [&](SceneSubmission frame, std::array<SceneRenderView, 5>& views,
                             const std::string& clip, int index, bool save) {
        std::array<Ref<const FramebufferReadback>, 5> images;
        const std::array<std::string, 5> modes{"probe", "ssr", "planar", "reference", "combined"};
        constexpr std::array<unsigned,4> timed{0,1,2,4};
        for (unsigned i=0; i<4; ++i) {
            const unsigned mode = timing ? timed[(i + unsigned(index + 4)) % 4] : i;
            frame.Presentation.ScreenReflections.Enabled = mode == 1 || mode == 4;
            images[mode] = emit(frame, views[mode], clip, index, modes[mode], save);
        }
        if (!frame.Presentation.TemporalAA)
            for (unsigned i=1; i<images.size(); ++i)
                if (images[i]) compareCoverage(*images.front(), *images[i]);
        return images;
    };

    if (fixture) {
        scene->SetAssets(assets);
        scene->Presentation().SceneReferred = true;
        scene->Presentation().Exposure = {};
        const std::filesystem::path mesh = "Native/Direct_v1/UnitCube.hmesh";
        const auto cube = assets->Mesh(mesh);
        if (!cube.Accepted || cube.Accepted->Definition.Slots.empty())
            throw std::runtime_error("Missing frozen unit cube");
        const auto box = [&](const std::string& name, const std::string& material, glm::vec3 position, glm::vec3 scale) {
            auto entity = scene->CreateEntity(name);
            auto& transform = entity.GetComponent<TransformComponent>();
            transform.Translation = position;
            transform.Scale = scale;
            auto& binding = entity.AddComponent<MeshRendererComponent>();
            binding.Mesh = mesh;
            binding.Materials[cube.Accepted->Definition.Slots.front().ID] = "ReflectionStudy/Materials/" + material + ".hmat";
            return entity;
        };
        auto floor = box("Receiver", "Polished floor", {0,-.1f,0}, {12,.2f,18});
        const auto source = box("Source", "Warm panel 1", {0,1.2f,-3.02f}, {3,2.4f,.04f});
        auto offscreen = box("Offscreen source", "Warm panel 1", {2.4f,6.4f,-8.02f}, {.8f,.8f,.04f});
        const auto blocker = box("Occluder", "Graphite", {.08f,1.1f,-2.51f}, {.6f,1.0f,.02f});
        const auto below = box("Clipped source", "Warm panel 1", {0,-.3f,-1}, {2,.2f,.2f});
        box("Excluded receiver", "Polished floor", {3.5f,.25f,-3}, {1,.1f,2});
        box("Rough receiver", "Matte floor", {-3.5f,.25f,-3}, {1,.1f,2});
        std::ofstream geometry(output / "fixture-ids.txt");
        geometry << int(static_cast<entt::entity>(floor)) << ' ' << int(static_cast<entt::entity>(source)) << ' ' << int(static_cast<entt::entity>(blocker)) << ' ' << int(static_cast<entt::entity>(below)) << ' ' << int(static_cast<entt::entity>(offscreen)) << '\n';
        const PlanarReflectionDiagnostic planar{uint64_t(floor.GetUUID()), 0, {-6,-9,6,9}, false};
        for (const bool ortho : {false,true}) {
            offscreen.GetComponent<TransformComponent>().Translation.y = ortho ? 3.4f : 6.4f;
            SceneCameraView camera;
            camera.Orthographic = ortho;
            camera.Position = {0,3.2f,6};
            camera.View = glm::lookAt(camera.Position, glm::vec3(0,.9f,-2), glm::vec3(0,1,0));
            camera.ToCamera = glm::vec3(glm::inverse(camera.View)[2]);
            camera.Projection = ortho ? glm::ortho(-6.f,6.f,-3.375f,3.375f,.1f,50.f) :
                glm::perspective(glm::radians(50.f), 16.f/9.f, .1f, 50.f);
            camera.ViewProjection = camera.Projection * camera.View;
            auto frame = SceneRenderer::Collect(*scene, camera, {spec.Width,spec.Height});
            frame.Presentation.ScreenReflections.Steps = 80;
            const std::string clip = ortho ? "ortho" : "perspective";
            std::array<SceneRenderView,5> views;
            views[2].PlanarDiagnostic = planar;
            views[3].PlanarDiagnostic = planar;
            views[3].PlanarDiagnostic->Reference = true;
            const auto images = runPose(frame, views, clip, 0, true);
            for (size_t i=0; i<images[0]->Color.size(); ++i)
                if (images[0]->Entity[i] != int(static_cast<entt::entity>(floor)) && images[0]->Color[i] != images[2]->Color[i])
                    throw std::runtime_error("Planar reflection changed a nonmember receiver");
            SceneRenderView trace;
            for (const auto mode : {ReflectionResolveView::Hit, ReflectionResolveView::Status, ReflectionResolveView::Receiver}) {
                trace.ReflectionDebug = mode;
                emit(frame, trace, clip, 0, "trace" + std::to_string(int(mode)), true);
            }
            frame.Presentation.ScreenReflections.Steps = 8;
            trace.ReflectionDebug = ReflectionResolveView::Status;
            emit(frame, trace, clip, 0, "short-budget", true);
            const auto savedEnvironment = scene->Presentation().Environment;
            scene->Presentation().Environment.Asset = "ReflectionStudy/Warm.henv";
            scene->Presentation().Environment.Background = false;
            auto composition = SceneRenderer::Collect(*scene, camera, {spec.Width,spec.Height});
            scene->Presentation().Environment = savedEnvironment;
            SceneRenderView compositionView;
            std::array<Ref<const FramebufferReadback>,5> terms;
            for (unsigned i=0; i<terms.size(); ++i) {
                compositionView.ReflectionDebug = ReflectionResolveView(int(ReflectionResolveView::Opaque) + int(i));
                if (i==3) {
                    scene->Presentation().Environment = composition.Presentation.Environment;
                    compositionView.PlanarDiagnostic = planar;
                }
                terms[i] = emit(composition, compositionView, clip, 0, "composition" + std::to_string(i), false);
                compareCoverage(*terms[0], *terms[i]);
            }
            scene->Presentation().Environment = savedEnvironment;
            std::array<size_t,3> coverageCases{};
            size_t fallbackOnly = 0, roughFallback = 0;
            double maximumError = 0;
            for (size_t i=0; i<terms[0]->Color.size(); ++i) {
                const auto base = glm::dvec3(terms[0]->Color[i]);
                const auto weight = glm::dvec3(terms[1]->Color[i]);
                const auto fallback = glm::dvec3(terms[2]->Color[i]);
                const auto sample = glm::dvec4(terms[3]->Color[i]);
                if (!(sample.a>=0 && sample.a<=1))
                    throw std::runtime_error("Invalid stored planar coverage");
                const auto expected = glm::max(base + sample.a*(glm::dvec3(sample)*weight-fallback), glm::dvec3(0));
                const auto error = glm::abs(expected - glm::dvec3(terms[4]->Color[i]));
                maximumError = std::max({maximumError,error.x,error.y,error.z});
                if (terms[0]->Entity[i]==int(static_cast<entt::entity>(floor))) {
                    ++coverageCases[sample.a==0 ? 0 : sample.a>=.99999 ? 2 : 1];
                    if (sample.a==0 && glm::length(fallback)>.001) ++fallbackOnly;
                }
                if (terms[1]->Color[i].a>=.55f && glm::length(base)>.001 && sample.a==0 &&
                    fallback==glm::dvec3(0) && weight==glm::dvec3(0))
                    ++roughFallback;
            }
            std::cout << "PLANAR_COMPOSITION ortho=" << ortho << " zero=" << coverageCases[0]
                << " partial=" << coverageCases[1] << " full=" << coverageCases[2]
                << " fallback=" << fallbackOnly << " rough=" << roughFallback << " maxError=" << maximumError << '\n';
            if (maximumError>1e-5 || !coverageCases[0] || !coverageCases[1] || !coverageCases[2] || !fallbackOnly || !roughFallback)
                throw std::runtime_error("Planar single-scatter composition failed");
#ifdef HZ_PLATFORM_MACOS
            if (metal && ortho) {
                record(frame, views[2]);
                target->Cancel();
                auto& backend = static_cast<MetalRendererAPI&>(RenderCommand::Backend());
                auto release = backend.GateQueueForTesting();
                std::array<Ref<const FramebufferReadback>,3> queued;
                try {
                    for (auto& packet : queued) {
                        record(frame, views[2]);
                        target->Unbind();
                        packet = target->Submit();
                        if (!packet || packet->Completed)
                            throw std::runtime_error("Planar packet failed to enter a gated queue slot");
                    }
                    views[2].Reset();
                    target->Resize(257,149);
                    if (backend.Observe()->Snapshot().InFlight != 3)
                        throw std::runtime_error("Planar retirement did not exercise three slots");
                } catch (...) {
                    release();
                    throw;
                }
                release();
                for (const auto& packet : queued) {
                    for (unsigned attempt=0; !packet->Completed && attempt<2500; ++attempt) {
                        target->Poll();
                        if (!packet->Completed) std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    }
                    if (!packet->Completed || !packet->Error.empty() || packet->Color != images[2]->Color)
                        throw std::runtime_error("Resized planar frame changed a queued result");
                    compareCoverage(*packet, *images[2]);
                }
                std::cout << "PLANAR_LIFETIME queued=3 reset=pass resize=pass\n";
            }
#endif
        }
        return;
    }

    const bool floorSweep = selection == "sweep";
    auto camera = floorSweep ? scene->GetEntityByUUID(4) : scene->GetPrimaryCameraEntity();
    const auto baseline = camera.GetComponent<CameraComponent>();
    const RuntimeCameraTour track(Project::ResolveOwnedAsset(assets->Root(), project->GetConfig().CameraTour));
    scene->OnViewportResize(spec.Width, spec.Height);
    auto floor = scene->FindEntityByName("Marble architecture");
    if (!floor) throw std::runtime_error("Pavilion floor batch missing");
    const PlanarReflectionDiagnostic planar{uint64_t(floor.GetUUID()), 0, {-7,-7.14f,7,6.10f}, false};
    std::ofstream receiver(output / "fixture-ids.txt");
    receiver << int(static_cast<entt::entity>(floor)) << '\n';
    const auto presentation = scene->Presentation();
    const auto seconds = std::array<double,5>{8.5,15.5,25.5,48.5,62.5};
    const auto names = std::array<const char*,5>{"arrival","exhibit","helmet","archive","exit"};
    const bool temporal = selection == "temporal";
    const bool diagnostics = selection == "trace";
    for (unsigned clip=0; clip<(floorSweep ? 1u : names.size()); ++clip) {
        std::array<SceneRenderView,5> views;
        views[2].PlanarDiagnostic = planar;
        views[4].PlanarDiagnostic = planar;
        views[3].PlanarDiagnostic = planar;
        views[3].PlanarDiagnostic->Reference = true;
        SceneRenderView direct, trace;
        for (int n=(timing ? -4 : temporal ? -16 : 0); n<(timing ? 15 : floorSweep ? 32 : 40); ++n) {
            scene->Presentation() = presentation;
            if (!floorSweep)
                track.Apply(camera, baseline, seconds[clip] + (timing ? 0 : n/30.));
            const auto& settings = camera.GetComponent<CameraComponent>();
            auto world = scene->GetWorldTransform(camera);
            if (floorSweep)
                world[3].x += .0022f * std::sin(float(n + 16) * .43f);
            SceneCameraView lens;
            lens.Position = glm::vec3(world[3]);
            lens.ToCamera = glm::normalize(glm::vec3(world[2]));
            lens.View = glm::inverse(world);
            lens.Projection = settings.Camera.GetProjection();
            lens.ViewProjection = lens.Projection * lens.View;
            lens.Identity = camera.GetUUID();
            auto frame = SceneRenderer::Collect(*scene, lens, {spec.Width,spec.Height});
            frame.Presentation.TemporalAA = temporal && metal;
            frame.Presentation.Exposure = {};
            frame.Presentation.Exposure.CompensationStops = -1;
            frame.Presentation.Bloom.Enabled = false;
            frame.FrameSeconds = 1.f / 30;
            const std::string name = floorSweep ? "floor" : names[clip];
            if (diagnostics) {
                for (const auto mode : {ReflectionResolveView::Hit, ReflectionResolveView::Status}) {
                    trace.ReflectionDebug = mode;
                    emit(frame, trace, name, n, "trace" + std::to_string(int(mode)), true);
                }
            } else {
                const auto images = runPose(frame, views, name, n, !timing && n>=0);
                if (!timing && !temporal) {
                    std::ofstream mask(output / (name + "-" + std::to_string(1000+n) + "-floor.pgm"),
                                       std::ios::binary);
                    mask << "P5\n" << spec.Width << ' ' << spec.Height << "\n255\n";
                    const auto inverse = glm::inverse(frame.Camera.ViewProjection);
                    for (unsigned y=spec.Height;y-- > 0;)
                        for (unsigned x=0;x<spec.Width;++x) {
                            const size_t index=size_t(y)*spec.Width+x;
                            bool member=images[0]->Entity[index]==int(static_cast<entt::entity>(floor));
                            if (member) {
                                const auto h=inverse*glm::vec4(2*(x+.5f)/spec.Width-1,2*(y+.5f)/spec.Height-1,
                                    2*images[0]->Depth[index]-1,1);
                                const auto p=glm::vec3(h)/h.w;
                                member=std::abs(p.y-planar.Height)<.003f &&
                                    p.x>=planar.Bounds.x && p.x<=planar.Bounds.z &&
                                    p.z>=planar.Bounds.y && p.z<=planar.Bounds.w;
                            }
                            mask.put(member ? char(255) : 0);
                        }
                    if (!mask) throw std::runtime_error("Could not write the Pavilion floor receiver mask");
                }
                if (!timing && !temporal && !floorSweep) {
                    frame.Debug = SurfaceView::DirectGGX;
                    frame.LinearLightingInspection = true;
                    frame.Presentation.ScreenReflections.Enabled = false;
                    emit(frame, direct, name, n, "direct", true);
                }
            }
        }
    }
}
}
