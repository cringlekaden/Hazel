#include "hzpch.h"
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Animation/SkeletalGraph.h"
#include <set>
#include "ImportedAssetAudit.h"
#include "RelocateImport.h"
#include "RelocationReferences.h"
#include "CookedTexture.h"
#include <fstream>
#include "Hazel/Core/DocumentSchema.h"
#include "Hazel/Project/Project.h"
#include <yaml-cpp/yaml.h>
namespace Hazel
{
namespace
{
void Check(bool yes, const char *why)
{
    if (!yes)
        throw std::runtime_error(why);
}
YAML::Node Root(const std::string &bytes, const char *key)
{
    Check(bytes.size() <= 4 * 1024 * 1024, "Asset document exceeds 4 MiB");
    auto root = YAML::Load(bytes);
    DocumentSchema::Structure(root);
    DocumentSchema::Keys(root, {key}, "root");
    auto n = root[key];
    Check(n["Version"].as<unsigned>() == 1, "Unsupported native asset document version");
    return n;
}
std::filesystem::path Path(const YAML::Node &n)
{
    return std::filesystem::u8path(n.as<std::string>());
}
void Hash(const std::string &s)
{
    ReadDigest(s);
}
void Key(uint64_t id)
{
    AssetKey(id);
}
YAML::Emitter &Field(YAML::Emitter &o, const char *name)
{
    return o << YAML::Key << name << YAML::Value;
}
void Sequence(const YAML::Node &n, size_t max)
{
    Check(n.IsSequence() && n.size() <= max, "Invalid/excessive native asset sequence");
}
} // namespace
void MeshDefinition::Validate() const
{
    Key(ID);
    AssetName(Name);
    AssetPath(Import, ".himport");
    Check(!Slots.empty() && Slots.size() <= 4096, "Mesh requires 1..4096 material slots");
    if (!StampGroups.empty() || !StampGeometry.empty()) {
        Hash(StampGeometry);
        Check(Slots.size()==1 && !StampGroups.empty() && StampGroups.size()<=256,
              "Ordered stamps require one section and 1..256 sheets");
        std::set<uint32_t> faces;
        for (const auto& group : StampGroups) {
            Check(group.size()>=2 && group.size()<=64, "Expected 2..64 triangles per stamp sheet");
            for (auto face : group)
                Check(faces.insert(face).second, "Repeated stamp triangle");
        }
    }
    std::set<uint64_t> ids;
    for (auto &s : Slots)
    {
        Key(s.ID);
        AssetName(s.Name);
        AssetPath(s.Material, ".hmat");
        Check(ids.insert(s.ID).second, "Duplicate mesh slot ID");
    }
}
void ImportManifest::Validate() const
{
    AssetName(Producer);
    AssetNotice(SourceNotice);
    if (!ProjectSource.empty())
    {
        AssetPath(ProjectSource);
        Check(ProjectSource.extension() == Source.extension(), "Original source type differs from owned source");
    }
    Key(ID);
    Key(Generation);
    Key(PrefabRoot);
    AssetPath(Source); // Producer provenance; runtime does not interpret a source format.
    AssetPath(Prefab, ".hprefab");
    Hash(SourceHash);
    Hash(PrefabSource);
    Hash(PrefabAcceptedHash);
    Check(Scene >= -1 && Scene < 10000, "Invalid import scene selection");
    Check(!Meshes.empty() && Meshes.size() <= 1024 && Materials.size() <= 4096,
          "Import output count limit");
    std::set<uint64_t> ids{ID, Generation, PrefabRoot};
    Check(ids.size() == 3, "Duplicate import/root/generation identities");
    Check(!Nodes.empty() && Nodes.size() <= 9999, "Import node count limit");
    for (auto &n : Nodes)
    {
        Key(n.ID);
        Hash(n.Source);
        AssetName(n.SourceKey);
        Check(ids.insert(n.ID).second, "Duplicate imported node identity");
    }
    std::set<std::filesystem::path> outputs{Source, Prefab};
    for (auto &m : Materials)
    {
        AssetName(m.SourceKey);
        Key(m.ID);
        Hash(m.Source);
        Hash(m.AcceptedHash);
        AssetPath(m.Output, ".hmat");
        Check(ids.insert(m.ID).second && outputs.insert(m.Output).second,
              "Duplicate import identity/output");
    }
    for (auto &m : Meshes)
    {
        AssetName(m.SourceKey);
        Key(m.ID);
        Hash(m.Source);
        Hash(m.GeometryHash);
        AssetPath(m.Output, ".hmesh");
        AssetPath(m.Geometry, ".hgeom");
        Check(ids.insert(m.ID).second && outputs.insert(m.Output).second &&
                  outputs.insert(m.Geometry).second,
              "Duplicate import identity/output");
        Check(!m.Slots.empty() && m.Slots.size() <= 4096, "Invalid imported slot count");
        for (auto &s : m.Slots)
        {
            AssetName(s.SourceKey);
            Key(s.ID);
            Hash(s.Source);
            AssetPath(s.Material, ".hmat");
            Check(ids.insert(s.ID).second, "Duplicate imported slot identity");
            bool found = false;
            for (auto &material : Materials)
                found |= material.Output == s.Material;
            Check(found, "Import slot references an unrecorded material");
        }
    }
}
MeshDefinition ReadMeshText(const std::string &bytes)
{
    auto n = Root(bytes, "Mesh");
    DocumentSchema::Keys(n, {"Version", "ID", "Name", "Import", "Slots", "OrderedStamps"}, "Mesh");
    MeshDefinition d;
    d.ID = ReadAssetKey(n["ID"].as<std::string>());
    d.Name = n["Name"].as<std::string>();
    d.Import = Path(n["Import"]);
    if (auto stamps=n["OrderedStamps"]) {
        DocumentSchema::Keys(stamps, {"GeometryHash", "Sheets"}, "OrderedStamps");
        d.StampGeometry=stamps["GeometryHash"].as<std::string>();
        Hash(d.StampGeometry);
        Sequence(stamps["Sheets"],256);
        for (auto group : stamps["Sheets"]) {
            Sequence(group,64);
            d.StampGroups.push_back(group.as<std::vector<uint32_t>>());
        }
    }
    Sequence(n["Slots"], 4096);
    for (auto s : n["Slots"])
    {
        DocumentSchema::Keys(s, {"ID", "Name", "Material"}, "mesh slot");
        d.Slots.push_back({ReadAssetKey(s["ID"].as<std::string>()), s["Name"].as<std::string>(),
                           Path(s["Material"])});
    }
    d.Validate();
    return d;
}
MeshDefinition ReadMesh(const std::filesystem::path &file)
{
    return ReadMeshText(ReadAssetBytes(file, 4 * 1024 * 1024));
}
std::string WriteMeshText(const MeshDefinition &d)
{
    d.Validate();
    YAML::Emitter o;
    o << YAML::BeginMap;
    Field(o, "Mesh") << YAML::BeginMap;
    Field(o, "Version") << 1;
    Field(o, "ID") << AssetKey(d.ID);
    Field(o, "Name") << d.Name;
    Field(o, "Import") << d.Import.generic_u8string();
    if (!d.StampGroups.empty()) {
        Field(o, "OrderedStamps") << YAML::BeginMap;
        Field(o, "GeometryHash") << d.StampGeometry;
        Field(o, "Sheets") << YAML::BeginSeq;
        for (const auto& group : d.StampGroups) o << YAML::Flow << group;
        o << YAML::EndSeq << YAML::EndMap;
    }
    Field(o, "Slots") << YAML::BeginSeq;
    for (auto &s : d.Slots)
    {
        o << YAML::BeginMap;
        Field(o, "ID") << AssetKey(s.ID);
        Field(o, "Name") << s.Name;
        Field(o, "Material") << s.Material.generic_u8string();
        o << YAML::EndMap;
    }
    o << YAML::EndSeq << YAML::EndMap << YAML::EndMap;
    FileDocument::Admit(o.size(), 4 * 1024 * 1024);
    return o.c_str();
}
ImportManifest ReadImportText(const std::string &bytes)
{
    auto n = Root(bytes, "Import");
    DocumentSchema::Keys(n,
                         {"Version", "Recipe", "ID", "Generation", "Source", "SourceHash", "Scene",
                          "Prefab", "PrefabSource", "PrefabAcceptedHash", "Meshes", "Materials",
                          "PrefabRoot", "Nodes", "Producer", "SourceNotice", "ProjectSource"},
                         "Import");
    Check(n["Recipe"].as<std::string>() == "StaticMesh_v1", "Unsupported import cooking recipe");
    ImportManifest d;
    d.Producer = n["Producer"].as<std::string>();
    if (n["SourceNotice"])
        d.SourceNotice = n["SourceNotice"].as<std::string>();
    d.ID = ReadAssetKey(n["ID"].as<std::string>());
    d.PrefabRoot = ReadAssetKey(n["PrefabRoot"].as<std::string>());
    d.Generation = ReadAssetKey(n["Generation"].as<std::string>());
    d.Source = Path(n["Source"]);
    if (n["ProjectSource"]) d.ProjectSource = Path(n["ProjectSource"]);
    d.SourceHash = n["SourceHash"].as<std::string>();
    d.Scene = n["Scene"].as<int>();
    d.Prefab = Path(n["Prefab"]);
    d.PrefabSource = n["PrefabSource"].as<std::string>();
    d.PrefabAcceptedHash = n["PrefabAcceptedHash"].as<std::string>();
    Sequence(n["Materials"], 4096);
    Sequence(n["Meshes"], 1024);
    for (auto m : n["Materials"])
    {
        DocumentSchema::Keys(m, {"ID", "Source", "Output", "AcceptedHash", "SourceKey"},
                             "import material");
        d.Materials.push_back({ReadAssetKey(m["ID"].as<std::string>()),
                               m["Source"].as<std::string>(), Path(m["Output"]),
                               m["AcceptedHash"].as<std::string>(),
                               m["SourceKey"].as<std::string>()});
    }
    for (auto m : n["Meshes"])
    {
        DocumentSchema::Keys(
            m, {"ID", "Source", "Output", "Geometry", "GeometryHash", "Slots", "SourceKey"},
            "import mesh");
        ImportMesh v;
        v.ID = ReadAssetKey(m["ID"].as<std::string>());
        v.Source = m["Source"].as<std::string>();
        v.SourceKey = m["SourceKey"].as<std::string>();
        v.Output = Path(m["Output"]);
        v.Geometry = Path(m["Geometry"]);
        v.GeometryHash = m["GeometryHash"].as<std::string>();
        Sequence(m["Slots"], 4096);
        for (auto s : m["Slots"])
        {
            DocumentSchema::Keys(s, {"ID", "Source", "Material", "SourceKey"}, "import slot");
            v.Slots.push_back({ReadAssetKey(s["ID"].as<std::string>()),
                               s["Source"].as<std::string>(), Path(s["Material"]),
                               s["SourceKey"].as<std::string>()});
        }
        d.Meshes.push_back(std::move(v));
    }
    Sequence(n["Nodes"], 9999);
    for (auto v : n["Nodes"])
    {
        DocumentSchema::Keys(v, {"ID", "Source", "SourceKey"}, "import node");
        d.Nodes.push_back({ReadAssetKey(v["ID"].as<std::string>()), v["Source"].as<std::string>(),
                           v["SourceKey"].as<std::string>()});
    }
    d.Validate();
    return d;
}
ImportManifest ReadImport(const std::filesystem::path &file)
{
    return ReadImportText(ReadAssetBytes(file, 4 * 1024 * 1024));
}
std::string WriteImportText(const ImportManifest &d)
{
    d.Validate();
    YAML::Emitter o;
    o << YAML::BeginMap;
    Field(o, "Import") << YAML::BeginMap;
    Field(o, "Version") << 1;
    Field(o, "Recipe") << "StaticMesh_v1";
    Field(o, "Producer") << d.Producer;
    if (!d.SourceNotice.empty())
        Field(o, "SourceNotice") << d.SourceNotice;
    Field(o, "ID") << AssetKey(d.ID);
    Field(o, "Generation") << AssetKey(d.Generation);
    Field(o, "PrefabRoot") << AssetKey(d.PrefabRoot);
    Field(o, "Source") << d.Source.generic_u8string();
    if (!d.ProjectSource.empty()) Field(o, "ProjectSource") << d.ProjectSource.generic_u8string();
    Field(o, "SourceHash") << d.SourceHash;
    Field(o, "Scene") << d.Scene;
    Field(o, "Prefab") << d.Prefab.generic_u8string();
    Field(o, "PrefabSource") << d.PrefabSource;
    Field(o, "PrefabAcceptedHash") << d.PrefabAcceptedHash;
    Field(o, "Materials") << YAML::BeginSeq;
    for (auto &m : d.Materials)
    {
        o << YAML::BeginMap;
        Field(o, "ID") << AssetKey(m.ID);
        Field(o, "Source") << m.Source;
        Field(o, "Output") << m.Output.generic_u8string();
        Field(o, "AcceptedHash") << m.AcceptedHash;
        Field(o, "SourceKey") << m.SourceKey;
        o << YAML::EndMap;
    }
    o << YAML::EndSeq;
    Field(o, "Meshes") << YAML::BeginSeq;
    for (auto &m : d.Meshes)
    {
        o << YAML::BeginMap;
        Field(o, "ID") << AssetKey(m.ID);
        Field(o, "Source") << m.Source;
        Field(o, "Output") << m.Output.generic_u8string();
        Field(o, "Geometry") << m.Geometry.generic_u8string();
        Field(o, "GeometryHash") << m.GeometryHash;
        Field(o, "SourceKey") << m.SourceKey;
        Field(o, "Slots") << YAML::BeginSeq;
        for (auto &s : m.Slots)
        {
            o << YAML::BeginMap;
            Field(o, "ID") << AssetKey(s.ID);
            Field(o, "Source") << s.Source;
            Field(o, "SourceKey") << s.SourceKey;
            Field(o, "Material") << s.Material.generic_u8string();
            o << YAML::EndMap;
        }
        o << YAML::EndSeq << YAML::EndMap;
    }
    o << YAML::EndSeq;
    Field(o, "Nodes") << YAML::BeginSeq;
    for (auto &n : d.Nodes)
    {
        o << YAML::BeginMap;
        Field(o, "ID") << AssetKey(n.ID);
        Field(o, "Source") << n.Source;
        Field(o, "SourceKey") << n.SourceKey;
        o << YAML::EndMap;
    }
    o << YAML::EndSeq << YAML::EndMap << YAML::EndMap;
    FileDocument::Admit(o.size(), 4 * 1024 * 1024);
    return o.c_str();
}
void MeshBinding::Validate() const
{
    AssetPath(Mesh, ".hmesh", true);
    AssetPath(SkeletalGraph, ".hskgraph", true);
    Check(SkeletalGraph.empty() || !Mesh.empty(), "A skeletal graph requires a mesh binding");
    Check(Materials.size() <= 4096 && (!Mesh.empty() || Materials.empty()),
          "Unassigned mesh cannot retain material overrides");
    for (auto &m : Materials)
    {
        Key(m.first);
        AssetPath(m.second, ".hmat");
    }
}
MeshBinding ReadMeshBinding(const YAML::Node &n)
{
    DocumentSchema::Keys(n, {"Version", "Mesh", "Materials", "SkeletalGraph"}, "MeshRendererComponent");
    Check(n["Version"].as<unsigned>() == 1, "Unsupported MeshRendererComponent.Version");
    MeshBinding b;
    b.Mesh = Path(n["Mesh"]);
    if (n["SkeletalGraph"]) b.SkeletalGraph = Path(n["SkeletalGraph"]);
    Sequence(n["Materials"], 4096);
    for (auto m : n["Materials"])
    {
        DocumentSchema::Keys(m, {"Slot", "Material"}, "mesh material override");
        Check(b.Materials.emplace(ReadAssetKey(m["Slot"].as<std::string>()), Path(m["Material"]))
                  .second,
              "Duplicate mesh material override slot");
    }
    b.Validate();
    return b;
}
void WriteMeshBinding(YAML::Emitter &o, const MeshBinding &b)
{
    b.Validate();
    o << YAML::BeginMap;
    Field(o, "Version") << 1;
    Field(o, "Mesh") << b.Mesh.generic_u8string();
    if (!b.SkeletalGraph.empty()) Field(o, "SkeletalGraph") << b.SkeletalGraph.generic_u8string();
    Field(o, "Materials") << YAML::BeginSeq;
    for (auto &m : b.Materials)
    {
        o << YAML::BeginMap;
        Field(o, "Slot") << AssetKey(m.first);
        Field(o, "Material") << m.second.generic_u8string();
        o << YAML::EndMap;
    }
    o << YAML::EndSeq << YAML::EndMap;
}
namespace
{
void ValidateGeometrySlots(const MeshDefinition &definition, uint64_t mesh,
                           const std::vector<MeshPrimitive> &primitives, const std::string& digest)
{
    if (!definition.StampGroups.empty()) {
        Check(definition.StampGeometry==digest && primitives.size()==1,
              "Ordered stamps require their original geometry");
        for (const auto& group : definition.StampGroups)
            for (auto face : group)
                Check(face<primitives.front().IndexCount/3, "Stamp triangle outside accepted section");
    }
    Check(mesh == definition.ID && primitives.size() == definition.Slots.size(),
          "Mesh geometry identity/slot count mismatch");
    std::set<uint64_t> ids;
    for (const auto &slot : definition.Slots)
        ids.insert(slot.ID);
    for (const auto &primitive : primitives)
        Check(ids.count(primitive.Slot), "Mesh slot is missing from geometry");
}
template <typename ReadManifest>
MeshAsset ReadMeshWithManifest(const std::filesystem::path &root, const std::filesystem::path &reference,
                               ReadManifest readManifest)
{
    AssetPath(reference, ".hmesh");
    MeshAsset a;
    a.Definition = ReadMesh(Project::ResolveOwnedAsset(root, reference));
    const auto &manifest = readManifest(Project::ResolveOwnedAsset(root, a.Definition.Import));
    a.Generation = manifest.Generation;
    auto found = std::find_if(manifest.Meshes.begin(), manifest.Meshes.end(), [&](auto &m) {
        return m.ID == a.Definition.ID && m.Output == reference;
    });
    Check(found != manifest.Meshes.end(), "Mesh is absent from accepted import generation");
    auto bytes =
        ReadAssetBytes(Project::ResolveOwnedAsset(root, found->Geometry), GeometryByteLimit);
    Check(AssetHash(bytes) == found->GeometryHash, "Accepted geometry digest mismatch");
    a.Geometry = DecodeGeometry(bytes);
    ValidateGeometrySlots(a.Definition, a.Geometry.Mesh, a.Geometry.Primitives, found->GeometryHash);
    return a;
}
} // namespace
MeshAsset ReadMeshAsset(const std::filesystem::path &root, const std::filesystem::path &reference)
{
    return ReadMeshWithManifest(root, reference, ReadImport);
}
MeshAsset SceneMeshReader::Read(const std::filesystem::path &root, const std::filesystem::path &reference)
{
    return ReadMeshWithManifest(root, reference, [&](const auto &file) -> const ImportManifest & {
        auto bytes = ReadAssetBytes(file, 4 * 1024 * 1024);
        if (m_Bytes.empty() || bytes != m_Bytes)
        {
            // Publish the new key only after validation succeeds. Repair mode
            // can continue to another binding after a failed parse.
            m_Manifest = ReadImportText(bytes);
            m_Bytes = std::move(bytes);
        }
        return m_Manifest;
    });
}
void ValidateMeshAssignment(const std::filesystem::path &root, const MeshAsset &a,
                            const std::map<uint64_t, std::filesystem::path> &overrides)
{
    for (auto &p : overrides)
    {
        AssetPath(p.second, ".hmat");
        Check(std::any_of(a.Definition.Slots.begin(), a.Definition.Slots.end(),
                          [&](auto &s) { return s.ID == p.first; }),
              "Material override refers to an unknown stable mesh slot");
    }
    for (auto &p : a.Geometry.Primitives)
    {
        auto s = std::find_if(a.Definition.Slots.begin(), a.Definition.Slots.end(),
                              [&](auto &s) { return s.ID == p.Slot; });
        auto it = overrides.find(p.Slot);
        auto path = it == overrides.end() ? s->Material : it->second;
        auto material = ReadMaterial(Project::ResolveOwnedAsset(root, path));
        AuditMaterial(root, material);
        ValidateMaterialCoordinates(material, p);
    }
}
void ValidateMaterialCoordinates(const MaterialDefinition &material, const MeshPrimitive &primitive)
{
    for (const auto &texture : material.Textures)
        Check(texture.Image.empty() || (primitive.Attributes & MeshUVSet(texture.Coordinates.Set)),
              texture.Coordinates.Set == 0 ? "Textured material requires missing TEXCOORD_0" :
                                             "Textured material requires missing TEXCOORD_1");
}
ImportedAssetAudit::ImportedAssetAudit(const std::filesystem::path &root, ImportedAssetAuditStats *stats)
    : m_Root(root), m_Stats(stats)
{
}

const ImportManifest &ImportedAssetAudit::Manifest(const std::filesystem::path &reference)
{
    AssetPath(reference, ".himport");
    if (m_Stats)
        ++m_Stats->ManifestRequests;
    auto existing = m_Manifests.find(reference);
    if (existing != m_Manifests.end())
        return existing->second;
    const auto bytes = ReadAssetBytes(Project::ResolveOwnedAsset(m_Root, reference), 4 * 1024 * 1024);
    auto manifest = ReadImportText(bytes);
    if (m_Stats)
    {
        ++m_Stats->ManifestReads;
        m_Stats->DocumentBytes += bytes.size();
    }
    return m_Manifests.emplace(reference, std::move(manifest)).first->second;
}

const ImportedAssetAudit::GeometrySummary &ImportedAssetAudit::Geometry(const ImportMesh &item)
{
    if (m_Stats)
        ++m_Stats->GeometryRequests;
    auto found = m_Geometry.find(item.Geometry);
    if (found == m_Geometry.end())
    {
        const auto bytes = ReadAssetBytes(Project::ResolveOwnedAsset(m_Root, item.Geometry), GeometryByteLimit);
        auto digest = AssetHash(bytes);
        Check(digest == item.GeometryHash, "Accepted geometry digest mismatch");
        auto data = DecodeGeometry(bytes);
        if (m_Stats)
        {
            ++m_Stats->GeometryReads;
            m_Stats->GeometryBytes += bytes.size();
        }
        found = m_Geometry.emplace(item.Geometry, GeometrySummary{data.Mesh, std::move(digest),
                                                                 std::move(data.Primitives)}).first;
    }
    Check(found->second.Digest == item.GeometryHash, "Accepted geometry digest mismatch");
    Check(found->second.ID == item.ID, "Import geometry identity mismatch");
    m_Dependencies.insert(item.Geometry);
    return found->second;
}

const MaterialDefinition &ImportedAssetAudit::Material(const std::filesystem::path &reference)
{
    if (m_Stats)
        ++m_Stats->MaterialRequests;
    m_Dependencies.insert(reference);
    auto found = m_Materials.find(reference);
    if (found != m_Materials.end())
        return found->second;
    const auto bytes = ReadAssetBytes(Project::ResolveOwnedAsset(m_Root, reference), 65536);
    auto material = ReadMaterialText(bytes);
    for (unsigned i = 0; i < material.Textures.size(); ++i)
    {
        const auto &image = material.Textures[i];
        if (image.Image.empty())
            continue;
        const auto spec = MaterialTextureSpecification(MaterialTexture(i), image);
        m_Dependencies.insert(image.Image);
        if (m_Stats)
            ++m_Stats->ImageRequests;
        const auto path = Project::ResolveOwnedAsset(m_Root, image.Image);
        auto validated = m_Images.find(path);
        if (validated == m_Images.end())
        {
            std::optional<CookedTextureInfo> info;
            if (path.extension() == ".htex")
            {
                std::ifstream file(path, std::ios::binary);
                info = ReadCookedTextureInfo(file);
                if (m_Stats)
                {
                    ++m_Stats->CookedReads;
                    m_Stats->CookedDescriptorBytes += info->Levels.front().RGBA8.Offset;
                }
            }
            else
            {
                const auto decoded = Texture2D::ReadImage(path, spec.Format);
                if (m_Stats)
                {
                    ++m_Stats->LegacyDecodes;
                    m_Stats->LegacyFileBytes += std::filesystem::file_size(path);
                    m_Stats->LegacyDecodedBytes += decoded.Pixels.size();
                }
            }
            validated = m_Images.emplace(path, std::move(info)).first;
        }
        if (validated->second)
            ValidateCookedMaterialTexture(MaterialTexture(i), image.Image, *validated->second);
    }
    if (m_Stats)
    {
        ++m_Stats->MaterialReads;
        m_Stats->DocumentBytes += bytes.size();
    }
    return m_Materials.emplace(reference, std::move(material)).first->second;
}

const ImportedAssetAudit::MeshSummary &ImportedAssetAudit::Mesh(const std::filesystem::path &reference)
{
    AssetPath(reference, ".hmesh");
    if (m_Stats)
        ++m_Stats->MeshRequests;
    auto found = m_Meshes.find(reference);
    if (found != m_Meshes.end())
        return found->second;
    const auto bytes = ReadAssetBytes(Project::ResolveOwnedAsset(m_Root, reference), 4 * 1024 * 1024);
    auto definition = ReadMeshText(bytes);
    const auto &manifest = Manifest(definition.Import);
    const auto accepted = std::find_if(manifest.Meshes.begin(), manifest.Meshes.end(), [&](const auto &item) {
        return item.ID == definition.ID && item.Output == reference;
    });
    Check(accepted != manifest.Meshes.end(), "Mesh is absent from accepted import generation");
    const auto &geometry = Geometry(*accepted);
    ValidateGeometrySlots(definition, geometry.ID, geometry.Primitives, geometry.Digest);
    for (const auto &slot : definition.Slots)
        Material(slot.Material);
    for (const auto &primitive : geometry.Primitives)
    {
        const auto slot = std::find_if(definition.Slots.begin(), definition.Slots.end(),
                                       [&](const auto &candidate) { return candidate.ID == primitive.Slot; });
        ValidateMaterialCoordinates(m_Materials.at(slot->Material), primitive);
    }
    // A standalone mesh depends on every geometry in its accepted manifest.
    if (!m_CompleteGeometry.count(definition.Import))
    {
        for (const auto &item : manifest.Meshes)
            Geometry(item);
        m_CompleteGeometry.insert(definition.Import);
    }
    m_Dependencies.insert(reference);
    m_Dependencies.insert(definition.Import);
    if (m_Stats)
    {
        ++m_Stats->MeshReads;
        m_Stats->DocumentBytes += bytes.size();
    }
    return m_Meshes.emplace(reference, MeshSummary{std::move(definition), &geometry}).first->second;
}

void ImportedAssetAudit::Binding(const MeshBinding &binding)
{
    binding.Validate();
    Check(!binding.Mesh.empty(), "Mesh renderer is unassigned; select a .hmesh asset");
    const auto &mesh = Mesh(binding.Mesh);
    if (!binding.SkeletalGraph.empty())
    {
        const auto geometry = ReadMeshAsset(m_Root, binding.Mesh).Geometry;
        CompileSkeletalGraph(ReadAnimationPoseGraph(Project::ResolveOwnedAsset(m_Root, binding.SkeletalGraph), binding.SkeletalGraph), geometry.Clips,
            [&](const auto &clipMesh) {
                if (clipMesh.extension() == ".hclips")
                {
                    m_Dependencies.insert(clipMesh);
                    return ReadStandaloneClips(Project::ResolveOwnedAsset(m_Root, clipMesh));
                }
                Mesh(clipMesh);
                return ReadMeshAsset(m_Root, clipMesh).Geometry.Clips;
            }, [&](const auto& clipMesh) {
                const auto path = ClipMarkerPath(clipMesh.empty() ? binding.Mesh : clipMesh);
                const auto file = Project::ResolveOwnedAsset(m_Root, path);
                if (std::filesystem::exists(file)) m_Dependencies.insert(path);
                return ReadClipMarkers(file);
            });
        m_Dependencies.insert(binding.SkeletalGraph);
    }
    for (const auto &override : binding.Materials)
    {
        const auto &primitives = mesh.Geometry->Primitives;
        const auto primitive = std::find_if(primitives.begin(), primitives.end(),
                                            [&](const auto &candidate) { return candidate.Slot == override.first; });
        Check(primitive != primitives.end(), "Material override refers to an unknown stable mesh slot");
        ValidateMaterialCoordinates(Material(override.second), *primitive);
    }
}

void ImportedAssetAudit::Import(const std::filesystem::path &reference)
{
    const auto &manifest = Manifest(reference);
    for (const auto &item : manifest.Meshes)
    {
        const auto &mesh = Mesh(item.Output);
        Check(mesh.Definition.Import == reference && mesh.Definition.ID == item.ID,
              "Import/mesh ownership mismatch");
    }
    for (const auto &item : manifest.Materials)
        Material(item.Output);
    // Source is authoring provenance, deliberately absent from runtime closure.
    const auto bytes = ReadAssetBytes(Project::ResolveOwnedAsset(m_Root, manifest.Prefab), 64 * 1024 * 1024);
    m_Dependencies.insert(reference);
    m_Dependencies.insert(manifest.Prefab);
    if (m_Stats)
        m_Stats->DocumentBytes += bytes.size();
}

std::optional<std::string> RelocateImportReferences(
    const std::filesystem::path &root, const std::filesystem::path &manifest,
    const std::filesystem::path &from, const std::filesystem::path &to,
    const std::map<std::filesystem::path, std::string> &changed)
{
    namespace fs = std::filesystem;
    auto data = ReadImport(Project::ResolveOwnedAsset(root, manifest));
    const auto within = [&](const fs::path &path, const fs::path &base) {
        return RelocationSuffix(root, path, base).has_value();
    };
    const auto relocate = [&](const fs::path &path) -> fs::path {
        const auto tail = RelocationSuffix(root, path, from);
        if (!tail) return path;
        return *tail == "." ? to : to / *tail;
    };
    const auto base = manifest.parent_path();
    if (!within(base, from))
    {
        const auto internal = [&](const fs::path &path) {
            return within(path, manifest) || within(path, data.Source) || within(path, base / "source") ||
                   within(path, base / "generations") ||
                   path == base / fs::path("Source").replace_extension(data.Source.extension());
        };
        Check(!internal(from) && !internal(to),
              "Move the import folder to relocate its manifest, source snapshot and cooked generations together");
        for (const auto &mesh : data.Meshes)
            Check(relocate(mesh.Geometry) == mesh.Geometry,
                  "Move the import folder to relocate its cooked geometry");
    }

    // External resources retain their URI relative to the original glTF/GLB.
    // The producer copied each accepted URI into the snapshot at that same
    // relative path. Moving an original and its resources together is safe.
    if (!data.ProjectSource.empty() && data.Source.parent_path().filename() == "source")
    {
        const auto snapshot = data.Source.parent_path();
        const auto originalFolder = data.ProjectSource.parent_path();
        if (within(from, originalFolder) || within(originalFolder, from))
        {
            const auto directory = Project::ResolveOwnedAsset(root, snapshot);
            for (const auto &item : fs::recursive_directory_iterator(directory))
            {
                if (!item.is_regular_file())
                    continue;
                const auto sidecar = item.path().lexically_relative(directory);
                if (sidecar == data.Source.filename())
                    continue;
                const auto original = originalFolder / sidecar;
                Check(relocate(original) == relocate(data.ProjectSource).parent_path() / sidecar,
                      "Move the original import source and its relative resources together");
            }
        }
    }
    bool modified = false;
    const auto update = [&](fs::path &path) {
        const auto next = relocate(path);
        if (next != path)
        {
            path = next;
            modified = true;
        }
    };
    const auto baseline = [&](const fs::path &path, std::string &hash, size_t limit) {
        auto replacement = changed.find(path);
        if (replacement == changed.end())
        {
            replacement = std::find_if(changed.begin(), changed.end(), [&](const auto& entry) {
                return RelocationSuffix(root, path, entry.first) == fs::path(".");
            });
            if (replacement == changed.end()) return;
        }
        const auto old = ReadAssetBytes(Project::ResolveOwnedAsset(root, path), limit);
        if (AssetHash(old) == hash)
        {
            // Only pristine imported outputs acquire a new pristine baseline.
            // Authored overrides retain the producer's original evidence.
            hash = AssetHash(replacement->second);
            modified = true;
        }
    };
    baseline(data.Prefab, data.PrefabAcceptedHash, 64 * 1024 * 1024);
    update(data.Prefab);
    update(data.Source);
    update(data.ProjectSource);
    for (auto &material : data.Materials)
    {
        baseline(material.Output, material.AcceptedHash, 65536);
        update(material.Output);
    }
    for (auto &mesh : data.Meshes)
    {
        update(mesh.Output);
        update(mesh.Geometry);
        for (auto &slot : mesh.Slots)
            update(slot.Material);
    }
    if (!modified)
        return std::nullopt;
    return WriteImportText(data);
}

std::vector<std::filesystem::path> AuditMeshBinding(const std::filesystem::path &root,
                                                    const MeshBinding &binding)
{
    ImportedAssetAudit audit(root);
    audit.Binding(binding);
    return {audit.Dependencies().begin(), audit.Dependencies().end()};
}

std::vector<std::filesystem::path> AuditImport(const std::filesystem::path &root,
                                               const std::filesystem::path &reference)
{
    ImportedAssetAudit audit(root);
    audit.Import(reference);
    return {audit.Dependencies().begin(), audit.Dependencies().end()};
}

std::vector<std::filesystem::path> AuditMesh(const std::filesystem::path &root,
                                             const std::filesystem::path &reference)
{
    ImportedAssetAudit audit(root);
    audit.VisitMesh(reference);
    return {audit.Dependencies().begin(), audit.Dependencies().end()};
}
} // namespace Hazel
