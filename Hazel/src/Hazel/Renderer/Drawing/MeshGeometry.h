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
    explicit MeshGeometry(const GeometryData &data);
    const Ref<VertexArray> &Vertices() const
    {
        return m_Vertices;
    }

  private:
    Ref<VertexArray> m_Vertices;
};
} // namespace Hazel
