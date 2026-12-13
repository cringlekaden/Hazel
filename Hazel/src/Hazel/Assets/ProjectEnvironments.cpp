#include "hzpch.h"
#include "Hazel/Renderer/Resources/EnvironmentResources.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "ProjectAssets.h"
namespace Hazel
{
namespace
{
constexpr size_t MaxProbeGPUBytes = 128 * 1024 * 1024;
size_t Bytes(const PreparedEnvironment &e)
{
    return e.Background.Bytes() + e.Irradiance.Bytes() + e.Specular.Bytes() + e.BRDF.Bytes();
}
} // namespace
void ProjectAssets::ReloadEnvironment(const std::string &key, EnvironmentEntry &entry)
{
    try
    {
        auto candidate = ReadPreparedEnvironment(m_Root, std::filesystem::u8path(key));
        if (entry.Accepted && entry.Accepted->Identity == candidate.Identity &&
            entry.Accepted->Generation == candidate.Generation)
        {
            if (entry.Accepted->Artifacts != candidate.Artifacts)
                throw std::runtime_error("Immutable lighting generation changed; restore accepted "
                                         "artifacts or Prepare a fresh generation");
            entry.Error.clear();
            return;
        }
        const auto bytes = Bytes(candidate);
        auto budget = m_AssetBudget;
        if (bytes > 64 * 1024 * 1024 || budget->EnvironmentVersions.load() >= 128 ||
            !MakeAssetRoom(bytes, nullptr, nullptr, &entry))
            throw std::runtime_error("Environment CPU cache exceeds shared 1 GiB / 128 versions; "
                                     "release inactive views and Refresh");
        auto value = CreateScope<PreparedEnvironment>(std::move(candidate));
        budget->Bytes.fetch_add(bytes);
        budget->EnvironmentVersions.fetch_add(1);
        entry.Accepted = Ref<const PreparedEnvironment>(value.release(), [budget, bytes](auto *p) {
            delete p;
            budget->Bytes.fetch_sub(bytes);
            budget->EnvironmentVersions.fetch_sub(1);
        });
        entry.Error.clear();
    }
    catch (const std::exception &e)
    {
        entry.Error = std::string(e.what()).substr(0, 1024);
    }
}
ProjectAssets::EnvironmentResolution ProjectAssets::Environment(const std::filesystem::path &r)
{
    AssetPath(r, ".henv");
    auto key = r.generic_u8string();
    auto it = m_Environments.find(key);
    if (it == m_Environments.end())
    {
        if (m_Environments.size() >= 8)
        {
            auto victim = std::find_if(m_Environments.begin(), m_Environments.end(), [](const auto &entry) {
                return !entry.second.Accepted || (entry.second.Error.empty() && entry.second.Accepted.use_count() == 1);
            });
            if (victim == m_Environments.end())
                return {{}, "Environment entry limit (8 pinned versions); release inactive views and Refresh"};
            m_Environments.erase(victim);
        }
        it = m_Environments.emplace(key, EnvironmentEntry{}).first;
        ReloadEnvironment(key, it->second);
    }
    it->second.LastUse = ++m_AssetAccess;
    return {it->second.Accepted, it->second.Error};
}
Ref<EnvironmentResources> ProjectAssets::RealizeEnvironment(const Ref<const PreparedEnvironment> &e)
{
    if (!e)
        throw std::runtime_error("No accepted environment to realize");
    auto key = e->Identity + AssetKey(e->Generation);
    auto it = m_EnvironmentGPU.find(key);
    if (it != m_EnvironmentGPU.end())
        return it->second;
    while (m_EnvironmentGPU.size() >= 4)
    {
        auto victim = std::find_if(m_EnvironmentGPU.begin(), m_EnvironmentGPU.end(),
                                   [](auto &p) { return p.second.use_count() == 1; });
        if (victim == m_EnvironmentGPU.end())
            throw std::runtime_error("Environment GPU cache exceeds four pinned generations");
        m_EnvironmentGPU.erase(victim);
    }
    auto resource = CreateRef<EnvironmentResources>(*e);
    m_EnvironmentGPU.emplace(key, resource);
    return resource;
}
Ref<ReflectionProbeResources> ProjectAssets::RealizeReflectionProbe(const Ref<const PreparedEnvironment> &environment)
{
    if (!environment)
        throw std::runtime_error("Reflection probe has no accepted environment");
    const auto key = environment->Identity + AssetKey(environment->Generation);
    if (const auto it = m_ReflectionProbeGPU.find(key); it != m_ReflectionProbeGPU.end())
        return it->second.Resource;
    // Admission includes the frame-owned generations awaiting retirement.
    // Account conservatively for RGBA32F backing on either backend.
    constexpr size_t maxGenerations = 8;
    const auto metal = RendererAPI::GetAPI() == RendererAPI::API::Metal;
    const size_t bytes = metal ? (environment->Specular.Bytes() + environment->Irradiance.Bytes()) / 3 * 4 : 0;
    if (bytes > MaxProbeGPUBytes)
        throw std::runtime_error("Reflection probe exceeds GPU texture budget");
    while (m_ReflectionProbeGPU.size() >= maxGenerations)
        if (!EvictReflectionProbe())
            throw std::runtime_error("Reflection probe GPU cache exceeds eight pinned generations");
    while (m_ReflectionProbeGPUBytes + bytes > MaxProbeGPUBytes)
        if (!EvictLightingCubes() && !EvictReflectionProbe())
            throw std::runtime_error("Pinned reflection probe resources exceed 128 MiB");
    auto resource = CreateRef<ReflectionProbeResources>(*environment);
    m_ReflectionProbeGPU.emplace(key, ProbeGPUEntry{resource, bytes});
    m_ReflectionProbeGPUBytes += bytes;
    return resource;
}
Ref<LightingCubeArray> ProjectAssets::RealizeLightingCubes(
    LightingImageKind kind, const std::array<Ref<const PreparedEnvironment>, 3> &environments)
{
    const auto identity = [](const Ref<const PreparedEnvironment> &value) {
        return value ? value->Identity + AssetKey(value->Generation) : std::string{};
    };
    auto key = std::to_string(unsigned(kind));
    for (const auto &environment : environments)
        key += '\0' + identity(environment);
    if (const auto entry = m_LightingCubeGPU.find(key); entry != m_LightingCubeGPU.end())
        return entry->second;
    LightingCubeArray::Images images{};
    for (unsigned i = 0; i < environments.size(); ++i)
        if (const auto &environment = environments[i])
            images[i] = kind == LightingImageKind::Irradiance ? &environment->Irradiance : &environment->Specular;
    const auto layout = LightingCubeArray::Describe(images, kind);
    constexpr size_t maxArrays = 8;
    const size_t bytes = layout.Bytes();
    if (bytes > MaxProbeGPUBytes)
        throw std::runtime_error("Lighting cube array exceeds its GPU texture budget");
    while (m_LightingCubeGPU.size() >= maxArrays)
        if (!EvictLightingCubes())
            throw std::runtime_error("Lighting cube cache exceeds eight pinned arrays");
    while (m_ReflectionProbeGPUBytes + bytes > MaxProbeGPUBytes)
        if (!EvictLightingCubes() && !EvictReflectionProbe())
            throw std::runtime_error("Pinned reflection probe resources exceed 128 MiB");
    auto resource = CreateRef<LightingCubeArray>(images, layout);
    m_LightingCubeGPU.emplace(key, resource);
    m_ReflectionProbeGPUBytes += bytes;
    return resource;
}
bool ProjectAssets::EvictReflectionProbe()
{
    const auto victim = std::find_if(m_ReflectionProbeGPU.begin(), m_ReflectionProbeGPU.end(),
        [](const auto &entry) { return entry.second.Resource.use_count() == 1; });
    if (victim == m_ReflectionProbeGPU.end())
        return false;
    m_ReflectionProbeGPUBytes -= victim->second.Bytes;
    m_ReflectionProbeGPU.erase(victim);
    return true;
}
bool ProjectAssets::EvictLightingCubes()
{
    const auto victim = std::find_if(m_LightingCubeGPU.begin(), m_LightingCubeGPU.end(),
        [](const auto &entry) { return entry.second.use_count() == 1; });
    if (victim == m_LightingCubeGPU.end())
        return false;
    m_ReflectionProbeGPUBytes -= victim->second->Texels.Bytes();
    m_LightingCubeGPU.erase(victim);
    return true;
}
void ProjectAssets::RefreshEnvironments()
{
    // Retain accepted versions through failed/stale refresh, including unpinned
    // entries. Explicit refresh is the only filesystem freshness boundary.
    for (auto &e : m_Environments)
        ReloadEnvironment(e.first, e.second);
}
} // namespace Hazel
