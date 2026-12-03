#pragma once
#include "AssetData.h"
#include "Hazel/Renderer/Resources/Texture.h"
#include <glm/glm.hpp>
#include <array>
#include <limits>
namespace Hazel
{
enum class MaterialModel : uint8_t
{
    MetallicRoughness,
    Unlit
};
enum class MaterialAlpha : uint8_t
{
    Opaque,
    Mask,
    Blend
};
enum class MaterialTexture : uint8_t
{
    BaseColor,
    MetallicRoughness,
    Normal,
    Occlusion,
    Emissive,
    SpecularWeight,
    SpecularColor,
    ClearcoatWeight,
    ClearcoatRoughness,
    ClearcoatNormal,
    Anisotropy,
    DiffuseTransmissionWeight,
    DiffuseTransmissionColor,
    SheenColor,
    SheenRoughness,
    IridescenceWeight,
    IridescenceThickness,
    Transmission,
    Thickness,
    Count
};
inline constexpr unsigned CoreMaterialTextureCount = unsigned(MaterialTexture::SpecularWeight);
inline constexpr unsigned PreClearcoatTextureCount = unsigned(MaterialTexture::ClearcoatWeight);
inline constexpr unsigned PreAnisotropyTextureCount = unsigned(MaterialTexture::Anisotropy);
inline constexpr unsigned PreDiffuseTransmissionTextureCount = unsigned(MaterialTexture::DiffuseTransmissionWeight);
inline constexpr unsigned PreSheenTextureCount = unsigned(MaterialTexture::SheenColor);
inline constexpr unsigned PreIridescenceTextureCount = unsigned(MaterialTexture::IridescenceWeight);
inline constexpr unsigned ForwardMaterialTextureCount = unsigned(MaterialTexture::Transmission);
inline constexpr unsigned MaterialTextureCount = unsigned(MaterialTexture::Count);
const char *MaterialTextureName(MaterialTexture slot);
TextureEncoding MaterialTextureEncoding(MaterialTexture slot);
uint32_t MaterialTextureChannels(MaterialTexture slot);
void ValidateCookedMaterialTexture(MaterialTexture slot, const std::filesystem::path &path,
                                   const CookedTextureInfo &info);
struct MaterialCoordinates
{
    unsigned Set = 0;
    glm::vec2 Offset{0}, Scale{1};
    float Rotation = 0; // radians about the top-left origin
    bool operator==(const MaterialCoordinates &b) const
    {
        return Set == b.Set && Offset == b.Offset && Scale == b.Scale && Rotation == b.Rotation;
    }
    glm::mat2 LinearTransform() const;
};
struct MaterialImage
{
    std::filesystem::path Image;
    TextureFilter Min = TextureFilter::LinearMipmapLinear, Mag = TextureFilter::Linear;
    TextureWrap S = TextureWrap::Repeat, T = TextureWrap::Repeat;
    MaterialCoordinates Coordinates;
    bool operator==(const MaterialImage &b) const
    {
        return Image == b.Image && Min == b.Min && Mag == b.Mag && S == b.S && T == b.T &&
               Coordinates == b.Coordinates;
    }
};
TextureSpecification MaterialTextureSpecification(MaterialTexture slot, const MaterialImage &image);
struct MaterialDefinition
{
    static constexpr float MaxEmissiveStrength = 1000;
    static constexpr float DefaultIOR = 1.5f, MaxIOR = 1000000.f;
    static constexpr float MaxSpecularColor = 1000000.f;

    std::string Name = "New material";
    MaterialModel Model = MaterialModel::MetallicRoughness;
    glm::vec4 BaseColor{1}; // Linear RGB / straight alpha. Pickers display sRGB.
    float EmissiveStrength = 1; // Linear radiance multiplier.
    glm::vec3 Emissive{};   // Linear nonnegative, no transfer on gains.
    float IndexOfRefraction = DefaultIOR; // Zero is glTF's constant-Fresnel compatibility mode.
    float SpecularFactor = 1;
    glm::vec3 SpecularColorFactor{1}; // Linear multiplier before the dielectric F0 clamp.
    float ClearcoatFactor = 0, ClearcoatRoughness = 0, ClearcoatNormalScale = 1;
    float AnisotropyStrength = 0, AnisotropyRotation = 0; // Radians from the tangent toward the bitangent.
    float DiffuseTransmissionFactor = 0;
    glm::vec3 DiffuseTransmissionColor{1};
    glm::vec3 SheenColor{0};
    float SheenRoughness = 0;
    static constexpr float DefaultFilmIOR = 1.3f;
    static constexpr float DefaultFilmMinimum = 100;
    static constexpr float DefaultFilmMaximum = 400;
    float IridescenceFactor = 0;
    float IridescenceIOR = DefaultFilmIOR;
    float IridescenceThicknessMinimum = DefaultFilmMinimum;
    float IridescenceThicknessMaximum = DefaultFilmMaximum;
    float TransmissionFactor = 0;
    float ThicknessFactor = 0; // Mesh-space thickness beneath the boundary.
    float AttenuationDistance = std::numeric_limits<float>::infinity(); // World units.
    glm::vec3 AttenuationColor{1};
    float Dispersion = 0; // 20 divided by the Abbe number.
    float Metallic = 0, Roughness = .5f, NormalScale = 1, OcclusionStrength = 1, AlphaCutoff = .5f;
    MaterialAlpha Alpha = MaterialAlpha::Opaque;
    bool DoubleSided = false;
    std::array<MaterialImage, MaterialTextureCount> Textures;
    void Validate() const;
    float DielectricReflectance() const;
    bool HasIridescenceProperties() const
    {
        return IridescenceFactor != 0 || IridescenceIOR != DefaultFilmIOR ||
               IridescenceThicknessMinimum != DefaultFilmMinimum || IridescenceThicknessMaximum != DefaultFilmMaximum;
    }
    bool HasSheen() const { return SheenColor != glm::vec3(0); }
    bool HasSpecularFactors() const;
    bool HasVolumeProperties() const;
    bool operator==(const MaterialDefinition &b) const;
};
MaterialDefinition ReadMaterialText(const std::string &bytes);
MaterialDefinition ReadMaterial(const std::filesystem::path &file);
std::string WriteMaterialText(const MaterialDefinition &data);
std::vector<std::filesystem::path> AuditMaterial(const std::filesystem::path &root,
                                                 const MaterialDefinition &data);
} // namespace Hazel
