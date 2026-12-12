#pragma once
#include "Hazel/Assets/Geometry.h"
#include "Hazel/Renderer/Resources/VertexArray.h"
namespace Hazel
{
// Renderer realization of one accepted CPU mesh. No importer or authored state.
class MeshGeometry
{
  public:
    static constexpr size_t VertexStride = 18 * sizeof(float);
    explicit MeshGeometry(const GeometryData &data, const GeometryData *previous = nullptr,
                          bool deformed = false);
    const Ref<VertexArray> &Vertices() const
    {
        return m_Vertices;
    }

  private:
    Ref<VertexArray> m_Vertices;
};
// Copies of one collected draw share ordinary packing. Temporal packets also key the
// auxiliary vertex channel by their view's last successfully presented deformation.
struct SubmittedMesh;
struct MeshAsset;
class PosedMeshBuffers
{
public:
    explicit PosedMeshBuffers(const SubmittedMesh& draw);
    Ref<MeshGeometry> Resolve(const SubmittedMesh& draw, bool motion);
private:
    uint64_t m_Actor;
    Ref<const MeshAsset> m_Source;
    Ref<const GeometryData> m_Current, m_Previous;
    Ref<MeshGeometry> m_Raster, m_Motion;
};
} // namespace Hazel
