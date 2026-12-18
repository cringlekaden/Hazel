#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>

namespace Hazel {
class Scene;

// The caller supplies the project and document lifetime. Never keep an Entity
// or a registry handle alive across Play, reload or a project change.
struct ReadinessError : std::runtime_error {
    ReadinessError(uint64_t entity, const std::string& component, const std::string& message)
        : std::runtime_error(message), EntityID(entity), Component(component) {}
    uint64_t EntityID;
    std::string Component;
};
void ValidatePhysicsReadiness(Scene& scene);
}
