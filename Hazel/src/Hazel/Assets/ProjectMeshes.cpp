#include "hzpch.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Renderer/Drawing/MeshGeometry.h"
#include "ProjectAssets.h"
namespace Hazel
{
namespace
{
constexpr size_t MaxMeshCPUBytes = 128 * 1024 * 1024;
constexpr size_t MaxMaterialCPUBytes = 4 * 1024 * 1024;
constexpr size_t MaxMeshGPUBytes = 128 * 1024 * 1024;
constexpr size_t MaxFailedLookups = 64;

template <class Cache, class Eligible>
auto LeastRecentlyUsed(Cache &cache, Eligible eligible)
{
    auto oldest = cache.end();
    for (auto it = cache.begin(); it != cache.end(); ++it)
        if (eligible(it->second) && (oldest == cache.end() || it->second.LastUse < oldest->second.LastUse))
            oldest = it;
    return oldest;
}

template <class Cache>
bool EvictUnused(Cache &cache, size_t &bytes, const typename Cache::mapped_type *loading)
{
    const auto victim = LeastRecentlyUsed(cache, [loading](const auto &entry) {
        return &entry != loading && entry.Accepted.use_count() == 1;
    });
    if (victim == cache.end())
        return false;
    bytes -= victim->second.Bytes;
    cache.erase(victim);
    return true;
}

template <class Cache, class Reload>
auto ResolveCachedAsset(Cache &cache, const std::string &key, uint64_t access, Reload reload)
{
    const auto [it, inserted] = cache.try_emplace(key);
    auto &entry = it->second;
    entry.LastUse = access;
    if (inserted || entry.NeedsReload || (!entry.Accepted && entry.RetryAfterPressure))
        reload(entry);
    auto result = std::pair{entry.DependenciesReady ? entry.Accepted : nullptr, entry.Error};
    if (!entry.Accepted && entry.RetryAfterPressure)
        cache.erase(it);
    else if (inserted && !entry.Accepted)
    {
        // Memoize broken paths without letting failed lookups consume the working cache.
        size_t failures = 0;
        const auto oldest = LeastRecentlyUsed(cache, [&failures](const auto &candidate) {
            if (candidate.Accepted)
                return false;
            ++failures;
            return true;
        });
        if (failures > MaxFailedLookups)
            cache.erase(oldest);
    }
    return result;
}

template <class T, class Budget>
Ref<const T> Admit(T value, size_t bytes, const Ref<Budget> &budget)
{
    auto owned = CreateScope<T>(std::move(value));
    budget->Bytes.fetch_add(bytes);
    return Ref<const T>(owned.release(), [budget, bytes](const T *p) {
        delete p;
        budget->Bytes.fetch_sub(bytes);
    });
}
} // namespace

bool ProjectAssets::MakeAssetRoom(size_t bytes, const MeshEntry *loadingMesh,
                                  const MaterialEntry *loadingMaterial, const EnvironmentEntry *loadingEnvironment)
{
    // The shared budget also counts old generations held by a view after publication.
    while (m_AssetBudget->Bytes.load() + bytes > MaxLiveAssetBytes)
    {
        if (EvictUnused(m_Meshes, m_MeshBytes, loadingMesh) ||
            EvictUnused(m_Materials, m_MaterialBytes, loadingMaterial))
            continue;
        const auto victim = LeastRecentlyUsed(m_Environments, [loadingEnvironment](const auto &entry) {
            return &entry != loadingEnvironment && entry.Error.empty() && entry.Accepted.use_count() == 1;
        });
        if (victim == m_Environments.end())
            return false;
        m_Environments.erase(victim);
    }
    return true;
}

Ref<MeshGeometry> ProjectAssets::RealizeMesh(const Ref<const MeshAsset> &mesh)
{
    if (!mesh)
        throw std::runtime_error("No accepted geometry to realize");
    const auto key = AssetKey(mesh->Definition.ID) + AssetKey(mesh->Generation);
    auto found = m_GPU.find(key);
    if (found != m_GPU.end())
    {
        found->second.LastUse = ++m_AssetAccess;
        return found->second.Resource;
    }
    const size_t bytes = mesh->Geometry.Vertices.size() * MeshGeometry::VertexStride +
                         mesh->Geometry.Indices.size() * sizeof(uint32_t);
    if (bytes > MaxMeshGPUBytes)
        throw std::runtime_error("Mesh geometry exceeds the 128 MiB GPU cache budget");
    while (m_GPUBytes + bytes > MaxMeshGPUBytes)
    {
        const auto victim = LeastRecentlyUsed(m_GPU, [](const auto &entry) {
            return entry.Resource.use_count() == 1;
        });
        if (victim == m_GPU.end())
            throw std::runtime_error("In-use mesh geometry exceeds the 128 MiB GPU cache budget");
        m_GPUBytes -= victim->second.Bytes;
        m_GPU.erase(victim);
    }
    auto resource = CreateRef<MeshGeometry>(mesh->Geometry);
    m_GPU.emplace(key, GPUEntry{resource, bytes, ++m_AssetAccess});
    m_GPUBytes += bytes;
    return resource;
}
void ProjectAssets::ReloadMesh(const std::string &key, MeshEntry &entry)
{
    entry.NeedsReload = false;
    entry.RetryAfterPressure = false;
    try
    {
        auto candidate = ReadMeshAsset(m_Root, std::filesystem::u8path(key));
        ValidateMeshAssignment(m_Root, candidate, {});
        const auto definition = WriteMeshText(candidate.Definition);
        const size_t bytes = sizeof(MeshEntry) + key.size() + sizeof(MeshAsset) +
                             candidate.Geometry.Vertices.capacity() * sizeof(MeshVertex) +
                             candidate.Geometry.Indices.capacity() * sizeof(uint32_t) +
                             candidate.Geometry.Primitives.capacity() * sizeof(MeshPrimitive) +
                             candidate.Geometry.SkeletalBytes.capacity() * 2 + definition.size() * 2;
        if (entry.Accepted && entry.Accepted->Generation == candidate.Generation &&
            WriteMeshText(entry.Accepted->Definition) == definition)
        {
            entry.Error.clear();
            return;
        }
        if (bytes > MaxMeshCPUBytes)
            throw std::runtime_error("Mesh metadata exceeds the 128 MiB CPU cache budget");
        while (m_MeshBytes - entry.Bytes + bytes > MaxMeshCPUBytes)
            if (!EvictUnused(m_Meshes, m_MeshBytes, &entry))
            {
                entry.RetryAfterPressure = true;
                throw std::runtime_error("In-use mesh metadata exceeds the 128 MiB CPU cache budget");
            }
        if (!MakeAssetRoom(bytes, &entry, nullptr, nullptr))
        {
            entry.RetryAfterPressure = true;
            throw std::runtime_error("In-use asset metadata exceeds the 256 MiB CPU cache budget");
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
    entry.NeedsReload = false;
    entry.DependenciesReady = true;
    entry.RetryAfterPressure = false;
    try
    {
        auto candidate =
            ReadMaterial(Project::ResolveOwnedAsset(m_Root, std::filesystem::u8path(key)));
        AuditMaterial(m_Root, candidate);
        if (entry.Accepted && *entry.Accepted == candidate)
        {
            entry.Error.clear();
            return;
        }
        const size_t bytes = sizeof(MaterialEntry) + key.size() + sizeof(MaterialDefinition) +
                             WriteMaterialText(candidate).size() * 2;
        if (bytes > MaxMaterialCPUBytes)
            throw std::runtime_error("Material metadata exceeds the 4 MiB CPU cache budget");
        while (m_MaterialBytes - entry.Bytes + bytes > MaxMaterialCPUBytes)
            if (!EvictUnused(m_Materials, m_MaterialBytes, &entry))
            {
                entry.RetryAfterPressure = true;
                throw std::runtime_error("In-use material metadata exceeds the 4 MiB CPU cache budget");
            }
        if (!MakeAssetRoom(bytes, nullptr, &entry, nullptr))
        {
            entry.RetryAfterPressure = true;
            throw std::runtime_error("In-use asset metadata exceeds the 256 MiB CPU cache budget");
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
        // A valid definition may refer to a texture that was removed during
        // refresh. Keep the definition for repair, but submit only usable draws.
        if (entry.Accepted)
        {
            try { AuditMaterial(m_Root, *entry.Accepted); }
            catch (const std::exception &dependency)
            {
                entry.DependenciesReady = false;
                const std::string reason = dependency.what();
                if (entry.Error != reason)
                    entry.Error += ". Previous material: " + reason.substr(0, 1024);
            }
        }
    }
}
ProjectAssets::MeshResolution ProjectAssets::Mesh(const std::filesystem::path &reference)
{
    AssetPath(reference, ".hmesh");
    const auto key = reference.generic_u8string();
    auto [accepted, error] = ResolveCachedAsset(m_Meshes, key, ++m_AssetAccess,
        [&](MeshEntry &entry) { ReloadMesh(key, entry); });
    return {std::move(accepted), std::move(error)};
}
ProjectAssets::MaterialResolution ProjectAssets::Material(const std::filesystem::path &reference)
{
    AssetPath(reference, ".hmat");
    const auto key = reference.generic_u8string();
    auto [accepted, error] = ResolveCachedAsset(m_Materials, key, ++m_AssetAccess,
        [&](MaterialEntry &entry) { ReloadMaterial(key, entry); });
    return {std::move(accepted), std::move(error)};
}
void ProjectAssets::RefreshMeshes()
{
    // Refresh open views immediately. A cache-only value remains a fallback
    // until the next lookup validates its replacement or the LRU needs room.
    const auto refresh = [](auto& cache, auto reload) {
        for (auto it = cache.begin(); it != cache.end();)
        {
            if (!it->second.Accepted)
                it = cache.erase(it);
            else
            {
                if (it->second.Accepted.use_count() == 1)
                    it->second.NeedsReload = true;
                else
                    reload(it->first, it->second);
                ++it;
            }
        }
    };
    refresh(m_Meshes, [this](const auto& key, auto& entry) { ReloadMesh(key, entry); });
    refresh(m_Materials, [this](const auto& key, auto& entry) { ReloadMaterial(key, entry); });
}
} // namespace Hazel
