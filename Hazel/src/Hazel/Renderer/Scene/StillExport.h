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
struct Staging {
    std::filesystem::path Temporary, Destination;
    ~Staging();
    void Publish();
};
void Encode(Staging&,StillFormat,const StillSettings&,RevisionIdentity,const glm::vec3*,const std::atomic<bool>&,
            std::optional<float> displayStops=std::nullopt);
}
