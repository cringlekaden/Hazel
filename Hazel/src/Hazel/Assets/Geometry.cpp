#include "hzpch.h"
#include <set>
#include <map>
#include "Geometry.h"
#include <cmath>
#include <cstring>
#include <algorithm>
#include <limits>
#include <glm/gtc/matrix_inverse.hpp>
namespace Hazel
{
namespace
{
void Require(bool yes, const char *why)
{
    if (!yes)
        throw std::runtime_error(why);
}
bool Near(float x, float y)
{
    return std::abs(x - y) <= .0001f;
}
MeshBounds Bounds(const GeometryData &d, const MeshPrimitive &p, bool *validTriangles = nullptr)
{
    Require(p.IndexCount && (!validTriangles || p.IndexCount % 3 == 0) &&
                p.FirstIndex <= d.Indices.size() &&
                p.IndexCount <= d.Indices.size() - p.FirstIndex,
            "Primitive index range is invalid");
    MeshBounds b;
    b.Min = glm::vec3(std::numeric_limits<float>::max());
    b.Max = -b.Min;
    auto include = [&](size_t i) {
        auto index = d.Indices[i];
        Require(index < d.Vertices.size(), "Geometry vertex index is invalid");
        auto v = d.Vertices[index].Position;
        b.Min = glm::min(b.Min, v);
        b.Max = glm::max(b.Max, v);
        return v;
    };
    const size_t end = size_t(p.FirstIndex) + p.IndexCount;
    if (validTriangles)
    {
        // Validate has checked triangle alignment. Keep the original error
        // priority by checking every index and the bounds before reporting area.
        bool valid = true;
        for (size_t i = p.FirstIndex; i < end; i += 3)
        {
            const auto v0 = include(i);
            const auto v1 = include(i + 1);
            const auto v2 = include(i + 2);
            const auto cross = glm::cross(v1 - v0, v2 - v0);
            valid &= glm::dot(cross, cross) > 1e-20f;
        }
        *validTriangles = valid;
    }
    else
    {
        for (size_t i = p.FirstIndex; i < end; ++i)
            include(i);
    }
    return b;
}
void U32(std::string &b, uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        b += char(v >> (i * 8));
}
void U64(std::string &b, uint64_t v)
{
    for (int i = 0; i < 8; ++i)
        b += char(v >> (i * 8));
}
void F32(std::string &b, float f)
{
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559,
                  "IEEE754 f32 required");
    uint32_t v;
    std::memcpy(&v, &f, 4);
    U32(b, v);
}
template <int N> void Vec(std::string &b, const glm::vec<N, float> &v)
{
    for (int i = 0; i < N; ++i)
        F32(b, v[i]);
}
struct Reader
{
    std::string_view Bytes;
    size_t At = 0;
    uint64_t Integer(size_t n)
    {
        Require(At <= Bytes.size() && n <= Bytes.size() - At, "Truncated geometry field");
        uint64_t v = 0;
        for (size_t i = 0; i < n; ++i)
            v |= uint64_t(uint8_t(Bytes[At++])) << (8 * i);
        return v;
    }
    uint32_t U32()
    {
        return uint32_t(Integer(4));
    }
    uint64_t U64()
    {
        return Integer(8);
    }
    float F32()
    {
        auto v = U32();
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }
    template <int N> glm::vec<N, float> Vec()
    {
        glm::vec<N, float> v;
        for (int i = 0; i < N; ++i)
            v[i] = F32();
        return v;
    }
};
} // namespace
void GeometryData::UpdateBounds()
{
    Require(!Primitives.empty(), "Geometry needs primitives");
    for (size_t i = 0; i < Primitives.size(); ++i)
    {
        auto &p = Primitives[i];
        p.Bounds = ::Hazel::Bounds(*this, p);
        if (!i)
            Bounds = p.Bounds;
        else
        {
            Bounds.Min = glm::min(Bounds.Min, p.Bounds.Min);
            Bounds.Max = glm::max(Bounds.Max, p.Bounds.Max);
        }
    }
}
void GeometryData::Validate() const
{
    Require(Mesh && !Vertices.empty() && Vertices.size() <= 1000000 && !Indices.empty() &&
                Indices.size() <= 3000000 && !Primitives.empty() && Primitives.size() <= 4096,
            "Geometry exceeds supported mesh/count limits");
    Require(SkeletalBytes.empty() == !Skeleton, "Geometry is missing its skeletal payload");
    if (Skeleton)
        for (const auto &vertex : Vertices)
        {
            float total = 0;
            for (int i = 0; i < 4; ++i)
            {
                Require(vertex.Joints[i] < Skeleton->Info().Joints.size() &&
                    std::isfinite(vertex.Weights[i]) && vertex.Weights[i] >= 0, "Invalid cooked skin influence");
                total += vertex.Weights[i];
            }
            Require(Near(total, 1), "Cooked skin weights must sum to one");
        }
    const bool hasUV1 = std::any_of(Primitives.begin(), Primitives.end(),
        [](const MeshPrimitive &primitive) { return (primitive.Attributes & MeshUV1) != 0; });
    for (const auto &v : Vertices)
    {
        auto finite = [](auto vec) {
            for (int i = 0; i < vec.length(); ++i)
                Require(std::isfinite(vec[i]) && std::abs(vec[i]) <= 1000000,
                        "Nonfinite/excessive geometry attribute");
        };
        finite(v.Position);
        finite(v.Normal);
        finite(v.Tangent);
        finite(v.UV);
        finite(v.UV1);
        Require(hasUV1 || v.UV1 == glm::vec2(0), "Secondary UVs require a UV1 primitive");
        finite(v.Color);
        Require(Near(glm::dot(v.Normal, v.Normal), 1) &&
                    Near(glm::dot(glm::vec3(v.Tangent), glm::vec3(v.Tangent)), 1) &&
                    Near(glm::dot(v.Normal, glm::vec3(v.Tangent)), 0) &&
                    (v.Tangent.w == 1 || v.Tangent.w == -1),
                "Geometry normal/tangent basis is invalid");
        for (int i = 0; i < 4; ++i)
            Require(v.Color[i] >= 0 && v.Color[i] <= 1,
                    "Geometry vertex colors require linear 0..1 values");
    }
    std::set<uint64_t> slots;
    size_t next = 0;
    MeshBounds total;
    for (size_t i = 0; i < Primitives.size(); ++i)
    {
        const auto &p = Primitives[i];
        Require(p.Slot && slots.insert(p.Slot).second && p.FirstIndex == next && p.IndexCount &&
                    p.IndexCount % 3 == 0 &&
                    !(p.Attributes & ~(MeshUV0 | MeshColor0 | MeshUV1 | MeshTangentUV1)) &&
                    (!(p.Attributes & MeshTangentUV1) || (p.Attributes & MeshUV1)),
                "Invalid geometry primitive/slot contract");
        bool validTriangles;
        auto actual = ::Hazel::Bounds(*this, p, &validTriangles);
        Require(actual == p.Bounds, "Geometry primitive bounds disagree with vertices");
        next += p.IndexCount;
        if (!i)
            total = actual;
        else
        {
            total.Min = glm::min(total.Min, actual.Min);
            total.Max = glm::max(total.Max, actual.Max);
        }
        Require(validTriangles, "Degenerate geometry triangle is unsupported");
    }
    Require(next == Indices.size() && total == Bounds, "Geometry coverage/bounds are invalid");
}
std::string EncodeGeometry(const GeometryData &d)
{
    d.Validate();
    const bool hasUV1 = std::any_of(d.Primitives.begin(), d.Primitives.end(),
        [](const MeshPrimitive &primitive) { return (primitive.Attributes & MeshUV1) != 0; });
    const uint32_t stride = d.Skeleton ? 96 : hasUV1 ? 72 : 64;
    std::string payload;
    payload.reserve(d.Vertices.size() * stride + d.Indices.size() * 4 + d.Primitives.size() * 48);
    for (auto &v : d.Vertices)
    {
        Vec(payload, v.Position);
        Vec(payload, v.Normal);
        Vec(payload, v.Tangent);
        Vec(payload, v.UV);
        Vec(payload, v.Color);
        if (hasUV1 || d.Skeleton) Vec(payload, v.UV1);
        if (d.Skeleton)
        {
            for (int i = 0; i < 4; ++i)
            {
                payload += char(v.Joints[i]);
                payload += char(v.Joints[i] >> 8);
            }
            Vec(payload, v.Weights);
        }
    }
    for (auto i : d.Indices)
        U32(payload, i);
    for (auto &p : d.Primitives)
    {
        U64(payload, p.Slot);
        U32(payload, p.FirstIndex);
        U32(payload, p.IndexCount);
        U32(payload, p.Attributes);
        Vec(payload, p.Bounds.Min);
        Vec(payload, p.Bounds.Max);
        U32(payload, 0);
    }
    payload += d.SkeletalBytes;
    const uint64_t index = 128 + d.Vertices.size() * stride, primitive = index + d.Indices.size() * 4;
    std::string b = "HZGEOM01";
    U32(b, d.Skeleton ? 3 : hasUV1 ? 2 : 1);
    U32(b, 128);
    U64(b, d.Mesh);
    U64(b, 128);
    U64(b, index);
    U64(b, primitive);
    U32(b, uint32_t(d.Vertices.size()));
    U32(b, uint32_t(d.Indices.size()));
    U32(b, uint32_t(d.Primitives.size()));
    U32(b, stride);
    U64(b, 128 + payload.size());
    auto digest = AssetSHA256(payload.data(), payload.size());
    b.append(reinterpret_cast<const char *>(digest.data()), digest.size());
    Vec(b, d.Bounds.Min);
    Vec(b, d.Bounds.Max);
    Require(b.size() == 128, "Internal geometry header size");
    b += payload;
    Require(b.size() <= GeometryByteLimit, "Geometry artifact exceeds byte limit");
    return b;
}
GeometryData DecodeGeometry(std::string_view bytes)
{
    Require(bytes.size() >= 128 && bytes.size() <= GeometryByteLimit &&
                bytes.substr(0, 8) == "HZGEOM01",
            "Invalid/oversized geometry artifact");
    Reader r{bytes, 8};
    const auto version = r.U32();
    Require((version >= 1 && version <= 3) && r.U32() == 128, "Unsupported geometry version/header");
    const uint32_t stride = version == 3 ? 96 : version == 2 ? 72 : 64;
    GeometryData d;
    d.Mesh = r.U64();
    auto vertices = r.U64(), indices = r.U64(), primitives = r.U64();
    auto vc = r.U32(), ic = r.U32(), pc = r.U32();
    Require(r.U32() == stride && r.U64() == bytes.size(), "Invalid geometry stride/length");
    const auto end = primitives + uint64_t(pc) * 48;
    Require(vc && vc <= 1000000 && ic && ic <= 3000000 && pc && pc <= 4096 && vertices == 128 &&
                indices == 128 + uint64_t(vc) * stride && primitives == indices + uint64_t(ic) * 4 &&
                (version == 3 ? bytes.size() > end : bytes.size() == end),
            "Invalid geometry counts/offsets");
    auto digest = AssetSHA256(bytes.data() + 128, bytes.size() - 128);
    Require(std::memcmp(bytes.data() + 72, digest.data(), 32) == 0,
            "Geometry payload checksum mismatch");
    r.At = 104;
    d.Bounds.Min = r.Vec<3>();
    d.Bounds.Max = r.Vec<3>();
    // Counts, stride, section boundaries and checksum are verified above.
    // Decode the fixed-width little-endian fields without a range branch per
    // component. Never overlay the file with a potentially padded MeshVertex.
    d.Vertices.resize(vc);
    for (auto &v : d.Vertices)
    {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        float fields[18];
        const size_t bytesPerVertex = version >= 2 ? 72 : 64;
        std::memcpy(fields, bytes.data() + r.At, bytesPerVertex);
        r.At += bytesPerVertex;
        v.Position = {fields[0], fields[1], fields[2]};
        v.Normal = {fields[3], fields[4], fields[5]};
        v.Tangent = {fields[6], fields[7], fields[8], fields[9]};
        v.UV = {fields[10], fields[11]};
        v.Color = {fields[12], fields[13], fields[14], fields[15]};
        if (version >= 2) v.UV1 = {fields[16], fields[17]};
#else
        v.Position = r.Vec<3>();
        v.Normal = r.Vec<3>();
        v.Tangent = r.Vec<4>();
        v.UV = r.Vec<2>();
        v.Color = r.Vec<4>();
        if (version >= 2) v.UV1 = r.Vec<2>();
#endif
        if (version == 3)
        {
            for (int i = 0; i < 4; ++i)
                v.Joints[i] = uint32_t(r.Integer(2));
            v.Weights = r.Vec<4>();
        }
    }
    d.Indices.resize(ic);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    std::memcpy(d.Indices.data(), bytes.data() + r.At, ic * sizeof(uint32_t));
    r.At += ic * sizeof(uint32_t);
#else
    for (auto &i : d.Indices)
        i = r.U32();
#endif
    d.Primitives.resize(pc);
    for (auto &p : d.Primitives)
    {
        p.Slot = r.U64();
        p.FirstIndex = r.U32();
        p.IndexCount = r.U32();
        p.Attributes = r.U32();
        Require(version >= 2 || !(p.Attributes & (MeshUV1 | MeshTangentUV1)),
                "Secondary UVs require geometry version 2");
        p.Bounds.Min = r.Vec<3>();
        p.Bounds.Max = r.Vec<3>();
        Require(!r.U32(), "Unknown geometry primitive fields");
    }
    if (version == 3)
    {
        Require(bytes.size() - r.At <= SkeletalPayloadLimit, "Skeletal artifact exceeds byte budget");
        d.SkeletalBytes = bytes.substr(r.At);
        d.LoadSkeletalPayload();
    }
    d.Validate();
    return d;
}
void GeometryData::LoadSkeletalPayload()
{
    if (SkeletalBytes.empty())
    {
        Skeleton.reset();
        Clips.clear();
        return;
    }
    Clips = DecodeSkeletalLibrary(SkeletalBytes);
    Skeleton = Clips.front().Animation;
}
static std::vector<glm::mat4> SkinPalette(const SkeletalAnimation& rig, const std::vector<glm::mat4>& pose)
{
    Require(pose.size() == rig.Info().Tracks, "Geometry and skeletal pose are incompatible");
    std::vector<glm::mat4> palette;
    palette.reserve(rig.Info().Joints.size());
    for (const auto& joint : rig.Info().Joints)
    {
        const auto matrix = pose.at(joint.Track) * joint.InverseBind;
        for (int c=0;c<4;++c) for (int r=0;r<4;++r)
            Require(std::isfinite(matrix[c][r]), "Nonfinite skin palette");
        palette.push_back(matrix);
    }
    return palette;
}

SkinEnvelope::SkinEnvelope(const GeometryData& source) : Source(&source), Rig(source.Skeleton)
{
    source.Validate();
    Require(bool(Rig), "Skin bounds require a rig");
    for (const auto& part : source.Primitives)
    {
        std::map<unsigned,MeshBounds> boxes;
        for (unsigned k=0;k<part.IndexCount;++k)
        {
            const auto& v=source.Vertices[source.Indices[part.FirstIndex+k]];
            double sum=0;
            for (int i=0;i<4;++i) if (v.Weights[i]>0)
            {
                auto& box=boxes.try_emplace(v.Joints[i], MeshBounds{v.Position,v.Position}).first->second;
                box.Min=glm::min(box.Min,v.Position);
                box.Max=glm::max(box.Max,v.Position);
                sum+=v.Weights[i];
            }
            WeightError=std::max(WeightError,float(std::abs(sum-1.)));
        }
        Sections.emplace_back(boxes.begin(),boxes.end());
    }
}

SkinPose::SkinPose(std::shared_ptr<const SkinEnvelope> envelope, const std::vector<glm::mat4>& model)
    : Envelope(std::move(envelope)), Palette(SkinPalette(*Envelope->Rig,model))
{
    Bounds={glm::vec3(INFINITY),glm::vec3(-INFINITY)};
    Sections.reserve(Envelope->Sections.size());
    // Positive influences place each vertex inside the union's convex hull.
    // Allow for the actual weight sum and cancellation in the affine transform.
    for (const auto& section : Envelope->Sections)
    {
        MeshBounds box{glm::vec3(INFINITY),glm::vec3(-INFINITY)};
        glm::vec3 scale(0);
        for (const auto& [id,b] : section)
        {
            const auto& m=Palette.at(id);
            const auto mid=(b.Max+b.Min)*.5f, radius=(b.Max-b.Min)*.5f;
            glm::vec3 center=m*glm::vec4(mid,1);
            const glm::mat3 absolute(glm::abs(glm::vec3(m[0])),glm::abs(glm::vec3(m[1])),glm::abs(glm::vec3(m[2])));
            const auto extent=absolute*radius;
            scale=glm::max(scale,absolute*(glm::abs(mid)+radius)+glm::abs(glm::vec3(m[3])));
            box.Min=glm::min(box.Min,center-extent);
            box.Max=glm::max(box.Max,center+extent);
        }
        const auto pad=(Envelope->WeightError+32*std::numeric_limits<float>::epsilon())*(scale+glm::vec3(1));
        box.Min-=pad;
        box.Max+=pad;
        for (int k=0;k<3;++k)
            Require(std::isfinite(box.Min[k]) && std::isfinite(box.Max[k]), "Nonfinite skin bounds");
        Sections.push_back(box);
        Bounds.Min=glm::min(Bounds.Min,box.Min);
        Bounds.Max=glm::max(Bounds.Max,box.Max);
    }
}

static GeometryData ApplySkin(const GeometryData& source,const std::vector<glm::mat4>& palette)
{
    GeometryData posed;
    posed.Mesh = source.Mesh;
    posed.Vertices = source.Vertices;
    posed.Indices = source.Indices;
    posed.Primitives = source.Primitives;
    for (auto &vertex : posed.Vertices)
    {
        glm::mat4 transform(0);
        for (int i = 0; i < 4; ++i)
            if (vertex.Weights[i] > 0)
                transform += palette[vertex.Joints[i]] * vertex.Weights[i];

        vertex.Position = glm::vec3(transform * glm::vec4(vertex.Position, 1));
        Require(std::isfinite(vertex.Position.x) && std::isfinite(vertex.Position.y) &&
            std::isfinite(vertex.Position.z), "Skeletal deformation produced a nonfinite position");
        const glm::mat3 basis(transform);
        const float determinant = glm::determinant(basis);
        if (std::isfinite(determinant) && std::abs(determinant) > 1e-10f)
        {
            const auto normal = glm::normalize(glm::inverseTranspose(basis) * vertex.Normal);
            const auto tangent = basis * glm::vec3(vertex.Tangent);
            const auto orthogonal = tangent - normal * glm::dot(normal, tangent);
            if (glm::dot(orthogonal, orthogonal) > 1e-14f)
            {
                vertex.Normal = normal;
                vertex.Tangent = {glm::normalize(orthogonal),
                    vertex.Tangent.w * (determinant < 0 ? -1 : 1)};
            }
        }
    }
    posed.UpdateBounds();
    return posed;
}
GeometryData DeformGeometry(const GeometryData& source,const std::vector<glm::mat4>& model)
{
    Require(bool(source.Skeleton), "Missing skin rig");
    return ApplySkin(source,SkinPalette(*source.Skeleton,model));
}

std::shared_ptr<const GeometryData> SkinPose::CPU(const GeometryData& source) const
{
    Require(&source==Envelope->Source && source.Skeleton==Envelope->Rig,"Stale skin topology");
    std::call_once(m_Once,[&]{ m_CPU=std::make_shared<GeometryData>(ApplySkin(source,Palette)); });
    return m_CPU;
}

GeometryData ReadGeometry(const std::filesystem::path &file)
{
    return DecodeGeometry(ReadAssetBytes(file, GeometryByteLimit));
}
} // namespace Hazel
