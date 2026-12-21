#pragma once
#include "AssetData.h"
#include "Hazel/Animation/SkeletalAnimation.h"
#include <glm/glm.hpp>
#include <vector>
#include <mutex>
namespace Hazel
{
// CPU-only mesh-local, right handed, +Y up, metres. UV origin is top left.
struct MeshVertex
{
    glm::vec3 Position{}, Normal{0, 0, 1};
    glm::vec4 Tangent{1, 0, 0, 1};
    glm::vec2 UV{};
    glm::vec4 Color{1}; // linear RGB, straight alpha
    glm::vec2 UV1{0};
    glm::uvec4 Joints{0};
    glm::vec4 Weights{0};
};
enum MeshAttribute : uint32_t
{
    MeshUV0 = 1, MeshColor0 = 2, MeshUV1 = 4, MeshTangentUV1 = 8
};
constexpr uint32_t MeshUVSet(unsigned set) { return set == 0 ? MeshUV0 : MeshUV1; }
struct MeshBounds
{
    glm::vec3 Min{}, Max{};
    bool operator==(const MeshBounds &b) const
    {
        return Min == b.Min && Max == b.Max;
    }
};
struct MeshPrimitive
{
    uint64_t Slot = 0;
    uint32_t FirstIndex = 0, IndexCount = 0, Attributes = 0;
    MeshBounds Bounds;
};
struct GeometryData
{
    uint64_t Mesh = 0;
    std::vector<MeshVertex> Vertices;
    std::vector<uint32_t> Indices;
    std::vector<MeshPrimitive> Primitives;
    MeshBounds Bounds;
    std::string SkeletalBytes;
    std::shared_ptr<const SkeletalAnimation> Skeleton;
    SkeletalClipLibrary Clips;
    void LoadSkeletalPayload();
    void UpdateBounds();
    void Validate() const;
};
// Immutable, mesh-local presentation data. CPU geometry is materialized only
// for exact placement proofs, CPU consumers and independent diagnostics.
struct SkinEnvelope
{
    explicit SkinEnvelope(const GeometryData& source);
    const GeometryData* Source;
    std::shared_ptr<const SkeletalAnimation> Rig;
    std::vector<std::vector<std::pair<unsigned, MeshBounds>>> Sections;
    float WeightError = 0;
};
struct SkinPose
{
    SkinPose(std::shared_ptr<const SkinEnvelope> envelope, const std::vector<glm::mat4>& model);
    std::shared_ptr<const SkinEnvelope> Envelope;
    std::vector<glm::mat4> Palette;
    std::vector<MeshBounds> Sections;
    MeshBounds Bounds;
    std::shared_ptr<const GeometryData> CPU(const GeometryData& source) const;
private:
    mutable std::once_flag m_Once;
    mutable std::shared_ptr<const GeometryData> m_CPU;
};
constexpr size_t GeometryByteLimit = 116 * 1024 * 1024;
// Checked little-endian scalar fields. Version 2 appends secondary UVs to each vertex.
std::string EncodeGeometry(const GeometryData &data);
GeometryData DecodeGeometry(std::string_view bytes);
GeometryData DeformGeometry(const GeometryData &source, const std::vector<glm::mat4> &pose);
GeometryData ReadGeometry(const std::filesystem::path &file);
} // namespace Hazel
