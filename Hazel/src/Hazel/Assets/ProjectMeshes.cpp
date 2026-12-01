#include "hzpch.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Renderer/Drawing/MeshGeometry.h"
#include "ProjectAssets.h"
namespace Hazel
{
namespace
{
template <class T, class Budget>
Ref<const T> Admit(T value, size_t bytes, const Ref<Budget> &budget)
{
    if (bytes > 128 * 1024 * 1024 || budget->Bytes.load() + bytes > 256 * 1024 * 1024)
        throw std::runtime_error("Mesh/material CPU metadata exceeds the 256 MiB shared budget; "
                                 "release inactive documents and Refresh");
    auto owned = CreateScope<T>(std::move(value));
    budget->Bytes.fetch_add(bytes);
    return Ref<const T>(owned.release(), [budget, bytes](const T *p) {
        delete p;
        budget->Bytes.fetch_sub(bytes);
    });
}

template <class Cache, class Load>
auto ResolveGeometryMetadata(Cache& cache, const std::string& key, size_t failureLimit, Load load)
{
    auto [it, inserted] = cache.try_emplace(key);
    if (inserted)
        load(it->second);
    auto resolution = std::pair{it->second.Accepted, it->second.Error};
    // Malformed or unavailable paths have no charged asset allocation.
    // Limit those negative entries independently of the accepted working set.
    if (inserted && !resolution.first &&
        size_t(std::count_if(cache.begin(), cache.end(), [](const auto& row) { return !row.second.Accepted; })) >
            failureLimit)
        cache.erase(it);
    return resolution;
}
} // namespace
Ref<MeshGeometry> ProjectAssets::RealizeMesh(const Ref<const MeshAsset> &mesh)
{
    if (!mesh)
        throw std::runtime_error("No accepted geometry to realize");
    const auto key = AssetKey(mesh->Definition.ID) + AssetKey(mesh->Generation);
    auto found = m_GPU.find(key);
    if (found != m_GPU.end())
        return found->second.Resource;
    size_t bytes = mesh->Geometry.Vertices.size() * MeshGeometry::VertexStride +
                   mesh->Geometry.Indices.size() * sizeof(uint32_t);
    while (m_GPUBytes + bytes > 128 * 1024 * 1024)
    {
        auto victim = std::find_if(m_GPU.begin(), m_GPU.end(),
                                   [](auto &p) { return p.second.Resource.use_count() == 1; });
        if (victim == m_GPU.end())
            throw std::runtime_error("In-use mesh geometry exceeds the 128 MiB GPU cache budget");
        m_GPUBytes -= victim->second.Bytes;
        m_GPU.erase(victim);
    }
    auto resource = CreateRef<MeshGeometry>(mesh->Geometry);
    m_GPU.emplace(key, GPUEntry{resource, bytes});
    m_GPUBytes += bytes;
    return resource;
}
void ProjectAssets::ReloadMesh(const std::string &key, MeshEntry &entry)
{
    try
    {
        auto candidate = ReadMeshAsset(m_Root, std::filesystem::u8path(key));
        ValidateMeshAssignment(m_Root, candidate, {});
        size_t bytes = sizeof(MeshAsset) + candidate.Geometry.Vertices.size() * sizeof(MeshVertex) +
                       candidate.Geometry.Indices.size() * 4 +
                       candidate.Geometry.Primitives.size() * sizeof(MeshPrimitive) +
                       WriteMeshText(candidate.Definition).size() * 2;
        if (m_MeshBytes - entry.Bytes + bytes > 128 * 1024 * 1024)
            throw std::runtime_error(
                "Accepted mesh metadata exceeds 128 MiB; release inactive documents and Refresh");
        if (entry.Accepted && entry.Accepted->Generation == candidate.Generation &&
            WriteMeshText(entry.Accepted->Definition) == WriteMeshText(candidate.Definition))
        {
            entry.Error.clear();
            return;
        }
        auto accepted = Admit(std::move(candidate), bytes, m_AssetBudget);
        m_MeshBytes = m_MeshBytes - entry.Bytes + bytes;
        entry.Accepted = std::move(accepted);
        entry.Bytes = bytes;
        entry.Error.clear();
    }
    catch (const std::exception &e)
    {
        entry.Error = std::string(e.what()).substr(0, 1024);
    }
}
void ProjectAssets::ReloadMaterial(const std::string &key, MaterialEntry &entry)
{
    try
    {
        auto candidate =
            ReadMaterial(Project::ResolveOwnedAsset(m_Root, std::filesystem::u8path(key)));
        AuditMaterial(m_Root, candidate);
        size_t bytes = sizeof(MaterialDefinition) + WriteMaterialText(candidate).size() * 2;
        if (m_MaterialBytes - entry.Bytes + bytes > 4 * 1024 * 1024)
            throw std::runtime_error(
                "Accepted material metadata exceeds 4 MiB; release inactive documents and Refresh");
        if (entry.Accepted && *entry.Accepted == candidate)
        {
            entry.Error.clear();
            return;
        }
        auto accepted = Admit(std::move(candidate), bytes, m_AssetBudget);
        m_MaterialBytes = m_MaterialBytes - entry.Bytes + bytes;
        entry.Accepted = std::move(accepted);
        entry.Bytes = bytes;
        entry.Error.clear();
    }
    catch (const std::exception &e)
    {
        entry.Error = std::string(e.what()).substr(0, 1024);
    }
}
ProjectAssets::MeshResolution ProjectAssets::Mesh(const std::filesystem::path &reference)
{
    AssetPath(reference, ".hmesh");
    const auto key = reference.generic_u8string();
    auto [accepted, error] = ResolveGeometryMetadata(m_Meshes, key, 32,
        [&](auto& entry) { ReloadMesh(key, entry); });
    return {std::move(accepted), std::move(error)};
}
ProjectAssets::MaterialResolution ProjectAssets::Material(const std::filesystem::path &reference)
{
    AssetPath(reference, ".hmat");
    const auto key = reference.generic_u8string();
    auto [accepted, error] = ResolveGeometryMetadata(m_Materials, key, 128,
        [&](auto& entry) { ReloadMaterial(key, entry); });
    return {std::move(accepted), std::move(error)};
}
void ProjectAssets::RefreshMeshes()
{
    for (auto it = m_Meshes.begin(); it != m_Meshes.end();)
        if (!it->second.Accepted || it->second.Accepted.use_count() == 1)
        {
            m_MeshBytes -= it->second.Bytes;
            it = m_Meshes.erase(it);
        }
        else
        {
            ReloadMesh(it->first, it->second);
            ++it;
        }
    for (auto it = m_Materials.begin(); it != m_Materials.end();)
        if (!it->second.Accepted || it->second.Accepted.use_count() == 1)
        {
            m_MaterialBytes -= it->second.Bytes;
            it = m_Materials.erase(it);
        }
        else
        {
            ReloadMaterial(it->first, it->second);
            ++it;
        }
}
} // namespace Hazel
