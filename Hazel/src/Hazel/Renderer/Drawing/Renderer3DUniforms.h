#pragma once
#include <glm/glm.hpp>
#include "Hazel/Assets/Material.h"
#include "Hazel/Renderer/Scene/Lighting.h"
#include "Hazel/Renderer/Scene/ReflectionProbe.h"
#include <array>
#include <cstddef>
#include <string_view>

// Shared CPU ABI for the direct Slang and remaining GLSL blocks.
namespace Hazel { struct RenderMesh; struct RenderRevision; }
namespace Hazel::Renderer3DUniforms
{
namespace ForwardMetalBindings
{
    inline constexpr unsigned ProbeCosine0 = 22;
    inline constexpr unsigned ScreenAO = 17;
    inline constexpr unsigned LightTiles = 18;
    inline constexpr unsigned DirectionalShadow = 19;
    inline constexpr unsigned SpotShadow = 20;
    inline constexpr unsigned PointShadow = 21;
    inline constexpr unsigned TextureCount = ProbeCosine0 + 1;
    inline constexpr unsigned DynamicSamplerCount = 16;
    inline constexpr std::array<unsigned, 7> EnvironmentUnits{5,6,7,13,14,ProbeCosine0,16};
    inline constexpr std::array<unsigned, 7> EnvironmentSamplers{5,6,7,13,14,11,12};

    inline constexpr unsigned DrawTextures = MaterialTextureCount + EnvironmentUnits.size();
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
    // The culling kernel consumes only the unchanged point/spot prefix.
    glm::vec4 RectMeta{0};
    std::array<glm::vec4, MaxRectLights * 4> RectLights{};
};
static_assert(offsetof(LocalLightData, RectMeta) == 15376 &&
              offsetof(LocalLightData, RectLights) == 15392 &&
              sizeof(LocalLightData) == 15648, "Local light std140 ABI");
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
// All direct vertex stages share the ObjectData prefix. Canonical
// triangle = (epoch, topology, primitive ordinal, local index / 3).
struct alignas(16) InstanceRow
{
    ObjectData Transform;
    uint64_t Epoch, Entity, Instance, Generation;
    uint64_t Geometry, GeometryGeneration, Topology, Format;
    uint64_t Vertices, Indices, VertexOffset, IndexOffset, VertexCount, IndexCount;
};
struct alignas(16) DrawRow
{
    glm::ivec4 Indices; // material row, image, sampler, primitive
    uint64_t Slot, Material, Generation, InstanceVersion, MaterialVersion, Previous;
    uint32_t First, Count, Attributes, Stride;
};
static_assert(sizeof(InstanceRow) == 256 && sizeof(DrawRow) == 80);

// Scene ABI 2. Logical image slots are scoped to the revision, sampler keys
// encode independent state. Only the admitted subset becomes native descriptors.
inline constexpr unsigned CoveragePageSize = 32;
struct alignas(16) SceneMaterial
{
    MaterialData Forward;
    std::array<glm::vec4, 4> OpticalUV;
    glm::vec4 Transmission, Attenuation, Emission;
    glm::ivec4 Revision;
    std::array<glm::ivec4, MaterialTextureCount> Roles;
};
MaterialData MaterialFactors(const MaterialDefinition&, uint32_t attributes, bool blend);
SceneMaterial PackMaterial(const MaterialData&, const RenderMesh&, size_t primitive, const RenderRevision*);
static_assert(sizeof(SceneMaterial) == 1152 && offsetof(SceneMaterial, Forward) == 0 &&
              offsetof(SceneMaterial, OpticalUV) == 720 && offsetof(SceneMaterial, Roles) == 848);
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
    glm::vec4 SolarDisk{}, SolarBeam{}, AirSource{};
};
static_assert(sizeof(EnvironmentData) == 272 && offsetof(EnvironmentData, SolarDisk) == 224, "std140 environment layout");
}
