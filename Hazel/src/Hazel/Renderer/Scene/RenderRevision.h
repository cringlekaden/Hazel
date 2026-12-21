#pragma once
#include "SceneSubmission.h"
#include <unordered_map>

namespace Hazel
{
struct AcceptedImage;

// A logical reference is project + kind + portable path. Handles are local
// to a scene incarnation. Content can change without replacing the handle.
template<class T> struct RenderAsset
{
    RenderHandle<T> Handle;
    uint64_t Content = 0;
    Ref<const T> Value;
};
template<class T> using RenderAssets = std::unordered_map<std::filesystem::path, RenderAsset<T>>;

struct RenderInstance
{
    uint64_t Lifetime = 0, Component = 0, Content = 0;
    RenderMesh Draw;
};

struct RenderRevision
{
    uint64_t SceneIdentity = 0, Serial = 0, AcceptedEpoch = 0;
    Ref<ProjectAssets> Assets;
    ScenePresentation Presentation;
    // Display settings retain the authored independent HDRI, even when the
    // effective instance is a sun-relative generated environment instead.
    SceneEnvironment SolarFrame;
    const SceneEnvironment& EnvironmentInstance() const
    {
        return Presentation.Daylight.Linked ? SolarFrame : Presentation.Environment;
    }
    double SolarTime=0;
    float SolarHaze=0;
    glm::vec3 SolarAxis{}, AirMean{};
    // Primary-view-only data. Camera disk, direct incident field and
    // isotropic source. The probes and filtered IBL never see a disk.
    void SolarView(glm::vec4& disk,glm::vec4& beam,glm::vec4& air) const
    {
        disk=glm::vec4(SolarAxis,Light ? .00464256f : 0.f);
        beam=glm::vec4(Light ? Light->Incident : glm::vec3(0),SolarHaze);
        air=glm::vec4(AirMean,Presentation.Daylight.Aerial && SolarFrame.Lighting ? 1.f : 0.f);
    }
    Ref<const PreparedEnvironment> Environment;
    std::vector<SubmittedReflectionProbe> ReflectionProbes;
    std::optional<SubmittedDirectional> Light;
    uint64_t DirectionalID = 0;
    // Diagnostic projections can continue after excluding a malformed emitter.
    std::vector<std::pair<uint64_t, std::string>> RejectedPanels;
    std::vector<SubmittedLocalLight> LocalLights;
    std::vector<SubmittedRectLight> RectLights;
    double LightCollectionMilliseconds = 0;
    bool CollectCasters = false, CaptureOnly = false, Diagnostic = false;
    std::unordered_map<uint64_t, glm::vec3> FocusSubjects;

    RenderAssets<MeshAsset> Geometry;
    RenderAssets<MaterialDefinition> Materials;
    RenderAssets<AcceptedImage> Images;
    std::vector<Ref<const RenderInstance>> Instances;
    std::unordered_map<uint32_t, size_t> Slots;
    uint32_t LastAssetSlot = 0;
    size_t Retained = 0, MaterialRequests = 0, ImageRequests = 0;

    const RenderInstance *Resolve(RenderHandle<RenderMesh> key) const
    {
        const auto found = Slots.find(key.Slot);
        if (found == Slots.end()) return nullptr;
        const auto &record = Instances[found->second];
        return record->Draw.Instance == key ? record.get() : nullptr;
    }
};
}
