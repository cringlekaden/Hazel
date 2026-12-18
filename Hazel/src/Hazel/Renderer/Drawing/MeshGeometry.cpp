#include "hzpch.h"
#include "Hazel/Renderer/Drawing/MeshGeometry.h"
#include "Hazel/Renderer/Scene/SceneSubmission.h"
namespace Hazel
{
MeshGeometry::MeshGeometry(const GeometryData &data, const GeometryData *previous, bool deformed)
{
    static const bool traceUploads = std::getenv("HAZEL_POSE_UPLOAD_TRACE") != nullptr;
    using Clock = std::chrono::steady_clock;
    const auto start = deformed && traceUploads ? Clock::now() : Clock::time_point{};
    if (!deformed)
        data.Validate();
    if (previous && previous->Vertices.size() != data.Vertices.size())
        throw std::runtime_error("Skeletal motion vertex topology changed");
    std::vector<float> packed;
    packed.reserve(data.Vertices.size() * VertexStride / sizeof(float));
    for (auto &v : data.Vertices)
    {
        for (int i = 0; i < 3; ++i)
            packed.push_back(v.Position[i]);
        // MotionPBR uses the normal slot for previous mesh-local positions.
        const auto &auxiliary = previous ? previous->Vertices[&v - data.Vertices.data()].Position : v.Normal;
        for (int i = 0; i < 3; ++i)
            packed.push_back(auxiliary[i]);
        for (int i = 0; i < 4; ++i)
            packed.push_back(v.Tangent[i]);
        for (int i = 0; i < 2; ++i)
            packed.push_back(v.UV[i]);
        for (int i = 0; i < 4; ++i)
            packed.push_back(v.Color[i]);
        for (int i = 0; i < 2; ++i)
            packed.push_back(v.UV1[i]);
    }
    m_Vertices = VertexArray::Create();
    auto buffer = VertexBuffer::Create(packed.data(), uint32_t(packed.size() * sizeof(float)));
    buffer->SetLayout({{ShaderDataType::Float3, "Position"},
                       {ShaderDataType::Float3, "Normal"},
                       {ShaderDataType::Float4, "Tangent"},
                       {ShaderDataType::Float2, "UV0"},
                       {ShaderDataType::Float4, "Color0"},
                       {ShaderDataType::Float2, "UV1"}});
    m_Vertices->AddVertexBuffer(buffer);
    auto indices = data.Indices;
    m_Vertices->SetIndexBuffer(IndexBuffer::Create(indices.data(), uint32_t(indices.size())));
    if (deformed && traceUploads)
        std::printf("POSE_UPLOAD bytes=%zu buffers=2 previous=%d us=%.3f\n",
                    packed.size()*sizeof(float) + indices.size()*sizeof(uint32_t),int(previous != nullptr),
                    std::chrono::duration<double,std::micro>(Clock::now()-start).count());
}

PosedMeshBuffers::PosedMeshBuffers(const SubmittedMesh& draw)
    : m_Actor(draw.Identity), m_Source(draw.Geometry), m_Current(draw.Posed) {}

Ref<MeshGeometry> PosedMeshBuffers::Resolve(const SubmittedMesh& draw, bool motion)
{
    const auto previous = motion ? draw.PreviousPose : nullptr;
    if (draw.Identity != m_Actor || draw.Geometry != m_Source || draw.Posed != m_Current)
        return CreateRef<MeshGeometry>(draw.GeometryForDraw(),motion ? draw.PriorGeometry() : nullptr,true);
    if (!previous)
    {
        if (!m_Raster) m_Raster = CreateRef<MeshGeometry>(draw.GeometryForDraw(),nullptr,true);
        return m_Raster;
    }
    if (!m_Motion || previous != m_Previous)
    {
        m_Motion = CreateRef<MeshGeometry>(draw.GeometryForDraw(),draw.PriorGeometry(),true);
        m_Previous = previous;
    }
    return m_Motion;
}
}
