#include "hzpch.h"
#include "SceneRenderer.h"
#include "SceneVisibility.h"
#include "RenderRevision.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Renderer/Drawing/MeshGeometry.h"
#include "Hazel/Renderer/Scene/Lighting.h"
#include "Hazel/Scene/Entity.h"
#include "Hazel/Scene/Scene.h"
#include <glm/gtc/matrix_inverse.hpp>
#include <chrono>
#include <cmath>
#include <type_traits>
namespace Hazel
{
void RenderMesh::SetWorld(const glm::mat4 &world)
{
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!std::isfinite(world[c][r]))
                throw std::runtime_error("Mesh world transform is nonfinite");
    auto determinant = glm::determinant(glm::mat3(world));
    if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12f)
        throw std::runtime_error("Mesh world transform is singular");
    World = world;
    Normal = glm::mat4(glm::inverseTranspose(glm::mat3(world)));
    Handedness = determinant < 0 ? -1 : 1;
}
void SceneRenderer::ValidateMaterial(const MaterialDefinition &material,
                                     const ScenePresentation &presentation)
{
    if (material.Model == MaterialModel::MetallicRoughness && !presentation.SceneReferred)
        throw std::runtime_error(
            "Lit materials require Scene-referred presentation in Scene Settings");
}
namespace
{
template<class T>
void Accept(RenderRevision &root, RenderAssets<T> &table, const RenderAssets<T> *previous,
            const std::filesystem::path &path, Ref<const T> value)
{
    auto &asset = table[path];
    if (previous) {
        const auto prior = previous->find(path);
        if (prior != previous->end()) asset = prior->second;
    }
    if (!asset.Handle.Slot) {
        if (root.LastAssetSlot == UINT32_MAX) throw std::overflow_error("Render asset slots exhausted");
        asset.Handle = {root.SceneIdentity, ++root.LastAssetSlot, root.Serial};
    }
    if (asset.Value != value) asset.Content = root.Serial;
    asset.Value = std::move(value);
}

// One rigid instance. Opposite, single-sided sections give a black opaque
// back without making either the shading or sampling material two-sided.
Ref<const MeshAsset> PanelGeometry()
{
    static const auto panel = [] {
        auto mesh = CreateRef<MeshAsset>();
        mesh->Definition.ID = 1;
        mesh->Definition.Name = "Rectangular light";
        mesh->Definition.Slots = {{1,"Front",{}}, {2,"Back",{}}};
        auto& g = mesh->Geometry;
        g.Mesh = 1;
        for (float side : {-1.f, 1.f}) {
            for (glm::vec2 xy : {glm::vec2(-1,-1), glm::vec2(1,-1), glm::vec2(1,1), glm::vec2(-1,1)}) {
                MeshVertex v;
                v.Position = glm::vec3(xy * .5f, 0);
                v.Normal.z = side;
                g.Vertices.push_back(v);
            }
        }
        g.Indices = {0,2,1, 0,3,2, 4,5,6, 4,6,7};
        g.Primitives = {{1,0,6,0,{}}, {2,6,6,0,{}}};
        g.UpdateBounds();
        g.Validate();
        return mesh;
    }();
    return panel;
}

RenderMesh MakePanel(RenderRevision& frame, const RenderRevision* old, const SubmittedRectLight& light)
{
    RenderMesh draw;
    draw.RectPanel = true;
    // Absolute keys cannot alias legal project-relative references. These
    // values live in the revision tables only and never enter a file resolver.
    const std::filesystem::path panel("/Hazel/RectLight");
    if (!frame.Geometry.count(panel))
        Accept(frame, frame.Geometry, old ? &old->Geometry : nullptr, panel, PanelGeometry());
    const auto& geometry = frame.Geometry.at(panel);
    draw.Geometry = geometry.Value;
    draw.Topology = {geometry.Handle.Slot, geometry.Handle.Generation, geometry.Content};
    auto bind = [&](const std::filesystem::path& key, glm::vec3 emission) {
        if (!frame.Materials.count(key)) {
            const float strength = std::max({emission.x, emission.y, emission.z});
            const auto color = strength > 0 ? emission / strength : glm::vec3(0);
            Ref<const MaterialDefinition> accepted;
            if (old) {
                auto prior = old->Materials.find(key);
                if (prior != old->Materials.end()) {
                    const auto& value = prior->second.Value;
                    if (value->Emissive == color && value->EmissiveStrength == strength) accepted = value;
                }
            }
            if (!accepted) {
                auto m = CreateRef<MaterialDefinition>();
                m->Name = "Rectangular light";
                m->BaseColor = {0,0,0,1};
                m->SpecularFactor = 0;
                m->EmissiveStrength = strength;
                m->Emissive = color;
                m->Validate();
                accepted = m;
            }
            Accept(frame, frame.Materials, old ? &old->Materials : nullptr, key, accepted);
        }
        const auto& material = frame.Materials.at(key);
        draw.Materials.push_back(material.Value);
        draw.Bindings.push_back({material.Handle.Slot, material.Handle.Generation, material.Content});
        draw.Appearance = std::max(draw.Appearance, material.Content);
    };
    bind(panel / std::to_string(light.Identity), light.Radiance);
    bind(panel / "Back", glm::vec3(0));
    draw.SetWorld(glm::mat4(glm::vec4(light.X,0), glm::vec4(light.Y,0),
                           glm::vec4(-light.Normal,0), glm::vec4(light.Position,1)));
    return draw;
}
}

Ref<const RenderRevision> Scene::SealRenderScene(std::string *bindingErrors, bool captureOnly, uint64_t extraSubject)
{
    CheckThread();
    static const bool trace = DaylightTraceEnabled();
    const auto begin = trace ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    // Direct captures and scrubbed editor seals can precede a scene tick.
    // Runtime and Simulate already settle sockets after the fixed step.
    if ((!m_IsRunning && !IsSimulating()) || m_JointAttachments.empty())
        UpdateJointAttachments();
    auto &scene = *this;
    auto candidate = CreateRef<RenderRevision>();
    auto &frame = *candidate;
    const auto old = m_RenderRevision;
    frame.SceneIdentity = RenderEpoch();
    if (m_RenderSerial == UINT64_MAX) throw std::overflow_error("Render serial exhausted");
    frame.Serial = ++m_RenderSerial;
    frame.LastAssetSlot = old ? old->LastAssetSlot : 0;
    frame.CaptureOnly = captureOnly;
    frame.Presentation = scene.Presentation();
    frame.Presentation.Validate();
    auto track = [&](uint64_t id) {
        if (id && !frame.FocusSubjects.count(id) && IsEntityValid(id))
            frame.FocusSubjects.emplace(id, glm::vec3(GetRenderWorldTransform(GetEntityByUUID(id))[3]));
    };
    track(extraSubject);
    for (auto h : GetAllEntitiesWith<CameraComponent>())
        track(m_Registry.get<CameraComponent>(h).DepthOfField.TrackedSubject);
    frame.Assets = scene.GetAssets();
    frame.AcceptedEpoch = frame.Assets ? frame.Assets->Epoch() : 0;
    auto daylight=frame.Presentation.Daylight;
    const auto problem=DaylightProblem();
    if (daylight.Linked) {
        if (!problem.empty()) {
            if (bindingErrors) *bindingErrors+=problem+"\n";
            else throw std::runtime_error(problem);
            frame.Diagnostic=true;
        }
    }
    if (!daylight.Linked && !frame.Presentation.Environment.Asset.empty())
    {
        if (!frame.Assets)
            throw std::runtime_error("Image environment requires project assets");
        auto environment = frame.Assets->Environment(frame.Presentation.Environment.Asset);
        if (!environment.Accepted || !environment.Error.empty())
            throw std::runtime_error(environment.Error);
        frame.Environment = environment.Accepted;
    }
    auto generation = [&](UUID id, std::type_index type) {
        return std::max(GetAuthoringLifetime(id), GetAuthoringComponentVersion(id, type));
    };
    for (auto h : scene.GetAllEntitiesWith<ReflectionProbeComponent>())
    {
        if (captureOnly) break;
        Entity entity(h, &scene);
        const auto &probe = entity.GetComponent<ReflectionProbeComponent>();
        probe.Validate();
        if (!probe.Enabled)
            continue;
        if (frame.ReflectionProbes.size() == MaxReflectionProbes)
            throw std::runtime_error("Only two enabled reflection probes are supported");
        if (!frame.Assets || !frame.Presentation.SceneReferred)
            throw std::runtime_error("Enabled reflection probes require scene-referred presentation and project assets");
        const glm::vec3 position(scene.GetRenderWorldTransform(entity)[3]);
        probe.ValidatePosition(position);
        const auto environment = frame.Assets->Environment(probe.Environment);
        if (!environment.Accepted || !environment.Error.empty())
            throw std::runtime_error(environment.Error);
        ValidateReflectionProbeEnvironment(*environment.Accepted);
        frame.ReflectionProbes.push_back({uint64_t(entity.GetUUID()), position, probe.InfluenceHalfSize,
            probe.ProjectionOffset, probe.ProjectionHalfSize, probe.BlendDistance, environment.Accepted});
        frame.ReflectionProbes.back().Handle = {frame.SceneIdentity, uint32_t(entt::registry::entity(h)) + 1,
            generation(entity.GetUUID(), typeid(ReflectionProbeComponent))};
    }
    std::sort(frame.ReflectionProbes.begin(), frame.ReflectionProbes.end(),
              [](const auto &a, const auto &b) { return a.Identity < b.Identity; });
    DaylightSample published;
    for (auto h : scene.GetAllEntitiesWith<DirectionalLightComponent>())
    {
        Entity e(h, &scene);
        auto &light = e.GetComponent<DirectionalLightComponent>();
        light.Validate();
        if (!light.Enabled)
            continue;
        if (daylight.Linked && (!problem.empty() || uint64_t(e.GetUUID())!=daylight.Sun))
            continue;
        if (frame.Light)
            throw std::runtime_error(
                "Only one enabled directional light is supported");
        if (daylight.Linked) {
            if (!m_Daylight) m_Daylight=std::make_unique<DaylightProvider>();
            daylight.Haze=DaylightHaze();
            published=m_Daylight->Evaluate(daylight,SolarTime());
            frame.SolarTime=published.Hour;
            frame.SolarHaze=published.Haze;
            frame.SolarAxis=published.Sun.ToSun;
            frame.AirMean=published.AirMean;
            frame.Environment=published.Sky;
            frame.SolarFrame.Yaw=published.Sun.Elevation<=-18 ? 0 : published.Sun.Yaw;
            if (published.Sun.Elevation<=0) continue;
            frame.Light=SubmittedDirectional{published.Sun.ToSun,published.Incident};
        } else {
            frame.Light = SubmittedDirectional{-DirectionalTravel(scene.GetRenderWorldTransform(e)),
                                               light.Color * light.Intensity};
        }
        frame.DirectionalID = uint64_t(e.GetUUID());
        frame.Light->Handle = {frame.SceneIdentity, uint32_t(entt::registry::entity(h)) + 1,
            generation(e.GetUUID(), typeid(DirectionalLightComponent))};
    }
    if (daylight.Linked && frame.Environment) {
        if (InspectDaylight==DaylightView::Direct) frame.Environment.reset();
        if (InspectDaylight==DaylightView::Sky) frame.Light.reset();
        if (InspectDaylight==DaylightView::Background) {
            frame.Light.reset();
            frame.SolarFrame.Lighting=false;
        }
    }
    const auto localStart=std::chrono::steady_clock::now();
    auto collectLocal = [&](auto component) {
        using T = decltype(component);
        for (auto h : scene.GetAllEntitiesWith<T>()) {
            Entity e(h, &scene);
            const auto &light = e.GetComponent<T>();
            light.Validate();
            if (!light.Enabled) continue;
            const auto world = scene.GetRenderWorldTransform(e);
            SubmittedLocalLight submitted;
            submitted.Identity = uint64_t(e.GetUUID());
            const auto slot = 2u * uint32_t(entt::registry::entity(h)) + (std::is_same_v<T, SpotLightComponent> ? 2u : 1u);
            submitted.Handle = {frame.SceneIdentity, slot, generation(e.GetUUID(), typeid(T))};
            submitted.Position = LightPosition(world);
            submitted.Incident = light.Color * light.Intensity;
            submitted.Range = light.Range;
            submitted.CastShadows = light.CastShadows;
            submitted.ShadowResolution = light.ShadowResolution;
            if constexpr (std::is_same_v<T, SpotLightComponent>) {
                submitted.Direction = DirectionalTravel(world);
                submitted.InnerCos = std::cos(light.InnerCone);
                submitted.OuterCos = std::cos(light.OuterCone);
                submitted.ShadowUp = glm::vec3(world[1]);
            }
            frame.LocalLights.push_back(submitted);
        }
    };
    collectLocal(PointLightComponent{});
    collectLocal(SpotLightComponent{});
    if (frame.LocalLights.size() > MaxLocalLights)
        throw std::runtime_error("Scene exceeds 320 enabled local lights; no lights were truncated");
    std::sort(frame.LocalLights.begin(), frame.LocalLights.end(), [](const auto &a, const auto &b) {
        return a.Identity!=b.Identity?a.Identity<b.Identity:a.OuterCos<b.OuterCos;
    });
    frame.LightCollectionMilliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-localStart).count();
    frame.CollectCasters = (frame.Presentation.Shadows.Enabled && frame.Light) ||
        std::any_of(frame.LocalLights.begin(), frame.LocalLights.end(), [](const auto& light) {
            return light.CastShadows && glm::any(glm::greaterThan(light.Incident, glm::vec3(0)));
        });
    const auto meshes = scene.GetAllEntitiesWith<MeshRendererComponent>();
    const auto panels = scene.GetAllEntitiesWith<RectLightComponent>();
    frame.Instances.reserve(meshes.size() + panels.size());
    frame.Slots.reserve(meshes.size() + panels.size());
    auto publish = [&](Entity e, RenderMesh draw, std::type_index type) {
        const auto h = entt::entity(e);
        draw.Picking = int(h);
        draw.Identity = uint64_t(e.GetUUID());
        const auto lifetime = GetAuthoringLifetime(draw.Identity);
        const auto component = GetAuthoringComponentVersion(draw.Identity, type);
        const auto slot = uint32_t(entt::registry::entity(h)) + 1;
        draw.Instance = {frame.SceneIdentity, slot, frame.Serial};
        frame.Slots.emplace(slot, frame.Instances.size());
        if (old) {
            const auto found = old->Slots.find(slot);
            if (found != old->Slots.end()) {
                const auto &prior = old->Instances[found->second];
                const auto &before = prior->Draw;
                if (before.RectPanel == draw.RectPanel && before.Identity == draw.Identity && prior->Lifetime == lifetime && prior->Component == component) {
                    draw.Instance = before.Instance;
                    if (before.World == draw.World && before.Picking == draw.Picking &&
                        before.Posed == draw.Posed && before.PoseDiscontinuity == draw.PoseDiscontinuity &&
                        before.Appearance == draw.Appearance && before.Geometry == draw.Geometry && before.Materials == draw.Materials) {
                        frame.Instances.push_back(prior);
                        ++frame.Retained;
                        return prior->Draw.Instance;
                    }
                }
            }
        }
        draw.InstanceContent = frame.Serial;
        frame.Instances.push_back(CreateRef<RenderInstance>(RenderInstance{lifetime, component, frame.Serial, std::move(draw)}));
        return frame.Instances.back()->Draw.Instance;
    };
    for (auto h : meshes)
    {
        Entity e(h, &scene);
        auto &binding = e.GetComponent<MeshRendererComponent>();
        if (binding.Mesh.empty())
            continue;
        if (!frame.Assets)
            throw std::runtime_error("Mesh rendering requires project-owned assets");
        RenderMesh draw;
        const std::filesystem::path *reference = &binding.Mesh;
        auto report = [&](const std::string &reason) {
            if (!bindingErrors)
                throw std::runtime_error(reason);
            if (!bindingErrors->empty())
                *bindingErrors += "\n";
            *bindingErrors += fmt::format("{} ({}), {}: {}. Check or reassign the binding.",
                e.GetName(), uint64_t(e.GetUUID()), reference->generic_u8string(), reason);
        };
        try
        {
            auto existing = frame.Geometry.find(binding.Mesh);
            if (existing == frame.Geometry.end()) {
                auto resolution = frame.Assets->Mesh(binding.Mesh);
                // A cache fallback is valid in the old root. Combining it with
                // freshly accepted overrides would create an unverified cut.
                if (!resolution.Accepted || !resolution.Error.empty())
                    throw std::runtime_error(resolution.Error);
                Accept(frame, frame.Geometry, old ? &old->Geometry : nullptr, binding.Mesh, resolution.Accepted);
                draw.Geometry = resolution.Accepted;
            } else draw.Geometry = existing->second.Value;
            const auto &mesh = frame.Geometry.at(binding.Mesh);
            draw.Topology = {mesh.Handle.Slot, mesh.Handle.Generation, mesh.Content};
            const auto &slots = draw.Geometry->Definition.Slots;
            for (const auto &replacement : binding.Materials)
                if (std::none_of(slots.begin(), slots.end(), [&](const auto &slot) { return slot.ID == replacement.first; }))
                {
                    reference = &replacement.second;
                    throw std::runtime_error("Material override refers to an unknown mesh slot");
                }
            for (const auto &primitive : draw.Geometry->Geometry.Primitives)
            {
                const auto slot = std::find_if(slots.begin(), slots.end(),
                    [&](const auto &item) { return item.ID == primitive.Slot; });
                if (slot == slots.end()) throw std::runtime_error("Primitive has no material slot");
                const auto override = binding.Materials.find(primitive.Slot);
                reference = override == binding.Materials.end() ? &slot->Material : &override->second;
                ++frame.MaterialRequests;
                auto found = frame.Materials.find(*reference);
                if (found == frame.Materials.end()) {
                    const auto material = frame.Assets->Material(*reference);
                    if (!material.Accepted || !material.Error.empty())
                        throw std::runtime_error(material.Error);
                    SceneRenderer::ValidateMaterial(*material.Accepted, frame.Presentation);
                    const auto &textures = material.Accepted->Textures;
                    for (size_t role = 0; role < textures.size(); ++role) {
                        const auto &map = textures[role];
                        if (map.Image.empty()) continue;
                        ++frame.ImageRequests;
                        if (!frame.Images.count(map.Image))
                            Accept(frame, frame.Images, old ? &old->Images : nullptr,
                                   map.Image, frame.Assets->Image(map.Image));
                        const auto &image = frame.Images.at(map.Image).Value;
                        if (image->Cooked)
                            ValidateCookedMaterialTexture(MaterialTexture(role), map.Image, *image->Cooked);
                    }
                    Accept(frame, frame.Materials, old ? &old->Materials : nullptr, *reference, material.Accepted);
                    found = frame.Materials.find(*reference);
                    for (const auto &map : textures)
                        if (!map.Image.empty())
                            found->second.Content = std::max(found->second.Content, frame.Images.at(map.Image).Content);
                }
                draw.Appearance = std::max(draw.Appearance, found->second.Content);
                ValidateMaterialCoordinates(*found->second.Value, primitive);
                draw.Materials.push_back(found->second.Value);
                const auto &accepted = found->second;
                draw.Bindings.push_back({accepted.Handle.Slot, accepted.Handle.Generation, accepted.Content});
            }
        }
        catch (const std::exception &error)
        {
            frame.Diagnostic = true;
            report(error.what());
            continue;
        }
        draw.Posed = scene.PresentedSkin(e, draw.Geometry->Geometry);
        if (draw.Posed)
            draw.PoseDiscontinuity = scene.AnimationTransport(e).Discontinuity;
        draw.SetWorld(scene.GetRenderWorldTransform(e));
        publish(e, std::move(draw), typeid(MeshRendererComponent));
    }
    unsigned spotMaps = 0, panelMaps = 0;
    if (panels.size()) {
        for (const auto& l : frame.LocalLights)
            if (l.CastShadows && l.OuterCos != -1) ++spotMaps;
    }
    // Stable sampling order and reproducible diagnostics across prefab/scene copies.
    std::vector<entt::entity> ordered(panels.begin(), panels.end());
    std::sort(ordered.begin(), ordered.end(), [&](auto a, auto b) {
        return uint64_t(Entity(a, &scene).GetUUID()) < uint64_t(Entity(b, &scene).GetUUID());
    });
    for (auto h : ordered) {
        Entity e(h, &scene);
        const auto& light = e.GetComponent<RectLightComponent>();
        if (!light.Enabled) continue;
        SubmittedRectLight submitted;
        try {
            if (!frame.Presentation.SceneReferred)
                throw std::runtime_error("Use Scene-referred presentation for a rectangular light");
            if (e.HasComponent<MeshRendererComponent>() && !e.GetComponent<MeshRendererComponent>().Mesh.empty())
                throw std::runtime_error("Move the mesh and rectangular light to separate entities");
            static_cast<RectEmitter&>(submitted) = ResolveRectLight(light, scene.GetRenderWorldTransform(e));
            submitted.Identity = uint64_t(e.GetUUID());
            submitted.CastShadows = light.CastShadows;
            ValidateRectCapacity(unsigned(frame.RectLights.size()) + 1, panelMaps + unsigned(light.CastShadows), spotMaps);
        } catch (const std::exception& error) {
            if (!bindingErrors) throw;
            frame.Diagnostic = true;
            if (!bindingErrors->empty()) *bindingErrors += "\n";
            frame.RejectedPanels.emplace_back(uint64_t(e.GetUUID()), error.what());
            *bindingErrors += fmt::format("{} ({}), rectangular light disabled: {}", e.GetName(), uint64_t(e.GetUUID()), error.what());
            continue;
        }
        auto draw = MakePanel(frame, old.get(), submitted);
        submitted.Handle = publish(e, std::move(draw), typeid(RectLightComponent));
        frame.RectLights.push_back(submitted);
        if (light.CastShadows) ++panelMaps;
    }
    frame.CollectCasters |= panelMaps != 0;

    if (frame.SceneIdentity != RenderEpoch() || frame.Assets != GetAssets() ||
        (frame.Assets && frame.AcceptedEpoch != frame.Assets->Epoch()))
        throw std::runtime_error("Scene or asset acceptance changed during publication");
    // A diagnostic editor preview or exclusion-only capture is never the live root.
    if (!frame.Diagnostic && !captureOnly) {
        m_RenderRevision=candidate;
        m_PublishedDaylight=published;
        if (!daylight.Linked) m_Daylight.reset();
    }
    if (trace)
        std::fprintf(stderr,"DAYLIGHT_SEAL serial=%llu ms=%.4f instances=%zu\n",
            static_cast<unsigned long long>(frame.Serial),
            std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count(),
            frame.Instances.size());
    return candidate;
}

const SceneEnvironment& SceneSubmission::EnvironmentInstance() const
{
    return Revision && Presentation.Daylight.Linked ? Revision->SolarFrame : Presentation.Environment;
}

SceneSubmission SceneRenderer::Collect(Scene &scene, const SceneCameraView &camera, glm::uvec2 extent,
                                       bool capture, std::string *errors)
{
    return ProjectView(scene.SealRenderScene(errors, capture, camera.DepthOfField.TrackedSubject),
                       camera, extent, capture);
}

SceneSubmission SceneRenderer::ProjectView(const Ref<const RenderRevision> &revision,
                                          const SceneCameraView &camera, glm::uvec2 physicalExtent,
                                          bool captureRadiance)
{
    if (!revision || (revision->CaptureOnly && !captureRadiance))
        throw std::invalid_argument("View requires a complete render revision");
    static const bool trace = DaylightTraceEnabled();
    const auto begin = trace ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    SceneSubmission frame;
    frame.Revision = revision;
    frame.Camera = camera;
    frame.Camera.FocusSubjectDepth.reset();
    if (camera.DepthOfField.Enabled && camera.DepthOfField.TrackedSubject && !camera.Orthographic && !captureRadiance) {
        auto subject = revision->FocusSubjects.find(camera.DepthOfField.TrackedSubject);
        if (subject != revision->FocusSubjects.end()) {
            const float depth = glm::dot(subject->second - camera.Position, -glm::normalize(camera.ToCamera));
            if (std::isfinite(depth) && depth > 0) frame.Camera.FocusSubjectDepth = depth;
        }
    }
    frame.SceneIdentity = revision->SceneIdentity;
    frame.Assets = revision->Assets;
    frame.Presentation = revision->Presentation;
    frame.Light = revision->Light;
    frame.LocalLights = revision->LocalLights;
    frame.RectLights = revision->RectLights;
    frame.LightCollectionMilliseconds = revision->LightCollectionMilliseconds;
    if (!captureRadiance) frame.ReflectionProbes = revision->ReflectionProbes;
    if (!captureRadiance || !revision->Environment || !revision->Environment->SceneCapture)
        frame.Environment = revision->Environment;
    frame.CaptureRadiance = captureRadiance;
    if (captureRadiance)
    {
        if (!frame.Presentation.SceneReferred)
            throw std::runtime_error("Probe capture requires scene-referred presentation");
        frame.Presentation.AmbientOcclusion.Enabled = false;
        frame.Presentation.TemporalAA = false;
        frame.Presentation.ScreenReflections.Enabled = false;
        frame.Presentation.Bloom.Enabled = false;
    }
    const auto guard = frame.Presentation.TemporalAA && physicalExtent.x && physicalExtent.y ?
        glm::vec2(1) / glm::vec2(physicalExtent) : glm::vec2(0);
    if (revision->CollectCasters) frame.ShadowCasters.reserve(revision->Instances.size());
    for (const auto &record : revision->Instances) {
        const auto &source = record->Draw;
        const bool visible = BoundsVisible(source.BoundsForDraw(), camera.ViewProjection * source.World, guard);
        if (!visible && !revision->CollectCasters) continue;
        SubmittedMesh draw;
        static_cast<RenderMesh&>(draw) = source;
#ifndef HZ_PLATFORM_MACOS
        if (draw.Posed) draw.PosedBuffers = CreateRef<PosedMeshBuffers>(draw);
#endif
        if (revision->CollectCasters) frame.ShadowCasters.push_back(draw);
        if (visible) frame.Meshes.push_back(std::move(draw));
    }
    if (captureRadiance)
    {
        // CopyForAuthoring can reverse component iteration. Keep equal-depth
        // surfaces and shadow casters in a repeatable order across probe bakes.
        const auto byEntity = [](const SubmittedMesh& a, const SubmittedMesh& b) {
            return a.Identity < b.Identity;
        };
        std::sort(frame.Meshes.begin(), frame.Meshes.end(), byEntity);
        std::sort(frame.ShadowCasters.begin(), frame.ShadowCasters.end(), byEntity);
    }
    if (trace)
        std::fprintf(stderr,"DAYLIGHT_PROJECT serial=%llu ms=%.4f visible=%zu\n",
            static_cast<unsigned long long>(revision->Serial),
            std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count(),
            frame.Meshes.size());
    return frame;
}
}
