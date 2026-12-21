#pragma once

#include <array>
#include <cstdint>
#include <glm/vec3.hpp>
#include <optional>
#include <string>

namespace Hazel
{
enum class ReachSpace { Model, World };

struct TwoBoneReach
{
    std::array<std::string, 3> Joints;
    ReachSpace Space = ReachSpace::World;
    uint64_t TargetEntity = 0;
    glm::vec3 Target{0, 1.3f, -.5f};
    glm::vec3 Pole{0, 1.f, 0};
    float Weight = 1.f;
    // Interior elbow angle in degrees. 180 is straight.
    float MinAngle = 0.f, MaxAngle = 180.f;
};

struct ReachInputs
{
    std::optional<glm::vec3> Target;
    glm::vec3 Pole{0};
    float WorldUnitsPerModelUnit = 1;
    std::string Error;
};

struct ReachDiagnostics
{
    std::array<glm::vec3, 3> Original{}, Solved{};
    glm::vec3 Target{0}, Pole{0};
    float Residual = 0;
    bool HasLimb = false, HasTarget = false;
    bool Applied = false; // True only after committing a validated pose.
    std::string Status;
};
}
