#pragma once
#include "Hazel/Assets/Geometry.h"

namespace Hazel
{
inline bool BoundsVisible(const MeshBounds &bounds, const glm::mat4 &clip, glm::vec2 guard)
{
    glm::vec4 corners[8];
    for (int i = 0; i < 8; ++i)
        corners[i] = clip * glm::vec4((i & 1) ? bounds.Max.x : bounds.Min.x,
                                      (i & 2) ? bounds.Max.y : bounds.Min.y,
                                      (i & 4) ? bounds.Max.z : bounds.Min.z, 1);
    for (int axis = 0; axis < 3; ++axis)
        for (int side : {-1, 1})
        {
            bool outside = true;
            for (auto &p : corners)
                outside &= side * p[axis] > p.w*(axis<2?1+guard[axis]:1);
            if (outside)
                return false;
        }
    return true;
}
}
