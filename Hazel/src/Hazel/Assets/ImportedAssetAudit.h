#pragma once

#include "ImportedAsset.h"
#include <iosfwd>
#include <optional>
#include <set>

namespace Hazel
{
// Stack-local to one scene load. Only the last validated import document is
// reusable, and only after reading and comparing its entire contents again.
class SceneMeshReader
{
public:
    MeshAsset Read(const std::filesystem::path &root, const std::filesystem::path &reference);

private:
    std::string m_Bytes;
    ImportManifest m_Manifest;
};

struct ImportedAssetAuditStats
{
    uint64_t MeshRequests = 0, MeshReads = 0;
    uint64_t ManifestRequests = 0, ManifestReads = 0;
    uint64_t GeometryRequests = 0, GeometryReads = 0, GeometryBytes = 0;
    uint64_t MaterialRequests = 0, MaterialReads = 0, DocumentBytes = 0;
    uint64_t ImageRequests = 0, LegacyDecodes = 0, LegacyFileBytes = 0, LegacyDecodedBytes = 0;
    uint64_t CookedReads = 0, CookedDescriptorBytes = 0;
};

// One synchronous traversal of a stable asset tree. Discard after each audit.
class ImportedAssetAudit
{
public:
    explicit ImportedAssetAudit(const std::filesystem::path &root, ImportedAssetAuditStats *stats = nullptr);
    ImportedAssetAudit(const ImportedAssetAudit &) = delete;
    ImportedAssetAudit &operator=(const ImportedAssetAudit &) = delete;
    const MeshDefinition &VisitMesh(const std::filesystem::path &reference) { return Mesh(reference).Definition; }
    void Import(const std::filesystem::path &reference);
    void Binding(const MeshBinding &binding);
    const MaterialDefinition &Material(const std::filesystem::path &reference);
    const std::set<std::filesystem::path> &Dependencies() const { return m_Dependencies; }

private:
    struct GeometrySummary
    {
        uint64_t ID;
        std::string Digest;
        std::vector<MeshPrimitive> Primitives;
    };
    struct MeshSummary
    {
        MeshDefinition Definition;
        const GeometrySummary *Geometry;
    };

    const ImportManifest &Manifest(const std::filesystem::path &reference);
    const GeometrySummary &Geometry(const ImportMesh &item);
    const MeshSummary &Mesh(const std::filesystem::path &reference);

    std::filesystem::path m_Root;
    ImportedAssetAuditStats *m_Stats;
    std::map<std::filesystem::path, ImportManifest> m_Manifests;
    std::map<std::filesystem::path, GeometrySummary> m_Geometry;
    std::map<std::filesystem::path, MeshSummary> m_Meshes;
    std::map<std::filesystem::path, MaterialDefinition> m_Materials;
    std::map<std::filesystem::path, std::optional<CookedTextureInfo>> m_Images;
    std::set<std::filesystem::path> m_Dependencies, m_CompleteGeometry;
};
std::vector<std::filesystem::path> AuditSpriteAssets(
    const std::filesystem::path &root, const std::vector<std::filesystem::path> &files,
    std::set<std::string> *requiredScripts, std::ostream *progress);
}
