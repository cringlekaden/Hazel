#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Hazel::Import::GLBPrivate
{
inline constexpr char ExtMeshopt[] = "EXT_meshopt_compression";
inline constexpr char KhrMeshopt[] = "KHR_meshopt_compression";

enum class MeshoptMode { Attributes, Triangles, Indices };
enum class MeshoptFilter { None, Octahedral, Quaternion, Exponential, Color };
struct MeshoptView
{
    unsigned Buffer = 0;
    size_t Offset = 0, Length = 0, Stride = 0, Count = 0;
    MeshoptMode Mode = MeshoptMode::Attributes;
    MeshoptFilter Filter = MeshoptFilter::None;
    bool Khronos = false, Required = false;

    const char *Extension() const { return Khronos ? KhrMeshopt : ExtMeshopt; }
};
std::vector<uint8_t> DecodeMeshopt(const MeshoptView &view, const uint8_t *source);
}
