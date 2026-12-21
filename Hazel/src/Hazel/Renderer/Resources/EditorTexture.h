#pragma once
#include <cstdint>
#include <memory>
#include <atomic>
#include <string>
#include <glm/mat4x4.hpp>

namespace Hazel {
// Optional receipt for one UI image. A callback holds no framebuffer or
// editor references. Late delivery cannot replace a newer positive display.
struct EditorPresentation {
    std::atomic<uint64_t> Serial{0};
    void Observe(uint64_t value) {
        auto prior = Serial.load();
        while (prior < value && !Serial.compare_exchange_weak(prior,value)) {}
    }
};

// One option set on one Edit viewport. Neither the request nor a result
// retains a scene, a native allocation or a reference to an editor object.
struct ViewportRayRequest {
    bool Shadows = false, Mirrors = false, Soft = false;
    static constexpr float DefaultDiameter = 0.5357f;
    float DiameterDegrees = DefaultDiameter;
    bool Any() const { return Shadows || Mirrors; }
};
struct ViewportRayFrame : EditorPresentation {
    ViewportRayRequest Request;
    uint64_t SolarView=0, SolarTicket=0;
    struct Result {
        bool Active = false;
        std::string Reason;
        uint32_t Eligible = 0, Queries = 0, Hits = 0;
    } Sun, Mirror;
    uint32_t Offscreen=0, Misses=0, Black=0, Panels=0;
    const char* Conventional="Probes / environment";
    glm::mat4 Camera{1};
    uint64_t Scene = 0, Revision = 0, Completed = 0, Edit = 0;
    uint32_t Width = 0, Height = 0;
    bool Sample = false, Counted = false, Cascades = false;
    // A batch refusal happens before encoding. Only this view's next
    // request inherits the retry deadline. No device state crosses views.
    bool BudgetRefused = false;
    double RetryAt = 0;
    // Device-thread retirement and positive display can arrive in either order.
    bool Visible() const { return Completed && Serial.load() == Completed; }
};

// A renderer-owned immutable texture version. The UI adapter retains Owner through
// GPU completion; Handle is full-width and is never a portable renderer ID.
struct EditorTexture
{
    uintptr_t Handle = 0;
    std::shared_ptr<const void> Owner;
    bool FlipY = false;
    // Optional backend sampler from the same immutable resource generation.
    // Zero selects the UI backend's default (encoded targets and font atlas).
    uintptr_t SamplerHandle = 0;
    std::shared_ptr<EditorPresentation> Presentation{};
};
}
