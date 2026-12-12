#pragma once

#include <glm/vec2.hpp>
#include <cstdint>
#include <optional>

namespace Hazel
{
// Coordinates are continuous pixel edges measured from the top left. Pixel i
// has center i + 0.5. Extent and Origin describe a half-open content rectangle.
struct ViewSurface
{
    glm::uvec2 Allocation{}, Origin{}, Extent{};

    static ViewSurface Full(glm::uvec2 size) { return {size, {}, size}; }
    bool Fits() const
    {
        return Extent.x && Extent.y && Origin.x <= Allocation.x && Origin.y <= Allocation.y &&
            Extent.x <= Allocation.x - Origin.x && Extent.y <= Allocation.y - Origin.y;
    }
    bool operator==(const ViewSurface& other) const
    {
        return Allocation == other.Allocation && Origin == other.Origin && Extent == other.Extent;
    }
};

struct ViewResolution
{
    ViewSurface Scene, Output;
    static ViewResolution Native(glm::uvec2 extent)
    {
        return {ViewSurface::Full(extent), ViewSurface::Full(extent)};
    }
    // Fit the whole scene into output pixels. Round only the unconstrained
    // dimension. An odd spare pixel belongs to the right or bottom bar.
    static ViewResolution Fit(glm::uvec2 scene, glm::uvec2 output)
    {
        ViewResolution result{ViewSurface::Full(scene), ViewSurface::Full(output)};
        if (!scene.x || !scene.y || !output.x || !output.y) return result;
        auto& extent = result.Output.Extent;
        if (uint64_t(output.x) * scene.y <= uint64_t(output.y) * scene.x)
            extent.y = uint32_t((uint64_t(output.x) * scene.y + scene.x / 2) / scene.x);
        else
            extent.x = uint32_t((uint64_t(output.y) * scene.x + scene.y / 2) / scene.y);
        if (!extent.x) extent.x = 1;
        if (!extent.y) extent.y = 1;
        result.Output.Origin = (output - extent) / 2u;
        return result;
    }
    bool Valid() const
    {
        if (!Scene.Fits() || !Output.Fits()) return false;
        if (uint64_t(Scene.Extent.x) * Output.Extent.y == uint64_t(Output.Extent.x) * Scene.Extent.y)
            return true;
        return Output == Fit(Scene.Extent, Output.Allocation).Output;
    }
    bool operator==(const ViewResolution& other) const { return Scene == other.Scene && Output == other.Output; }

    // Points outside active output (including letterbox bars) have no scene owner.
    std::optional<glm::dvec2> OutputToScene(glm::dvec2 point) const
    {
        if (!Valid()) return {};
        const auto local = point - glm::dvec2(Output.Origin);
        if (!(local.x >= 0 && local.y >= 0 && local.x < Output.Extent.x && local.y < Output.Extent.y))
            return {};
        return glm::dvec2(Scene.Origin) + local * glm::dvec2(Scene.Extent) / glm::dvec2(Output.Extent);
    }
};
}
