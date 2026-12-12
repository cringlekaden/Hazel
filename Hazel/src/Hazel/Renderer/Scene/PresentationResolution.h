#pragma once

#include "ViewResolution.h"
#include <charconv>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>

namespace Hazel
{
inline std::optional<glm::uvec2> ReadPresentationExtent(const char* variable)
{
    const char* value = std::getenv(variable);
    if (!value || std::string_view(value) == "native") return {};
    const std::string_view text(value);
    const auto end = value + text.size();
    glm::uvec2 size{};
    const auto width = std::from_chars(value, end, size.x);
    if (width.ec == std::errc{} && width.ptr != end && *width.ptr == 'x') {
        const auto height = std::from_chars(width.ptr + 1, end, size.y);
        if (height.ec == std::errc{} && height.ptr == end && size.x && size.y && size.x <= 8192 && size.y <= 8192)
            return size;
    }
    throw std::invalid_argument(std::string(variable) + " requires native or WIDTHxHEIGHT in the range 1..8192 (subject to backend limits)");
}
enum class ReconstructionMode { Basic, MetalFX, MetalFXTemporal };
inline ReconstructionMode RequestedReconstructionMode()
{
    static const auto mode = [] {
        const char* value = std::getenv("HAZEL_RECONSTRUCTION");
        if (!value || std::string_view(value) == "basic") return ReconstructionMode::Basic;
        if (std::string_view(value) == "metalfx") return ReconstructionMode::MetalFX;
        if (std::string_view(value) == "metalfx-temporal") return ReconstructionMode::MetalFXTemporal;
        throw std::invalid_argument("HAZEL_RECONSTRUCTION requires basic, metalfx or metalfx-temporal");
    }();
    return mode;
}
inline std::optional<glm::uvec2> RequestedSceneExtent()
{
    static const auto extent = ReadPresentationExtent("HAZEL_INTERNAL_RESOLUTION");
    return extent;
}
inline glm::uvec2 SceneRenderExtent(glm::uvec2 output, unsigned percent)
{
    if (std::getenv("HAZEL_INTERNAL_RESOLUTION")) return RequestedSceneExtent().value_or(output);
    const auto scale = [percent](uint32_t pixels) {
        const auto rounded = uint32_t((uint64_t(pixels) * percent + 50) / 100);
        return pixels && !rounded ? 1u : rounded;
    };
    return {scale(output.x),scale(output.y)};
}
}
