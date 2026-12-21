#pragma once

#include "Hazel/Renderer/Resources/Framebuffer.h"
#include "Hazel/Renderer/Scene/SceneSubmission.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>

namespace Hazel
{
struct InsetPoint
{
    uint32_t Column, Row;
    glm::dvec2 NDC;
    glm::uvec2 Allocation;
};

struct InsetGeometry
{
    glm::vec2 StripMin{}, BoxMin{}, BoxSize{}, ImageMin{}, ImageSize{};
    glm::uvec2 Pixels{};

    glm::vec2 Scale{};
    bool operator==(const InsetGeometry& b) const
    {
        return StripMin == b.StripMin && BoxMin == b.BoxMin && BoxSize == b.BoxSize &&
               ImageMin == b.ImageMin && ImageSize == b.ImageSize && Pixels == b.Pixels && Scale == b.Scale;
    }
    bool Valid() const { return Pixels.x && Pixels.y; }

    // The caller subtracts occupied overlays from the host's content rectangle.
    // Fit the camera gate in points first. Rounding affects only the allocation.
    static InsetGeometry Fit(glm::vec2 clearMin, glm::vec2 clearSize, float aspect,
                             glm::vec2 pixelScale, float uiScale = 1.f)
    {
        if (!(aspect > 0 && std::isfinite(aspect) && uiScale > 0 && std::isfinite(uiScale) &&
              pixelScale.x > 0 && pixelScale.y > 0 && std::isfinite(clearMin.x) &&
              std::isfinite(clearMin.y) && std::isfinite(clearSize.x) && std::isfinite(clearSize.y)))
            return {};
        const float margin = 12.f * uiScale, strip = 36.f * uiScale;
        InsetGeometry g;
        g.BoxSize = clearSize * .5f;
        g.BoxSize.y = std::min(g.BoxSize.y, clearSize.y - strip - 2.f * margin);
        if (g.BoxSize.x < 128.f * uiScale || g.BoxSize.y < 32.f * uiScale) return {};
        g.BoxMin = clearMin + clearSize - glm::vec2(margin) - g.BoxSize;
        g.StripMin = g.BoxMin - glm::vec2(0,strip);
        g.ImageSize = {std::min(g.BoxSize.x, g.BoxSize.y * aspect),
                       std::min(g.BoxSize.y, g.BoxSize.x / aspect)};
        g.ImageMin = g.BoxMin + .5f * (g.BoxSize - g.ImageSize);
        // Scale the complete gate uniformly, preserving the camera projection
        // and display rectangle. A detached Retina host can be much larger.
        const auto display = g.ImageSize * pixelScale;
        constexpr float LongEdge = 320.f;
        const auto pixels = glm::round(display * std::min(1.f,LongEdge / std::max(display.x,display.y)));
        if (!(pixels.x >= 1 && pixels.y >= 1 && pixels.x <= 16384 && pixels.y <= 16384)) return {};
        g.Scale = pixelScale;
        g.Pixels = glm::uvec2(pixels);
        return g;
    }

    // Leave the center of the editor clear for manipulation. Keep the
    // title and bars inside the same lower-right footprint across DPI changes.
    static InsetGeometry Selected(glm::vec2 origin, glm::vec2 extent, float aspect, glm::vec2 pixelScale)
    {
        if (!(std::isfinite(extent.x) && std::isfinite(extent.y))) return {};
        // Fit allocates half the available area along each axis.
        const auto region = glm::min(extent * .8f, glm::vec2(640,400));
        return Fit(origin + extent - region,region,aspect,pixelScale);
    }

    // The image displays the active output rectangle. Bars are outside this
    // rectangle and must never be clamped to a neighboring surface sample.
    std::optional<InsetPoint> Map(glm::vec2 mouse, const ViewResolution& layout) const
    {
        const auto end = ImageMin + ImageSize;
        if (!Valid() || !(mouse.x >= ImageMin.x && mouse.y >= ImageMin.y &&
                          mouse.x < end.x && mouse.y < end.y)) return {};
        const auto uv = (glm::dvec2(mouse) - glm::dvec2(ImageMin)) / glm::dvec2(ImageSize);
        auto scene = layout.OutputToScene(glm::dvec2(layout.Output.Origin) + uv * glm::dvec2(layout.Output.Extent));
        if (!scene) return {};
        const auto& surface = layout.Scene;
        const auto ndc = 2.0 * (*scene - glm::dvec2(surface.Origin)) / glm::dvec2(surface.Extent) - 1.0;
        return InsetPoint{uint32_t(scene->x), surface.Allocation.y - 1 - uint32_t(scene->y),
                          {ndc.x, -ndc.y}, surface.Allocation};
    }
};

// Limit additional producers independently of the editor clock. Reuse only
// a valid image on the same host. Accumulate scene time only while the shot
// has pending work, never across a settled hold or a selection transition.
class InsetSchedule
{
public:
    bool Due(double now, float seconds, const char* reason, bool reusable)
    {
        if (m_Last > 0) {
            // Main loop back pressure includes drawable waits. Recover slowly
            // after a stall rather than alternating rates on each sample.
            const double interval = now - m_Last;
            m_Frame += .125 * (std::clamp(interval,0.,.05) - m_Frame);
        }
        m_Last = now;
        if (!reason && reusable) {
            m_Pending = 0;
            m_Rate = 0;
            return false;
        }
        m_Pending += std::max(0.f,seconds);
        const std::string_view change = reason ? reason : "";
        const bool camera = change == "pose" || change == "lens" || change == "gate";
        const bool immediate = !reusable || change == "camera cut" || change == "assets";
        int rate = camera ? 60 : change == "meter" ? 15 : 30;
        if (m_Frame > .027) rate = std::min(rate,15);
        else if (m_Frame > .019) rate = std::min(rate,30);
        const double period = 1. / rate;
        if (immediate || rate != m_Rate) {
            m_Rate = rate;
            m_Next = now + period;
            return true;
        }
        // Preserve phase across normal jitter without queuing catch-up work.
        if (now + .0005 < m_Next) return false;
        m_Next = std::max(m_Next + period, now + .5 * period);
        return true;
    }
    float ConsumeSeconds()
    {
        const auto elapsed = m_Pending;
        m_Pending = 0;
        return elapsed;
    }

private:
    float m_Pending = 0;
    int m_Rate = 0;
    double m_Last = 0, m_Next = 0, m_Frame = 0;
};

inline bool InsetFocusEligible(const SceneCameraView& shot)
{
    if (shot.Physical) {
        try { shot.Physical->Validate(); }
        catch (const std::runtime_error&) { return false; }
    }
    return !shot.Orthographic && !shot.DepthOfField.TrackedSubject && shot.LensEffects.Distortion == 0;
}

// The caller retains the exact ticket from the shot's output pass. Advance
// generation on every ownership, layout or content change, including A-B-A.
inline std::optional<float> InsetFocusDistance(const InsetPoint& point, const SceneCameraView& shot,
                                               const FramebufferReadback& ticket,
                                               uint64_t submittedGeneration, uint64_t activeGeneration)
{
    if (submittedGeneration != activeGeneration || !InsetFocusEligible(shot) ||
        !ticket.Completed || !ticket.Error.empty() ||
        point.Allocation != glm::uvec2(ticket.Width,ticket.Height) ||
        point.Column >= ticket.Width || point.Row >= ticket.Height) return {};
    const size_t index = size_t(point.Row) * ticket.Width + point.Column;
    const size_t count = size_t(ticket.Width) * ticket.Height;
    if (ticket.Entity.size() != count || ticket.Depth.size() != count || ticket.Entity[index] == -1) return {};
    const float z = ticket.Depth[index];
    if (!(z >= 0 && z < 1)) return {};
    const auto eye = glm::inverse(glm::dmat4(shot.Projection)) * glm::dvec4(point.NDC, 2.0*z-1.0, 1.0);
    if (!std::isfinite(eye.w) || eye.w <= 0) return {};
    const float distance = float(-eye.z / eye.w);
    if (!std::isfinite(distance) || !(distance > shot.Physical.value_or(PhysicalCamera{}).FocalLengthMM * .001f))
        return {};
    return distance;
}
}
