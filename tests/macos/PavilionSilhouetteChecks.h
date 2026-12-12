#pragma once
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include <fstream>
#include <iomanip>
#include <algorithm>
#include <array>
#include <string_view>

// Probe the authored tour using actual scene submissions and completed GPU attachments.
struct PavilionSilhouetteSite
{
    const char *Name;
    double Time;
    unsigned X, Y;
};

template <typename Collect, typename Capture>
static void CapturePavilionSilhouette(const std::filesystem::path &output, const PavilionSilhouetteSite &site,
                                      const Hazel::FramebufferSpecification &spec,
                                      const Hazel::Ref<Hazel::Framebuffer> &target, Collect &&collect,
                                      Capture &&capture)
{
    using namespace Hazel;
    constexpr unsigned side = 64;
    const auto left = std::min(site.X - side / 2, spec.Width - side);
    const auto top = std::min(unsigned(std::max(0, int(site.Y) - int(side / 2))), spec.Height - side);
    auto fixed = collect(site.Time, 1.f / 30);
    if (fixed.Meshes.empty())
        throw std::runtime_error("Missing frozen scene submission");
    fixed.Presentation.TemporalAA = false;
    fixed.TemporalPhase = 1;
    std::ofstream terms(output / (std::string(site.Name) + "-terms.csv"));
    terms << "sample,lane,x,y,id,depth,r,g,b\n" << std::setprecision(10);
    // Matched isolated direct-light raster for the MetalCup comparison.
    if (const auto exportDir = FileSystem::GetEnvironmentPath("HAZEL_SILHOUETTE_RING"); !exportDir.empty())
    {
        if (std::string_view(site.Name) == "helmet")
            return;
        auto ring = fixed;
        const int owner = std::string_view(site.Name) == "arrival" ? 47 : 46;
        ring.Meshes.erase(std::remove_if(ring.Meshes.begin(), ring.Meshes.end(),
                                         [&](const auto &mesh) { return mesh.Picking != owner; }),
                          ring.Meshes.end());
        ring.LocalLights.erase(std::remove_if(ring.LocalLights.begin(), ring.LocalLights.end(),
                                              [](const auto &light) { return light.Identity != 19; }),
                               ring.LocalLights.end());
        if (ring.Meshes.size() != 1 || ring.LocalLights.size() != 1)
            throw std::runtime_error("Ring comparison lost its source owner");
        ring.Light.reset();
        ring.Environment.reset();
        ring.Presentation.Environment = {};
        ring.ReflectionProbes.clear();
        ring.Presentation.Background = {0, 0, 0, 1};
        ring.Presentation.Shadows.Enabled = false;
        ring.Presentation.Bloom.Enabled = false;
        ring.Presentation.AmbientOcclusion.Enabled = false;
        ring.Presentation.ScreenReflections.Enabled = false;
        ring.CaptureRadiance = true;
        const auto &mesh = ring.Meshes.front();
        const auto &g = mesh.GeometryForDraw();
        if (g.Primitives.size() != 1)
            throw std::runtime_error("Ring material range changed");
        const auto &mat = *mesh.Materials.front();
        const auto &light = ring.LocalLights.front();
        std::ofstream vertices(exportDir / (std::string(site.Name) + ".verts"), std::ios::binary);
        const auto put = [&](glm::vec4 v) { vertices.write(reinterpret_cast<const char *>(&v), sizeof(v)); };
        put(glm::vec4(ring.Camera.Position, 1));
        put(mat.BaseColor);
        put({mat.Metallic, mat.Roughness, mat.ClearcoatFactor, mat.ClearcoatRoughness});
        put(glm::vec4(light.Position, light.Range));
        put(glm::vec4(light.Incident, 1));
        for (auto index : g.Indices)
        {
            const auto &v = g.Vertices.at(index);
            const auto w = mesh.World * glm::vec4(v.Position, 1);
            put(ring.Camera.ViewProjection * w);
            put(w);
            put(glm::vec4(glm::normalize(glm::mat3(mesh.Normal) * v.Normal), 0));
        }
        std::ofstream sampleFile(exportDir / (std::string(site.Name) + "-hazel.csv"));
        for (int i = -1; i < 64; ++i)
        {
            auto packet = ring;
            glm::mat4 shift(1);
            if (i >= 0)
            {
                shift[3][0] = 2 * ((i % 8 + .5f) / 8 - .5f) / spec.Width;
                shift[3][1] = 2 * ((i / 8 + .5f) / 8 - .5f) / spec.Height;
            }
            packet.Camera.ViewProjection = shift * ring.Camera.ViewProjection;
            SceneRenderView isolated;
            target->Bind();
            target->Clear({0, 0, 0, 1});
            target->ClearAttachment(1, -1);
            SceneRenderer::Render(packet, isolated, target, [] {}, [] {});
            const auto result = capture(target);
            if (!result || !result->Completed || !result->Error.empty())
                throw std::runtime_error("Ring readback failed");
            auto j = (spec.Height - 1 - site.Y) * spec.Width + site.X;
            auto c = result->Color[j];
            sampleFile << i << ',' << result->Entity[j] << ',' << c.r << ',' << c.g << ',' << c.b << '\n';
        }
        return;
    }
    // Per-light observations keep tile indices, shadow admission and geometry fixed.
    std::ofstream lightTerms(output / (std::string(site.Name) + "-lights.csv"));
    lightTerms << "index,uuid,kind,r,g,b\n" << std::setprecision(10);
    for (size_t k = 0; k < fixed.LocalLights.size(); ++k)
    {
        auto packet = fixed;
        packet.Debug = SurfaceView::DirectGGX;
        packet.LinearLightingInspection = true;
        if (packet.Light)
            packet.Light->Incident = {0, 0, 0};
        for (size_t j = 0; j < packet.LocalLights.size(); ++j)
            if (k != j)
                packet.LocalLights[j].Incident = {0, 0, 0};
        SceneRenderView isolated;
        target->Bind();
        target->Clear(packet.Presentation.Background);
        target->ClearAttachment(1, -1);
        SceneRenderer::Render(packet, isolated, target, [] {}, [] {});
        auto result = capture(target);
        if (!result || !result->Completed || !result->Error.empty())
            throw std::runtime_error("Incomplete local-light replay");
        auto rgb = result->Color[(spec.Height - 1 - site.Y) * spec.Width + site.X];
        lightTerms << k << ',' << packet.LocalLights[k].Identity << ','
                   << (packet.LocalLights[k].OuterCos < 0 ? "point" : "spot") << ',' << rgb.r << ',' << rgb.g
                   << ',' << rgb.b << '\n';
    }
    for (int index : {-1, 0, 16, 495, 528, 1023})
    {
        auto pose = fixed;
        if (index >= 0)
        {
            glm::mat4 shift(1);
            shift[3][0] = 2 * ((index % 32 + .5f) / 32 - .5f) / spec.Width;
            shift[3][1] = 2 * ((index / 32 + .5f) / 32 - .5f) / spec.Height;
            pose.Camera.ViewProjection = shift * fixed.Camera.ViewProjection;
        }
        for (std::string_view lane :
             {"world", "repeat", "direct", "sun", "locals", "diffuse-ibl", "specular-ibl", "no-ssr", "base-normal",
              "geometry-normal", "parameters", "position", "horizon"})
        {
            auto packet = pose;
            if (lane == "direct" || lane == "sun" || lane == "locals")
                packet.Debug = SurfaceView::Direct;
            if (lane == "sun")
                for (auto &light : packet.LocalLights)
                    light.Incident = {0, 0, 0};
            if (lane == "locals" && packet.Light)
                packet.Light->Incident = {0, 0, 0};
            if (lane == "diffuse-ibl")
                packet.Debug = SurfaceView::DiffuseIBL;
            if (lane == "specular-ibl")
                packet.Debug = SurfaceView::SpecularIBL;
            if (lane == "no-ssr")
                packet.Presentation.ScreenReflections.Enabled = false;
            if (lane == "base-normal")
                packet.Debug = SurfaceView::BaseNormal;
            if (lane == "geometry-normal")
                packet.Debug = SurfaceView::GeometricNormal;
            if (lane == "parameters")
                packet.Debug = SurfaceView::SurfaceParameters;
            if (lane == "position")
                packet.Debug = SurfaceView::WorldPosition;
            if (lane == "horizon")
                packet.Debug = SurfaceView::NormalHorizon;
            packet.LinearLightingInspection = packet.Debug != SurfaceView::Shaded;
            SceneRenderView isolated;
            target->Bind();
            target->Clear(packet.Presentation.Background);
            target->ClearAttachment(1, -1);
            SceneRenderer::Render(packet, isolated, target, [] {}, [] {});
            const auto sample = capture(target);
            if (!sample || !sample->Completed || !sample->Error.empty())
                throw std::runtime_error("Incomplete silhouette probe");
            for (unsigned y = site.Y - 1; y <= site.Y + 1; ++y)
                for (unsigned x = site.X - 1; x <= site.X + 1; ++x)
                {
                    const auto i = (spec.Height - 1 - y) * spec.Width + x;
                    const auto rgb = sample->Color[i];
                    terms << index << ',' << lane << ',' << x << ',' << y << ',' << sample->Entity[i] << ','
                          << sample->Depth[i] << ',' << rgb.r << ',' << rgb.g << ',' << rgb.b << '\n';
                }
        }
    }
    std::ofstream matrix(output / (std::string(site.Name) + "-matrix.csv"));
    matrix << "lane,frame,phase,x,y,id,depth,r,g,b\n" << std::setprecision(10);
    std::vector<SceneSubmission> moving;
    for (int n = 0; n < 16; ++n)
    {
        moving.push_back(collect(site.Time + n / 30., 0.f));
    }
    const bool residual = std::getenv("HAZEL_SILHOUETTE_RESIDUAL") != nullptr;
    if (residual)
        for (unsigned n = 0; n < 4; ++n)
        {
            std::vector<glm::dvec3> sum(side * side);
            std::vector<int> owner(side * side);
            std::vector<uint8_t> mixed(side * side);
            for (unsigned phase = 0; phase < 64; ++phase)
            {
                auto packet = moving[n];
                packet.TemporalPhase = 1;
                packet.Presentation.TemporalAA = false;
                glm::mat4 shift(1);
                shift[3][0] = 2 * ((phase % 8 + .5f) / 8 - .5f) / spec.Width;
                shift[3][1] = 2 * ((phase / 8 + .5f) / 8 - .5f) / spec.Height;
                packet.Camera.ViewProjection = shift * packet.Camera.ViewProjection;
                SceneRenderView state;
                target->Bind();
                target->Clear(packet.Presentation.Background);
                target->ClearAttachment(1, -1);
                SceneRenderer::Render(packet, state, target, [] {}, [] {});
                auto image = capture(target);
                if (!image || !image->Completed || !image->Error.empty())
                    throw std::runtime_error("Incomplete moving reference");
                for (unsigned y = 0; y < side; ++y)
                    for (unsigned x = 0; x < side; ++x)
                    {
                        const auto j = y * side + x, i = (spec.Height - 1 - top - y) * spec.Width + left + x;
                        if (phase == 0)
                            owner[j] = image->Entity[i];
                        else
                            mixed[j] |= owner[j] != image->Entity[i];
                        sum[j] += glm::dvec3(image->Color[i]);
                    }
            }
            std::ofstream file(output / (std::string(site.Name) + "-ref-" + std::to_string(n) + ".bin"),
                               std::ios::binary);
            for (unsigned j = 0; j < side * side; ++j)
            {
                const glm::vec3 rgb = sum[j] / 64.;
                file.write(reinterpret_cast<const char *>(&rgb.x), 12);
                file.put(char(mixed[j]));
            }
        }
    const bool spatialControl = std::getenv("HAZEL_SILHOUETTE_SPATIAL") != nullptr;
    for (char lane : spatialControl ? std::string("CS") : std::string("ABCDE"))
    {
        target->SetReconstruction(lane == 'E' ? ReconstructionMode::MetalFXTemporal : ReconstructionMode::Basic);
        SceneRenderView state;
        state.SpatialReconstruction = lane == 'S';
        for (int n = -16; n < 16; ++n)
        {
            auto packet = lane < 'C' ? fixed : moving[std::max(0, n)];
            packet.Presentation.TemporalAA = lane == 'D';
            packet.TemporalPhase = 1;
            if (lane == 'B')
            {
                auto halton = [](int t, int base) {
                    float r = 0, f = 1;
                    while (t)
                    {
                        f /= float(base);
                        r += f * (t % base);
                        t /= base;
                    }
                    return r;
                };
                glm::mat4 shift(1);
                shift[3][0] = 2 * (halton(n + 17, 2) - .5f) / spec.Width;
                shift[3][1] = 2 * (halton(n + 17, 3) - .5f) / spec.Height;
                packet.Camera.ViewProjection = shift * packet.Camera.ViewProjection;
            }
            target->Bind();
            target->Clear(packet.Presentation.Background);
            target->ClearAttachment(1, -1);
            SceneRenderer::Render(packet, state, target, [] {}, [] {});
            auto image = capture(target);
            if (!image || !image->Completed || !image->Error.empty())
                throw std::runtime_error("Incomplete moving replay");
            if (n < 0)
                continue;
            if (lane == 'E' && !state.Temporal.MetalFX)
                throw std::runtime_error("MetalFX inactive");
            if ((residual || spatialControl) && n < 4 && lane >= 'C')
            {
                std::ofstream f(output / (std::string(site.Name) + "-" + lane + "-" + std::to_string(n) + ".bin"),
                                std::ios::binary);
                const auto reproject = moving[std::max(n - 1, 0)].Camera.ViewProjection *
                                       glm::inverse(moving[n].Camera.ViewProjection);
                for (unsigned y = 0; y < side; ++y)
                    for (unsigned x = 0; x < side; ++x)
                    {
                        unsigned px = left + x, py = top + y, i = (spec.Height - 1 - py) * spec.Width + px;
                        glm::vec4 h =
                            reproject * glm::vec4(2 * (px + .5f) / spec.Width - 1,
                                                  1 - 2 * (py + .5f) / spec.Height, 2 * image->Depth[i] - 1, 1);
                        glm::vec3 prev = h / h.w;
                        glm::vec3 at((prev.x + 1) * spec.Width * .5f - .5f - left,
                                     (1 - prev.y) * spec.Height * .5f - .5f - top, prev.z * .5f + .5f);
                        f.write(reinterpret_cast<const char *>(&image->Color[i].x), 12);
                        f.write(reinterpret_cast<const char *>(&image->Entity[i]), 4);
                        f.write(reinterpret_cast<const char *>(&image->Depth[i]), 4);
                        f.write(reinterpret_cast<const char *>(&at.x), 12);
                    }
            }
            for (unsigned y = site.Y - 1; y <= site.Y + 1; ++y)
                for (unsigned x = site.X - 1; x <= site.X + 1; ++x)
                {
                    auto i = (spec.Height - 1 - y) * spec.Width + x;
                    auto c = image->Color[i];
                    matrix << lane << ',' << n << ',' << state.Temporal.Phase << ',' << x << ',' << y << ','
                           << image->Entity[i] << ',' << image->Depth[i] << ',' << c.r << ',' << c.g << ',' << c.b
                           << '\n';
                }
        }
    }
    target->SetReconstruction(ReconstructionMode::Basic);
}
