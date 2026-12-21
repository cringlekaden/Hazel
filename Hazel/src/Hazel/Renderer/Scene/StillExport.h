#pragma once
#include "StillJob.h"
#include <atomic>

namespace Hazel::StillOutput {
// Scene-linear RGB to the same encoded bytes for previews and PNG.
glm::u8vec3 Display(glm::vec3 linear,float gain);
// Value-only metadata allows a retained still to outlive all source assets.
struct RevisionIdentity {
    uint64_t SceneIdentity, Serial, AcceptedEpoch;
    bool SpatialLocals=false;
    uint64_t DaylightGeneration=0, Sun=0;
    double Hour=0;
    float Haze=0;
    bool Aerial=false;
    glm::vec3 ToSun{}, Incident{};
};
// Snapshot once on the device thread. A later export may run after a project
// switch, a cancelled write, or a long interval of image inspection.
struct Execution {
    std::string Backend, Device, Driver, CameraLightingHash;
    glm::uvec2 Tile{};
    bool Reverse=false;
    float Yaw=0, Gain=0;
    bool Lighting=false, Background=false, HasEnvironment=false;
    glm::vec3 Clear{};
    double Assembly=0;
    uint64_t MaxPacketBytes=0;
    StillProgress Completed;
};
Execution Describe(const RendererAPI&,const StillSettings&,const RenderRevision&,glm::uvec2 tile,bool reverse);
struct Staging {
    std::filesystem::path Temporary, Destination;
    ~Staging();
    void Publish();
};
void Encode(Staging&,StillFormat,const StillSettings&,const RevisionIdentity&,const Execution&,
            const glm::vec3*,const std::atomic<bool>&,
            std::optional<float> displayStops=std::nullopt);
}
