#include "hzpch.h"
#include "Hazel/Core/FileDocument.h"
#include <set>
#include "Material.h"
#include "CookedTexture.h"
#include <fstream>
#include "Hazel/Core/DocumentSchema.h"
#include "Hazel/Project/Project.h"
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cmath>
#include <cstring>
namespace Hazel
{
const char *MaterialTextureName(MaterialTexture s)
{
    static constexpr std::array<const char *, MaterialTextureCount> names{
        "BaseColor", "MetallicRoughness", "Normal", "Occlusion", "Emissive", "SpecularWeight",
        "SpecularColor", "ClearcoatWeight", "ClearcoatRoughness", "ClearcoatNormal", "Anisotropy",
        "DiffuseTransmissionWeight", "DiffuseTransmissionColor", "SheenColor", "SheenRoughness", "IridescenceWeight", "IridescenceThickness", "Transmission", "Thickness"};
    if (unsigned(s) >= names.size())
        throw std::runtime_error("Unknown material texture slot");
    return names[unsigned(s)];
}
TextureEncoding MaterialTextureEncoding(MaterialTexture s)
{
    MaterialTextureName(s);
    return s == MaterialTexture::BaseColor || s == MaterialTexture::Emissive ||
                   s == MaterialTexture::SpecularColor || s == MaterialTexture::DiffuseTransmissionColor ||
                   s == MaterialTexture::SheenColor
               ? TextureEncoding::SRGB
               : TextureEncoding::Linear;
}
uint32_t MaterialTextureChannels(MaterialTexture slot)
{
    switch (slot)
    {
    case MaterialTexture::Occlusion:
    case MaterialTexture::ClearcoatWeight:
    case MaterialTexture::IridescenceWeight:
    case MaterialTexture::Transmission:
        return 1;
    case MaterialTexture::ClearcoatRoughness:
    case MaterialTexture::IridescenceThickness:
    case MaterialTexture::Thickness:
        return 2;
    case MaterialTexture::MetallicRoughness:
        return 6;
    default:
        // Color and direction use RGB. RGB textures supply implicit opaque alpha.
        return 7;
    }
}
void ValidateCookedMaterialTexture(MaterialTexture slot, const std::filesystem::path &path,
                                   const CookedTextureInfo &info)
{
    const auto wantSRGB = MaterialTextureEncoding(slot) == TextureEncoding::SRGB;
    const auto channels = MaterialTextureChannels(slot);
    if (info.SRGB == wantSRGB && (info.ChannelMask & channels) == channels)
        return;
    const std::string binding = std::string(MaterialTextureName(slot)) + " texture " + path.generic_u8string();
    if (info.SRGB != wantSRGB)
        throw std::runtime_error(binding + (wantSRGB ? " requires sRGB transfer" : " requires linear transfer"));
    throw std::runtime_error(binding + " omits required material channels");
}
glm::mat2 MaterialCoordinates::LinearTransform() const
{
    const auto c = std::cos(Rotation), s = std::sin(Rotation);
    // Positive texture rotation is counterclockwise in the top-left UV domain.
    // The Khronos transform test assets reflect the convention in glTF issue #1563.
    return {c * Scale.x, -s * Scale.x, s * Scale.y, c * Scale.y};
}
TextureSpecification MaterialTextureSpecification(MaterialTexture slot, const MaterialImage &image)
{
    auto spec = TextureSpecification::FileDefaults();
    spec.Format = ImageFormat::RGBA8;
    spec.Encoding = MaterialTextureEncoding(slot);
    spec.MinFilter = image.Min;
    spec.MagFilter = image.Mag;
    spec.WrapS = image.S;
    spec.WrapT = image.T;
    spec.GenerateMips = unsigned(image.Min) >= 2;
    spec.Validate(true);
    return spec;
}
void MaterialDefinition::Validate() const
{
    AssetName(Name);
    if (unsigned(Model) > 1 || unsigned(Alpha) > unsigned(MaterialAlpha::Blend))
        throw std::runtime_error("Unsupported material model/alpha mode");
    if (Alpha == MaterialAlpha::Blend && TransmissionFactor > 0)
        throw std::runtime_error("Active optical transmission requires Opaque or Mask coverage");
    auto range = [](float v, float lo, float hi) {
        if (!std::isfinite(v) || v < lo || v > hi)
            throw std::runtime_error("Material value is nonfinite/out of range");
    };
    for (int i = 0; i < 4; ++i)
        range(BaseColor[i], 0, 1);
    for (int i = 0; i < 3; ++i)
        range(Emissive[i], 0, 1);
    range(EmissiveStrength, 0, MaxEmissiveStrength);
    if (IndexOfRefraction != 0)
        range(IndexOfRefraction, 1, MaxIOR);
    range(SpecularFactor, 0, 1);
    for (int i = 0; i < 3; ++i)
        range(SpecularColorFactor[i], 0, MaxSpecularColor);
    range(ClearcoatFactor, 0, 1);
    range(ClearcoatRoughness, 0, 1);
    range(AnisotropyStrength, 0, 1);
    range(DiffuseTransmissionFactor, 0, 1);
    for (int i = 0; i < 3; ++i)
        range(DiffuseTransmissionColor[i], 0, 1);
    range(SheenRoughness, 0, 1);
    range(IridescenceFactor, 0, 1);
    range(IridescenceIOR, 1, std::numeric_limits<float>::max());
    range(IridescenceThicknessMinimum, 0, std::numeric_limits<float>::max());
    range(IridescenceThicknessMaximum, 0, std::numeric_limits<float>::max());
    for (int i = 0; i < 3; ++i)
        range(SheenColor[i], 0, 1);
    if (!std::isfinite(AnisotropyRotation))
        throw std::runtime_error("Anisotropy rotation must be finite");
    range(TransmissionFactor, 0, 1);
    range(ThicknessFactor, 0, std::numeric_limits<float>::max());
    range(Dispersion, 0, std::numeric_limits<float>::max());
    if (!(AttenuationDistance > 0))
        throw std::runtime_error("Volume attenuation distance must be positive");
    for (unsigned i=0; i<3; ++i)
        range(AttenuationColor[i],0,1);
    if (!std::isfinite(ClearcoatNormalScale))
        throw std::runtime_error("Clearcoat normal scale must be finite");
    range(Metallic, 0, 1);
    range(Roughness, 0, 1);
    range(NormalScale, -16, 16);
    range(OcclusionStrength, 0, 1);
    range(AlphaCutoff, 0, 1);
    for (auto &t : Textures)
    {
        AssetPath(t.Image, nullptr, true);
        if (t.Coordinates.Set > 1)
            throw std::runtime_error("Material texture requires UV set 0 or 1");
        for (int i = 0; i < 2; ++i)
        {
            range(t.Coordinates.Offset[i], -1e6f, 1e6f);
            range(t.Coordinates.Scale[i], -1e6f, 1e6f);
        }
        range(t.Coordinates.Rotation, -1e6f, 1e6f);
        TextureSpecification s = TextureSpecification::FileDefaults();
        s.MinFilter = t.Min;
        s.MagFilter = t.Mag;
        s.WrapS = t.S;
        s.WrapT = t.T;
        s.Validate(true);
    }
    if (Model == MaterialModel::Unlit)
    {
        const bool litTextures = std::any_of(Textures.begin() + 1, Textures.end(),
            [](const MaterialImage &texture) { return !texture.Image.empty(); });
        if (litTextures || Emissive != glm::vec3(0) || EmissiveStrength != 1 ||
            IndexOfRefraction != DefaultIOR || HasSpecularFactors() ||
            ClearcoatFactor != 0 || ClearcoatRoughness != 0 || ClearcoatNormalScale != 1 ||
            AnisotropyStrength != 0 || AnisotropyRotation != 0 ||
            TransmissionFactor != 0 || HasVolumeProperties() || Dispersion != 0 ||
            DiffuseTransmissionFactor != 0 || DiffuseTransmissionColor != glm::vec3(1) || HasSheen() || SheenRoughness != 0 ||
            HasIridescenceProperties())
            throw std::runtime_error("Unlit materials support base color and alpha only");
    }
}
float MaterialDefinition::DielectricReflectance() const
{
    if (IndexOfRefraction == 0)
        return 1;
    const auto ior = double(IndexOfRefraction);
    const auto amplitude = (ior - 1) / (ior + 1);
    return float(amplitude * amplitude);
}
bool MaterialDefinition::HasSpecularFactors() const
{
    return SpecularFactor != 1 || SpecularColorFactor != glm::vec3(1);
}
bool MaterialDefinition::HasVolumeProperties() const
{
    return ThicknessFactor != 0 || std::isfinite(AttenuationDistance) || AttenuationColor != glm::vec3(1) ||
        !(Textures[unsigned(MaterialTexture::Thickness)] == MaterialImage{});
}
bool MaterialDefinition::operator==(const MaterialDefinition &b) const
{
    auto same = [](float a, float b) { return std::memcmp(&a, &b, sizeof(float)) == 0; };
    bool values = true;
    for (int i = 0; i < 4; ++i)
        values &= same(BaseColor[i], b.BaseColor[i]);
    for (int i = 0; i < 3; ++i)
    {
        values &= same(Emissive[i], b.Emissive[i]);
        values &= same(SpecularColorFactor[i], b.SpecularColorFactor[i]);
        values &= same(AttenuationColor[i], b.AttenuationColor[i]);
        values &= same(DiffuseTransmissionColor[i], b.DiffuseTransmissionColor[i]) && same(SheenColor[i], b.SheenColor[i]);
    }
    return values && same(EmissiveStrength, b.EmissiveStrength) &&
           same(IndexOfRefraction, b.IndexOfRefraction) && same(SpecularFactor, b.SpecularFactor) &&
           same(ClearcoatFactor, b.ClearcoatFactor) && same(ClearcoatRoughness, b.ClearcoatRoughness) &&
           same(ClearcoatNormalScale, b.ClearcoatNormalScale) &&
           same(AnisotropyStrength, b.AnisotropyStrength) && same(AnisotropyRotation, b.AnisotropyRotation) &&
           same(DiffuseTransmissionFactor, b.DiffuseTransmissionFactor) && same(SheenRoughness, b.SheenRoughness) &&
           same(IridescenceFactor, b.IridescenceFactor) && same(IridescenceIOR, b.IridescenceIOR) &&
           same(IridescenceThicknessMinimum, b.IridescenceThicknessMinimum) &&
           same(IridescenceThicknessMaximum, b.IridescenceThicknessMaximum) &&
           same(TransmissionFactor, b.TransmissionFactor) &&
           same(ThicknessFactor, b.ThicknessFactor) && same(AttenuationDistance, b.AttenuationDistance) &&
           same(Dispersion, b.Dispersion) &&
           Name == b.Name && Model == b.Model &&
           same(Metallic, b.Metallic) &&
           same(Roughness, b.Roughness) && same(NormalScale, b.NormalScale) &&
           same(OcclusionStrength, b.OcclusionStrength) && same(AlphaCutoff, b.AlphaCutoff) &&
           Alpha == b.Alpha && DoubleSided == b.DoubleSided && Textures == b.Textures;
}
namespace
{
template <int N> void ReadVector(const YAML::Node &n, glm::vec<N, float> &v)
{
    if (!n.IsSequence() || n.size() != N)
        throw std::runtime_error("Invalid material vector");
    for (int i = 0; i < N; ++i)
        v[i] = n[i].as<float>();
}
template <int N> void WriteVector(YAML::Emitter &o, const glm::vec<N, float> &v)
{
    o << YAML::Flow << YAML::BeginSeq;
    for (int i = 0; i < N; ++i)
        o << v[i];
    o << YAML::EndSeq;
}
} // namespace
MaterialDefinition ReadMaterialText(const std::string &bytes)
{
    if (bytes.size() > 65536)
        throw std::runtime_error("Material exceeds 64 KiB");
    auto root = YAML::Load(bytes);
    DocumentSchema::Structure(root);
    DocumentSchema::Keys(root, {"Material"}, "root");
    auto n = root["Material"];
    DocumentSchema::Keys(n,
                         {"Version", "Name", "Model", "BaseColor", "Emissive", "EmissiveStrength", "Metallic",
                          "Roughness", "NormalScale", "OcclusionStrength", "Alpha", "AlphaCutoff",
                          "DoubleSided", "Textures", "IndexOfRefraction", "SpecularFactor",
                          "SpecularColorFactor", "ClearcoatFactor", "ClearcoatRoughness",
                          "ClearcoatNormalScale", "TransmissionFactor", "ThicknessFactor",
                          "AttenuationDistance", "AttenuationColor", "Dispersion",
                          "AnisotropyStrength", "AnisotropyRotation", "DiffuseTransmissionFactor",
                          "DiffuseTransmissionColor", "SheenColor", "SheenRoughness", "IridescenceFactor", "IridescenceIOR",
                          "IridescenceThicknessMinimum", "IridescenceThicknessMaximum"},
                         "Material");
    const auto version = n["Version"].as<unsigned>();
    if (version < 1 || version > 15)
        throw std::runtime_error("Unsupported Material.Version");
    if (version == 1 && n["IndexOfRefraction"])
        throw std::runtime_error("IndexOfRefraction requires Material.Version 2");
    if (version == 2 && !n["IndexOfRefraction"])
        throw std::runtime_error("Material.Version 2 requires IndexOfRefraction");
    if (version < 4 && (n["SpecularFactor"] || n["SpecularColorFactor"]))
        throw std::runtime_error("Specular factors require Material.Version 4");
    if (version < 6 && (n["ClearcoatFactor"] || n["ClearcoatRoughness"]))
        throw std::runtime_error("Clearcoat factors require Material.Version 6");
    if (version < 7 && n["ClearcoatNormalScale"])
        throw std::runtime_error("Clearcoat normal scale requires Material.Version 7");
    if (version < 8 && n["TransmissionFactor"])
        throw std::runtime_error("Transmission requires Material.Version 8");
    if (version < 9 && (n["ThicknessFactor"] || n["AttenuationColor"] || n["AttenuationDistance"]))
        throw std::runtime_error("Volume properties require Material.Version 9");
    if (version < 11 && n["Dispersion"])
        throw std::runtime_error("Dispersion requires Material.Version 11");
    if (version < 12 && (n["AnisotropyStrength"] || n["AnisotropyRotation"]))
        throw std::runtime_error("Anisotropy factors require Material.Version 12");
    if (version < 15 && (n["IridescenceFactor"] || n["IridescenceIOR"] ||
                         n["IridescenceThicknessMinimum"] || n["IridescenceThicknessMaximum"]))
        throw std::runtime_error("Iridescence factors require Material.Version 15");
    if (version < 14 && (n["SheenColor"] || n["SheenRoughness"]))
        throw std::runtime_error("Sheen factors require Material.Version 14");
    if (version < 13 && (n["DiffuseTransmissionFactor"] || n["DiffuseTransmissionColor"]))
        throw std::runtime_error("Diffuse transmission factors require Material.Version 13");
    MaterialDefinition d;
    d.Name = n["Name"].as<std::string>();
    auto model = n["Model"].as<std::string>();
    if (model == "MetallicRoughness")
        d.Model = MaterialModel::MetallicRoughness;
    else if (model == "Unlit")
        d.Model = MaterialModel::Unlit;
    else
        throw std::runtime_error("Unknown material model");
    ReadVector(n["BaseColor"], d.BaseColor);
    ReadVector(n["Emissive"], d.Emissive);
    if (n["EmissiveStrength"])
        d.EmissiveStrength = n["EmissiveStrength"].as<float>();
    if (n["IndexOfRefraction"])
        d.IndexOfRefraction = n["IndexOfRefraction"].as<float>();
    if (n["SpecularFactor"])
        d.SpecularFactor = n["SpecularFactor"].as<float>();
    if (n["SpecularColorFactor"])
        ReadVector(n["SpecularColorFactor"], d.SpecularColorFactor);
    if (n["ClearcoatFactor"])
        d.ClearcoatFactor = n["ClearcoatFactor"].as<float>();
    if (n["ClearcoatRoughness"])
        d.ClearcoatRoughness = n["ClearcoatRoughness"].as<float>();
    if (n["ClearcoatNormalScale"])
        d.ClearcoatNormalScale = n["ClearcoatNormalScale"].as<float>();
    if (n["AnisotropyStrength"])
        d.AnisotropyStrength = n["AnisotropyStrength"].as<float>();
    if (n["AnisotropyRotation"])
        d.AnisotropyRotation = n["AnisotropyRotation"].as<float>();
    if (n["IridescenceFactor"])
        d.IridescenceFactor = n["IridescenceFactor"].as<float>();
    if (n["IridescenceIOR"])
        d.IridescenceIOR = n["IridescenceIOR"].as<float>();
    if (n["IridescenceThicknessMinimum"])
        d.IridescenceThicknessMinimum = n["IridescenceThicknessMinimum"].as<float>();
    if (n["IridescenceThicknessMaximum"])
        d.IridescenceThicknessMaximum = n["IridescenceThicknessMaximum"].as<float>();
    if (n["SheenColor"])
        ReadVector(n["SheenColor"], d.SheenColor);
    if (n["SheenRoughness"])
        d.SheenRoughness = n["SheenRoughness"].as<float>();
    if (n["DiffuseTransmissionFactor"])
        d.DiffuseTransmissionFactor = n["DiffuseTransmissionFactor"].as<float>();
    if (n["DiffuseTransmissionColor"])
        ReadVector(n["DiffuseTransmissionColor"], d.DiffuseTransmissionColor);
    if (n["TransmissionFactor"])
        d.TransmissionFactor = n["TransmissionFactor"].as<float>();
    if (n["ThicknessFactor"])
        d.ThicknessFactor = n["ThicknessFactor"].as<float>();
    if (n["AttenuationDistance"])
        d.AttenuationDistance = n["AttenuationDistance"].as<float>();
    if (n["AttenuationColor"])
        ReadVector(n["AttenuationColor"],d.AttenuationColor);
    if (n["Dispersion"])
        d.Dispersion=n["Dispersion"].as<float>();
    d.Metallic = n["Metallic"].as<float>();
    d.Roughness = n["Roughness"].as<float>();
    d.NormalScale = n["NormalScale"].as<float>();
    d.OcclusionStrength = n["OcclusionStrength"].as<float>();
    d.AlphaCutoff = n["AlphaCutoff"].as<float>();
    d.DoubleSided = n["DoubleSided"].as<bool>();
    auto alpha = n["Alpha"].as<std::string>();
    if (alpha == "Opaque")
        d.Alpha = MaterialAlpha::Opaque;
    else if (alpha == "Mask")
        d.Alpha = MaterialAlpha::Mask;
    else if (alpha == "Blend" && version >= 10)
        d.Alpha = MaterialAlpha::Blend;
    else
        throw std::runtime_error("Invalid alpha mode or material version");
    auto textures = n["Textures"];
    DocumentSchema::Keys(textures,
                         {"BaseColor", "MetallicRoughness", "Normal", "Occlusion", "Emissive",
                          "SpecularWeight", "SpecularColor", "ClearcoatWeight", "ClearcoatRoughness",
                          "ClearcoatNormal", "Anisotropy", "DiffuseTransmissionWeight",
                          "DiffuseTransmissionColor", "SheenColor", "SheenRoughness", "IridescenceWeight", "IridescenceThickness",
                          "Transmission", "Thickness"},
                         "material textures");
    for (unsigned i = 0; i < d.Textures.size(); ++i)
    {
        auto t = textures[MaterialTextureName(MaterialTexture(i))];
        if (i >= CoreMaterialTextureCount)
        {
            if (!t)
                continue;
            if (i == unsigned(MaterialTexture::Anisotropy) && version < 12)
                throw std::runtime_error("Anisotropy texture bindings require Material.Version 12");
            if (i >= PreDiffuseTransmissionTextureCount && i < PreSheenTextureCount && version < 13)
                throw std::runtime_error("Diffuse transmission texture bindings require Material.Version 13");
            if (i >= PreSheenTextureCount && i < PreIridescenceTextureCount && version < 14)
                throw std::runtime_error("Sheen texture bindings require Material.Version 14");
            if (i >= PreIridescenceTextureCount && i < ForwardMaterialTextureCount && version < 15)
                throw std::runtime_error("Iridescence texture bindings require Material.Version 15");
            if (i == unsigned(MaterialTexture::Transmission) && version < 8)
                throw std::runtime_error("Transmission texture bindings require Material.Version 8");
            if (i == unsigned(MaterialTexture::Thickness) && version < 9)
                throw std::runtime_error("Thickness texture bindings require Material.Version 9");
            if (i >= PreClearcoatTextureCount && version < 7)
                throw std::runtime_error("Clearcoat texture bindings require Material.Version 7");
            if (version < 5)
                throw std::runtime_error("Specular texture bindings require Material.Version 5");
        }
        DocumentSchema::Keys(t, {"Image", "Min", "Mag", "S", "T", "Coordinates"}, "material texture");
        auto &v = d.Textures[i];
        v.Image = std::filesystem::u8path(t["Image"].as<std::string>());
        v.Min = ParseTextureFilter(t["Min"].as<std::string>());
        v.Mag = ParseTextureFilter(t["Mag"].as<std::string>());
        v.S = ParseTextureWrap(t["S"].as<std::string>());
        v.T = ParseTextureWrap(t["T"].as<std::string>());
        if (auto uv = t["Coordinates"])
        {
            if (version < 3)
                throw std::runtime_error("Texture Coordinates require Material.Version 3");
            DocumentSchema::Keys(uv, {"Set", "Offset", "Scale", "Rotation"}, "texture coordinates");
            v.Coordinates.Set = uv["Set"].as<unsigned>();
            ReadVector(uv["Offset"], v.Coordinates.Offset);
            ReadVector(uv["Scale"], v.Coordinates.Scale);
            v.Coordinates.Rotation = uv["Rotation"].as<float>();
        }
    }
    d.Validate();
    return d;
}
MaterialDefinition ReadMaterial(const std::filesystem::path &file)
{
    return ReadMaterialText(ReadAssetBytes(file, 65536));
}
std::string WriteMaterialText(const MaterialDefinition &d)
{
    d.Validate();
    YAML::Emitter o;
    o.SetFloatPrecision(9);
    const bool customCoordinates = std::any_of(d.Textures.begin(), d.Textures.end(),
        [](const MaterialImage &texture) { return !(texture.Coordinates == MaterialCoordinates{}); });
    int version = d.IndexOfRefraction == MaterialDefinition::DefaultIOR ? 1 : 2;
    if (customCoordinates)
        version = 3;
    if (d.HasSpecularFactors())
        version = 4;
    if (std::any_of(d.Textures.begin() + CoreMaterialTextureCount,
                    d.Textures.begin() + PreClearcoatTextureCount,
                    [](const MaterialImage &texture) { return !(texture == MaterialImage{}); }))
        version = 5;
    if (d.ClearcoatFactor != 0 || d.ClearcoatRoughness != 0)
        version = 6;
    if (d.ClearcoatNormalScale != 1 ||
        std::any_of(d.Textures.begin() + PreClearcoatTextureCount,
                    d.Textures.begin() + PreAnisotropyTextureCount,
                    [](const MaterialImage &texture) { return !(texture == MaterialImage{}); }))
        version = 7;
    if (d.TransmissionFactor != 0 || !(d.Textures[unsigned(MaterialTexture::Transmission)] == MaterialImage{}))
        version = 8;
    if (d.HasVolumeProperties())
        version = 9;
    if (d.Alpha == MaterialAlpha::Blend)
        version = 10;
    if (d.Dispersion != 0)
        version = 11;
    if (d.AnisotropyStrength != 0 || d.AnisotropyRotation != 0 ||
        !(d.Textures[unsigned(MaterialTexture::Anisotropy)] == MaterialImage{}))
        version = 12;
    if (d.DiffuseTransmissionFactor != 0 || d.DiffuseTransmissionColor != glm::vec3(1) ||
        std::any_of(d.Textures.begin() + PreDiffuseTransmissionTextureCount,
                    d.Textures.begin() + PreSheenTextureCount,
                    [](const MaterialImage& texture) { return !(texture == MaterialImage{}); }))
        version = 13;
    if (d.HasSheen() || d.SheenRoughness != 0 ||
        !(d.Textures[unsigned(MaterialTexture::SheenColor)] == MaterialImage{}) ||
        !(d.Textures[unsigned(MaterialTexture::SheenRoughness)] == MaterialImage{}))
        version = 14;
    if (d.HasIridescenceProperties() || !(d.Textures[unsigned(MaterialTexture::IridescenceWeight)] == MaterialImage{}) ||
        !(d.Textures[unsigned(MaterialTexture::IridescenceThickness)] == MaterialImage{}))
        version = 15;
    o << YAML::BeginMap << YAML::Key << "Material" << YAML::Value << YAML::BeginMap << YAML::Key
      << "Version" << YAML::Value << version
      << YAML::Key << "Name" << YAML::Value << d.Name << YAML::Key
      << "Model" << YAML::Value << (d.Model == MaterialModel::Unlit ? "Unlit" : "MetallicRoughness")
      << YAML::Key << "BaseColor" << YAML::Value;
    WriteVector(o, d.BaseColor);
    o << YAML::Key << "Emissive" << YAML::Value;
    WriteVector(o, d.Emissive);
    if (d.EmissiveStrength != 1)
        o << YAML::Key << "EmissiveStrength" << YAML::Value << d.EmissiveStrength;
    if (d.IndexOfRefraction != MaterialDefinition::DefaultIOR)
        o << YAML::Key << "IndexOfRefraction" << YAML::Value << d.IndexOfRefraction;
    if (d.SpecularFactor != 1)
        o << YAML::Key << "SpecularFactor" << YAML::Value << d.SpecularFactor;
    if (d.SpecularColorFactor != glm::vec3(1))
    {
        o << YAML::Key << "SpecularColorFactor" << YAML::Value;
        WriteVector(o, d.SpecularColorFactor);
    }
    if (d.ClearcoatFactor != 0)
        o << YAML::Key << "ClearcoatFactor" << YAML::Value << d.ClearcoatFactor;
    if (d.ClearcoatRoughness != 0)
        o << YAML::Key << "ClearcoatRoughness" << YAML::Value << d.ClearcoatRoughness;
    if (d.ClearcoatNormalScale != 1)
        o << YAML::Key << "ClearcoatNormalScale" << YAML::Value << d.ClearcoatNormalScale;
    if (d.AnisotropyStrength != 0)
        o << YAML::Key << "AnisotropyStrength" << YAML::Value << d.AnisotropyStrength;
    if (d.AnisotropyRotation != 0)
        o << YAML::Key << "AnisotropyRotation" << YAML::Value << d.AnisotropyRotation;
    if (d.IridescenceFactor != 0)
        o << YAML::Key << "IridescenceFactor" << YAML::Value << d.IridescenceFactor;
    if (d.IridescenceIOR != MaterialDefinition::DefaultFilmIOR)
        o << YAML::Key << "IridescenceIOR" << YAML::Value << d.IridescenceIOR;
    if (d.IridescenceThicknessMinimum != MaterialDefinition::DefaultFilmMinimum)
        o << YAML::Key << "IridescenceThicknessMinimum" << YAML::Value << d.IridescenceThicknessMinimum;
    if (d.IridescenceThicknessMaximum != MaterialDefinition::DefaultFilmMaximum)
        o << YAML::Key << "IridescenceThicknessMaximum" << YAML::Value << d.IridescenceThicknessMaximum;
    if (d.HasSheen())
    {
        o << YAML::Key << "SheenColor" << YAML::Value;
        WriteVector(o, d.SheenColor);
    }
    if (d.SheenRoughness != 0)
        o << YAML::Key << "SheenRoughness" << YAML::Value << d.SheenRoughness;
    if (d.DiffuseTransmissionFactor != 0)
        o << YAML::Key << "DiffuseTransmissionFactor" << YAML::Value << d.DiffuseTransmissionFactor;
    if (d.DiffuseTransmissionColor != glm::vec3(1))
    {
        o << YAML::Key << "DiffuseTransmissionColor" << YAML::Value;
        WriteVector(o, d.DiffuseTransmissionColor);
    }
    if (d.TransmissionFactor != 0)
        o << YAML::Key << "TransmissionFactor" << YAML::Value << d.TransmissionFactor;
    if (d.ThicknessFactor != 0)
        o << YAML::Key << "ThicknessFactor" << YAML::Value << d.ThicknessFactor;
    if (d.Dispersion != 0)
        o << YAML::Key << "Dispersion" << YAML::Value << d.Dispersion;
    if (std::isfinite(d.AttenuationDistance))
        o << YAML::Key << "AttenuationDistance" << YAML::Value << d.AttenuationDistance;
    if (d.AttenuationColor != glm::vec3(1))
    {
        o << YAML::Key << "AttenuationColor" << YAML::Value;
        WriteVector(o,d.AttenuationColor);
    }
    o << YAML::Key << "Metallic" << YAML::Value << d.Metallic << YAML::Key << "Roughness"
      << YAML::Value << d.Roughness << YAML::Key << "NormalScale" << YAML::Value << d.NormalScale
      << YAML::Key << "OcclusionStrength" << YAML::Value << d.OcclusionStrength << YAML::Key
      << "Alpha" << YAML::Value << (d.Alpha == MaterialAlpha::Opaque ? "Opaque" :
                                      d.Alpha == MaterialAlpha::Mask ? "Mask" : "Blend")
      << YAML::Key << "AlphaCutoff" << YAML::Value << d.AlphaCutoff << YAML::Key << "DoubleSided"
      << YAML::Value << d.DoubleSided << YAML::Key << "Textures" << YAML::Value << YAML::BeginMap;
    for (unsigned i = 0; i < d.Textures.size(); ++i)
    {
        auto &t = d.Textures[i];
        if (i >= CoreMaterialTextureCount && t == MaterialImage{})
            continue;
        o << YAML::Key << MaterialTextureName(MaterialTexture(i)) << YAML::Value << YAML::BeginMap
          << YAML::Key << "Image" << YAML::Value << t.Image.generic_u8string() << YAML::Key << "Min"
          << YAML::Value << TextureFilterName(t.Min) << YAML::Key << "Mag" << YAML::Value
          << TextureFilterName(t.Mag) << YAML::Key << "S" << YAML::Value << TextureWrapName(t.S)
          << YAML::Key << "T" << YAML::Value << TextureWrapName(t.T);
        if (!(t.Coordinates == MaterialCoordinates{}))
        {
            const auto &uv = t.Coordinates;
            o << YAML::Key << "Coordinates" << YAML::Value << YAML::BeginMap << YAML::Key
              << "Set" << YAML::Value << uv.Set << YAML::Key << "Offset" << YAML::Value;
            WriteVector(o, uv.Offset);
            o << YAML::Key << "Scale" << YAML::Value;
            WriteVector(o, uv.Scale);
            o << YAML::Key << "Rotation" << YAML::Value << uv.Rotation << YAML::EndMap;
        }
        o << YAML::EndMap;
    }
    o << YAML::EndMap << YAML::EndMap << YAML::EndMap;
    FileDocument::Admit(o.size(), 65536);
    return o.c_str();
}
std::vector<std::filesystem::path> AuditMaterial(const std::filesystem::path &root,
                                                 const MaterialDefinition &d)
{
    d.Validate();
    std::set<std::filesystem::path> deps;
    for (unsigned i = 0; i < d.Textures.size(); ++i)
        if (const auto &t = d.Textures[i]; !t.Image.empty())
        {
            try
            {
                auto spec = MaterialTextureSpecification(MaterialTexture(i), t);
                const auto path = Project::ResolveOwnedAsset(root, t.Image);
                if (path.extension() == ".htex")
                {
                    std::ifstream file(path, std::ios::binary);
                    ValidateCookedMaterialTexture(MaterialTexture(i), t.Image, ReadCookedTextureInfo(file));
                }
                else
                    Texture2D::ReadImage(path, spec.Format);
            }
            catch (const std::exception &error)
            {
                throw std::runtime_error(t.Image.generic_u8string() + ": " + error.what());
            }
            deps.insert(t.Image);
        }
    return {deps.begin(), deps.end()};
}
} // namespace Hazel
