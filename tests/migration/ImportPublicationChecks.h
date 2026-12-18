#pragma once
#include "Import.h"
#include "Hazel/Assets/ImportedAssetAudit.h"
#include "Hazel/Scene/RuntimeSession.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "RenderRevisionChecks.h"
#include "Hazel/Assets/AssetRelocation.h"
#include "Hazel/Assets/MaterialDocument.h"
#include "Hazel/Assets/RelocateImport.h"
#include "Hazel/Renderer/Resources/ImageDecodeMemory.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"

inline void MeshCacheChecks(const std::filesystem::path &assets, const std::filesystem::path &source)
{
    using namespace Hazel;
    auto cache = CreateRef<ProjectAssets>(assets);
    auto scene = CreateRef<Scene>();
    scene->SetAssets(cache);
    scene->Presentation().SceneReferred = true;
    constexpr size_t meshCount = 70;
    for (size_t i = 0; i < meshCount; ++i)
    {
        const auto imported = Import::ImportGLB(
            {assets, source, "CachePressure/Mesh" + std::to_string(i), -1, {}});
        const auto manifest = ReadImport(assets / imported.Manifest);
        auto entity = scene->CreateEntity();
        entity.GetComponent<TransformComponent>().Scale = glm::vec3(.1f);
        auto &binding = entity.AddComponent<MeshRendererComponent>();
        binding.Mesh = manifest.Meshes.at(0).Output;
        // Use both imported materials even if publication chooses a repeated default.
        for (size_t slot = 0; slot < manifest.Meshes.at(0).Slots.size(); ++slot)
            binding.Materials[manifest.Meshes.at(0).Slots[slot].ID] = manifest.Materials.at(slot).Output;
    }
    const auto frame = SceneRenderer::Collect(*scene, {});
    Check(frame.Meshes.size() == meshCount, "A scene with 70 distinct mesh assets lost submissions");
    const auto next = SceneRenderer::Collect(*scene, {});
    Check(next.Meshes.size() == frame.Meshes.size(), "Queued scene collection lost mesh submissions");
    for (size_t i = 0; i < frame.Meshes.size(); ++i)
        Check(next.Meshes[i].Geometry == frame.Meshes[i].Geometry &&
                  frame.Meshes[i].Materials.size() == 2 && next.Meshes[i].Materials == frame.Meshes[i].Materials,
              "Queued scene collection lost accepted mesh or material generations");
    auto broken = scene->CreateEntity("Missing mesh");
    broken.AddComponent<MeshRendererComponent>().Mesh = "missing.hmesh";
    auto wrongMaterial = scene->CreateEntity("Missing override");
    auto &overrideBinding = wrongMaterial.AddComponent<MeshRendererComponent>();
    const auto &good = frame.Meshes.front().Geometry->Definition;
    const auto manifest = ReadImport(assets / good.Import);
    overrideBinding.Mesh = manifest.Meshes.front().Output;
    overrideBinding.Materials[good.Slots.front().ID] = "missing.hmat";
    std::string errors;
    auto partial = SceneRenderer::Collect(*scene, {}, {}, false, &errors);
    Check(partial.Meshes.size() == meshCount && errors.find("Missing mesh") != std::string::npos &&
              errors.find("missing.hmesh") != std::string::npos && errors.find("Missing override") != std::string::npos &&
              errors.find("missing.hmat") != std::string::npos,
          "Broken mesh and material must leave all valid editor submissions and actionable diagnostics");
    bool rejected = false;
    try { AuditMeshBinding(assets, overrideBinding); }
    catch (const std::exception &) { rejected = true; }
    Check(rejected, "Package audit accepted an invalid override");
    broken.GetComponent<MeshRendererComponent>().Mesh = overrideBinding.Mesh;
    rejected = false;
    try { scene->ValidateMeshes(); }
    catch (const std::exception &) { rejected = true; }
    Check(rejected, "Scene audit reused a mesh without validating its per-instance override");
    overrideBinding.Materials.clear();
    ImportedAssetAuditStats audit;
    scene->ValidateMeshes(true, &audit);
    Check(audit.MeshRequests == 2 * (meshCount + 2) && audit.MeshReads == meshCount &&
              audit.ManifestReads == meshCount && audit.GeometryReads == meshCount,
          "Rendering admission repeated the import audit or skipped an instance");
    auto& scale = wrongMaterial.GetComponent<TransformComponent>().Scale;
    scale.x = 0;
    rejected = false;
    try { RuntimeSession::Validate(scene, false); }
    catch (const std::exception &) { rejected = true; }
    Check(rejected, "Reused mesh bypassed instance transform validation");
    scale.x = 1;
    RuntimeSession::Validate(scene, false);
    errors.clear();
    partial = SceneRenderer::Collect(*scene, {}, {}, false, &errors);
    Check(partial.Meshes.size() == meshCount + 2 && errors.empty(),
          "Repairing bindings did not restore both entities in the open scene");
    // This override was drawable before an external edit broke its image.
    const auto image = std::filesystem::path("Recovery.tga");
    const auto material = std::filesystem::path("Recovery.hmat");
    const auto pixels = Import::CookImage({"recovery", "Recovery", {1, 1, ImageFormat::RGBA8, {255, 64, 32, 255}}});
    FileSystem::WriteFileAtomically(assets / image, [&](auto& out) { out << pixels; });
    auto definition = *frame.Meshes.front().Materials.front();
    definition.Textures[0].Image = image;
    FileSystem::WriteFileAtomically(assets / material, [&](auto& out) { out << WriteMaterialText(definition); });
    overrideBinding.Materials[good.Slots.front().ID] = material;
    scene->ValidateMeshes();
    auto previousMaterial = cache->Material(material).Accepted;
    Check(bool(previousMaterial), "Recovery material failed initial admission");
    for (bool missing : {false, true})
    {
        if (missing) std::filesystem::remove(assets / image);
        else FileSystem::WriteFileAtomically(assets / image, [](auto& out) { out << "truncated"; });
        rejected = false;
        try { RuntimeSession::Validate(scene, false); }
        catch (const std::exception &) { rejected = true; }
        Check(rejected, "New scene audit retained stale material dependencies");
        cache->Refresh();
        errors.clear();
        partial = SceneRenderer::Collect(*scene, {}, {}, false, &errors);
        Check(partial.Meshes.size() == meshCount + 1 && errors.find("Recovery.tga") != std::string::npos &&
              errors.find("Recovery.hmat") != std::string::npos && !cache->Material(material).Accepted,
              "Unavailable texture reached a draw or removed unrelated editor submissions");
        FileSystem::WriteFileAtomically(assets / image, [&](auto& out) { out << pixels; });
        RuntimeSession::Validate(scene, false);
        cache->Refresh();
        errors.clear();
        partial = SceneRenderer::Collect(*scene, {}, {}, false, &errors);
        Check(errors.empty() && partial.Meshes.size() == meshCount + 2 &&
              cache->Material(material).Accepted == previousMaterial,
              "Restored texture failed to resume the previously accepted material");
    }
    RevisionChecks(cache, overrideBinding, material, image);
    std::cout << "PASS: 70 visible meshes and 140 materials retained across scene submissions\n";
}

inline void ImportPublicationChecks()
{
    using namespace Hazel;
    using namespace Hazel::Import;
    auto root = std::filesystem::temp_directory_path() /
                std::filesystem::u8path("hazel-import-café-" + AssetKey(UUID()));
    std::filesystem::create_directories(root / "Assets");
    struct Cleanup
    {
        std::filesystem::path Root;
        ~Cleanup()
        {
            std::error_code ec;
            std::filesystem::remove_all(Root, ec);
        }
    } cleanup{root};
    auto [json, bin] = ImportFixture();
    auto source = root / "model.glb";
    auto write = [&](const auto &path, const auto &bytes) {
        FileSystem::WriteFileAtomically(path,
                                        [&](auto &out) { out.write(bytes.data(), bytes.size()); });
    };
    write(source, ImportGLB(json, bin));
    auto assets = root / "Assets";
    auto imported = Hazel::Import::ImportGLB({assets, source, "Imported/Diagnostic", -1, {}});
    auto manifest = ReadImport(assets / imported.Manifest);
    Check(manifest.SourceNotice == "Original diagnostic fixture (Apache-2.0)\nHazel maintainers" &&
              ReadImportText(WriteImportText(manifest)).SourceNotice == manifest.SourceNotice,
          "Native import lost original attribution or multiline round trip");
    Check(manifest.Meshes.size() == 1 && manifest.Materials.size() == 2,
          "Native publication omitted outputs");
    auto original = ReadAssetBytes(assets / imported.Manifest, 4 * 1024 * 1024);
    auto mesh = ReadMeshAsset(assets, manifest.Meshes[0].Output);
    {
        // Two distinct bindings reach the same manifest during a single load.
        auto document = CreateRef<Scene>();
        SceneSerializer author(document, assets);
        const auto &output = manifest.Meshes.front().Output;
        document->CreateEntity().AddComponent<MeshRendererComponent>().Mesh = output;
        auto &other = document->CreateEntity().AddComponent<MeshRendererComponent>();
        other.Mesh = output;
        const auto &slot = mesh.Definition.Slots.front();
        other.Materials[slot.ID] = slot.Material;
        const auto text = author.SerializeText();
        auto target = CreateRef<Scene>();
        SceneSerializer strict(target, assets);
        Check(strict.DeserializeText(text), "Two mesh bindings failed initial load");
        SceneMeshReader reader;
        Check(reader.Read(assets, output).Generation == manifest.Generation, "Initial import generation lost");
        auto bad = original;
        bad.at(bad.find(AssetKey(manifest.Generation))) = 'X';
        write(assets / imported.Manifest, bad);
        for (unsigned attempt = 0; attempt < 2; ++attempt)
        {
            bool failed = false;
            try { (void)reader.Read(assets, output); }
            catch (const std::exception &) { failed = true; }
            Check(failed, "Changed or rejected manifest reused a stale parse");
        }
        Check(!strict.DeserializeText(text) && target->GetAllEntitiesWith<MeshRendererComponent>().size() == 2,
              "Broken manifest admitted or previous scene lost");
        SceneSerializer repair(CreateRef<Scene>(), assets, true);
        Check(repair.DeserializeText(text) && repair.Report().Problems.size() == 2,
              "Repair mode lost a broken mesh binding");
        write(assets / imported.Manifest, original);
        Check(reader.Read(assets, output).Generation == manifest.Generation && strict.DeserializeText(text) &&
                  repair.DeserializeText(text) && repair.Report().Problems.empty(),
              "Corrected manifest failed on retry");
        std::cout << "PASS: scene manifest reuse, changed bytes, repeated rejection and repair\n";
    }
    auto oldGeometry = EncodeGeometry(mesh.Geometry);
    auto oldGeneration = manifest.Generation;
    auto prefab = Prefab::Load(assets, imported.Prefab, false, ResourceLoading::MetadataOnly);
    Check(prefab->GetAllEntitiesWith<MeshRendererComponent>().size() == 2,
          "Detached imported prefab lost repeated mesh nodes");
    Prefab::GetEntity(prefab).GetComponent<TagComponent>().Tag = "Authored prefab override";
    write(assets / manifest.Prefab,
          Prefab::Serialize(assets, prefab, Prefab::GetEntity(prefab), true));
    auto authoredMesh = mesh.Definition;
    authoredMesh.Name = "Authored mesh name";
    authoredMesh.Slots[0].Name = "Authored slot label";
    authoredMesh.Slots[0].Material = authoredMesh.Slots[1].Material;
    auto meshBytes = WriteMeshText(authoredMesh);
    write(assets / manifest.Meshes[0].Output, meshBytes);
    auto authored = ReadAssetBytes(assets / manifest.Prefab, 64 * 1024 * 1024);
    auto edited = ReadMaterial(assets / manifest.Materials[0].Output);
    edited.Roughness = .37f;
    auto materialBytes = WriteMaterialText(edited);
    write(assets / manifest.Materials[0].Output, materialBytes);
    auto rejects = [](auto f) {
        bool rejected = false;
        try
        {
            f();
        }
        catch (const std::exception &)
        {
            rejected = true;
        }
        Check(rejected, "Failed import operation was accepted");
    };
    rejects([&] { Hazel::Import::ImportGLB({assets, source, "Imported/Diagnostic", -1, {}}); });
    Check(ReadAssetBytes(assets / imported.Manifest, 4 * 1024 * 1024) == original,
          "Failed initial import replaced accepted manifest");
    // Locate a project original after it is moved and renamed, then retry reimport.
    auto originalProjectSource = assets / "Before.glb";
    const std::filesystem::path relocatedProjectSource = "Relocated/After.glb";
    auto textured = json;
    textured.insert(textured.find(R"("materials":)"),
        R"("images":[{"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP438HwHwAGmAKHfbWTmQAAAABJRU5ErkJggg=="}],"textures":[{"source":0}],)");
    textured.insert(textured.find(R"("metallicFactor":)"), R"("baseColorTexture":{"index":0},)");
    write(originalProjectSource, ImportGLB(textured, bin));
    auto moveCase = Hazel::Import::ImportGLB({assets, originalProjectSource, "Imported/Relink", -1, {}});
    auto beforeRelink = ReadAssetBytes(assets / moveCase.Manifest, 4 * 1024 * 1024);
    std::filesystem::create_directories((assets / relocatedProjectSource).parent_path());
    std::filesystem::rename(originalProjectSource, assets / relocatedProjectSource);
    rejects([&] { ReimportGLB(assets, moveCase.Manifest, {}, true); });
    rejects([&] { ReimportGLB(assets, moveCase.Manifest, [] { return true; }, false, relocatedProjectSource); });
    Check(ReadAssetBytes(assets / moveCase.Manifest, 4 * 1024 * 1024) == beforeRelink,
          "Failed source lookup or cancelled repair replaced the accepted manifest");
    auto located = ReimportGLB(assets, moveCase.Manifest, {}, false, relocatedProjectSource);
    Check(located.Generation == moveCase.Generation &&
          ReadImport(assets / moveCase.Manifest).ProjectSource == relocatedProjectSource &&
          ReimportGLB(assets, moveCase.Manifest, {}, true).Unchanged,
          "Locating the moved original discarded generation identity or failed to persist the new path");
    auto sourceOwned = assets / manifest.Source;
    auto changed = bin;
    float two = 2;
    uint32_t bits;
    std::memcpy(&bits, &two, 4);
    for (int i = 0; i < 4; ++i)
        changed[12 + i] = char(bits >> (8 * i));
    // Exercise a changed generation after the accepted prefab location was updated.
    auto movedManifest = ReadImport(assets / moveCase.Manifest);
    const auto oldPrefabPath = movedManifest.Prefab;
    const std::filesystem::path newPrefabPath = "Relocated/Renamed.hprefab";
    rejects([&] { RelocateImportReferences(assets, moveCase.Manifest, movedManifest.Source, "Source.glb", {}); });
    rejects([&] { RelocateImportReferences(assets, moveCase.Manifest, movedManifest.Meshes[0].Geometry,
                                           "OldGeometry.hgeom", {}); });
    const auto relocatedManifest = RelocateImportReferences(assets, moveCase.Manifest,
                                                            oldPrefabPath, newPrefabPath, {});
    Check(relocatedManifest.has_value(), "Relocated prefab was missing from its import plan");
    movedManifest = ReadImportText(*relocatedManifest);
    Check(movedManifest.Prefab == newPrefabPath && movedManifest.Generation == moveCase.Generation,
          "Planning relocation changed the accepted generation or lost the new prefab path");
    std::filesystem::rename(assets / oldPrefabPath, assets / movedManifest.Prefab);
    write(assets / moveCase.Manifest, *relocatedManifest);
    const auto materialPath = movedManifest.Materials.front().Output;
    const auto oldImage = ReadMaterial(assets / materialPath).Textures[0].Image;
    const std::filesystem::path newImage = "Relocated/Suit.tga";
    const auto imageBytes = ReadAssetBytes(assets / oldImage, 65536);
    RelocateAsset(assets, oldImage, newImage);
    const auto relocatedMaterial = ReadAssetBytes(assets / materialPath, 65536);
    Check(ReadMaterialText(relocatedMaterial).Textures[0].Image == newImage &&
          ReadImport(assets / moveCase.Manifest).Materials.front().AcceptedHash == AssetHash(relocatedMaterial),
          "Texture move lost the material binding or its pristine accepted baseline");
    write(assets / relocatedProjectSource, ImportGLB(textured, changed));
    const auto rebuilt = ReimportGLB(assets, moveCase.Manifest, {}, true);
    const auto afterMove = ReadImport(assets / moveCase.Manifest);
    Check(!rebuilt.Unchanged && rebuilt.Generation != movedManifest.Generation &&
          rebuilt.Prefab == movedManifest.Prefab && afterMove.Prefab == movedManifest.Prefab &&
          afterMove.PrefabRoot == movedManifest.PrefabRoot &&
          afterMove.PrefabAcceptedHash == movedManifest.PrefabAcceptedHash &&
          !std::filesystem::exists(assets / oldPrefabPath),
          "Changed-source reimport discarded the accepted prefab location or identity");
    Check(!std::filesystem::exists(assets / oldImage) &&
          ReadAssetBytes(assets / newImage, 65536) == imageBytes &&
          ReadAssetBytes(assets / materialPath, 65536) == relocatedMaterial &&
          afterMove.Materials.front().AcceptedHash == AssetHash(relocatedMaterial),
          "Reimport restored an obsolete texture path or republished a relocated texture/material");
    write(sourceOwned, ImportGLB(json, changed));
    rejects([&] { ReimportGLB(assets, imported.Manifest, [] { return true; }); });
    Check(ReadAssetBytes(assets / imported.Manifest, 4 * 1024 * 1024) == original,
          "Cancelled import accepted partial generation");
    auto accepted = ReimportGLB(assets, imported.Manifest);
    auto next = ReadImport(assets / imported.Manifest);
    Check(next.Generation != oldGeneration && next.Meshes[0].ID == manifest.Meshes[0].ID &&
              next.Meshes[0].Slots[0].ID == manifest.Meshes[0].Slots[0].ID,
          "Geometry reimport changed persistent mesh/slot identities");
    Check(ReadAssetBytes(assets / manifest.Materials[0].Output, 65536) == materialBytes &&
              ReadAssetBytes(assets / manifest.Prefab, 64 * 1024 * 1024) == authored,
          "Reimport overwrote authored material/prefab");
    Check(ReadAssetBytes(assets / manifest.Meshes[0].Output, 4 * 1024 * 1024) == meshBytes,
          "Reimport overwrote authored mesh name/slot label/default material");
    Check(ReadAssetBytes(assets / manifest.Meshes[0].Geometry, GeometryByteLimit) == oldGeometry,
          "Reimport removed old immutable geometry");
    const std::string first =
        R"({"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2,"material":0})";
    const std::string second =
        R"({"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2,"material":1})";
    auto reordered = json;
    auto primitiveAt = reordered.find(first + "," + second);
    Check(primitiveAt != std::string::npos, "Reorder fixture missing");
    reordered.replace(primitiveAt, first.size() + second.size() + 1, second + "," + first);
    write(sourceOwned, ImportGLB(reordered, changed));
    ReimportGLB(assets, imported.Manifest);
    auto reorderedManifest = ReadImport(assets / imported.Manifest);
    Check(reorderedManifest.Meshes[0].Slots[0].ID == next.Meshes[0].Slots[1].ID &&
              reorderedManifest.Meshes[0].Slots[1].ID == next.Meshes[0].Slots[0].ID,
          "Primitive reorder redirected stable material slots by array index");
    Check(reorderedManifest.Nodes[0].ID == next.Nodes[0].ID &&
              reorderedManifest.Nodes[1].ID == next.Nodes[1].ID,
          "Geometry-only reorder changed recorded source-node IDs");
    json = std::move(reordered);
    next = std::move(reorderedManifest);
    auto acceptedBytes = ReadAssetBytes(assets / imported.Manifest, 4 * 1024 * 1024);
    auto removed = json;
    auto removedAt = removed.find("," + first);
    Check(removedAt != std::string::npos, "Slot removal fixture missing");
    removed.erase(removedAt, first.size() + 1);
    write(sourceOwned, ImportGLB(removed, changed));
    rejects([&] { ReimportGLB(assets, imported.Manifest); });
    auto ambiguous = json;
    auto ambiguousAt = ambiguous.find("\"material\":0");
    ambiguous.replace(ambiguousAt, std::strlen("\"material\":0"), "\"material\":1");
    write(sourceOwned, ImportGLB(ambiguous, changed));
    rejects([&] { ReimportGLB(assets, imported.Manifest); });
    Check(ReadAssetBytes(assets / imported.Manifest, 4 * 1024 * 1024) == acceptedBytes &&
              ReadAssetBytes(assets / manifest.Meshes[0].Output, 4 * 1024 * 1024) == meshBytes,
          "Ambiguous/removal reimport changed accepted slots or authored mesh defaults");
    auto extra = json;
    extra.insert(extra.size() - 1, ",\"extras\":{\"publicationProbe\":1}");
    write(sourceOwned, ImportGLB(extra, changed));
    auto generations = assets / imported.Manifest.parent_path() / "generations";
    auto countGenerations = [&] {
        return std::distance(std::filesystem::directory_iterator(generations),
                             std::filesystem::directory_iterator{});
    };
    const auto generationCount = countGenerations();
    bool cancelledAfterPublish = false;
    rejects([&] {
        ReimportGLB(assets, imported.Manifest, [&] {
            if (countGenerations() > generationCount)
            {
                cancelledAfterPublish = true;
                return true;
            }
            return false;
        });
    });
    Check(cancelledAfterPublish &&
              ReadAssetBytes(assets / imported.Manifest, 4 * 1024 * 1024) == acceptedBytes,
          "Cancellation after immutable publication changed accepted generation");
    ReimportGLB(assets, imported.Manifest);
    Check(ReadImport(assets / imported.Manifest).Generation != next.Generation,
          "Retry after partial producer publication failed");
    next = ReadImport(assets / imported.Manifest);
    acceptedBytes = ReadAssetBytes(assets / imported.Manifest, 4 * 1024 * 1024);
    // Raw owned values, rather than parser objects, drive the common publisher.
    auto owned = ReadGLB(ImportGLB(json, changed), -1);
    owned.Adapter = "engine-owned-boundary-test";
    auto ownedSource = root / "owned.input";
    std::string ownedBytes = "independent source provenance";
    write(ownedSource, ownedBytes);
    auto neutral = Publish({assets, ownedSource, "Imported/Owned", -1, {}}, std::move(owned),
                           ownedBytes, false);
    auto neutralManifest = ReadImport(assets / neutral.Manifest);
    Check(neutralManifest.Source.extension() == ".input" &&
              ReadMeshAsset(assets, neutralManifest.Meshes[0].Output).Geometry.Vertices.size() > 0,
          "Common publication required a GLB source or parser object");
    auto conflicting = json;
    auto where = conflicting.find("\"metallicFactor\":0");
    conflicting.replace(where, std::strlen("\"metallicFactor\":0"), "\"metallicFactor\":0.5");
    write(sourceOwned, ImportGLB(conflicting, changed));
    rejects([&] { ReimportGLB(assets, imported.Manifest); });
    Check(ReadAssetBytes(assets / imported.Manifest, 4 * 1024 * 1024) == acceptedBytes,
          "Conflicting material semantics changed accepted generation");
    write(sourceOwned, ImportGLB(json, changed));
    bool changedDuring = false;
    {
        OperationProgress::Scope progress([&](const std::string &operation, size_t, size_t) {
            if (operation == "Accepting validated import generation")
            {
                changedDuring = true;
                write(sourceOwned, std::string("Changed during import"));
            }
        }); // Force a new, valid source generation, then change it at acceptance.
        auto extra = json;
        extra.insert(extra.size() - 1, ",\"extras\":{\"revision\":2}");
        write(sourceOwned, ImportGLB(extra, changed));
        rejects([&] { ReimportGLB(assets, imported.Manifest); });
    }
    Check(changedDuring &&
              ReadAssetBytes(assets / imported.Manifest, 4 * 1024 * 1024) == acceptedBytes,
          "Changing source at acceptance published a partial generation");
    auto cache = CreateRef<ProjectAssets>(assets);
    MaterialDocument materialDocument(cache);
    materialDocument.Open(next.Materials[0].Output);
    auto beforeMaterial = materialDocument.Draft(), afterMaterial = beforeMaterial;
    afterMaterial.Name = "Edited natively";
    afterMaterial.EmissiveStrength = 16;
    afterMaterial.IndexOfRefraction = 2.42f;
    afterMaterial.SpecularFactor = .375f;
    afterMaterial.SpecularColorFactor = {.125f, 2, 25};
    afterMaterial.ClearcoatFactor = .625f;
    afterMaterial.ClearcoatRoughness = .125f;
    afterMaterial.ClearcoatNormalScale = .5f;
    afterMaterial.DiffuseTransmissionFactor = .625f;
    afterMaterial.DiffuseTransmissionColor = {.25f, .6f, .8f};
    afterMaterial.Textures[0].Coordinates = {1, {.3f, .2f}, {-2, 1}, .5f};
    const ImportedImageData specularImage{"specular", "Specular authoring image",
                                         {1, 1, ImageFormat::RGBA8, {32, 128, 220, 64}}};
    write(assets / "Specular.tga", CookImage(specularImage));
    afterMaterial.Textures[unsigned(MaterialTexture::SpecularColor)].Image = "Specular.tga";
    auto& diffuse = afterMaterial.Textures[unsigned(MaterialTexture::DiffuseTransmissionWeight)];
    diffuse.Image = "Specular.tga";
    diffuse.Coordinates = {0, {.4f, .1f}, {2, -1}, .3f};
    auto &coatNormal = afterMaterial.Textures[unsigned(MaterialTexture::ClearcoatNormal)];
    coatNormal.Image = "Specular.tga";
    coatNormal.Coordinates = {1, {.25f, .75f}, {2, -1}, -.5f};
    afterMaterial.SheenColor = {.4f, .17f, .21f};
    afterMaterial.SheenRoughness = .63f;
    afterMaterial.IridescenceFactor = .81f;
    afterMaterial.IridescenceIOR = 1.35f;
    afterMaterial.IridescenceThicknessMinimum = 309;
    afterMaterial.IridescenceThicknessMaximum = 123;
    for (auto slot : {MaterialTexture::SheenColor, MaterialTexture::SheenRoughness,
                      MaterialTexture::IridescenceWeight, MaterialTexture::IridescenceThickness})
        afterMaterial.Textures[unsigned(slot)] = diffuse;
    materialDocument.Edit(afterMaterial);
    Check(materialDocument.Dirty() && materialDocument.CanUndo(),
          "Material authored edit/history missing");
    materialDocument.Save();
    materialDocument.Undo();
    Check(materialDocument.Dirty() && materialDocument.Draft() == beforeMaterial,
          "Material undo after save lost exact dirty state");
    materialDocument.Redo();
    Check(!materialDocument.Dirty() && materialDocument.Draft() == afterMaterial &&
              ReadMaterial(assets / next.Materials[0].Output) == afterMaterial,
          "Material redo/save did not restore the layered bindings and factors");
    MaterialDocument reloaded(cache);
    reloaded.Open(next.Materials[0].Output);
    Check(reloaded.Draft() == afterMaterial && !reloaded.Dirty(),
          "A fresh Material document did not load the saved layered parameters and textures");
    afterMaterial.Roughness = .6f;
    materialDocument.Begin();
    materialDocument.Preview(afterMaterial);
    materialDocument.Finish(true);
    Check(!materialDocument.Dirty(), "Material gesture cancellation changed saved content");
    auto retainedDraft = materialDocument.Draft();
    write(assets / next.Materials[0].Output, materialBytes);
    rejects([&] { materialDocument.Save(); });
    Check(materialDocument.Draft() == retainedDraft &&
              ReadAssetBytes(assets / next.Materials[0].Output, 65536) == materialBytes,
          "Material save conflict overwrote draft/disk");
    {
        ImageDecodeBudget budget(64);
        auto p = ImageDecodeAllocate(1024);
        Check(!p && budget.Failed(), "Shared decoder allocation hook bypassed its budget");
    }
    auto pinned = cache->Mesh(next.Meshes[0].Output);
    Check(pinned.Accepted && pinned.Error.empty(), "CPU mesh accepted cache failed");
    auto geometryFile = assets / next.Meshes[0].Geometry;
    auto geometryBytes = ReadAssetBytes(geometryFile, GeometryByteLimit);
    write(geometryFile, std::string("corrupt"));
    cache->Reload(next.Meshes[0].Output);
    auto retained = cache->Mesh(next.Meshes[0].Output);
    Check(retained.Accepted == pinned.Accepted && !retained.Error.empty(),
          "Corrupt replacement retired accepted CPU mesh");
    retained.Accepted.reset();
    pinned.Accepted.reset();
    auto idleCache = CreateRef<ProjectAssets>(assets);
    write(geometryFile, geometryBytes);
    Check(idleCache->Mesh(next.Meshes[0].Output).Accepted != nullptr, "Idle mesh initial admission");
    Check(idleCache->Material(next.Materials[0].Output).Accepted != nullptr, "Idle material initial admission");
    write(geometryFile, std::string("corrupt"));
    write(assets / next.Materials[0].Output, std::string("invalid material"));
    idleCache->Refresh();
    auto idleMesh = idleCache->Mesh(next.Meshes[0].Output);
    auto idleMaterial = idleCache->Material(next.Materials[0].Output);
    Check(idleMesh.Accepted && idleMesh.Accepted->Generation == next.Generation && !idleMesh.Error.empty() &&
          idleMaterial.Accepted && !idleMaterial.Error.empty(), "Refresh dropped cache-only accepted assets");
    write(geometryFile, geometryBytes);
    write(assets / next.Materials[0].Output, materialBytes);
    idleCache->Refresh();
    Check(idleCache->Mesh(next.Meshes[0].Output).Error.empty() &&
          idleCache->Material(next.Materials[0].Output).Error.empty(), "Repaired assets kept stale refresh diagnostics");
    std::filesystem::remove(sourceOwned);
    Check(ReadMeshAsset(assets, next.Meshes[0].Output).Generation == next.Generation,
          "Runtime mesh decoding required original GLB/source access");
    AuditMesh(assets, next.Meshes[0].Output);
    Check(ReadImport(assets / imported.Manifest).SourceNotice == manifest.SourceNotice,
          "Source-free native assets lost original attribution");
    prefab->SetAssets(cache);
    RuntimeSession::Validate(prefab, false, false);
    RuntimeSession::Validate(
        prefab, false); // Authored slot defaults here are genuinely unlit; Stage 3 renders them.
    auto copy = Scene::Copy(prefab);
    Check(copy->GetAllEntitiesWith<MeshRendererComponent>().size() == 2,
          "Scene copy omitted authored mesh references");
    std::cout
        << "PASS: coherent native import; stable geometry reimport; material/prefab preservation; "
           "cancellation/source-change/conflict/failed-destination atomicity; accepted CPU "
           "versions retained; parser/source-free decoding and explicit unsupported Play\n";
    MeshCacheChecks(assets, source);
}
