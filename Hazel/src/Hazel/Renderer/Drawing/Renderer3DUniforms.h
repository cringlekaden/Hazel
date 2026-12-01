#pragma once
#include <glm/glm.hpp>
#include "Hazel/Assets/Material.h"
#include "Hazel/Renderer/Scene/Lighting.h"
#include "Hazel/Renderer/Scene/ReflectionProbe.h"
#include <array>
#include <string_view>

// Shared CPU ABI for the existing GLSL std140 blocks; no backend-specific shading data.
namespace Hazel::Renderer3DUniforms
{
namespace ForwardMetalBindings
{
    // Metal texture and sampler indices are separate namespaces. Texel loads and
    // the fixed-filter cosine endpoints do not consume dynamic sampler indices.
    inline constexpr unsigned SpecularWeight = 8;
    inline constexpr unsigned SpecularColor = 9;
    inline constexpr unsigned ClearcoatWeight = 10;
    inline constexpr unsigned ClearcoatRoughness = 11;
    inline constexpr unsigned ClearcoatNormal = 12;
    inline constexpr unsigned Anisotropy = 15;
    inline constexpr unsigned ProbeCosine0 = 22;
    inline constexpr unsigned ScreenAO = 17;
    inline constexpr unsigned LightTiles = 18;
    inline constexpr unsigned DirectionalShadow = 19;
    inline constexpr unsigned SpotShadow = 20;
    inline constexpr unsigned PointShadow = 21;
    inline constexpr unsigned DiffuseTransmissionWeight = 23;
    inline constexpr unsigned DiffuseTransmissionColor = 24;
    inline constexpr unsigned SheenColor = 25;
    inline constexpr unsigned SheenRoughness = 26;
    inline constexpr unsigned IridescenceWeight = 27;
    inline constexpr unsigned IridescenceThickness = 28;
    inline constexpr unsigned TextureCount = IridescenceThickness + 1;
    inline constexpr unsigned DynamicSamplerCount = 16;
    inline constexpr unsigned DrawTextures = TextureCount;
    inline constexpr unsigned MaterialDescriptorSet = 1;
    inline constexpr unsigned MaterialDescriptorBuffer = 8;
    inline constexpr std::array<unsigned, ForwardMaterialTextureCount> MaterialTextureUnits{
        0, 1, 2, 3, 4, SpecularWeight, SpecularColor, ClearcoatWeight, ClearcoatRoughness,
        ClearcoatNormal, Anisotropy, DiffuseTransmissionWeight, DiffuseTransmissionColor, SheenColor, SheenRoughness,
        IridescenceWeight, IridescenceThickness};

    constexpr bool UsesFixedSampler(std::string_view name)
    {
        return name == "u_ProbeCosine0" || name == "u_ProbeCosine1" || name == "u_BRDF";
    }
    constexpr bool IsTexelLoad(std::string_view name, unsigned binding)
    {
        return (name == "u_ScreenAO" && binding == ScreenAO) ||
               (name == "u_LightTiles" && binding == LightTiles) ||
               (name == "u_ShadowAtlas" && binding == DirectionalShadow) ||
               (name == "u_SpotShadowAtlas" && binding == SpotShadow) ||
               (name == "u_PointShadowAtlas" && binding == PointShadow) ||
               (name == "u_OpticalBackground" && binding == 1) ||
               (name == "u_OpticalDepth" && binding == 2) ||
               (name == "u_OpticalSurface" && binding == 3) ||
               (name == "u_OpticalNormalRoughness" && binding == 4) ||
               (name == "u_OpticalDiffuseThroughput" && binding == 6) ||
               (name == "u_OpticalFrontDepth" && binding == 7) ||
               (name == "u_OpticalFrontIdentity" && binding == 9);
    }
}

struct alignas(16) ViewData
{
    glm::mat4 VP;
    glm::vec4 Eye, ToCamera, LightDirection, Incident;
};
struct alignas(16) LocalLightData
{
    glm::vec4 Meta{0}; // count; remaining fields reserved for transient inspection.
    std::array<glm::vec4, MaxLocalLights * 3> Lights{};
};
static_assert(sizeof(LocalLightData) == 15376, "Local light std140 ABI");
struct alignas(16) ObjectData
{
    glm::mat4 Model, Normal;
    glm::ivec4 Identity;
};
struct alignas(16) MotionData {glm::mat4 PreviousMVP;glm::vec4 Valid;};
static_assert(sizeof(MotionData)==80,"Motion std140 ABI");
struct alignas(16) MaterialData
{
    glm::vec4 Base, Emissive, Surface, Options, Dielectric;
    // Two rows per binding. The coverage passes consume only the base-color rows.
    std::array<glm::vec4, ForwardMaterialTextureCount * 2> Coordinates{};
    glm::vec4 Specular{1}; // RGB dielectric color multiplier and scalar weight.
    glm::vec4 Anisotropy{}; // Strength and rotation cosine/sine.
    glm::vec4 Clearcoat{}; // Weight, perceptual roughness, normal scale, derivative chart flag.
    glm::vec4 DiffuseTransmission{1, 1, 1, 0}; // Linear transmission color and weight.
    glm::vec4 Sheen{0}; // Linear fiber color and perceptual roughness.
    glm::vec4 Iridescence{0, 1.3, 100, 400}; // Weight, film IOR, endpoints in nm.
};
static_assert(sizeof(ViewData) == 128 && sizeof(ObjectData) == 144 && sizeof(MaterialData) == 720,
              "std140 direct forward layout");
struct alignas(16) OpticalMaterialData
{
    glm::vec4 Transmission, CoordinatesX, CoordinatesY;
    glm::vec4 Base, BaseCoordinatesX, BaseCoordinatesY;
    glm::vec4 Attenuation, ThicknessCoordinatesX, ThicknessCoordinatesY;
    glm::vec4 Dispersion;
};
static_assert(sizeof(OpticalMaterialData) == 160, "Transmission std140 ABI");
struct alignas(16) VolumeViewData
{
    glm::vec4 Background, RotationGain;
};
static_assert(sizeof(VolumeViewData) == 32, "Volume view std140 ABI");
struct alignas(16) EnvironmentData
{
    glm::mat4 InverseVP;
    glm::vec4 RotationGain, Options;
    std::array<glm::vec4, MaxReflectionProbes * 4> Probes{};
};
static_assert(sizeof(EnvironmentData) == 224, "std140 environment layout");
}
