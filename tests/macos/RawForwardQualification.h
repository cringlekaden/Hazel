#pragma once

#include "Hazel/Core/FileDocument.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "Hazel/Scene/Entity.h"
#include "Hazel/Scene/RuntimeCameraTour.h"
#include "Hazel/Scene/SceneSerializer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <glm/gtc/matrix_transform.hpp>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace RawForwardQualification
{
using namespace Hazel;
using Image = Ref<const FramebufferReadback>;
using Capture = std::function<Image(const Ref<Framebuffer>&)>;

inline unsigned Option(const char* name, unsigned fallback, unsigned minimum, unsigned maximum)
{
    const auto value = FileSystem::GetEnvironmentPath(name).string();
    if (value.empty()) return fallback;
    size_t end = 0;
    const auto result = std::stoul(value, &end);
    if (end != value.size() || result < minimum || result > maximum)
        throw std::runtime_error(std::string("Invalid raw capture option ") + name);
    return unsigned(result);
}

inline Ref<Framebuffer> Target(unsigned width, unsigned height)
{
    FramebufferSpecification spec;
    spec.Width = width;
    spec.Height = height;
    spec.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
        RendererAPI::GetAPI() == RendererAPI::API::Metal ? FramebufferTextureFormat::DEPTH32F :
                                                        FramebufferTextureFormat::Depth};
    return Framebuffer::Create(spec);
}

inline Image Render(SceneSubmission& frame, SceneRenderView& view, const Ref<Framebuffer>& target,
                    const Capture& capture, bool timing = false)
{
    target->Bind();
    if (RendererAPI::GetAPI() == RendererAPI::API::Metal)
        target->Clear(frame.Presentation.Background);
    else {
        RenderCommand::SetClearColor(frame.Presentation.Background);
        RenderCommand::Clear();
    }
    target->ClearAttachment(1, -1);
    SceneRenderer::Render(frame, view, target, [] {}, [] {});
    auto image = capture(target);
    const auto& spec = target->GetSpecification();
    if (!image || !image->Error.empty() ||
        (!timing && (!image->Completed || image->Width != spec.Width || image->Height != spec.Height ||
         image->Color.size() != size_t(spec.Width) * spec.Height ||
         image->Entity.size() != image->Color.size() || image->Depth.size() != image->Color.size())))
        throw std::runtime_error("Incomplete raw forward readback");
    return image;
}

template<class T> inline bool SameBits(const std::vector<T>& a, const std::vector<T>& b)
{
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0;
}

inline void Save(const Image& image, const std::filesystem::path& path)
{
    static_assert(sizeof(glm::vec4) == 16 && sizeof(float) == 4);
    std::ofstream file(path, std::ios::binary);
    for (size_t i = 0; i < image->Color.size(); ++i) {
        file.write(reinterpret_cast<const char*>(&image->Color[i]), 16);
        file.write(reinterpret_cast<const char*>(&image->Entity[i]), 4);
        file.write(reinterpret_cast<const char*>(&image->Depth[i]), 4);
    }
    if (!file) throw std::runtime_error("Could not write raw forward capture");
}

inline void Record(std::ostream& csv, std::string_view clip, std::string_view path, unsigned sample,
                   const Image& image, const Image& fixed, double forward)
{
    uint64_t nan = 0, positiveInfinity = 0, negativeInfinity = 0, negative = 0, outOfHalf = 0;
    uint64_t badDepth = 0, ownerChanged = 0, depthChanged = 0, sameOwnerColorChanged = 0;
    float peak = 0;
    for (size_t i = 0; i < image->Color.size(); ++i) {
        for (int c = 0; c < 4; ++c) {
            const float value = image->Color[i][c];
            nan += std::isnan(value);
            positiveInfinity += std::isinf(value) && value > 0;
            negativeInfinity += std::isinf(value) && value < 0;
            if (std::isfinite(value)) {
                negative += value < 0;
                outOfHalf += std::abs(value) > 65504;
                if (c < 3) peak = std::max(peak, value);
            }
        }
        const float depth = image->Depth[i];
        badDepth += !(depth >= 0 && depth <= 1);
        if (fixed) {
            const bool sameOwner = image->Entity[i] == fixed->Entity[i];
            ownerChanged += !sameOwner;
            depthChanged += std::memcmp(&depth, &fixed->Depth[i], 4) != 0;
            sameOwnerColorChanged += sameOwner &&
                std::memcmp(&image->Color[i], &fixed->Color[i], 16) != 0;
        }
    }
    csv << clip << ',' << path << ',' << sample << ',' << image->Serial << ',' << peak << ',' << nan << ','
        << positiveInfinity << ',' << negativeInfinity << ',' << negative << ',' << outOfHalf << ',' << badDepth
        << ',' << ownerChanged << ',' << depthChanged << ',' << sameOwnerColorChanged << ',' << forward << '\n';
}

inline void DisableEffects(SceneSubmission& frame, std::string_view lane)
{
    frame.Presentation.TemporalAA = false;
    frame.Presentation.AmbientOcclusion.Enabled = false;
    frame.Presentation.ScreenReflections.Enabled = false;
    frame.Presentation.Bloom.Enabled = false;
    frame.Presentation.Shadows.Enabled = false;
    for (auto& light : frame.LocalLights) light.CastShadows = false;
    // Probe-capture layout requires no feedback from baked local captures.
    frame.ReflectionProbes.clear();
    if (lane == "flags") {
        // Packed integer flags are read through FP32 color, so alpha blending
        // and the transmission resolve cannot participate in this replay.
        frame.Presentation.Background = {0, 0, 0, 1};
        frame.Presentation.Environment.Background = false;
        const auto transparent = [](const auto& draw) {
            return std::any_of(draw.Materials.begin(), draw.Materials.end(), [](const auto& material) {
                return material->Alpha == MaterialAlpha::Blend || material->TransmissionFactor > 0;
            });
        };
        frame.Meshes.erase(std::remove_if(frame.Meshes.begin(), frame.Meshes.end(), transparent), frame.Meshes.end());
    }

    if (lane == "direct") {
        frame.Debug = SurfaceView::DirectGGX;
        frame.LinearLightingInspection = true;
        frame.Environment.reset();
        frame.Presentation.Environment = {};
        frame.Presentation.Background = {0, 0, 0, 1};
    } else {
        frame.CaptureRadiance = true;
        if (lane == "ibl") {
            frame.Light.reset();
            frame.LocalLights.clear();
        }
    }
}

inline void Fixture(const std::filesystem::path& output, const Ref<ProjectAssets>& assets,
                    std::ostream& csv, const Capture& capture, std::string_view lane)
{
    const auto source = assets->Mesh("Native/Direct_v1/UnitCube.hmesh");
    if (!source.Accepted) throw std::runtime_error(source.Error);
    const bool stress = lane == "basis-timing" || lane == "basis-witness";
    const unsigned width = stress ? 1920 : 64;
    const auto target = Target(width, stress ? 1080 : 64);
    SceneSubmission frame;
    frame.SceneIdentity = 601;
    frame.Assets = assets;
    frame.Presentation.SceneReferred = true;
    frame.Presentation.Background = {0, 0, 0, 1};
    frame.Camera.Orthographic = true;
    frame.Camera.Position = {0, 0, 3};
    auto geometry = CreateRef<MeshAsset>(*source.Accepted);
    auto& data = geometry->Geometry;
    const auto slot = data.Primitives.front().Slot;
    constexpr float middle = 1.f / 64; // Pixel center x=32 at a 64-pixel viewport.
    data.Vertices = {
        {{middle - .75f, -.75f, 0}, {0, 0, 1}, {1, 0, 0, 1}, {0, 0}},
        {{middle + .75f, -.75f, 0}, {0, 0, 1}, {1, 0, 0, 1}, {1, 0}},
        {{middle - .75f,  .75f, 0}, {0, 0, 1}, {1, 0, 0, 1}, {0, 1}}
    };
    for (auto& vertex : data.Vertices) vertex.UV1 = {1 - vertex.UV.x, vertex.UV.y};
    data.Indices = {0, 1, 2};
    data.Primitives = {{slot, 0, 3, MeshUV0 | MeshUV1, {}}};
    data.UpdateBounds();

    const auto paint = CreateRef<MaterialDefinition>();
    paint->BaseColor = {.72f, .48f, .25f, 1};
    paint->Metallic = .7f;
    paint->Roughness = .22f;
    SubmittedMesh mesh;
    mesh.Picking = -2000000003;
    mesh.Identity = 1;
    mesh.Geometry = geometry;
    mesh.Materials = {paint};
    frame.Meshes = {mesh};
    frame.Light = SubmittedDirectional{glm::normalize(glm::vec3(.08f, -.03f, 1)), glm::vec3(64)};
    DisableEffects(frame, "full");

    uint64_t generation = geometry->Generation;
    for (const std::string_view kind : {"regular", "tangent", "normal", "mapped-regular", "mapped-tangent", "mapped-normal",
                                        "mirrored", "negative", "singular-uv", "mask",
                                        "collapsed-chart", "near-plane", "coplanar", "depth-separated", "coat-map", "coat-collapse", "grazing", "minimum", "maximum", "anisotropy", "anisotropy-regular", "clearcoat",
                                        "sheen", "film", "diffuse-transmission", "layered", "unlit"}) {
        if ((stress || lane == "basis-motion") && kind != "mapped-tangent") continue;
        auto fixture = CreateRef<MeshAsset>(*geometry);
        fixture->Generation = ++generation;
        auto material = CreateRef<MaterialDefinition>(*paint);
        auto& vertices = fixture->Geometry.Vertices;
        auto& draw = frame.Meshes.front();
        draw.Geometry = fixture;
        draw.Materials = {material};
        draw.SetWorld(glm::mat4(1));
        frame.Light = SubmittedDirectional{glm::normalize(glm::vec3(.08f, -.03f, 1)), glm::vec3(64)};
        if (kind == "tangent" || kind == "mapped-tangent" || kind == "anisotropy" || kind == "layered")
            vertices[1].Tangent.x = -1;
        if (kind == "normal" || kind == "mapped-normal") vertices[1].Normal.z = -1;
        if (kind == "collapsed-chart" || kind == "coat-collapse") vertices[1].Tangent.x=-1;
        if (kind == "near-plane") vertices[0].Position.z=-2;
        if (kind == "coat-map" || kind == "coat-collapse") {
            material->ClearcoatFactor=1;
            material->Textures[unsigned(MaterialTexture::ClearcoatNormal)].Image="Reference/Direct_v1/Surfaces/NormalPlusY.tga";
        }
        auto& normalMap = material->Textures[unsigned(MaterialTexture::Normal)];
        if (kind == "mapped-regular" || kind == "mapped-tangent" || kind == "mapped-normal" ||
            kind == "mirrored" || kind == "singular-uv" || kind == "collapsed-chart")
            normalMap.Image = "Reference/Direct_v1/Surfaces/NormalPlusY.tga";
        if (kind == "singular-uv" || kind == "collapsed-chart") normalMap.Coordinates.Scale = {0, 1};
        if (kind == "mask") {
            material->Alpha = MaterialAlpha::Mask;
            for (auto& vertex : vertices) vertex.Color.a = vertex.UV.x;
        }
        if (kind == "mirrored") {
            for (auto& vertex : vertices) vertex.Tangent = {-1, 0, 0, -1};
            normalMap.Coordinates.Set = 1;
            fixture->Geometry.Primitives.front().Attributes |= MeshTangentUV1;
        }
        if (kind == "negative")
            draw.SetWorld(glm::scale(glm::mat4(1), glm::vec3(-1, .75f, 2)));
        if (kind == "grazing")
            frame.Light->ToLight = glm::normalize(glm::vec3(1, 0, .0001f));
        if (kind == "minimum" || kind == "maximum") {
            material->Roughness = kind == "minimum" ? 0.f : 1.f;
            frame.Light = SubmittedDirectional{{0, 0, 1}, glm::vec3(4096)};
        }
        if (kind == "anisotropy" || kind == "anisotropy-regular" || kind == "layered") material->AnisotropyStrength = .8f;
        if (kind == "clearcoat" || kind == "layered") material->ClearcoatFactor = .9f;
        if (kind == "sheen" || kind == "layered") material->SheenColor = {.4f, .25f, .1f};
        if (kind == "film" || kind == "layered") material->IridescenceFactor = .85f;
        if (kind == "diffuse-transmission" || kind == "layered") {
            material->DiffuseTransmissionFactor = .75f;
            material->Metallic = 0;
            frame.Light->ToLight.z *= -1;
        }
        if (kind == "unlit") material->Model = MaterialModel::Unlit;
        if (stress) {
            // Four-pixel stripes place one pixel column on the cancellation line.
            auto& strip = fixture->Geometry;
            const auto corners = strip.Vertices;
            strip.Vertices.clear();
            strip.Indices.clear();
            for (unsigned x=0; x<width; x+=4) {
                const float left=2.f*(float(x)+.5f)/width-1.f;
                const float right=left+8.f/width;
                const uint32_t first=uint32_t(strip.Vertices.size());
                for (unsigned j=0;j<4;++j) {
                    auto v=corners[j&1];
                    v.Position={j&1 ? right : left, j&2 ? 1.f : -1.f, 0};
                    v.UV={float(j&1),float(j>>1)};
                    strip.Vertices.push_back(v);
                }
                for (unsigned j : {0,1,2,2,1,3}) strip.Indices.push_back(first+j);
            }
            strip.Primitives.front().IndexCount=uint32_t(strip.Indices.size());
        }
        fixture->Geometry.UpdateBounds();
        fixture->Geometry.Validate();
        material->Validate();
        SceneRenderView view;
        if (lane == "basis-witness") {
            const auto image = Render(frame, view, target, capture);
            Save(image, output / "strip.raw");
            continue;
        }
        if (stress || lane == "basis-motion") {
            for (int n=-6;n<(stress?48:32);++n) {
                if (!stress) frame.Camera.ViewProjection[3][0]=float(std::max(n,0))*.125f*2.f/width;
                frame.LocalMetrics=view.LocalMetrics;
                const auto result=Render(frame,view,target,capture,stress);
                if(n<0) continue;
                Record(csv,kind,lane,unsigned(n),result,{},view.LocalMetrics->ForwardMilliseconds);
                if (!stress) Save(result,output/("basis-slow-"+std::to_string(1000+n)+".raw"));
            }
            continue;
        }
        if (kind == "coplanar" || kind == "depth-separated") {
            auto overlay=draw;
            overlay.Picking=17;
            overlay.Identity=2;
            if (kind == "depth-separated") overlay.SetWorld(glm::translate(glm::mat4(1),glm::vec3(0,0,-1.f/65536)));
            frame.Meshes.push_back(overlay);
        }
        const auto image = Render(frame, view, target, capture);
        frame.Meshes.resize(1);
        const size_t center = size_t(24) * image->Width + 32;
        if (image->Entity[center] != (kind == "depth-separated" ? 17 : mesh.Picking) && kind != "mask")
            throw std::runtime_error("Analytic triangle missed the antiparallel interpolation sample");
        Save(image, output / (std::string(kind) + ".raw"));
        Record(csv, kind, "fixture", 0, image, {}, 0);
    }
}

inline void Pavilion(const std::filesystem::path& output, const Ref<Project>& project,
                     const Ref<ProjectAssets>& assets, std::ostream& csv, const Capture& capture,
                     std::string_view lane)
{
    const unsigned width = Option("HAZEL_RAW_WIDTH", 960, 96, 3840);
    const unsigned height = width * 9 / 16;
    const unsigned staticFrames = Option("HAZEL_RAW_STATIC_FRAMES", 128, 1, 512);
    const unsigned movingFrames = Option("HAZEL_RAW_MOVING_FRAMES", 32, 1, 128);
    const bool timing = lane == "timing";
    const bool reference = lane == "reference";
    if (reference && width != 960)
        throw std::runtime_error("Pavilion reference windows require 960x540 framing");
    if (timing && RendererAPI::GetAPI() != RendererAPI::API::Metal)
        throw std::runtime_error("Raw forward timing requires the native Metal counter path");
    const auto only = FileSystem::GetEnvironmentPath("HAZEL_RAW_CLIP").string();
    const auto onlyPath = FileSystem::GetEnvironmentPath("HAZEL_RAW_PATH").string();
    const auto target = Target(width, height);
    const auto scene = CreateRef<Scene>();
    SceneSerializer serializer(scene, assets->Root(), false, assets);
    const auto path = Project::ResolveOwnedAsset(assets->Root(), project->GetConfig().StartScene);
    if (!serializer.DeserializeText(FileDocument::Read(path), false))
        throw std::runtime_error(serializer.Report().Error);
    scene->OnViewportResize(width, height);
    auto camera = scene->GetPrimaryCameraEntity();
    const auto baseline = camera.GetComponent<CameraComponent>();
    const RuntimeCameraTour track(Project::ResolveOwnedAsset(assets->Root(), project->GetConfig().CameraTour));
    std::ofstream names(output / "owners.tsv");
    names << "picking\tuuid\tname\n";
    for (auto handle : scene->GetAllEntitiesWith<MeshRendererComponent>()) {
        Entity owner(handle, scene.get());
        names << int(handle) << '\t' << uint64_t(owner.GetUUID()) << '\t' << owner.GetName() << '\n';
    }
    if (!names) throw std::runtime_error("Could not write raw forward owner table");

    struct Shot { const char* Name; double Start; unsigned HotspotFrame; unsigned X, Top; };
    constexpr unsigned regionSize = 64;
    std::ofstream regions;
    if (reference) {
        regions.open(output / "regions.csv");
        regions << "clip,x,top,width,height\n";
    }
    bool attempted = false;
    for (const auto& shot : std::array<Shot, 3>{{
             {"arrival", 8.5, 26, 556, 173}, {"exhibit", 15.5, 20, 617, 0}, {"helmet", 25.5, 14, 420, 142}}}) {
        if (!only.empty() && only != shot.Name) continue;
        if (reference) {
            attempted = true;
            track.Apply(camera, baseline, shot.Start + shot.HotspotFrame / 30.);
            const auto world = scene->GetWorldTransform(camera);
            const auto projection = camera.GetComponent<CameraComponent>().Camera.GetProjection();
            SceneCameraView lens;
            lens.Position = glm::vec3(world[3]);
            lens.ToCamera = glm::normalize(glm::vec3(world[2]));
            lens.View = glm::inverse(world);
            lens.Projection = projection;
            lens.ViewProjection = projection * lens.View;
            lens.Identity = camera.GetUUID();
            auto frame = SceneRenderer::Collect(*scene, lens, {width, height});
            DisableEffects(frame, "direct");

            const auto cropped = Target(regionSize, regionSize);
            SceneRenderView view;
            const unsigned bottom = height - shot.Top - regionSize;
            regions << shot.Name << ',' << shot.X << ',' << shot.Top << ',' << regionSize << ',' << regionSize << '\n';
            const auto grids = std::array<unsigned, 5>{1, 4, 8, 16, 32};
            const unsigned maxGrid = Option("HAZEL_RAW_MAX_GRID", 16, 1, 32);
            for (const unsigned grid : grids) {
                if (grid > maxGrid) break;
                for (unsigned y = 0; y < grid; ++y) {
                    for (unsigned x = 0; x < grid; ++x) {
                        // Keep the original texel footprint and vary the evaluation
                        // point within each pixel independently of temporal jitter.
                        const glm::vec2 sample = (glm::vec2(x, y) + .5f) / float(grid) - .5f;
                        glm::mat4 crop(1);
                        crop[0][0] = float(width) / regionSize;
                        crop[1][1] = float(height) / regionSize;
                        crop[3][0] = (float(width) - 2.f * (float(shot.X) + sample.x)) / regionSize - 1;
                        crop[3][1] = (float(height) - 2.f * (float(bottom) + sample.y)) / regionSize - 1;
                        frame.Camera.Projection = crop * projection;
                        frame.Camera.ViewProjection = frame.Camera.Projection * lens.View;
                        const auto image = Render(frame, view, cropped, capture);
                        Save(image, output / (std::string(shot.Name) + "-grid" + std::to_string(grid) + "-" +
                            std::to_string(y * grid + x) + ".raw"));
                    }
                }
            }
            continue;
        }
        for (std::string_view motion : {"fixed", "slow", "subpixel"}) {
            if ((!onlyPath.empty() && onlyPath != motion) || (timing && motion != "fixed")) continue;
            attempted = true;
            SceneRenderView view;
            Image fixed;
            Image previous;
            const unsigned count = motion == "fixed" ? staticFrames : movingFrames;
            constexpr int warmup = 6;
            for (int n = -warmup; n < int(count); ++n) {
                const double centerTime = shot.Start + shot.HotspotFrame / 30.;
                const double time = motion == "slow" ? centerTime + std::max(n, 0) / 240. : centerTime;
                track.Apply(camera, baseline, time);
                const auto& settings = camera.GetComponent<CameraComponent>();
                const auto world = scene->GetWorldTransform(camera);
                SceneCameraView lens;
                lens.Position = glm::vec3(world[3]);
                lens.ToCamera = glm::normalize(glm::vec3(world[2]));
                lens.View = glm::inverse(world);
                lens.Projection = settings.Camera.GetProjection();
                if (lane == "jitter" && motion == "subpixel") {
                    auto halton=[](unsigned index,unsigned base) {
                        float f=1,result=0;
                        while(index){f/=base; result+=f*(index%base); index/=base;}
                        return result;
                    };
                    const unsigned phase=unsigned(std::max(n,0))%64+1;
                    glm::mat4 shift(1);
                    shift[3][0]=2.f*(halton(phase,2)-.5f)/width;
                    shift[3][1]=2.f*(halton(phase,3)-.5f)/height;
                    lens.Projection=shift*lens.Projection;
                } else if (motion == "subpixel") {
                    glm::mat4 shift(1);
                    shift[3][0] = 2.f * .125f * float(std::max(n, 0)) / float(width);
                    shift[3][1] = 2.f * .0625f * float(std::max(n, 0)) / float(height);
                    lens.Projection = shift * lens.Projection;
                }
                lens.ViewProjection = lens.Projection * lens.View;
                lens.Identity = camera.GetUUID();
                auto frame = SceneRenderer::Collect(*scene, lens, {width, height});
                frame.LocalMetrics = view.LocalMetrics;
                DisableEffects(frame, lane);
                const auto image = Render(frame, view, target, capture, timing);
                if (n < 0) continue;
                if (timing) {
                    Record(csv, shot.Name, "timing", unsigned(n), image, {}, view.LocalMetrics->ForwardMilliseconds);
                    continue;
                }
                Record(csv, shot.Name, motion, unsigned(n), image, motion == "fixed" ? fixed : previous,
                    view.LocalMetrics->ForwardMilliseconds);
                if (n == 0) fixed = image;
                if (motion == "fixed" && (!SameBits(image->Entity, fixed->Entity) ||
                    !SameBits(image->Depth, fixed->Depth) || !SameBits(image->Color, fixed->Color)))
                    throw std::runtime_error(std::string(shot.Name) + " raw fixed pose changed at frame " + std::to_string(n));
                if (n == 0 || motion != "fixed")
                    Save(image, output / (std::string(shot.Name) + "-" + std::string(motion) + "-" +
                        std::to_string(1000 + n) + ".raw"));
                previous = image;
            }
        }
    }
    if (!attempted) throw std::runtime_error("No raw forward capture paths selected");
    if (reference && !regions) throw std::runtime_error("Could not write raw forward reference windows");
}

inline void Run(const std::filesystem::path& output, const Ref<Project>& project,
                const Ref<ProjectAssets>& assets, const Capture& capture, std::string_view lane)
{
    if (lane != "basis-witness" && lane != "basis-timing" && lane != "basis-motion" && lane != "jitter" && lane != "fixture" && lane != "full" && lane != "direct" && lane != "ibl" && lane != "timing" && lane != "reference" && lane != "flags")
        throw std::runtime_error("Unknown raw forward qualification lane: " + std::string(lane));
    std::ofstream csv(output / "frames.csv");
    csv << std::setprecision(9)
        << "clip,path,frame,serial,peak_rgb,nan,pos_inf,neg_inf,negative,out_of_half,bad_depth,"
           "id_changed,depth_changed,same_id_color_changed,forward_gpu_ms\n";
    if (lane == "fixture" || lane == "basis-witness" || lane == "basis-timing" || lane == "basis-motion")
        Fixture(output, assets, csv, capture, lane);
    else
        Pavilion(output, project, assets, csv, capture, lane);
    if (!csv) throw std::runtime_error("Could not write raw forward statistics");
    std::cout << "PASS raw forward capture lane=" << lane << '\n';
}
}
