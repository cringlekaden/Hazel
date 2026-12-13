// Private GLB adapter checks. No symbols/types escape to engine assets or cooking.
#pragma once
#include "tinygltf_json_c.h"
#include "GLBMeshopt.h"
#include "GLTFResources.h"
#include "Hazel/Assets/Material.h"
#include "Hazel/Utils/UTF8.h"
#include <set>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>
#include <vector>
namespace Hazel::Import::GLBPrivate
{
using JSON = tg3json_value;
inline void Require(bool yes, const std::string &why)
{
    if (!yes)
        throw std::runtime_error("GLB: " + why);
}
inline const JSON *Get(const JSON &n, const char *key)
{
    return tg3json_object_get(&n, key);
}
inline const JSON &Need(const JSON &n, const char *key)
{
    auto p = Get(n, key);
    Require(p, std::string("missing required field ") + key);
    return *p;
}
inline std::string Text(const JSON &n)
{
    Require(n.type == TG3JSON_STRING, "expected a string");
    std::string s(n.u.string.ptr, n.u.string.len);
    UTF8::Validate(s);
    return s;
}
inline uint64_t Integer(const JSON &n, uint64_t max = UINT32_MAX)
{
    if (n.type == TG3JSON_INT)
    {
        Require(n.u.integer >= 0 && uint64_t(n.u.integer) <= max,
                "expected a bounded nonnegative integer");
        return uint64_t(n.u.integer);
    }
    Require(n.type == TG3JSON_REAL && std::isfinite(n.u.real) && n.u.real >= 0 &&
                n.u.real <= double(max) && std::floor(n.u.real) == n.u.real,
            "expected a bounded nonnegative integer");
    return uint64_t(n.u.real);
}
inline double Number(const JSON &n)
{
    Require(n.type == TG3JSON_INT || n.type == TG3JSON_REAL, "expected a finite number");
    double v = n.type == TG3JSON_INT ? double(n.u.integer) : n.u.real;
    Require(std::isfinite(v) && std::abs(v) <= 1000000, "nonfinite/excessive number");
    return v;
}
inline void Boolean(const JSON &n)
{
    Require(n.type == TG3JSON_BOOL, "expected a boolean");
}
inline void Array(const JSON &n, size_t max)
{
    Require(n.type == TG3JSON_ARRAY && n.u.array.count <= max, "invalid/excessive array");
}
inline void Object(const JSON &n, std::initializer_list<const char *> keys)
{
    Require(n.type == TG3JSON_OBJECT, "expected an object");
    for (size_t i = 0; i < n.u.object.count; ++i)
    {
        auto &e = n.u.object.items[i];
        std::string key(e.key, e.key_len);
        bool found = key == "extras";
        for (auto allowed : keys)
            found |= key == allowed;
        Require(found,
                "unsupported field '" + key + "'; remove unsupported content before importing");
    }
    if (auto name = Get(n, "name"))
    {
        auto value = Text(*name);
        if (!value.empty())
            AssetName(value);
    }
}
inline void Vector(const JSON &n, size_t count)
{
    Array(n, count);
    Require(n.u.array.count == count, "wrong fixed-vector shape");
    for (size_t i = 0; i < count; ++i)
        Number(n.u.array.items[i]);
}
inline void IntField(const JSON &n, const char *key, uint64_t max = UINT32_MAX)
{
    if (auto v = Get(n, key))
        Integer(*v, max);
}
inline void NumField(const JSON &n, const char *key)
{
    if (auto v = Get(n, key))
        Number(*v);
}
inline void VecField(const JSON &n, const char *key, size_t size)
{
    if (auto v = Get(n, key))
        Vector(*v, size);
}
inline void Walk(const JSON &n, unsigned depth, size_t &remaining)
{
    Require(depth <= 64 && remaining, "JSON nesting/semantic traversal limit exceeded");
    --remaining;
    if (n.type == TG3JSON_STRING)
    {
        Text(n);
        return;
    }
    if (n.type == TG3JSON_OBJECT)
    {
        std::set<std::string> keys;
        for (size_t i = 0; i < n.u.object.count; ++i)
        {
            auto &e = n.u.object.items[i];
            std::string key(e.key, e.key_len);
            UTF8::Validate(key);
            Require(keys.insert(key).second, "duplicate JSON field '" + key + "'");
            Walk(*e.value, depth + 1, remaining);
        }
    }
    else if (n.type == TG3JSON_ARRAY)
        for (size_t i = 0; i < n.u.array.count; ++i)
            Walk(n.u.array.items[i], depth + 1, remaining);
}
template <class F> void Each(const JSON &root, const char *name, size_t max, F visit)
{
    if (auto a = Get(root, name))
    {
        Array(*a, max);
        for (size_t i = 0; i < a->u.array.count; ++i)
            try
            {
                visit(a->u.array.items[i]);
            }
            catch (const std::exception &e)
            {
                throw std::runtime_error(std::string(name) + "[" + std::to_string(i) +
                                         "]: " + e.what());
            }
    }
}
inline constexpr char TextureTransformExtension[] = "KHR_texture_transform";
inline constexpr char SpecularExtension[] = "KHR_materials_specular";
inline constexpr char ClearcoatExtension[] = "KHR_materials_clearcoat";
inline constexpr char AnisotropyExtension[] = "KHR_materials_anisotropy";
inline constexpr char IridescenceExtension[] = "KHR_materials_iridescence";
inline constexpr char SheenExtension[] = "KHR_materials_sheen";
inline constexpr char DiffuseTransmissionExtension[] = "KHR_materials_diffuse_transmission";
inline constexpr char TransmissionExtension[] = "KHR_materials_transmission";
inline constexpr char VolumeExtension[] = "KHR_materials_volume";
inline constexpr char DispersionExtension[] = "KHR_materials_dispersion";
inline constexpr char MeshQuantizationExtension[] = "KHR_mesh_quantization";
inline constexpr char WebPExtension[] = "EXT_texture_webp";
inline constexpr char BasisExtension[] = "KHR_texture_basisu";
inline constexpr char VariantsExtension[] = "KHR_materials_variants";
struct TextureSemantics
{
    int Index = -1;
    MaterialCoordinates Coordinates;
};
inline TextureSemantics TextureInfo(const JSON &n, const std::set<std::string> &used,
                                    MaterialTexture role)
{
    const bool normal = role == MaterialTexture::Normal || role == MaterialTexture::ClearcoatNormal;
    Object(n, {"index", "texCoord", "extensions", normal ? "scale" : "",
               role == MaterialTexture::Occlusion ? "strength" : ""});
    TextureSemantics texture;
    texture.Index = int(Integer(Need(n, "index"), 4095));
    auto &uvCoordinates = texture.Coordinates;
    if (auto uv = Get(n, "texCoord"))
        uvCoordinates.Set = unsigned(Integer(*uv, 1));
    if (normal)
        NumField(n, "scale");
    if (role == MaterialTexture::Occlusion)
        NumField(n, "strength");
    if (auto extensions = Get(n, "extensions"))
    {
        Object(*extensions, {TextureTransformExtension});
        if (auto transform = Get(*extensions, TextureTransformExtension))
        {
            Require(used.count(TextureTransformExtension), "undeclared KHR_texture_transform");
            Object(*transform, {"offset", "rotation", "scale", "texCoord"});
            const auto vector = [&](const char *key, glm::vec2 &value) {
                if (auto input = Get(*transform, key))
                {
                    Vector(*input, 2);
                    for (unsigned axis = 0; axis < 2; ++axis)
                        value[axis] = float(Number(input->u.array.items[axis]));
                }
            };
            vector("offset", uvCoordinates.Offset);
            vector("scale", uvCoordinates.Scale);
            if (auto rotation = Get(*transform, "rotation"))
                uvCoordinates.Rotation = float(Number(*rotation));
            if (auto set = Get(*transform, "texCoord"))
                uvCoordinates.Set = unsigned(Integer(*set, 1));
        }
    }
    return texture;
}
struct MaterialSemantics
{
    MaterialModel Model = MaterialModel::MetallicRoughness;
    float EmissiveStrength = 1;
    float IndexOfRefraction = MaterialDefinition::DefaultIOR;
    float SpecularFactor = 1;
    glm::vec3 SpecularColorFactor{1};
    float ClearcoatFactor = 0, ClearcoatRoughness = 0, ClearcoatNormalScale = 1;
    float AnisotropyStrength = 0, AnisotropyRotation = 0;
    bool Anisotropy = false;
    float DiffuseTransmissionFactor = 0;
    glm::vec3 DiffuseTransmissionColor{1};
    glm::vec3 SheenColor{0};
    float SheenRoughness = 0;
    float IridescenceFactor = 0;
    float IridescenceIOR = MaterialDefinition::DefaultFilmIOR;
    float IridescenceThicknessMinimum = MaterialDefinition::DefaultFilmMinimum;
    float IridescenceThicknessMaximum = MaterialDefinition::DefaultFilmMaximum;
    float TransmissionFactor = 0;
    float ThicknessFactor = 0, AttenuationDistance = std::numeric_limits<float>::infinity();
    glm::vec3 AttenuationColor{1};
    float Dispersion = 0;
    std::array<TextureSemantics, MaterialTextureCount> Textures;
};
inline MeshoptView MeshoptSemantics(const JSON &n, bool khronos,
                                                 bool required, size_t length, size_t stride)
{
    Object(n, {"buffer", "byteOffset", "byteLength", "byteStride", "count", "mode", "filter"});
    MeshoptView view;
    view.Khronos = khronos;
    view.Required = required;
    view.Buffer = unsigned(Integer(Need(n, "buffer"), 4095));
    if (const auto offset = Get(n, "byteOffset"))
        view.Offset = size_t(Integer(*offset, SourceByteLimit));
    view.Length = size_t(Integer(Need(n, "byteLength"), SourceByteLimit));
    view.Stride = size_t(Integer(Need(n, "byteStride"), 256));
    view.Count = size_t(Integer(Need(n, "count"), 3000000));
    Require(view.Length && view.Count && view.Stride && length == view.Count * view.Stride &&
                (khronos || !stride || stride == view.Stride),
            "invalid meshopt encoded length/count/decoded stride or length");

    const auto mode = Text(Need(n, "mode"));
    if (mode == "TRIANGLES") view.Mode = MeshoptMode::Triangles;
    else if (mode == "INDICES") view.Mode = MeshoptMode::Indices;
    else Require(mode == "ATTRIBUTES", "unknown meshopt compression mode");

    const auto filter = Get(n, "filter");
    const auto name = filter ? Text(*filter) : "NONE";
    if (name == "OCTAHEDRAL") view.Filter = MeshoptFilter::Octahedral;
    else if (name == "QUATERNION") view.Filter = MeshoptFilter::Quaternion;
    else if (name == "EXPONENTIAL") view.Filter = MeshoptFilter::Exponential;
    else if (name == "COLOR" && khronos) view.Filter = MeshoptFilter::Color;
    else Require(name == "NONE", "unknown meshopt filter for this extension");

    if (view.Mode == MeshoptMode::Attributes)
        Require(view.Stride % 4 == 0, "meshopt ATTRIBUTES stride must be a multiple of four");
    else
        Require((view.Stride == 2 || view.Stride == 4) && view.Filter == MeshoptFilter::None &&
                    (view.Mode != MeshoptMode::Triangles || view.Count % 3 == 0),
                "invalid meshopt index layout or filter");
    if (view.Filter == MeshoptFilter::Octahedral || view.Filter == MeshoptFilter::Color)
        Require(view.Stride == 4 || view.Stride == 8, "meshopt filter requires a four or eight byte stride");
    if (view.Filter == MeshoptFilter::Quaternion)
        Require(view.Stride == 8, "meshopt QUATERNION requires an eight byte stride");
    return view;
}

struct DocumentSemantics
{
    std::vector<MaterialSemantics> Materials;
    bool MeshQuantization = false;
    std::vector<int> WebPImages;
    bool WebPRequired = false;
    std::vector<int> BasisImages;
    bool BasisRequired = false;
    std::vector<std::optional<MeshoptView>> CompressedViews;
    std::vector<std::string> FallbackBuffers;
    bool HasAnimation = false, HasSkin = false, UsesDefaultVariants = false;
};
inline DocumentSemantics Preflight(const JSON &root, bool clipsOnly = false)
{
    size_t remaining = 1000000;
    Walk(root, 0, remaining);
    bool hasAnimation = false;
    if (const auto animations = Get(root, "animations"))
    {
        Array(*animations, 10000);
        hasAnimation = animations->u.array.count != 0;
    }
    bool hasSkin = false;
    if (const auto skins = Get(root, "skins"))
    {
        Array(*skins, 1);
        hasSkin = skins->u.array.count != 0;
        Each(root, "skins", 1, [](const auto &skin) {
            Object(skin, {"name", "joints", "skeleton", "inverseBindMatrices"});
            const auto *joints = Get(skin, "joints");
            Require(joints, "skin deformation requires a joints array");
            Array(*joints, 256);
            Require(joints->u.array.count != 0, "skin deformation requires at least one joint");
            Each(skin, "joints", 256, [](const auto &joint) { Integer(joint, 9999); });
            IntField(skin, "skeleton", 9999);
            IntField(skin, "inverseBindMatrices", 65535);
        });
    }
    if (hasSkin || clipsOnly)
        Each(root, "animations", 64, [](const auto &clip) {
            Object(clip, {"name", "channels", "samplers"});
            Array(Need(clip, "channels"), 768);
            Array(Need(clip, "samplers"), 768);
            Each(clip, "samplers", 768, [](const auto &sampler) {
                Object(sampler, {"input", "output", "interpolation"});
                Integer(Need(sampler, "input"), 65535);
                Integer(Need(sampler, "output"), 65535);
            });
            Each(clip, "channels", 768, [](const auto &channel) {
                Object(channel, {"sampler", "target"});
                Integer(Need(channel, "sampler"), 767);
                const auto &target = Need(channel, "target");
                Object(target, {"node", "path"});
                Integer(Need(target, "node"), 9999);
                Text(Need(target, "path"));
            });
        });
    Object(root, {"asset", "scene", "scenes", "nodes", "meshes", "materials", "textures", "images",
                  "samplers", "accessors", "bufferViews", "buffers", "extensionsUsed",
                  "extensionsRequired", "animations", "skins", "extensions"});
    auto &asset = Need(root, "asset");
    Object(asset, {"version", "generator", "copyright", "minVersion"});
    Require(Text(Need(asset, "version")) == "2.0", "only glTF 2.0 is supported");
    if (auto v = Get(asset, "minVersion"))
        Require(Text(*v) == "2.0", "unsupported minimum glTF version");
    for (auto key : {"generator", "copyright"})
        if (auto v = Get(asset, key))
            Text(*v);
    std::set<std::string> used, required;
    const auto supportsExtension = [](const std::string &name) {
        return name == "KHR_materials_unlit" || name == "KHR_materials_emissive_strength" ||
                    name == "KHR_materials_ior" || name == TextureTransformExtension ||
                    name == SpecularExtension || name == ClearcoatExtension || name == TransmissionExtension ||
                    name == VolumeExtension || name == DispersionExtension || name == AnisotropyExtension ||
                    name == DiffuseTransmissionExtension || name == SheenExtension || name == IridescenceExtension ||
                    name == MeshQuantizationExtension || name == WebPExtension || name == BasisExtension ||
                    name == ExtMeshopt || name == KhrMeshopt;
    };
    Each(root, "extensionsUsed", 256, [&](const auto &e) {
        const auto name = Text(e);
        Require(!name.empty() && used.insert(name).second,
                "empty or duplicate extensionsUsed entry '" + name + "'");
    });
    Each(root, "extensionsRequired", 256, [&](const auto &e) {
        const auto name = Text(e);
        Require(used.count(name) && required.insert(name).second,
                "extensionsRequired must be a unique subset of extensionsUsed: '" + name + "'");
        Require(supportsExtension(name), "unsupported required extension '" + name + "'");
    });
    Each(root, "extensionsUsed", 256, [&](const auto &e) {
        const auto name = Text(e);
        Require(supportsExtension(name) || name == VariantsExtension, "unsupported optional extension '" + name +
                "'; this producer cannot certify a faithful core fallback");
    });
    size_t variantCount = 0;
    if (const auto extensions = Get(root, "extensions"))
    {
        Object(*extensions, {VariantsExtension});
        if (const auto variants = Get(*extensions, VariantsExtension))
        {
            Require(used.count(VariantsExtension), "undeclared KHR_materials_variants");
            Object(*variants, {"variants"});
            const auto &list = Need(*variants, "variants");
            Array(list, 4096);
            variantCount = list.u.array.count;
            Require(variantCount > 0, "KHR_materials_variants requires at least one variant");
            Each(*variants, "variants", 4096, [](const auto &item) {
                Object(item, {"name"});
                Text(Need(item, "name"));
            });
        }
    }
    const bool meshQuantization = used.count(MeshQuantizationExtension) != 0;
    Require(!meshQuantization || required.count(MeshQuantizationExtension),
            "KHR_mesh_quantization must be declared in extensionsRequired");
    IntField(root, "scene", 9999);
    const auto meshopt = [&](const JSON &extensions) {
        Object(extensions, {ExtMeshopt, KhrMeshopt});
        const auto ext = Get(extensions, ExtMeshopt), khr = Get(extensions, KhrMeshopt);
        Require(!ext || !khr, "buffer or view cannot combine both meshopt extensions");
        Require((!ext || used.count(ExtMeshopt)) && (!khr || used.count(KhrMeshopt)),
                "undeclared meshopt extension");
        return std::make_pair(ext ? ext : khr, khr != nullptr);
    };
    std::vector<std::string> fallbackBuffers;
    Each(root, "buffers", 4096, [&](auto &n) {
        Object(n, {"name", "byteLength", "uri", "extensions"});
        Require(Integer(Need(n, "byteLength"), SourceByteLimit) > 0, "empty buffer is unsupported");
        if (auto uri = Get(n, "uri"))
            Require(!Text(*uri).empty(), "buffer URI is empty");
        std::string fallback;
        if (const auto extensions = Get(n, "extensions"))
        {
            const auto [value, khr] = meshopt(*extensions);
            if (value)
            {
                Object(*value, {"fallback"});
                if (const auto field = Get(*value, "fallback"))
                {
                    Boolean(*field);
                    if (field->u.boolean)
                        fallback = khr ? KhrMeshopt : ExtMeshopt;
                }
            }
        }
        fallbackBuffers.push_back(std::move(fallback));
    });
    std::vector<std::optional<MeshoptView>> compressedViews;
    Each(root, "bufferViews", 65536, [&](auto &n) {
        Object(n, {"name", "buffer", "byteOffset", "byteLength", "byteStride", "target", "extensions"});
        Integer(Need(n, "buffer"), 4095);
        const auto length = Integer(Need(n, "byteLength"), SourceByteLimit);
        Require(length > 0, "empty buffer view");
        IntField(n, "byteOffset", SourceByteLimit);
        size_t stride = 0;
        if (auto s = Get(n, "byteStride"))
        {
            stride = size_t(Integer(*s, 252));
            Require(stride >= 4 && stride % 4 == 0,
                    "bufferView byteStride requires 4..252, multiple of 4");
        }
        if (auto t = Get(n, "target"))
        {
            auto target = Integer(*t);
            Require(target == 34962 || target == 34963, "unsupported bufferView target");
        }
        std::optional<MeshoptView> compressed;
        if (const auto extensions = Get(n, "extensions"))
        {
            const auto [value, khr] = meshopt(*extensions);
            if (value)
                compressed = MeshoptSemantics(*value, khr, required.count(khr ? KhrMeshopt : ExtMeshopt),
                                               size_t(length), stride);
        }
        compressedViews.push_back(compressed);
    });
    Each(root, "accessors", 65536, [](auto &n) {
        Object(n, {"name", "bufferView", "byteOffset", "componentType", "normalized", "count",
                   "type", "min", "max", "sparse"});
        IntField(n, "bufferView", 65535);
        Require(!Get(n, "byteOffset") || Get(n, "bufferView"),
                "accessor byteOffset requires a base bufferView");
        IntField(n, "byteOffset", SourceByteLimit);
        auto count = Integer(Need(n, "count"), 3000000);
        Require(count > 0, "empty accessor");
        auto type = Text(Need(n, "type"));
        size_t shape = type == "SCALAR" ? 1
                       : type == "VEC2" ? 2
                       : type == "VEC3" ? 3
                       : type == "VEC4" ? 4
                       : type == "MAT4" ? 16
                                        : 0;
        Require(shape, "unsupported accessor shape");
        Require(shape == 1 || count <= 1000000, "accessor vector count exceeds 1 million vertices");
        auto component = Integer(Need(n, "componentType"));
        Require(component == 5120 || component == 5121 || component == 5122 || component == 5123 ||
                    component == 5125 || component == 5126,
                "unsupported accessor component type");
        if (auto v = Get(n, "normalized"))
        {
            Boolean(*v);
            Require(!v->u.boolean || component == 5120 || component == 5121 || component == 5122 ||
                        component == 5123,
                    "invalid normalized component type");
        }
        VecField(n, "min", shape);
        VecField(n, "max", shape);
        if (const auto sparse = Get(n, "sparse"))
        {
            Object(*sparse, {"count", "indices", "values"});
            Require(Get(*sparse, "count") && Get(*sparse, "indices") && Get(*sparse, "values"),
                    "sparse accessor requires count, indices and values");
            Require(Integer(Need(*sparse, "count"), count) > 0, "sparse accessor has no overrides");
            const auto &indices = Need(*sparse, "indices");
            Object(indices, {"bufferView", "byteOffset", "componentType"});
            Integer(Need(indices, "bufferView"), 65535);
            IntField(indices, "byteOffset", SourceByteLimit);
            const auto indexType = Integer(Need(indices, "componentType"));
            Require(indexType == 5121 || indexType == 5123 || indexType == 5125,
                    "sparse indices must use unsigned BYTE, SHORT or INT");
            const auto &values = Need(*sparse, "values");
            Object(values, {"bufferView", "byteOffset"});
            Integer(Need(values, "bufferView"), 65535);
            IntField(values, "byteOffset", SourceByteLimit);
        }
    });
    Each(root, "samplers", 4096, [](auto &n) {
        Object(n, {"name", "minFilter", "magFilter", "wrapS", "wrapT"});
        for (auto key : {"minFilter", "magFilter", "wrapS", "wrapT"})
            IntField(n, key);
    });
    const bool webPRequired = required.count(WebPExtension) != 0;
    const bool basisRequired = required.count(BasisExtension) != 0;
    std::vector<int> webPImages, basisImages;
    Each(root, "textures", 4096, [&](auto &n) {
        Object(n, {"name", "sampler", "source", "extensions"});
        const auto source = Get(n, "source");
        if (source)
            Integer(*source, 1023);
        IntField(n, "sampler", 4095);
        int webp = -1, basis = -1;
        if (const auto extensions = Get(n, "extensions"))
        {
            Object(*extensions, {WebPExtension, BasisExtension});
            const auto image = [&](const char *name) -> int {
                if (const auto selection = Get(*extensions, name))
                {
                    Require(used.count(name), std::string("undeclared ") + name);
                    Object(*selection, {"source"});
                    return int(Integer(Need(*selection, "source"), 1023));
                }
                return -1;
            };
            webp = image(WebPExtension);
            basis = image(BasisExtension);
        }
        Require(source || (webp >= 0 && webPRequired) || (basis >= 0 && basisRequired),
                "texture requires a core source or a required extension source");
        Require(basis < 0 || webp < 0 || !basisRequired || !webPRequired,
                "texture cannot select two required alternative encodings");
        webPImages.push_back(webp);
        basisImages.push_back(basis);
    });
    Each(root, "images", 1024, [](auto &n) {
        Object(n, {"name", "bufferView", "mimeType", "uri"});
        const auto bufferView = Get(n, "bufferView");
        const auto uri = Get(n, "uri");
        Require(bool(uri) != bool(bufferView), "image requires exactly one of uri and bufferView");
        if (bufferView)
        {
            Integer(*bufferView, 65535);
            Need(n, "mimeType");
        }
        if (uri)
            Require(!Text(*uri).empty(), "image URI is empty");
        if (const auto field = Get(n, "mimeType"))
        {
            const auto mime = Text(*field);
            Require(mime == "image/png" || mime == "image/jpeg" || mime == "image/webp" || mime == "image/ktx2",
                    "image MIME must be PNG, JPEG, WebP or KTX2");
        }
    });
    std::vector<MaterialSemantics> materialSemantics;
    Each(root, "materials", 4096, [&](auto &n) {
        MaterialSemantics material;
        const auto textureInfo = [&](const JSON &parent, const char *key, MaterialTexture role) {
            if (auto texture = Get(parent, key))
                material.Textures[unsigned(role)] = TextureInfo(*texture, used, role);
        };
        Object(n, {"name", "pbrMetallicRoughness", "normalTexture", "occlusionTexture",
                   "emissiveTexture", "emissiveFactor", "alphaMode", "alphaCutoff", "doubleSided",
                   "extensions"});
        if (auto p = Get(n, "pbrMetallicRoughness"))
        {
            Object(*p, {"baseColorFactor", "baseColorTexture", "metallicFactor", "roughnessFactor",
                        "metallicRoughnessTexture"});
            VecField(*p, "baseColorFactor", 4);
            NumField(*p, "metallicFactor");
            NumField(*p, "roughnessFactor");
            textureInfo(*p, "baseColorTexture", MaterialTexture::BaseColor);
            textureInfo(*p, "metallicRoughnessTexture", MaterialTexture::MetallicRoughness);
        }
        textureInfo(n, "normalTexture", MaterialTexture::Normal);
        textureInfo(n, "occlusionTexture", MaterialTexture::Occlusion);
        textureInfo(n, "emissiveTexture", MaterialTexture::Emissive);
        VecField(n, "emissiveFactor", 3);
        NumField(n, "alphaCutoff");
        if (auto v = Get(n, "doubleSided"))
            Boolean(*v);
        if (auto v = Get(n, "alphaMode"))
        {
            auto mode = Text(*v);
            Require(mode == "OPAQUE" || mode == "MASK" || mode == "BLEND", "invalid alphaMode");
        }
        if (auto ex = Get(n, "extensions"))
        {
            Object(*ex, {"KHR_materials_unlit", "KHR_materials_emissive_strength",
                         "KHR_materials_ior", SpecularExtension, ClearcoatExtension, TransmissionExtension,
                         VolumeExtension, DispersionExtension, AnisotropyExtension, DiffuseTransmissionExtension, SheenExtension,
                         IridescenceExtension});
            auto unlit = Get(*ex, "KHR_materials_unlit");
            if (unlit)
            {
                Require(used.count("KHR_materials_unlit"), "undeclared KHR_materials_unlit");
                Require(unlit->type == TG3JSON_OBJECT && unlit->u.object.count == 0,
                        "KHR_materials_unlit must be an empty object");
                material.Model = MaterialModel::Unlit;
            }
            if (auto emission = Get(*ex, "KHR_materials_emissive_strength"))
            {
                Require(used.count("KHR_materials_emissive_strength"),
                        "undeclared KHR_materials_emissive_strength");
                Require(!unlit, "KHR_materials_emissive_strength cannot be combined with unlit");
                Object(*emission, {"emissiveStrength"});
                if (auto value = Get(*emission, "emissiveStrength"))
                {
                    const auto strength = Number(*value);
                    Require(strength >= 0 && strength <= MaterialDefinition::MaxEmissiveStrength,
                            "KHR_materials_emissive_strength is outside Hazel's supported range [0, 1000]");
                    material.EmissiveStrength = float(strength);
                }
            }
            if (auto dielectric = Get(*ex, "KHR_materials_ior"))
            {
                Require(used.count("KHR_materials_ior"), "undeclared KHR_materials_ior");
                Require(!unlit, "KHR_materials_ior cannot be combined with unlit");
                Object(*dielectric, {"ior"});
                if (auto value = Get(*dielectric, "ior"))
                {
                    const auto ior = Number(*value);
                    Require(ior == 0 || (ior >= 1 && ior <= MaterialDefinition::MaxIOR),
                            "KHR_materials_ior requires zero or a value in [1, 1000000]");
                    material.IndexOfRefraction = float(ior);
                }
            }
            if (auto specular = Get(*ex, SpecularExtension))
            {
                Require(used.count(SpecularExtension), "undeclared KHR_materials_specular");
                Require(!unlit, "KHR_materials_specular cannot be combined with unlit");
                Object(*specular, {"specularFactor", "specularColorFactor",
                                   "specularTexture", "specularColorTexture"});
                textureInfo(*specular, "specularTexture", MaterialTexture::SpecularWeight);
                textureInfo(*specular, "specularColorTexture", MaterialTexture::SpecularColor);
                if (auto strength = Get(*specular, "specularFactor"))
                {
                    const auto factor = Number(*strength);
                    Require(factor >= 0 && factor <= 1, "KHR_materials_specular factor requires [0, 1]");
                    material.SpecularFactor = float(factor);
                }
                if (auto color = Get(*specular, "specularColorFactor"))
                {
                    Vector(*color, 3);
                    for (int channel = 0; channel < 3; ++channel)
                    {
                        const auto factor = Number(color->u.array.items[channel]);
                        Require(factor >= 0 && factor <= MaterialDefinition::MaxSpecularColor,
                                "KHR_materials_specular color factor is outside Hazel's supported range");
                        material.SpecularColorFactor[channel] = float(factor);
                    }
                }
            }
            if (auto coat = Get(*ex, ClearcoatExtension))
            {
                Require(used.count(ClearcoatExtension), "undeclared KHR_materials_clearcoat");
                Require(!unlit, "KHR_materials_clearcoat cannot be combined with unlit");
                Object(*coat, {"clearcoatFactor", "clearcoatRoughnessFactor", "clearcoatTexture",
                               "clearcoatRoughnessTexture", "clearcoatNormalTexture"});
                textureInfo(*coat, "clearcoatTexture", MaterialTexture::ClearcoatWeight);
                textureInfo(*coat, "clearcoatRoughnessTexture", MaterialTexture::ClearcoatRoughness);
                textureInfo(*coat, "clearcoatNormalTexture", MaterialTexture::ClearcoatNormal);
                if (const auto normal = Get(*coat, "clearcoatNormalTexture"))
                    if (const auto scale = Get(*normal, "scale"))
                        material.ClearcoatNormalScale = float(Number(*scale));
                const auto factor = [&](const char* name) {
                    const auto field = Get(*coat, name);
                    const double value = field ? Number(*field) : 0;
                    Require(value >= 0 && value <= 1,
                            std::string("KHR_materials_clearcoat ") + name + " requires [0, 1]");
                    return float(value);
                };
                material.ClearcoatFactor = factor("clearcoatFactor");
                material.ClearcoatRoughness = factor("clearcoatRoughnessFactor");
            }
            if (auto anisotropy = Get(*ex, AnisotropyExtension))
            {
                Require(used.count(AnisotropyExtension), "undeclared KHR_materials_anisotropy");
                Require(!unlit, "KHR_materials_anisotropy cannot be combined with unlit");
                Object(*anisotropy, {"anisotropyStrength", "anisotropyRotation", "anisotropyTexture"});
                textureInfo(*anisotropy, "anisotropyTexture", MaterialTexture::Anisotropy);
                material.Anisotropy = true;
                if (const auto strength = Get(*anisotropy, "anisotropyStrength"))
                {
                    const auto value = Number(*strength);
                    Require(value >= 0 && value <= 1, "Anisotropy strength requires [0, 1]");
                    material.AnisotropyStrength = float(value);
                }
                if (const auto rotation = Get(*anisotropy, "anisotropyRotation"))
                {
                    const auto value = Number(*rotation);
                    Require(std::abs(value) <= std::numeric_limits<float>::max(),
                            "Anisotropy rotation exceeds FP32");
                    material.AnisotropyRotation = float(value);
                }
            }
            if (const auto diffuse = Get(*ex, DiffuseTransmissionExtension))
            {
                Require(used.count(DiffuseTransmissionExtension), "undeclared KHR_materials_diffuse_transmission");
                Require(!unlit, "KHR_materials_diffuse_transmission cannot be combined with unlit");
                Object(*diffuse, {"diffuseTransmissionFactor", "diffuseTransmissionTexture",
                                  "diffuseTransmissionColorFactor", "diffuseTransmissionColorTexture"});
                textureInfo(*diffuse, "diffuseTransmissionTexture", MaterialTexture::DiffuseTransmissionWeight);
                textureInfo(*diffuse, "diffuseTransmissionColorTexture", MaterialTexture::DiffuseTransmissionColor);
                if (const auto field = Get(*diffuse, "diffuseTransmissionFactor"))
                {
                    const auto value = Number(*field);
                    Require(value >= 0 && value <= 1, "diffuseTransmissionFactor requires [0, 1]");
                    material.DiffuseTransmissionFactor = float(value);
                }
                if (const auto color = Get(*diffuse, "diffuseTransmissionColorFactor"))
                {
                    Vector(*color, 3);
                    for (unsigned channel = 0; channel < 3; ++channel)
                    {
                        const auto value = Number(color->u.array.items[channel]);
                        Require(value >= 0 && value <= 1, "diffuseTransmissionColorFactor requires [0, 1]");
                        material.DiffuseTransmissionColor[channel] = float(value);
                    }
                }
            }
            if (const auto sheen = Get(*ex, SheenExtension))
            {
                Require(used.count(SheenExtension), "undeclared KHR_materials_sheen");
                Require(!unlit, "KHR_materials_sheen cannot be combined with unlit");
                Object(*sheen, {"sheenColorFactor", "sheenColorTexture",
                                "sheenRoughnessFactor", "sheenRoughnessTexture"});
                textureInfo(*sheen, "sheenColorTexture", MaterialTexture::SheenColor);
                textureInfo(*sheen, "sheenRoughnessTexture", MaterialTexture::SheenRoughness);
                if (const auto roughness = Get(*sheen, "sheenRoughnessFactor"))
                {
                    const auto value = Number(*roughness);
                    Require(value >= 0 && value <= 1, "sheenRoughnessFactor requires [0, 1]");
                    material.SheenRoughness = float(value);
                }
                if (const auto color = Get(*sheen, "sheenColorFactor"))
                {
                    Vector(*color, 3);
                    for (unsigned channel = 0; channel < 3; ++channel)
                    {
                        const auto value = Number(color->u.array.items[channel]);
                        Require(value >= 0 && value <= 1, "sheenColorFactor requires [0, 1]");
                        material.SheenColor[channel] = float(value);
                    }
                }
            }
            if (const auto film = Get(*ex, IridescenceExtension))
            {
                Require(used.count(IridescenceExtension), "undeclared KHR_materials_iridescence");
                Require(!unlit, "KHR_materials_iridescence cannot be combined with unlit");
                Object(*film, {"iridescenceFactor", "iridescenceTexture", "iridescenceIor",
                               "iridescenceThicknessMinimum", "iridescenceThicknessMaximum", "iridescenceThicknessTexture"});
                textureInfo(*film, "iridescenceTexture", MaterialTexture::IridescenceWeight);
                textureInfo(*film, "iridescenceThicknessTexture", MaterialTexture::IridescenceThickness);
                const auto read = [&](const char* key, float& destination, double minimum, double maximum) {
                    if (const auto field = Get(*film, key))
                    {
                        const auto value = Number(*field);
                        Require(value >= minimum && value <= maximum, key);
                        destination = float(value);
                    }
                };
                constexpr double maximum = std::numeric_limits<float>::max();
                read("iridescenceFactor", material.IridescenceFactor, 0, 1);
                read("iridescenceIor", material.IridescenceIOR, 1, maximum);
                read("iridescenceThicknessMinimum", material.IridescenceThicknessMinimum, 0, maximum);
                read("iridescenceThicknessMaximum", material.IridescenceThicknessMaximum, 0, maximum);
            }
            if (auto transmission = Get(*ex, TransmissionExtension))
            {
                Require(used.count(TransmissionExtension), "undeclared KHR_materials_transmission");
                Require(!unlit, "KHR_materials_transmission cannot be combined with unlit");
                Object(*transmission, {"transmissionFactor", "transmissionTexture"});
                textureInfo(*transmission, "transmissionTexture", MaterialTexture::Transmission);
                if (const auto field = Get(*transmission, "transmissionFactor"))
                {
                    const double value = Number(*field);
                    Require(value >= 0 && value <= 1, "transmissionFactor requires [0, 1]");
                    material.TransmissionFactor = float(value);
                }
            }
            if (const auto volume = Get(*ex, VolumeExtension))
            {
                Require(used.count(VolumeExtension), "undeclared KHR_materials_volume");
                Require(Get(*ex, TransmissionExtension) && !unlit,
                        "KHR_materials_volume requires KHR_materials_transmission on the same material");
                Object(*volume, {"thicknessFactor", "thicknessTexture", "attenuationColor", "attenuationDistance"});
                textureInfo(*volume, "thicknessTexture", MaterialTexture::Thickness);
                if (const auto field = Get(*volume, "thicknessFactor"))
                {
                    const auto value = Number(*field);
                    Require(value >= 0 && value <= std::numeric_limits<float>::max(), "Invalid volume thicknessFactor");
                    material.ThicknessFactor = float(value);
                }
                if (const auto field = Get(*volume, "attenuationDistance"))
                {
                    const auto value = Number(*field);
                    Require(value > 0 && value <= std::numeric_limits<float>::max() && float(value) > 0,
                            "Invalid volume attenuationDistance");
                    material.AttenuationDistance = float(value);
                }
                if (const auto color = Get(*volume, "attenuationColor"))
                {
                    Array(*color, 3);
                    Require(color->u.array.count == 3, "attenuationColor requires three components");
                    for (unsigned channel = 0; channel < 3; ++channel)
                    {
                        const auto value = Number(color->u.array.items[channel]);
                        Require(value >= 0 && value <= 1, "attenuationColor components require [0, 1]");
                        material.AttenuationColor[channel] = float(value);
                    }
                }
            }
            if (const auto dispersion = Get(*ex, DispersionExtension))
            {
                Require(used.count(DispersionExtension), "undeclared KHR_materials_dispersion");
                Require(Get(*ex, VolumeExtension) && !unlit,
                        "KHR_materials_dispersion requires KHR_materials_volume on the same material");
                Object(*dispersion, {"dispersion"});
                if (const auto field = Get(*dispersion, "dispersion"))
                {
                    const auto value = Number(*field);
                    Require(value >= 0 && value <= std::numeric_limits<float>::max(), "Invalid dispersion");
                    material.Dispersion = float(value);
                }
            }
        }
        if (const auto alpha = Get(n, "alphaMode"))
            Require(Text(*alpha) != "BLEND" || material.TransmissionFactor == 0,
                    "alpha BLEND with active optical transmission is unsupported");
        materialSemantics.push_back(material);
    });
    Each(root, "meshes", 1024, [&](auto &n) {
        Object(n, {"name", "primitives"});
        auto &primitives = Need(n, "primitives");
        Array(primitives, 4096);
        Require(primitives.u.array.count > 0, "mesh has no primitives");
        for (size_t i = 0; i < primitives.u.array.count; ++i)
        {
            auto &p = primitives.u.array.items[i];
            Require(!Get(p, "targets"), "primitives[" + std::to_string(i) +
                    "].targets: unsupported capability; morph target deformation is deferred");
            Object(p, {"attributes", "indices", "material", "mode", "extensions"});
            if (const auto extensions = Get(p, "extensions"))
            {
                Object(*extensions, {VariantsExtension});
                if (const auto variants = Get(*extensions, VariantsExtension))
                {
                    Require(variantCount, "KHR_materials_variants requires root variant declarations");
                    Object(*variants, {"mappings"});
                    const auto &mappings = Need(*variants, "mappings");
                    Array(mappings, 4096);
                    Require(mappings.u.array.count, "KHR_materials_variants requires primitive mappings");
                    std::set<size_t> mapped;
                    Each(*variants, "mappings", 4096, [&](const auto &mapping) {
                        Object(mapping, {"material", "variants"});
                        const auto material = Integer(Need(mapping, "material"), 4095);
                        Require(material < materialSemantics.size(), "variant material index out of range");
                        const auto &list = Need(mapping, "variants");
                        Array(list, variantCount);
                        Require(list.u.array.count, "mapping needs one or more variant indices");
                        Each(mapping, "variants", variantCount, [&](const auto &index) {
                            Require(mapped.insert(size_t(Integer(index, variantCount - 1))).second,
                                    "variant appears in more than one primitive mapping");
                        });
                    });
                }
            }
            if (auto mode = Get(p, "mode"))
                Require(Integer(*mode, 6) >= 4,
                        "primitives[" + std::to_string(i) +
                            "].mode: unsupported topology; points and lines require a different draw path");
            IntField(p, "indices", 65535);
            IntField(p, "material", 4095);
            auto &a = Need(p, "attributes");
            Object(a, {"POSITION", "NORMAL", "TANGENT", "TEXCOORD_0", "TEXCOORD_1", "COLOR_0",
                       "JOINTS_0", "WEIGHTS_0", "JOINTS_1", "WEIGHTS_1"});
            for (auto key : {"JOINTS_0", "WEIGHTS_0", "JOINTS_1", "WEIGHTS_1"})
                IntField(a, key, 65535);
            Integer(Need(a, "POSITION"), 65535);
            for (auto key : {"NORMAL", "TANGENT", "TEXCOORD_0", "TEXCOORD_1", "COLOR_0"})
                IntField(a, key, 65535);
        }
    });
    Each(root, "nodes", 10000, [](auto &n) {
        Object(n, {"name", "mesh", "children", "translation", "rotation", "scale", "matrix", "skin"});
        IntField(n, "skin", 0);
        IntField(n, "mesh", 1023);
        if (auto children = Get(n, "children"))
        {
            Array(*children, 10000);
            for (size_t i = 0; i < children->u.array.count; ++i)
                Integer(children->u.array.items[i], 9999);
        }
        VecField(n, "translation", 3);
        VecField(n, "rotation", 4);
        VecField(n, "scale", 3);
        VecField(n, "matrix", 16);
        Require(!Get(n, "matrix") ||
                    (!Get(n, "translation") && !Get(n, "rotation") && !Get(n, "scale")),
                "node cannot combine matrix with TRS");
    });
    Each(root, "scenes", 10000, [](auto &n) {
        Object(n, {"name", "nodes"});
        auto &nodes = Need(n, "nodes");
        Array(nodes, 10000);
        for (size_t i = 0; i < nodes.u.array.count; ++i)
            Integer(nodes.u.array.items[i], 9999);
    });
    return {std::move(materialSemantics), meshQuantization, std::move(webPImages), webPRequired,
            std::move(basisImages), basisRequired,
            std::move(compressedViews), std::move(fallbackBuffers), hasAnimation, hasSkin, variantCount != 0};
}
} // namespace Hazel::Import::GLBPrivate
