#pragma once
#include "Hazel/Assets/Geometry.h"
#include "Hazel/Assets/Material.h"
#include "Hazel/Assets/CookedTexture.h"
#include <cstddef>
#include <functional>
#include <optional>
namespace Hazel::Import
{
// Retained decoded texels are budgeted independently from parser and decoder scratch.
inline constexpr std::size_t MaxImportedImageBytes = 256 * 1024 * 1024;
inline constexpr std::size_t MaxImportedPayloadBytes = 320 * 1024 * 1024;

// Format-independent producer boundary: owned CPU values, no parser handles/GL.
struct ImportedImageData
{
    std::string SourceKey, Name;
    TextureImage Pixels;
    std::optional<CookedTexture> Cooked = std::nullopt;
    size_t PayloadBytes() const;
};
struct ImportedMaterialData
{
    std::string SourceKey;
    MaterialDefinition Values;
    bool Anisotropy = false; // Source extension requires an authored or generated tangent frame.
    std::array<int, MaterialTextureCount> Images = [] {
        std::array<int, MaterialTextureCount> images;
        images.fill(-1);
        return images;
    }();
};
struct ImportedPrimitiveData
{
    std::string SourceKey;
    std::vector<MeshVertex> Vertices;
    std::vector<uint32_t> Indices;
    int Material = -1;
    bool Normals = false, Tangents = false, UV0 = false, Color0 = false, UV1 = false;
};
struct ImportedMeshData
{
    std::string SourceKey, Name;
    std::vector<ImportedPrimitiveData> Primitives;
    std::string SkeletalBytes;
};
struct ImportedNodeData
{
    std::string SourceKey, Name;
    glm::vec3 Translation{}, Rotation{}, Scale{1}; // exact representable signed TRS
    int Mesh = -1;
    bool AnimatedMesh = false;
    std::vector<int> Children;
};
struct ImportedSceneData
{
    std::string ClipLibrary;
    std::string Adapter;      // actual parser/adapter revision, producer provenance only
    std::string SourceNotice; // Owned original copyright/attribution, not a parser view.
    std::vector<ImportedImageData> Images;
    std::vector<ImportedMaterialData> Materials;
    std::vector<ImportedMeshData> Meshes;
    std::vector<ImportedNodeData> Nodes;
    std::vector<int> Roots;
};
using Cancel = std::function<bool()>;
void CheckCancelled(const Cancel &cancel);
// Each adapter owns byte acquisition/format parsing and releases all parser memory
// before returning. The same common validator/cooker accepts other adapters later.
ImportedSceneData ReadGLB(std::string_view bytes, int scene, const Cancel &cancel = {});
void ValidateImported(const ImportedSceneData &data);
GeometryData CookMesh(const ImportedMeshData &mesh,
                      const std::vector<ImportedMaterialData> &materials, uint64_t id,
                      const std::vector<uint64_t> &slots, const Cancel &cancel = {});
std::string CookImage(const ImportedImageData &image);
} // namespace Hazel::Import
