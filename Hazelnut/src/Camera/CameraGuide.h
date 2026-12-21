#pragma once
#include "Hazel/Renderer/Scene/SceneSubmission.h"
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace Hazel
{
// Bits 0 and 1 select right and top. Bit 2 selects the matching back corner.
// This is an editor overlay. Never move the shot's clipping planes to fit the observer.
inline std::optional<std::array<glm::vec3, 8>> CameraGuideCorners(const SceneCameraView& shot, bool clipPlanes)
{
    const auto& p = shot.Projection;
    if (!(p[0][0] > 0 && p[1][1] > 0 && shot.FarClip > shot.NearClip) ||
        !(shot.Orthographic || shot.NearClip > 0) ||
        !std::isfinite(shot.NearClip) || !std::isfinite(shot.FarClip))
        return {};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            if (!std::isfinite(shot.View[i][j]) || !std::isfinite(p[i][j]))
                return {};

    // Keep the local frame stable during orbit, dolly and lens edits. If the
    // clip interval misses the camera, still show at least its closest metre.
    const float front = clipPlanes ? shot.NearClip : std::max(shot.NearClip, std::min(-4.f, shot.FarClip - 1.f));
    const float back = clipPlanes ? shot.FarClip : std::min(shot.FarClip, std::max(4.f, shot.NearClip + 1.f));
    const glm::dmat4 view(shot.View);
    if (glm::determinant(view) == 0)
        return {};
    const auto world = glm::inverse(view);
    std::array<glm::vec3, 8> corners;
    for (int i = 0; i < 8; ++i)
    {
        // Both SceneCamera projections are centered. Solve x/w and y/w
        // directly at known axial depths. Inverting projected z at +1 loses
        // metres (or yields w=0) for long perspective clip intervals.
        const double distance = i & 4 ? back : front;
        const double w = shot.Orthographic ? 1 : distance;
        const auto point = world * glm::dvec4((i & 1 ? w : -w) / p[0][0],
                                              (i & 2 ? w : -w) / p[1][1], -distance, 1);
        if (!std::isfinite(point.w) || point.w == 0)
            return {};
        corners[i] = glm::vec3(glm::dvec3(point) / point.w);
        for (int axis = 0; axis < 3; ++axis)
            if (!std::isfinite(corners[i][axis]))
                return {};
    }
    return corners;
}
} // namespace Hazel
