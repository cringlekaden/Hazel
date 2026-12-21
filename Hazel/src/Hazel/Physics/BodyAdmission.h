#pragma once
#include "Physics3D.h"

namespace Hazel {
    // Cooks exactly the registration shape, without registering a body.
    std::string AssessBody(const StaticCollider3DComponent& collider, const glm::mat4& world);
}
