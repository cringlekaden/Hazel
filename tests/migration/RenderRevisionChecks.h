#pragma once
#include "Hazel/Renderer/Scene/RenderRevision.h"
#include "Hazel/Assets/AssetData.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "Hazel/Scene/Entity.h"
#include <chrono>
#ifdef __APPLE__
#include <malloc/malloc.h>
#endif

inline void MeasureRevision(Hazel::Scene &scene, const char *label, unsigned samples,
                            const std::function<void(unsigned)> &update)
{
    using namespace Hazel;
    using Clock = std::chrono::steady_clock;
    double micros = 0, views = 0;
    size_t retained = 0, high = 0, changed = 0, heap = 0, bytes = 0;
    const auto initial = Clock::now();
    const auto baseline = scene.SealRenderScene();
    const double initialMS = std::chrono::duration<double, std::milli>(Clock::now() - initial).count();
    SceneCameraView camera;
    if (auto primary = scene.GetPrimaryCameraEntity()) {
        const auto world = scene.GetWorldTransform(primary);
        camera.View = glm::inverse(world);
        camera.Projection = primary.GetComponent<CameraComponent>().Camera.GetProjection();
        camera.ViewProjection = camera.Projection * camera.View;
    }
    size_t visible = 0, allocated = 0;
    for (unsigned i = 0; i < samples; ++i) {
        update(i);
        const auto start = Clock::now();
        const auto root = scene.SealRenderScene();
        const auto projected = Clock::now();
        const auto a = SceneRenderer::ProjectView(root, camera);
        visible = a.Meshes.size();
        SceneCameraView opposite;
        opposite.ViewProjection[3].x = 10000.f;
        const auto b = SceneRenderer::ProjectView(root, opposite);
        views += std::chrono::duration<double, std::micro>(Clock::now() - projected).count();
        micros += std::chrono::duration<double, std::micro>(projected - start).count();
        Check(a.Revision == b.Revision && root->Serial == baseline->Serial + i + 1,
              "View projection repeated collection");
        retained += root->Retained;
        changed += root->Instances.size() - root->Retained;
        size_t live = root->Instances.size();
        bytes = 0;
        for (const auto &instance : root->Instances)
            bytes += sizeof(RenderInstance) + instance->Draw.Materials.capacity() * sizeof(Ref<const MaterialDefinition>);
        for (const auto &instance : baseline->Instances)
            if (root->Resolve(instance->Draw.Instance) != instance.get()) ++live;
        high = std::max(high, live);
#ifdef __APPLE__
        malloc_statistics_t stats{};
        malloc_zone_statistics(nullptr, &stats);
        heap = std::max(heap, stats.size_in_use);
        allocated = std::max(allocated, stats.size_allocated);
#endif
    }
    size_t images = 0, clones = 0;
    for (const auto &entry : baseline->Images) {
        images += entry.second.Value->Bytes;
        clones += entry.second.Value->Cloned;
    }
    std::cout << "PUBLICATION " << label << " seals=" << samples << " views=" << 2 * samples
              << " first_ms=" << initialMS << " visible=" << visible << " mean_us=" << micros / samples << " two_views_us=" << views / samples
              << " retained=" << retained << " changed=" << changed << " geometry=" << baseline->Geometry.size()
              << " materials=" << baseline->Materials.size() << "/" << baseline->MaterialRequests
              << " images=" << baseline->Images.size() << "/" << baseline->ImageRequests
              << " instance_bytes=" << bytes << " file_bytes=" << images << " clones=" << clones
              << " baseline_plus_current_peak_records=" << high << " sampled_process_heap_peak=" << heap << " allocated=" << allocated << '\n';
}

inline void RevisionChecks(const Hazel::Ref<Hazel::ProjectAssets> &cache, const Hazel::MeshBinding &binding,
                           const std::filesystem::path &material, const std::filesystem::path &image)
{
    using namespace Hazel;
    auto scene = CreateRef<Scene>();
    scene->SetAssets(cache);
    scene->Presentation().SceneReferred = true;
    auto light = scene->CreateEntity();
    auto &point = light.AddComponent<PointLightComponent>();
    point.CastShadows = true;
    auto add = [&](uint64_t id) {
        auto e = scene->CreateEntityWithUUID(id);
        e.GetComponent<TransformComponent>().Scale = glm::vec3(.1f);
        static_cast<MeshBinding&>(e.AddComponent<MeshRendererComponent>()) = binding;
        return e;
    };
    auto one = add(1), two = add(2);
    two.GetComponent<TransformComponent>().Translation.x = 100;
    two.GetComponent<MeshRendererComponent>().Materials.clear();
    const auto first = scene->SealRenderScene();
    const auto view = SceneRenderer::ProjectView(first, {});
    Check(view.Meshes.size() == 1 && view.ShadowCasters.size() == 2 && first->Geometry.size() == 1 &&
          view.ShadowCasters[0].Materials != view.ShadowCasters[1].Materials, "Override or off-camera caster lost");
    const auto handle = view.Meshes.front().Instance;
    const auto &accepted = first->Materials.at(material);
    auto edited = *accepted.Value;
    edited.Roughness = edited.Roughness > .4f ? .2f : .7f;
    FileSystem::WriteFileAtomically(cache->Root() / material, [&](auto &out) { out << WriteMaterialText(edited); });
    cache->Reload(material);
    const auto next = scene->SealRenderScene();
    const auto &version = next->Materials.at(material);
    Check(version.Handle == accepted.Handle && version.Content > accepted.Content &&
          accepted.Value->Roughness != version.Value->Roughness && next->Resolve(handle) &&
          next->Retained == 1, "Material edit replaced identity or mutated an older root");
    const auto meshFile = cache->Root() / binding.Mesh;
    const auto original = ReadAssetBytes(meshFile, 4 * 1024 * 1024);
    FileSystem::WriteFileAtomically(meshFile, [](auto &out) { out << "broken reimport"; });
    cache->Reload(binding.Mesh);
    bool failedImport = false;
    try { scene->SealRenderScene(); } catch (const std::exception &) { failedImport = true; }
    Check(failedImport && scene->PublishedRenderScene() == next &&
          cache->Mesh(binding.Mesh).Accepted == next->Geometry.at(binding.Mesh).Value,
          "Failed mesh reimport published a mixed root or discarded the accepted geometry");
    FileSystem::WriteFileAtomically(meshFile, [&](auto &out) { out << original; });
    cache->Reload(binding.Mesh);
    const auto pixels = first->Images.at(image).Value;
    FileSystem::WriteFileAtomically(cache->Root() / image, [](auto &out) { out << "invalid"; });
    cache->Refresh();
    bool rejected = false;
    try { scene->SealRenderScene(); } catch (const std::exception &) { rejected = true; }
    Check(rejected && scene->PublishedRenderScene() == next && ReadAssetBytes(pixels->Snapshot, 1024).size() == pixels->Bytes, "Partial dependency publication");
    FileSystem::WriteFileAtomically(cache->Root() / image, [&](auto &out) { out << ReadAssetBytes(pixels->Snapshot, 1024); });
    cache->Refresh();
    const auto epoch = scene->PickingEpoch();
    scene->DestroyEntity(one);
    add(1);
    const auto restored = scene->SealRenderScene();
    Check(!restored->Resolve(handle) && first->Resolve(handle) && scene->PickingEpoch() != epoch,
          "Undo resurrection revived old handle or signed pick");
    const auto pending = restored->Instances.front()->Draw;
    auto replacement = scene->GetEntityByUUID(pending.Identity);
    auto saved = replacement.GetComponent<MeshRendererComponent>();
    replacement.RemoveComponent<MeshRendererComponent>();
    replacement.AddComponent<MeshRendererComponent>(saved);
    Check(!scene->SealRenderScene()->Resolve(pending.Instance), "Component replacement revived old history");
    auto copy = Scene::Copy(scene);
    Check(!copy->SealRenderScene()->Resolve(restored->Instances[0]->Draw.Instance), "Copied scene shared history");
    const auto copied = copy->PublishedRenderScene();
    copy->SetAssets(CreateRef<ProjectAssets>(cache->Root()));
    Check(!copy->PublishedRenderScene() && !copy->SealRenderScene()->Resolve(copied->Instances[0]->Draw.Instance),
          "Project replacement resolved an old handle");
    for (unsigned i = 3; i <= 256; ++i) add(i);
    auto move = [&](uint64_t id) { scene->GetEntityByUUID(id).GetComponent<TransformComponent>().Translation.y += .01f; };
    auto compareCold = [&](size_t expectedRetained) {
        // Compare the retained inventory with a fresh publisher on the same authored state.
        const auto oracle = Scene::Copy(scene)->SealRenderScene();
        const auto current = scene->PublishedRenderScene();
        Check(current->Retained == expectedRetained, "Unexpected publication delta");
        Check(current->Instances.size() == oracle->Instances.size(), "Gather count mismatch");
        for (const auto &item : current->Instances) {
            const auto found = std::find_if(oracle->Instances.begin(), oracle->Instances.end(),
                [&](const auto &other) { return item->Draw.Identity == other->Draw.Identity; });
            Check(found != oracle->Instances.end() && item->Draw.World == (*found)->Draw.World &&
                  item->Draw.Geometry == (*found)->Draw.Geometry && item->Draw.Materials == (*found)->Draw.Materials,
                  "Cold gather disagrees with retained records");
        }
    };
    MeasureRevision(*scene, "static", 24, [](unsigned) {});
    compareCold(256);
    MeasureRevision(*scene, "sparse", 24, [&](unsigned i) { move(i + 1); });
    compareCold(255);
    MeasureRevision(*scene, "moving", 24, [&](unsigned) { for (unsigned id = 1; id <= 128; ++id) move(id); });
    compareCold(128);
    MeasureRevision(*scene, "churn", 12, [&](unsigned) {
        for (unsigned id = 1; id <= 256; ++id) {
            scene->DestroyEntity(scene->GetEntityByUUID(id));
            add(id);
        }
    });
    compareCold(0);
}
