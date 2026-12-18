#pragma once
#include <cmath>
#include <glm/glm.hpp>
#include <stdexcept>
#include <string>
namespace Hazel
{
// Linear Rec.709 incident RGB, renderer-relative intensity; no photometric units.
struct LightParameters
{
    glm::vec3 Color{1};
    float Intensity = 1;
    bool Enabled = true;
    void Validate() const
    {
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(Color[i]) || Color[i] < 0 || Color[i] > 1)
                throw std::runtime_error("Light color requires linear RGB in [0,1]");
        if (!std::isfinite(Intensity) || Intensity < 0 || Intensity > 1000)
            throw std::runtime_error("Light intensity requires [0,1000]");
    }
};
struct DirectionalLight : LightParameters {};
// Shared lighting block layout is 16 + 320 * 48 bytes.
inline constexpr unsigned MaxLocalLights = 320;
struct LocalLight : LightParameters
{
    float Range = 10;
    void Validate() const
    {
        LightParameters::Validate();
        if (!std::isfinite(Range) || Range < .01f || Range > 10000)
            throw std::runtime_error("Local light range requires [.01,10000] world units");
    }
};
struct PointLight : LocalLight
{
    bool CastShadows = false;
    unsigned ShadowResolution = 256;
    void Validate() const
    {
        LocalLight::Validate();
        if (ShadowResolution != 256 && ShadowResolution != 512)
            throw std::runtime_error("Point shadow resolution requires 256 or 512");
    }
};
struct SpotLight : LocalLight
{
    // Half angles in radians. A strictly positive penumbra avoids undefined smoothstep.
    float InnerCone = .34906585f, OuterCone = .52359878f;
    bool CastShadows = false;
    unsigned ShadowResolution = 512;
    static void ValidateShadowResolution(unsigned resolution)
    {
        if (resolution != 256 && resolution != 512 && resolution != 1024)
            throw std::runtime_error("Spot shadow resolution requires 256, 512 or 1024");
    }
    void Validate() const
    {
        LocalLight::Validate();
        ValidateShadowResolution(ShadowResolution);
        if (!std::isfinite(InnerCone) || !std::isfinite(OuterCone) ||
            InnerCone < 0 || OuterCone > 1.553343f || OuterCone - InnerCone < .001f)
            throw std::runtime_error("Spot half angles require 0 <= inner < outer <= 89 degrees and .001 rad penumbra");
    }
};
inline glm::vec3 LightPosition(const glm::mat4 &world)
{
    glm::vec3 position(world[3]);
    for (int i=0;i<3;++i)
        if (!std::isfinite(position[i])) throw std::runtime_error("Nonfinite local light position");
    return position;
}
inline glm::vec3 DirectionalTravel(const glm::mat4 &world)
{
    auto travel = glm::vec3(world * glm::vec4(0, 0, -1, 0));
    auto length = glm::length(travel);
    if (!std::isfinite(length) || length <= 0)
        throw std::runtime_error("Directional light transform has no finite direction");
    return travel / length;
}
inline constexpr unsigned MaxRectLights = 4;
inline void ValidateRectCapacity(unsigned enabled, unsigned rectShadows, unsigned spotShadows)
{
    if (enabled > MaxRectLights)
        throw std::runtime_error("Requested " + std::to_string(enabled) + " rectangle lights. Disable some to keep at most " +
            std::to_string(MaxRectLights) + " enabled.");
    if (rectShadows && rectShadows + spotShadows > 4)
        throw std::runtime_error("Rectangle and spot lights share four shadow maps. Turn off Cast shadows on excess lights.");
}
struct RectLight : LightParameters
{
    float Width = 2, Height = 1;
    bool NormalizePower = false, CastShadows = true;
    void Validate() const
    {
        if (!(std::isfinite(Width) && std::isfinite(Height) && Width > 0 && Height > 0))
            throw std::runtime_error("Rectangle light width and height must be positive and finite");
        if (!std::isfinite(Intensity) || Intensity < 0)
            throw std::runtime_error("Rectangle light intensity must be nonnegative and finite");
        LightParameters parameters = *this;
        // The intensity ceiling applies to radiance. A large panel may have higher total power.
        if (NormalizePower) parameters.Intensity = 0;
        parameters.Validate();
    }
    static double PowerScale(float area) { return 3.141592653589793 * area; }
    void SetPowerMode(bool power, float area)
    {
        if (power == NormalizePower) return;
        if (!(area > 1.e-12f && std::isfinite(area)))
            throw std::runtime_error("Adjust the rectangle dimensions before changing intensity mode");
        RectLight next = *this;
        next.Intensity = float(power ? Intensity * PowerScale(area) : Intensity / PowerScale(area));
        // Round the maximum power toward the representable side of the radiance limit.
        if (power && std::isfinite(next.Intensity) && next.Intensity / PowerScale(area) > 1000.)
            next.Intensity = std::nextafter(next.Intensity, 0.f);
        next.NormalizePower = power;
        next.Validate();
        *this = next;
    }
};
struct RectEmitter
{
    glm::vec3 Position, X, Y, Normal, Radiance;
    float Area;
};
inline RectEmitter ResolveRectLight(const RectLight &light, const glm::mat4 &world)
{
    light.Validate();
    const auto center = LightPosition(world);
    const auto x = glm::vec3(world[0]) * light.Width, y = glm::vec3(world[1]) * light.Height;
    const auto width = glm::length(x), height = glm::length(y), depth = glm::length(glm::vec3(world[2]));
    const float area = width * height;
    if (!(area > 1.e-12f && std::isfinite(area) && depth > 0 && std::isfinite(depth)) ||
        center + .5f * x == center || center + .5f * y == center)
        throw std::runtime_error("Rectangle light collapsed. Check size, position and parent scale.");
    // Local XY spans the panel. A mirror may reverse winding, but local -Z still emits.
    const auto u = x / width, v = y / height, front = -glm::vec3(world[2]) / depth;
    if (std::abs(glm::dot(u, v)) > 1.e-5f || std::abs(glm::dot(u, front)) > 1.e-5f ||
        std::abs(glm::dot(v, front)) > 1.e-5f)
        throw std::runtime_error("Rectangle light is sheared. Use uniform parent scale or unparent the light.");
    auto normal = glm::normalize(glm::cross(u, v));
    if (glm::dot(front, normal) < 0) normal = -normal;
    const float radiance = light.NormalizePower ? float(light.Intensity / RectLight::PowerScale(area)) : light.Intensity;
    if (!(radiance <= 1000))
        throw std::runtime_error("Rectangle light radiance exceeds 1000. Lower power or enlarge the panel.");
    return {center, x, y, normal, light.Color * radiance, area};
}
inline constexpr float DirectBRDFRoughnessFloor =
    .045f; // Direct_v1: single scattering GGX / correlated Smith.
} // namespace Hazel
