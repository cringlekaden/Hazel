#pragma once
#include "Hazel/Renderer/Scene/Lighting.h"
#include <algorithm>

namespace Hazel::LightEditing
{
// All cone angles cross the authoring boundary as half angles in radians.
inline void Range(LocalLight& light, float value)
{
    if (std::isfinite(value)) light.Range = std::clamp(value, .01f, 10000.f);
}
inline float MaxInnerCone(const SpotLight& light)
{
    // Imported outer angles can be as small as the serializer's .001 radian gap.
    return std::max(0.f, light.OuterCone - .0011f);
}
inline void Cone(SpotLight& light, bool outer, float angle)
{
    if (!std::isfinite(angle)) return;
    if (outer) {
        light.OuterCone = std::clamp(angle, glm::radians(.1f), glm::radians(89.f));
        light.InnerCone = std::min(light.InnerCone, MaxInnerCone(light));
    } else light.InnerCone = std::clamp(angle, 0.f, MaxInnerCone(light));
}
inline float PanelSize(float value)
{
    return std::clamp(value, .001f, 10000.f);
}

// Minimize screen distance along the projected meridian. This also works
// looking down the cone where intersecting its axial plane is ill-conditioned.
template<class Project>
float DragAngle(float angle, glm::vec2 delta, const Project& project)
{
    if (delta == glm::vec2(0)) return angle;
    const auto target = project(angle) + delta;
    auto error = [&](float a) {
        const auto d = project(a) - target;
        return glm::dot(d, d);
    };
    auto best = angle;
    auto distance = error(angle);
    float step = glm::radians(89.f) / 32;
    auto offer = [&](float a) {
        const auto e = error(a);
        if (e < distance) { best = a; distance = e; }
    };
    for (int i = 0; i <= 32; ++i) offer(i * step);
    for (int i = 0; i < 14; ++i) {
        step *= .5f;
        const float mid = best;
        offer(std::max(0.f, mid - step));
        offer(std::min(glm::radians(89.f), mid + step));
    }
    return best;
}
}
