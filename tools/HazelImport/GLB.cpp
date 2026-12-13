#include <locale>
#include <sstream>
#include <tuple>
#include "SkeletalCook.h"
#include "ImportedSceneData.h"
#include "Allocation.h"
#include "tiny_gltf_v3.h"
#include "GLBSemantics.h"
#include "BasisTexture.h"
#include "GLTFResources.h"
#include "Hazel/Core/OperationProgress.h"
#include "src/webp/decode.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>
#include <cstring>
#include <chrono>
#include <algorithm>
#include <map>
#include <optional>
namespace Hazel::Import
{
namespace
{
using namespace GLBPrivate;
uint32_t U32(std::string_view b, size_t at)
{
    Require(at <= b.size() && b.size() - at >= 4, "truncated field");
    return uint32_t(uint8_t(b[at])) | (uint32_t(uint8_t(b[at + 1])) << 8) |
           (uint32_t(uint8_t(b[at + 2])) << 16) | (uint32_t(uint8_t(b[at + 3])) << 24);
}
const char *ParserReason(tg3_error_code code)
{
    switch (code)
    {
    case TG3_ERR_INVALID_INDEX:
        return "out-of-range source index; inspect node/accessor/material references";
    case TG3_ERR_INVALID_ACCESSOR:
        return "invalid accessor shape/count/offset/stride or byte range";
    case TG3_ERR_INVALID_BUFFER:
    case TG3_ERR_BUFFER_SIZE_MISMATCH:
        return "embedded buffer byte length/range mismatch";
    case TG3_ERR_INVALID_BUFFER_VIEW:
        return "invalid bufferView offset/length/stride";
    case TG3_ERR_INVALID_IMAGE:
        return "invalid embedded image bufferView/MIME";
    case TG3_ERR_OUT_OF_MEMORY:
        return "parser allocation budget exceeded";
    default:
        return "invalid source schema; check required fields, types and declared ranges";
    }
}
struct Framing
{
    std::string_view JSON, Bin;
};
Framing Frame(std::string_view b)
{
    Require(b.size() >= 20 && b.size() <= SourceByteLimit && b.substr(0, 4) == "glTF" && U32(b, 4) == 2 &&
                U32(b, 8) == b.size(),
            "requires a complete GLB 2 file, at most 256 MiB");
    Framing f;
    size_t at = 12;
    unsigned chunks = 0;
    while (at < b.size())
    {
        Require(at % 4 == 0 && b.size() - at >= 8, "invalid chunk header/alignment");
        auto length = U32(b, at), type = U32(b, at + 4);
        at += 8;
        Require(length % 4 == 0 && length <= b.size() - at, "invalid chunk length/alignment");
        if (chunks == 0)
        {
            Require(type == 0x4e4f534a && length, "first chunk must be JSON");
            f.JSON = b.substr(at, length);
        }
        else if (type == 0x004e4942)
        {
            Require(chunks == 1 && length, "BIN must be the second chunk and cannot be repeated");
            f.Bin = b.substr(at, length);
        }
        else
            Require(type != 0x4e4f534a, "JSON chunk cannot be repeated");
        at += length;
        ++chunks;
    }
    return f;
}
std::string String(tg3_str s)
{
    return s.len ? std::string(s.data, s.len) : std::string();
}
std::string Name(tg3_str s, const char *fallback, size_t index)
{
    auto value = String(s);
    if (value.empty())
        value = std::string(fallback) + " " + std::to_string(index + 1);
    AssetName(value);
    return value;
}
template <class T> const T &At(const T *data, uint32_t count, int index, const char *label)
{
    Require(index >= 0 && uint32_t(index) < count, std::string("invalid ") + label + " index");
    return data[index];
}
struct Span
{
    const uint8_t *Data;
    uint64_t Size;
};
class BufferViews
{
public:
    BufferViews(const tg3_model &model, const DocumentSemantics &semantics, const Cancel &cancel)
        : Model(model), Decoded(model.buffer_views_count)
    {
        Require(semantics.CompressedViews.size() == Model.buffer_views_count &&
                    semantics.FallbackBuffers.size() == Model.buffers_count,
                "buffer layout count changed during parsing");
        std::vector<bool> placeholders(Model.buffers_count);
        for (uint32_t i = 0; i < Model.buffers_count; ++i)
        {
            const auto &buffer = Model.buffers[i];
            placeholders[i] = !buffer.data.count && !buffer.uri.len;
            Require(placeholders[i] || buffer.data.count == buffer.byte_length,
                    "buffers[" + std::to_string(i) + "] does not match the declared byteLength");
        }
        constexpr size_t decodedLimit = 128 * 1024 * 1024;
        size_t decodedBytes = 0;
        std::vector<bool> placeholderUsed(Model.buffers_count);
        for (uint32_t i = 0; i < Model.buffer_views_count; ++i)
        {
            const auto &layout = Model.buffer_views[i];
            const auto &buffer = At(Model.buffers, Model.buffers_count, layout.buffer, "buffer");
            const auto &compressed = semantics.CompressedViews[i];
            const auto &tag = semantics.FallbackBuffers[layout.buffer];
            const auto label = "bufferViews[" + std::to_string(i) + "]";
            Require(tag.empty() || (compressed && tag == compressed->Extension()),
                    label + " references a fallback buffer without the matching extension");
            Require(layout.byte_offset <= buffer.byte_length &&
                        layout.byte_length <= buffer.byte_length - layout.byte_offset,
                    label + " escapes its declared buffer");
            const bool placeholder = placeholders[layout.buffer];
            Require(!placeholder || (compressed && compressed->Required),
                    label + " requires a resident core buffer or required meshopt data");
            placeholderUsed[layout.buffer] = true;
            if (!compressed)
                continue;
            CheckCancelled(cancel);
            const auto &source = At(Model.buffers, Model.buffers_count, int(compressed->Buffer),
                                    "meshopt compressed buffer");
            const auto context = label + " " + compressed->Extension();
            Require(semantics.FallbackBuffers[compressed->Buffer].empty() && source.data.data &&
                        compressed->Offset <= source.data.count &&
                        compressed->Length <= source.data.count - compressed->Offset,
                    context + " has an invalid compressed source range");
            Require(layout.byte_length <= decodedLimit - decodedBytes,
                    context + " exceeds the 128 MiB decoded meshopt view budget");
            try
            {
                Decoded[i] = DecodeMeshopt(*compressed, source.data.data + compressed->Offset);
                decodedBytes += Decoded[i].size();
            }
            catch (const std::runtime_error &error)
            {
                if (compressed->Required || placeholder)
                    throw std::runtime_error(context + ": " + error.what());
                OperationProgress::Report(context + " using core fallback: " + error.what());
            }
        }
        for (uint32_t i = 0; i < Model.buffers_count; ++i)
            Require(!placeholders[i] || placeholderUsed[i],
                    "buffers[" + std::to_string(i) + "] has no resource");
    }

    Span Read(int index) const
    {
        const auto &layout = At(Model.buffer_views, Model.buffer_views_count, index, "bufferView");
        const auto &decoded = Decoded[size_t(index)];
        if (!decoded.empty())
            return {decoded.data(), decoded.size()};
        const auto &buffer = Model.buffers[layout.buffer];
        return {buffer.data.data + layout.byte_offset, layout.byte_length};
    }
private:
    const tg3_model &Model;
    std::vector<std::vector<uint8_t>> Decoded;
};
unsigned ComponentBytes(int component)
{
    return component == 5126 || component == 5125 ? 4 :
           component == 5122 || component == 5123 ? 2 : 1;
}
uint32_t ReadUnsigned(const uint8_t *p, unsigned bytes)
{
    uint32_t value = uint32_t(p[0]);
    if (bytes >= 2)
        value |= uint32_t(p[1]) << 8;
    if (bytes == 4)
        value |= (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    return value;
}
struct Accessor
{
    uint64_t Count, Stride;
    int Component, Components;
    bool Normalized;
    const uint8_t *Data = nullptr, *SparseIndices = nullptr, *SparseValues = nullptr;
    unsigned SparseCount = 0, SparseIndexBytes = 0;

    uint32_t SparseIndex(unsigned entry) const
    {
        return ReadUnsigned(SparseIndices + size_t(entry) * SparseIndexBytes, SparseIndexBytes);
    }

    double Read(uint64_t index, int component) const
    {
        Require(index < Count && component >= 0 && component < Components, "accessor element out of range");
        const auto bytes = ComponentBytes(Component);
        const uint8_t *row = Data ? Data + index * Stride : nullptr;
        if (SparseCount)
        {
            unsigned first = 0, end = SparseCount;
            while (first < end)
            {
                const auto middle = first + (end - first) / 2;
                if (SparseIndex(middle) < index)
                    first = middle + 1;
                else
                    end = middle;
            }
            if (first < SparseCount && SparseIndex(first) == index)
                row = SparseValues + size_t(first) * bytes * Components;
        }
        if (!row)
            return 0;
        const auto value = ReadUnsigned(row + component * bytes, bytes);
        if (Component == 5126)
        {
            float f;
            std::memcpy(&f, &value, 4);
            Require(std::isfinite(f) && std::abs(f) <= 1000000,
                    "nonfinite/excessive floating accessor value");
            return f;
        }
        if (Component == 5120)
        {
            const int v = int(value) - (value >= 128 ? 256 : 0);
            return Normalized ? std::max(-1., double(v) / 127) : v;
        }
        if (Component == 5122)
        {
            const int v = int(value) - (value >= 32768 ? 65536 : 0);
            return Normalized ? std::max(-1., double(v) / 32767) : v;
        }
        return Normalized ? double(value) / (Component == 5121 ? 255. : 65535.) : value;
    }
};
enum class AccessorUse { Position, Direction, TexCoord, Color, Index, Joint, Weight, Curve };
Accessor ReadAccessor(const tg3_model &m, const BufferViews &views,
                      int index, int components, AccessorUse use,
                      bool quantization = false)
{
    auto &a = At(m.accessors, m.accessors_count, index, "accessor");
    const auto *base = a.buffer_view >= 0 ?
        &At(m.buffer_views, m.buffer_views_count, a.buffer_view, "accessor bufferView") : nullptr;
    auto type = components == 1 ? TG3_TYPE_SCALAR : components == 16 ? TG3_TYPE_MAT4 : components;
    Require(a.type == type, "accessor has the wrong vector shape");
    const bool indices = use == AccessorUse::Index;
    const bool floating = a.component_type == 5126 && !a.normalized;
    const bool signedInteger = a.component_type == 5120 || a.component_type == 5122;
    const bool unsignedInteger = a.component_type == 5121 || a.component_type == 5123;
    const bool coreAttribute = use == AccessorUse::Joint ? unsignedInteger && !a.normalized :
        floating || ((use == AccessorUse::TexCoord || use == AccessorUse::Color || use == AccessorUse::Weight) &&
                     unsignedInteger && a.normalized);
    if (use == AccessorUse::Curve)
        Require(!base || !base->byte_stride, "Skeletal curve/bind accessor must be tightly packed");
    const bool extendedAttribute = quantization &&
        (((use == AccessorUse::Position || use == AccessorUse::TexCoord) && (signedInteger || unsignedInteger)) ||
         (use == AccessorUse::Direction && signedInteger && a.normalized));
    if (indices)
        Require(
            (unsignedInteger || a.component_type == 5125) &&
                !a.normalized && (!base || !base->byte_stride),
            "indices require tightly packed unsigned BYTE/SHORT/INT");
    else
        Require(coreAttribute || extendedAttribute,
                "accessor component type/normalization is unsupported for this vertex attribute");
    const auto size = ComponentBytes(a.component_type);
    const auto element = uint64_t(size) * components;
    const auto stride = base && base->byte_stride ? base->byte_stride : element;
    Require(a.count && a.count <= (indices ? 3000000 : 1000000), "invalid accessor count");
    Accessor result{a.count, stride, a.component_type, components, a.normalized != 0};
    if (base)
    {
        const auto span = views.Read(a.buffer_view);
        Require(stride >= element && stride <= 252 && stride % size == 0 &&
                    a.byte_offset % size == 0 && base->byte_offset % size == 0 && a.byte_offset <= span.Size,
                "invalid accessor stride/alignment/offset");
        if (!coreAttribute && extendedAttribute)
            Require(stride % 4 == 0 && a.byte_offset % 4 == 0,
                    "quantized vertex elements must be aligned to four bytes within the bufferView");
        Require(element <= span.Size - a.byte_offset &&
                    a.count - 1 <= (span.Size - a.byte_offset - element) / stride,
                "accessor range escapes its bufferView");
        result.Data = span.Data + a.byte_offset;
    }
    if (a.sparse.is_sparse)
    {
        const auto &sparse = a.sparse;
        Require(sparse.count > 0 && uint64_t(sparse.count) <= result.Count,
                "invalid sparse accessor count");
        result.SparseCount = unsigned(sparse.count);
        result.SparseIndexBytes = ComponentBytes(sparse.indices.component_type);
        const auto sparseData = [&](int view, uint64_t offset, unsigned alignment, uint64_t bytes) {
            const auto &layout = At(m.buffer_views, m.buffer_views_count, view, "sparse bufferView");
            const auto span = views.Read(view);
            Require(!layout.byte_stride && !layout.target && layout.byte_offset % alignment == 0 &&
                        offset % alignment == 0 && offset <= span.Size && bytes <= span.Size - offset,
                    "sparse accessor has invalid bufferView layout or range");
            return span.Data + offset;
        };
        result.SparseIndices = sparseData(sparse.indices.buffer_view, sparse.indices.byte_offset,
            result.SparseIndexBytes, uint64_t(result.SparseCount) * result.SparseIndexBytes);
        result.SparseValues = sparseData(sparse.values.buffer_view, sparse.values.byte_offset,
            size, uint64_t(result.SparseCount) * element);
        uint32_t previous = 0;
        for (unsigned i = 0; i < result.SparseCount; ++i)
        {
            const auto value = result.SparseIndex(i);
            Require(value < result.Count && (!i || previous < value),
                    "sparse accessor indices must be strictly increasing and in bounds");
            previous = value;
        }
    }
    return result;
}
int Attribute(const tg3_primitive &p, const char *key)
{
    for (uint32_t i = 0; i < p.attributes_count; ++i)
        if (String(p.attributes[i].key) == key)
            return p.attributes[i].value;
    return -1;
}
TextureFilter Filter(int value, bool mag)
{
    switch (value)
    {
    case -1:
        return mag ? TextureFilter::Linear : TextureFilter::LinearMipmapLinear;
    case 9728:
        return TextureFilter::Nearest;
    case 9729:
        return TextureFilter::Linear;
    case 9984:
        Require(!mag, "mipmap magnification");
        return TextureFilter::NearestMipmapNearest;
    case 9985:
        Require(!mag, "mipmap magnification");
        return TextureFilter::LinearMipmapNearest;
    case 9986:
        Require(!mag, "mipmap magnification");
        return TextureFilter::NearestMipmapLinear;
    case 9987:
        Require(!mag, "mipmap magnification");
        return TextureFilter::LinearMipmapLinear;
    default:
        throw std::runtime_error("GLB: unknown sampler filter");
    }
}
TextureWrap Wrap(int value)
{
    switch (value)
    {
    case 10497:
        return TextureWrap::Repeat;
    case 33071:
        return TextureWrap::ClampToEdge;
    case 33648:
        return TextureWrap::MirroredRepeat;
    default:
        throw std::runtime_error("GLB: unknown sampler wrap");
    }
}
void Texture(const tg3_model &m, const std::vector<int> &images, int texture,
             ImportedMaterialData &material, unsigned slot)
{
    if (texture < 0)
        return;
    auto &t = At(m.textures, m.textures_count, texture, "texture");
    material.Images[slot] = images[size_t(texture)];
    auto &value = material.Values.Textures[slot];
    if (t.sampler >= 0)
    {
        auto &s = At(m.samplers, m.samplers_count, t.sampler, "sampler");
        value.Min = Filter(s.min_filter, false);
        value.Mag = Filter(s.mag_filter, true);
        value.S = Wrap(s.wrap_s);
        value.T = Wrap(s.wrap_t);
    }
}
TextureImage DecodeWebP(Span input, size_t pixelBudget)
{
    Require(input.Size >= 12 && std::memcmp(input.Data, "RIFF", 4) == 0 &&
                std::memcmp(input.Data + 8, "WEBP", 4) == 0 &&
                ReadUnsigned(input.Data + 4, 4) == input.Size - 8,
            "invalid WebP RIFF container");
    WebPBitstreamFeatures info{};
    Require(WebPGetFeatures(input.Data, size_t(input.Size), &info) == VP8_STATUS_OK &&
                !info.has_animation && info.width > 0 && info.height > 0,
            "invalid or animated WebP image");
    const size_t pixels = size_t(info.width) * size_t(info.height);
    Require(pixels <= pixelBudget, "WebP image exceeds remaining pixel decode budget");
    TextureImage image{uint32_t(info.width), uint32_t(info.height), ImageFormat::RGBA8,
                       std::vector<uint8_t>(pixels * 4)};
    Require(WebPDecodeRGBAInto(input.Data, size_t(input.Size), image.Pixels.data(),
                               image.Pixels.size(), info.width * 4),
            "corrupted or truncated WebP bitstream");
    return image;
}
void Transform(const tg3_node &n, ImportedNodeData &out)
{
    glm::mat4 original(1);
    glm::quat rotation;
    if (n.has_matrix)
    {
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                original[c][r] = float(n.matrix[c * 4 + r]);
        Require(original[0][3] == 0 && original[1][3] == 0 && original[2][3] == 0 &&
                    original[3][3] == 1,
                "node matrix must be affine");
        out.Translation = glm::vec3(original[3]);
        glm::mat3 axes(original);
        for (int i = 0; i < 3; ++i)
        {
            out.Scale[i] = glm::length(axes[i]);
            Require(out.Scale[i] >= 1e-6f, "singular node matrix");
            axes[i] /= out.Scale[i];
        }
        Require(std::abs(glm::dot(axes[0], axes[1])) < 1e-5f &&
                    std::abs(glm::dot(axes[0], axes[2])) < 1e-5f &&
                    std::abs(glm::dot(axes[1], axes[2])) < 1e-5f,
                "sheared node matrices cannot be represented as native TRS");
        if (glm::determinant(axes) < 0)
        {
            out.Scale.x = -out.Scale.x;
            axes[0] = -axes[0];
        }
        rotation = glm::quat_cast(axes);
    }
    else
    {
        for (int i = 0; i < 3; ++i)
        {
            out.Translation[i] = float(n.translation[i]);
            out.Scale[i] = float(n.scale[i]);
        }
        rotation = {float(n.rotation[3]), float(n.rotation[0]), float(n.rotation[1]),
                    float(n.rotation[2])};
        Require(std::abs(glm::dot(rotation, rotation) - 1) < 1e-4f,
                "node rotation must be a unit quaternion");
        original = glm::translate(glm::mat4(1), out.Translation) * glm::toMat4(rotation) *
                   glm::scale(glm::mat4(1), out.Scale);
    }
    const auto basis = glm::mat3_cast(glm::normalize(glm::dquat(rotation)));
    const auto cosine = std::hypot(basis[0][0], basis[0][1]);
    const auto pitch = std::atan2(-basis[0][2], cosine);
    // Native Euler angles use Rz * Ry * Rx. At gimbal lock only the
    // combined yaw/roll is observable, so select the representative with z=0.
    out.Rotation = glm::eulerAngles(rotation);
    if (cosine < .005)
        out.Rotation = cosine > 1e-7 ?
        glm::vec3(std::atan2(basis[1][2], basis[2][2]), pitch, std::atan2(basis[0][1], basis[0][0])) :
        glm::vec3(std::atan2(-basis[2][1], basis[1][1]), pitch, 0);
    auto rebuilt = glm::translate(glm::mat4(1), out.Translation) *
                   glm::toMat4(glm::quat(out.Rotation)) * glm::scale(glm::mat4(1), out.Scale);
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            Require(std::isfinite(original[c][r]) &&
                        std::abs(original[c][r] - rebuilt[c][r]) <=
                            1e-4f * std::max(1.f, std::abs(original[c][r])),
                    "node matrix is not exactly representable by native signed TRS");
}
void ValidateHierarchy(const tg3_model &m)
{
    std::vector<int> parents(m.nodes_count, -1);
    for (uint32_t i = 0; i < m.nodes_count; ++i)
    {
        const auto &node = m.nodes[i];
        for (uint32_t j = 0; j < node.children_count; ++j)
        {
            const int child = node.children[j];
            At(m.nodes, m.nodes_count, child, "child node");
            Require(parents[child] < 0, "nodes[" + std::to_string(child) +
                    "] has multiple parent references");
            parents[child] = int(i);
        }
    }
    std::vector<unsigned> visited(m.nodes_count);
    const auto visit = [&](auto &&self, unsigned index, unsigned depth) -> void {
        Require(depth <= 256, "node hierarchy exceeds 256 levels");
        visited[index] = 1;
        const auto &node = m.nodes[index];
        for (uint32_t j = 0; j < node.children_count; ++j)
            self(self, unsigned(node.children[j]), depth + 1);
    };
    for (uint32_t i = 0; i < m.nodes_count; ++i)
        if (parents[i] < 0)
            visit(visit, i, 0);
    Require(std::all_of(visited.begin(), visited.end(), [](unsigned value) { return value != 0; }),
            "node hierarchy contains a cycle");
    std::fill(visited.begin(), visited.end(), 0);
    for (uint32_t i = 0; i < m.scenes_count; ++i)
        for (uint32_t j = 0; j < m.scenes[i].nodes_count; ++j)
        {
            const auto root = m.scenes[i].nodes[j];
            At(m.nodes, m.nodes_count, root, "scene root");
            Require(parents[root] < 0 && visited[root] != i + 1,
                    "scenes[" + std::to_string(i) + "] repeats a root or names a child as a root");
            visited[root] = i + 1;
        }
}
} // namespace
ImportedSceneData GLBPrivate::ReadDocument(std::string_view bytes, bool binary, int scene,
                                           const Cancel &cancel, SourceResources &resources, bool clipsOnly)
{
    CheckCancelled(cancel);
    OperationProgress::Report("Validating glTF framing and semantics");
    Require(bytes.size() <= SourceByteLimit, "source exceeds 256 MiB");
    auto frame = binary ? Frame(bytes) : Framing{bytes, {}};
    hz_import_memory_begin(SourceByteLimit + 128 * 1024 * 1024);
    DocumentSemantics semantics;
    {
        struct JSONOwner
        {
            JSON Value{};
            ~JSONOwner()
            {
                tg3json_value_free(&Value);
            }
        } root;
        tg3json_parse_options options{};
        options.depth_limit = 64;
        options.memory_budget = 64 * 1024 * 1024;
        options.max_single_alloc = 32 * 1024 * 1024;
        options.max_string_length = 1024 * 1024;
        const char *error = nullptr;
        Require(tg3json_parse_n_opts(frame.JSON.data(), frame.JSON.size(), &options, &root.Value,
                                     &error) &&
                    !hz_import_memory_failed(),
                "malformed JSON or 64 MiB JSON allocation limit exceeded");
        semantics = Preflight(root.Value, clipsOnly);
    }
    Require(!hz_import_memory_live(), "JSON preflight did not release memory");
    if (semantics.HasAnimation && !semantics.HasSkin && !clipsOnly)
        OperationProgress::Report("Animation playback is deferred; importing authored static node transforms");
    if (semantics.UsesDefaultVariants)
        OperationProgress::Report("KHR_materials_variants: using source default materials; variant switching is unavailable");
    CheckCancelled(cancel);
    struct ModelOwner
    {
        tg3_model Model{};
        tg3_error_stack Errors{};
        ModelOwner()
        {
            tg3_error_stack_init(&Errors);
        }
        ~ModelOwner()
        {
            tg3_model_free(&Model);
            tg3_error_stack_free(&Errors);
        }
    } owner;
    tg3_parse_options options;
    tg3_parse_options_init(&options);
    options.strictness = TG3_STRICT;
    options.images_as_is = 1;
    options.borrow_input_buffers = 1;
    options.skip_extras_values = 1;
    // TinyGLTF borrows GLB bytes but copies external buffers into its arena.
    options.memory.memory_budget = SourceByteLimit + 64 * 1024 * 1024;
    options.memory.max_single_alloc = SourceByteLimit;
    options.fs.read_file = SourceResources::ReadExternal;
    options.fs.user_data = &resources;
    const auto parse = binary ? tg3_parse_glb : tg3_parse;
    const auto code = parse(&owner.Model, &owner.Errors,
                            reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size(),
                            nullptr, 0, &options);
    if (resources.Error)
        std::rethrow_exception(resources.Error);
    // Never read upstream message/json_path pointers (including under arena exhaustion).
    Require(code == TG3_OK && !owner.Errors.has_error && !hz_import_memory_failed(),
            std::string(hz_import_memory_failed() ? "parser allocation budget exceeded"
                                                  : ParserReason(code)) +
                " (code " + std::to_string(unsigned(code)) + ")");
    const auto &m = owner.Model;
    if (!frame.Bin.empty())
    {
        Require(m.buffers_count && !m.buffers[0].uri.len &&
                    m.buffers[0].byte_length <= frame.Bin.size() &&
                    frame.Bin.size() - m.buffers[0].byte_length <= 3,
                "BIN length does not match buffers[0]");
        for (size_t i = size_t(m.buffers[0].byte_length); i < frame.Bin.size(); ++i)
            Require(frame.Bin[i] == 0, "BIN padding must be zero");
    }
    Require((clipsOnly || m.meshes_count) && m.meshes_count <= 1024 && m.materials_count <= 4096 &&
                m.images_count <= 1024 && m.nodes_count <= 10000 && m.scenes_count &&
                m.scenes_count <= 10000,
            "unsupported model counts/no scene geometry");
    Require(!clipsOnly || (!m.meshes_count && !m.skins_count && !m.materials_count && !m.images_count),
        "Clip-only glTF must contain the matching rig nodes and TRS channels");
    ValidateHierarchy(m);
    const BufferViews views(m, semantics, cancel);
    const auto &materialSemantics = semantics.Materials;
    Require(materialSemantics.size() == m.materials_count,
            "material order/count did not survive parser conversion");
    if (scene < 0)
    {
        scene = m.default_scene;
        if (scene < 0)
        {
            Require(m.scenes_count == 1, "multiple scenes without a default; choose a scene index");
            scene = 0;
        }
    }
    auto &selected = At(m.scenes, m.scenes_count, scene, "selected scene");
    Require(semantics.WebPImages.size() == m.textures_count &&
                semantics.BasisImages.size() == m.textures_count, "texture count changed during parsing");
    struct ImageSources { int Preferred = -1, Alternate = -1; };
    std::vector<ImageSources> selections(m.textures_count);
    std::vector<bool> webp(m.images_count), basis(m.images_count), canSkip(m.images_count, true);
    std::vector<unsigned> transfer(m.images_count), channels(m.images_count);
    std::vector<bool> primaryImages(m.images_count);
    bool usesExtension = false;
    for (uint32_t i = 0; i < m.textures_count; ++i)
    {
        const int webpSource = semantics.WebPImages[i], basisSource = semantics.BasisImages[i];
        const int core = m.textures[i].source;
        if (webpSource >= 0)
        {
            At(m.images, m.images_count, webpSource, "EXT_texture_webp source");
            webp[webpSource] = true;
        }
        if (basisSource >= 0)
        {
            At(m.images, m.images_count, basisSource, "KHR_texture_basisu source");
            basis[basisSource] = true;
        }
        auto &selection = selections[i];
        if (webpSource >= 0 && semantics.WebPRequired)
            selection.Preferred = webpSource;
        else if (basisSource >= 0)
        {
            selection.Preferred = basisSource;
            if (!semantics.BasisRequired)
                selection.Alternate = webpSource;
        }
        else
            selection.Preferred = webpSource;
        if (selection.Preferred >= 0)
        {
            usesExtension = true;
            primaryImages[selection.Preferred] = true;
            const bool required = (selection.Preferred == basisSource && semantics.BasisRequired) ||
                                  (selection.Preferred == webpSource && semantics.WebPRequired);
            canSkip[selection.Preferred] = canSkip[selection.Preferred] && !required &&
                                           (selection.Alternate >= 0 || core >= 0);
        }
        if (selection.Alternate >= 0)
            canSkip[selection.Alternate] = canSkip[selection.Alternate] && core >= 0;
    }
    for (uint32_t i = 0; i < m.images_count; ++i)
        Require(!webp[i] || !basis[i], "image is referenced as both KTX2 and WebP");
    for (uint32_t i = 0; i < m.textures_count; ++i)
    {
        const int core = m.textures[i].source;
        if (core >= 0)
        {
            At(m.images, m.images_count, core, "core texture source");
            Require(!webp[core] && !basis[core], "core texture source must use PNG or JPEG");
        }
    }
    for (const auto &material : materialSemantics)
        for (unsigned slot = 0; slot < material.Textures.size(); ++slot)
        {
            const int texture = material.Textures[slot].Index;
            if (texture < 0)
                continue;
            At(m.textures, m.textures_count, texture, "material texture");
            const int source = selections[texture].Preferred;
            if (source < 0 || !basis[source])
                continue;
            const auto role = MaterialTexture(slot);
            transfer[source] |= MaterialTextureEncoding(role) == TextureEncoding::SRGB ? 2u : 1u;
            channels[source] |= MaterialTextureChannels(role);
        }
    std::vector<int> imageRemap(m.images_count, -1);
    ImportedSceneData d;
    d.Adapter = binary ? "GLB2/TinyGLTF-" HZ_IMPORT_TINYGLTF_COMMIT :
                         "glTF2/TinyGLTF-" HZ_IMPORT_TINYGLTF_COMMIT;
    d.SourceNotice = String(m.asset.copyright);
    AssetNotice(d.SourceNotice);
    size_t imageBytes = 0, vertexCount = 0, indexCount = 0;
    const auto checkGeometryBudget = [&] {
        Require(imageBytes + vertexCount * sizeof(MeshVertex) + indexCount * sizeof(uint32_t) <=
                    MaxImportedPayloadBytes,
                "source exceeds 640 MiB owned vertex/index/image budget");
    };
    const auto decodeImage = [&](uint32_t i) {
        if (imageRemap[i] != -1)
            return;
        CheckCancelled(cancel);
        OperationProgress::Report("Decoding glTF image", i, m.images_count);
        auto &image = m.images[i];
        try
        {
            const auto uri = image.uri.len ? std::string_view(image.uri.data, image.uri.len) :
                                            std::string_view();
            auto mime = String(image.mime_type);
            std::string dataURI;
            Span encoded{};
            if (image.buffer_view >= 0)
                encoded = views.Read(image.buffer_view);
            else if (uri.substr(0, 5) == "data:")
            {
                auto inlineImage = DecodeDataImage(uri);
                Require(mime.empty() || mime == inlineImage.MIME, "image MIME and data URI disagree");
                mime = inlineImage.MIME;
                dataURI = std::move(inlineImage.Bytes);
                encoded = {reinterpret_cast<const uint8_t *>(dataURI.data()), dataURI.size()};
            }
            else
            {
                const auto &contents = resources.External(uri);
                encoded = {reinterpret_cast<const uint8_t *>(contents.data()), contents.size()};
            }
            const bool png = encoded.Size >= 8 && std::memcmp(encoded.Data, "\x89PNG\r\n\x1a\n", 8) == 0;
            const bool jpeg = encoded.Size >= 3 && encoded.Data[0] == 255 &&
                              encoded.Data[1] == 216 && encoded.Data[2] == 255;
            const size_t pixelBudget = (MaxImportedImageBytes - imageBytes) / 4;
            ImportedImageData imported{"image:" + std::to_string(i), Name(image.name, "Image", i), {}};
            using Clock = std::chrono::steady_clock;
            const bool trace = Texture2D::TraceFileLoads();
            const auto started = trace ? Clock::now() : Clock::time_point{};
            if (basis[i])
            {
                Require(mime.empty() || mime == "image/ktx2", "KHR_texture_basisu MIME must be image/ktx2");
                imported.Cooked = DecodeBasisTexture(encoded.Data, size_t(encoded.Size),
                                                      MaxImportedImageBytes - imageBytes, cancel);
                const auto &info = imported.Cooked->Info;
                Require(!transfer[i] || transfer[i] == (info.SRGB ? 2u : 1u),
                        "KHR_texture_basisu DFD transfer does not match material usage");
                Require((info.ChannelMask & channels[i]) == channels[i],
                        "KHR_texture_basisu DFD omits material channels");
            }
            else if (webp[i])
            {
                Require(mime.empty() || mime == "image/webp", "EXT_texture_webp source MIME must be image/webp");
                imported.Pixels = DecodeWebP(encoded, pixelBudget);
            }
            else
            {
                Require((png && (mime.empty() || mime == "image/png")) ||
                            (jpeg && (mime.empty() || mime == "image/jpeg")),
                        "expected PNG/JPEG bytes matching the image MIME");
                imported.Pixels = Texture2D::ReadImageBytes(encoded.Data, size_t(encoded.Size),
                                                   ImageFormat::RGBA8, pixelBudget, true);
            }
            const auto size = imported.PayloadBytes();
            d.Images.push_back(std::move(imported));
            imageBytes += size;
            imageRemap[i] = int(d.Images.size()) - 1;
            if (trace)
                OperationProgress::Report("Texture producer image=" + std::to_string(i) +
                    " codec=" + (basis[i] ? "Basis" : webp[i] ? "WebP" : png ? "PNG" : "JPEG") +
                    " decode_transcode_ms=" + std::to_string(std::chrono::duration<double, std::milli>(
                        Clock::now() - started).count()) + " retained_image_payload_bytes=" +
                    std::to_string(imageBytes));
        }
        catch (const std::exception &error)
        {
            if ((basis[i] || webp[i]) && canSkip[i])
            {
                imageRemap[i] = -2;
                OperationProgress::Report(std::string(basis[i] ? BasisExtension : WebPExtension) +
                    " images[" + std::to_string(i) + "] using core fallback if needed: " + error.what());
                return;
            }
            throw std::runtime_error("GLB images[" + std::to_string(i) + "]: " + error.what());
        }
    };
    for (uint32_t i = 0; i < m.images_count; ++i)
        if (primaryImages[i])
            decodeImage(i);
    std::vector<bool> needsAlternate(m.images_count), needsCoreImage(m.images_count, !usesExtension);
    for (const auto &selection : selections)
        if (selection.Alternate >= 0 && imageRemap[selection.Preferred] < 0)
            needsAlternate[selection.Alternate] = true;
    for (uint32_t i = 0; i < m.images_count; ++i)
        if (needsAlternate[i])
            decodeImage(i);
    const auto selectedExtension = [&](const ImageSources &sources) {
        if (sources.Preferred >= 0 && imageRemap[sources.Preferred] >= 0)
            return sources.Preferred;
        if (sources.Alternate >= 0 && imageRemap[sources.Alternate] >= 0)
            return sources.Alternate;
        return -1;
    };
    for (uint32_t i = 0; i < m.textures_count; ++i)
    {
        const auto &selection = selections[i];
        const auto core = m.textures[i].source;
        if (selectedExtension(selection) < 0 && core >= 0)
            needsCoreImage[core] = true;
        for (const int fallback : {core, selection.Alternate})
            if (fallback >= 0 && !needsCoreImage[fallback] && m.images[fallback].uri.len)
            {
                const auto &uri = m.images[fallback].uri;
                const std::string_view path(uri.data, uri.len);
                if (path.substr(0, 5) != "data:")
                    resources.External(path);
            }
    }
    for (uint32_t i = 0; i < m.images_count; ++i)
        if (needsCoreImage[i])
            decodeImage(i);
    std::vector<int> textureImages(m.textures_count);
    for (uint32_t i = 0; i < m.textures_count; ++i)
    {
        auto source = selectedExtension(selections[i]);
        if (source < 0)
            source = m.textures[i].source;
        Require(source >= 0 && imageRemap[source] >= 0, "texture has no decoded source image");
        textureImages[i] = imageRemap[source];
    }
    for (uint32_t i = 0; i < m.materials_count; ++i)
    {
        auto &in = m.materials[i];
        ImportedMaterialData out;
        out.SourceKey = "material:" + std::to_string(i);
        auto &v = out.Values;
        v.Name = Name(in.name, "Material", i);
        v.Model = materialSemantics[i].Model;
        v.EmissiveStrength = materialSemantics[i].EmissiveStrength;
        v.IndexOfRefraction = materialSemantics[i].IndexOfRefraction;
        v.SpecularFactor = materialSemantics[i].SpecularFactor;
        v.SpecularColorFactor = materialSemantics[i].SpecularColorFactor;
        v.ClearcoatFactor = materialSemantics[i].ClearcoatFactor;
        v.ClearcoatRoughness = materialSemantics[i].ClearcoatRoughness;
        v.ClearcoatNormalScale = materialSemantics[i].ClearcoatNormalScale;
        v.AnisotropyStrength = materialSemantics[i].AnisotropyStrength;
        v.AnisotropyRotation = materialSemantics[i].AnisotropyRotation;
        v.DiffuseTransmissionFactor = materialSemantics[i].DiffuseTransmissionFactor;
        v.DiffuseTransmissionColor = materialSemantics[i].DiffuseTransmissionColor;
        v.SheenColor = materialSemantics[i].SheenColor;
        v.SheenRoughness = materialSemantics[i].SheenRoughness;
        v.IridescenceFactor = materialSemantics[i].IridescenceFactor;
        v.IridescenceIOR = materialSemantics[i].IridescenceIOR;
        v.IridescenceThicknessMinimum = materialSemantics[i].IridescenceThicknessMinimum;
        v.IridescenceThicknessMaximum = materialSemantics[i].IridescenceThicknessMaximum;
        out.Anisotropy = materialSemantics[i].Anisotropy;
        v.TransmissionFactor = materialSemantics[i].TransmissionFactor;
        v.ThicknessFactor = materialSemantics[i].ThicknessFactor;
        v.AttenuationDistance = materialSemantics[i].AttenuationDistance;
        v.AttenuationColor = materialSemantics[i].AttenuationColor;
        v.Dispersion = materialSemantics[i].Dispersion;
        auto &p = in.pbr_metallic_roughness;
        for (int j = 0; j < 4; ++j)
            v.BaseColor[j] = float(p.base_color_factor[j]);
        for (int j = 0; j < 3; ++j)
            v.Emissive[j] = float(in.emissive_factor[j]);
        v.Metallic = float(p.metallic_factor);
        v.Roughness = float(p.roughness_factor);
        v.NormalScale = float(in.normal_texture.scale);
        v.OcclusionStrength = float(in.occlusion_texture.strength);
        v.AlphaCutoff = float(in.alpha_cutoff);
        v.DoubleSided = in.double_sided != 0;
        auto alpha = String(in.alpha_mode);
        Require(alpha == "OPAQUE" || alpha == "MASK" || alpha == "BLEND", "unsupported material alpha mode");
        v.Alpha = alpha == "BLEND" ? MaterialAlpha::Blend :
            alpha == "MASK" ? MaterialAlpha::Mask : MaterialAlpha::Opaque;
        for (unsigned slot = 0; slot < v.Textures.size(); ++slot)
        {
            const auto &texture = materialSemantics[i].Textures[slot];
            v.Textures[slot].Coordinates = texture.Coordinates;
            Texture(m, textureImages, texture.Index, out, slot);
        }
        if (v.Model == MaterialModel::Unlit)
            Require(out.Images[1] < 0 && out.Images[2] < 0 && out.Images[3] < 0 &&
                        out.Images[4] < 0 && v.Emissive == glm::vec3(0),
                    "Unlit source contains ignored lighting inputs; remove them explicitly before "
                    "importing");
        v.Validate();
        d.Materials.push_back(std::move(out));
    }
    for (uint32_t i = 0; i < m.meshes_count; ++i)
    {
        CheckCancelled(cancel);
        auto &mesh = m.meshes[i];
        ImportedMeshData out;
        out.Name = Name(mesh.name, "Mesh", i);
        out.SourceKey = "mesh:" + std::to_string(i);
        Require(mesh.primitives_count && mesh.primitives_count <= 4096, "invalid primitive count");
        for (uint32_t j = 0; j < mesh.primitives_count; ++j)
        {
            auto &primitive = mesh.primitives[j];
            ImportedPrimitiveData p;
            p.SourceKey = out.SourceKey + "/primitive:" + std::to_string(j);
            p.Material = primitive.material;
            auto position = ReadAccessor(m, views, Attribute(primitive, "POSITION"), 3, AccessorUse::Position,
                                         semantics.MeshQuantization);
            vertexCount += position.Count;
            Require(vertexCount <= 1000000, "source exceeds 1 million vertices");
            checkGeometryBudget();
            p.Vertices.resize(size_t(position.Count));
            for (size_t k = 0; k < p.Vertices.size(); ++k)
                for (int c = 0; c < 3; ++c)
                    p.Vertices[k].Position[c] = float(position.Read(k, c));
            if (Attribute(primitive, "JOINTS_0") >= 0 || Attribute(primitive, "WEIGHTS_0") >= 0 ||
                Attribute(primitive, "JOINTS_1") >= 0 || Attribute(primitive, "WEIGHTS_1") >= 0)
            {
                const auto joints = At(m.skins, m.skins_count, 0, "skin");
                Require(joints.joints_count && joints.joints_count <= SkeletalRigNodeLimit, "Invalid skin joint count");
                const auto decode = [&](const char *jointName, const char *weightName, bool optional) {
                    const int j = Attribute(primitive, jointName), w = Attribute(primitive, weightName);
                    if (optional && j < 0 && w < 0)
                        return;
                    const auto indices = ReadAccessor(m, views, j, 4, AccessorUse::Joint);
                    const auto weights = ReadAccessor(m, views, w, 4, AccessorUse::Weight);
                    Require(indices.Count == position.Count && weights.Count == position.Count, "Skin attribute count mismatch");
                    for (size_t k = 0; k < p.Vertices.size(); ++k)
                    {
                        auto &v = p.Vertices[k];
                        for (int c = 0; c < 4; ++c)
                        {
                            const auto joint = unsigned(indices.Read(k, c));
                            const auto weight = float(weights.Read(k, c));
                            Require(joint < joints.joints_count && weight >= 0 && weight <= 1,
                                "Skin influence has invalid joint or weight");
                            if (!weight)
                                continue;
                            int slot = 0;
                            for (; slot < 4 && v.Weights[slot] > 0; ++slot)
                                Require(v.Joints[slot] != joint, "Repeated positive skin influence");
                            Require(slot < 4, "More than four positive skin influences");
                            v.Joints[slot] = joint;
                            v.Weights[slot] = weight;
                        }
                    }
                };
                decode("JOINTS_0", "WEIGHTS_0", false);
                decode("JOINTS_1", "WEIGHTS_1", true);
                const auto first = m.accessors[Attribute(primitive, "WEIGHTS_0")].component_type;
                const int secondIndex = Attribute(primitive, "WEIGHTS_1");
                const auto second = secondIndex < 0 ? first : m.accessors[secondIndex].component_type;
                const float tolerance = first == 5126 || second == 5126 ? 0.001f : 0.000001f;
                for (auto &v : p.Vertices)
                {
                    const float sum = glm::dot(v.Weights, glm::vec4(1));
                    Require(std::abs(sum - 1) <= tolerance, "Skin weights must sum to one");
                    v.Weights /= sum;
                }
            }
            bool quantizedFrame = false;
            for (auto key : {"NORMAL", "TANGENT", "TEXCOORD_0", "TEXCOORD_1", "COLOR_0"})
            {
                int index = Attribute(primitive, key);
                if (index < 0)
                    continue;
                bool normal = std::strcmp(key, "NORMAL") == 0,
                     tangent = std::strcmp(key, "TANGENT") == 0,
                     uv0 = std::strcmp(key, "TEXCOORD_0") == 0,
                     uv1 = std::strcmp(key, "TEXCOORD_1") == 0;
                int shape = normal    ? 3
                            : tangent ? 4
                            : uv0 || uv1 ? 2
                            : At(m.accessors, m.accessors_count, index, "color accessor").type ==
                                    TG3_TYPE_VEC3
                                ? 3
                                : 4;
                const auto use = normal || tangent ? AccessorUse::Direction :
                    uv0 || uv1 ? AccessorUse::TexCoord : AccessorUse::Color;
                auto values = ReadAccessor(m, views, index, shape, use, semantics.MeshQuantization);
                quantizedFrame |= (normal || tangent) && values.Component != 5126;
                Require(values.Count == position.Count, "attribute counts disagree");
                p.Normals |= normal;
                p.Tangents |= tangent;
                p.UV0 |= uv0;
                p.UV1 |= uv1;
                p.Color0 |= !normal && !tangent && !uv0 && !uv1;
                for (size_t k = 0; k < p.Vertices.size(); ++k)
                    for (int c = 0; c < shape; ++c)
                    {
                        float value = float(values.Read(k, c));
                        auto &v = p.Vertices[k];
                        if (normal)
                            v.Normal[c] = value;
                        else if (tangent)
                            v.Tangent[c] = value;
                        else if (uv0)
                            v.UV[c] = value;
                        else if (uv1)
                            v.UV1[c] = value;
                        else
                            v.Color[c] = value;
                    }
            }
            if (quantizedFrame && p.Normals && p.Tangents)
                for (auto &vertex : p.Vertices)
                {
                    const auto normal = glm::dvec3(vertex.Normal);
                    const auto tangent = glm::dvec3(vertex.Tangent);
                    const auto normalLength = glm::dot(normal, normal);
                    Require(normalLength > 1e-12, "zero-length quantized normal");
                    const auto projected = tangent - normal * (glm::dot(normal, tangent) / normalLength);
                    Require(glm::dot(projected, projected) > 1e-12, "degenerate quantized tangent frame");
                    vertex.Tangent = {glm::vec3(glm::normalize(projected)), vertex.Tangent.w};
                }
            std::optional<Accessor> indices;
            if (primitive.indices >= 0)
                indices = ReadAccessor(m, views, primitive.indices, 1, AccessorUse::Index);
            const auto count = indices ? indices->Count : position.Count;
            const auto readIndex = [&](uint64_t index) {
                const auto value = indices ? indices->Read(index, 0) : double(index);
                Require(value < p.Vertices.size(), "triangle index escapes its position accessor");
                return uint32_t(value);
            };
            Require(count >= 3, "triangle primitive requires at least three indices or vertices");
            const bool list = primitive.mode == TG3_MODE_TRIANGLES;
            Require(!list || count % 3 == 0, "triangle list index count is not divisible by three");
            const auto expanded = list ? count : 3 * (count - 2);
            indexCount += expanded;
            Require(indexCount <= 3000000, "source exceeds 3 million cooked triangle indices");
            checkGeometryBudget();
            p.Indices.reserve(size_t(expanded));
            if (list) {
                for (uint64_t k = 0; k < count; ++k)
                    p.Indices.push_back(readIndex(k));
            } else {
                const bool strip = primitive.mode == TG3_MODE_TRIANGLE_STRIP;
                uint32_t first = readIndex(0), previous = readIndex(1);
                for (uint64_t k = 2; k < count; ++k)
                {
                    const auto next = readIndex(k);
                    if (first != previous && first != next && previous != next)
                    {
                        if (strip && k % 2)
                            p.Indices.insert(p.Indices.end(), {previous, first, next});
                        else
                            p.Indices.insert(p.Indices.end(), {first, previous, next});
                    }
                    if (strip) first = previous;
                    previous = next;
                }
                Require(!p.Indices.empty(), "triangle strip/fan has no nondegenerate index triples");
            }
            out.Primitives.push_back(std::move(p));
        }
        d.Meshes.push_back(std::move(out));
    }
    // Only the selected hierarchy is published. Source array indices remain provenance.
    std::vector<int> trackForNode(m.nodes_count, -1);
    std::vector<SkeletalRest> rest;
    const auto copy = [&](auto &&self, int index, int parent) -> int {
        const auto &node = m.nodes[index];
        int target = int(d.Nodes.size());
        ImportedNodeData out;
        out.Name = Name(node.name, "Node", size_t(index));
        out.SourceKey = "node:" + std::to_string(index);
        out.Mesh = node.mesh;
        Transform(node, out);
        trackForNode[index] = target;
        if (m.skins_count || clipsOnly)
            rest.push_back({out.SourceKey, out.Translation, out.Scale,
                node.has_matrix ? glm::quat(out.Rotation) :
                    glm::normalize(glm::quat(float(node.rotation[3]), float(node.rotation[0]),
                                             float(node.rotation[1]), float(node.rotation[2]))), parent});
        d.Nodes.push_back(std::move(out));
        for (uint32_t j = 0; j < node.children_count; ++j)
        {
            int child = self(self, node.children[j], target);
            d.Nodes[target].Children.push_back(child);
        }
        return target;
    };
    for (uint32_t i = 0; i < selected.nodes_count; ++i)
        d.Roots.push_back(copy(copy, selected.nodes[i], -1));
    if (m.skins_count || clipsOnly)
    {
        Require((clipsOnly || m.skins_count == 1) && m.animations_count <= 64 &&
            !rest.empty() && rest.size() <= SkeletalRigNodeLimit,
            "Skeletal import supports one skin, up to 64 clips and at most 256 rig nodes");
        Require(!clipsOnly || m.animations_count != 0, "Clip-only source has no animation takes");
        const auto trackOf = [&](int index) {
            const auto track = At(trackForNode.data(), unsigned(trackForNode.size()), index, "skeletal node");
            Require(track >= 0, "Skeletal node is outside the selected scene");
            return unsigned(track);
        };
        std::vector<SkinJoint> joints;
        if (!clipsOnly)
        {
            const auto &skin = m.skins[0];
            Require(skin.joints_count && skin.joints_count <= rest.size(), "Invalid skeletal joint list");
            for (unsigned i = 0; i < skin.joints_count; ++i)
                joints.push_back({trackOf(skin.joints[i]), glm::mat4(1)});
            if (skin.skeleton >= 0)
            {
                const int root = int(trackOf(skin.skeleton));
                for (const auto &joint : joints)
                {
                    int node = int(joint.Track);
                    while (node >= 0 && node != root)
                        node = rest[node].Parent;
                    Require(node == root, "skin.skeleton is not an ancestor of every joint");
                }
            }
            if (skin.inverse_bind_matrices >= 0)
            {
                const auto matrices = ReadAccessor(m, views, skin.inverse_bind_matrices, 16, AccessorUse::Curve);
                Require(matrices.Count == joints.size(), "Inverse bind count does not match joint count");
                for (unsigned i = 0; i < joints.size(); ++i)
                    for (int c = 0; c < 4; ++c)
                        for (int r = 0; r < 4; ++r)
                            joints[i].InverseBind[c][r] = float(matrices.Read(i, c*4+r));
            }
        }
        struct SourceClip
        {
            std::string Name, ID;
            std::vector<SkeletalCurve> Curves;
        };
        std::vector<SourceClip> clips;
        for (unsigned clipIndex = 0; clipIndex < m.animations_count; ++clipIndex)
        {
            const auto &animation = m.animations[clipIndex];
            Require(animation.channels_count && animation.channels_count <= rest.size() * 3,
                "Invalid skeletal animation channel count");
            std::set<std::pair<unsigned, SkeletalProperty>> targets;
            std::vector<SkeletalCurve> curves;
            size_t keyCount = 0;
            for (unsigned i = 0; i < animation.channels_count; ++i)
            {
                CheckCancelled(cancel);
                const auto &channel = animation.channels[i];
                const unsigned track = trackOf(channel.target.node);
                const auto &node = m.nodes[channel.target.node];
                Require(!node.has_matrix, "Skeletal channel targets a node with an authored matrix");
                const auto path = String(channel.target.path);
                Require(path == "translation" || path == "rotation" || path == "scale", "Unsupported skeletal channel target");
                const auto property = path == "translation" ? SkeletalProperty::Translation :
                    path == "rotation" ? SkeletalProperty::Rotation : SkeletalProperty::Scale;
                Require(targets.emplace(track, property).second, "Duplicate skeletal channel target");
                const auto &sampler = At(animation.samplers, animation.samplers_count, channel.sampler, "animation sampler");
                const auto interpolation = String(sampler.interpolation);
                Require(interpolation.empty() || interpolation == "LINEAR" || interpolation == "STEP" ||
                    interpolation == "CUBICSPLINE", "Unsupported skeletal interpolation");
                const auto mode = interpolation == "STEP" ? CurveInterpolation::Step :
                    interpolation == "CUBICSPLINE" ? CurveInterpolation::Cubic : CurveInterpolation::Linear;
                const auto times = ReadAccessor(m, views, sampler.input, 1, AccessorUse::Curve);
                const int dimensions = property == SkeletalProperty::Rotation ? 4 : 3;
                const auto values = ReadAccessor(m, views, sampler.output, dimensions, AccessorUse::Curve);
                const bool cubic = mode == CurveInterpolation::Cubic;
                Require(values.Count == times.Count * (cubic ? 3 : 1) && (!cubic || times.Count >= 2),
                    "Skeletal channel input/output counts disagree");
                keyCount += times.Count;
                Require(keyCount <= 16384, "Skeletal clip exceeds source key limit");
                SkeletalCurve curve{track, property, mode, {}, {}};
                for (unsigned k = 0; k < times.Count; ++k)
                {
                    const float time = float(times.Read(k, 0));
                    Require(time >= 0 && (curve.Times.empty() || time > curve.Times.back()),
                        "Skeletal key times must be nonnegative and strictly increasing");
                    curve.Times.push_back(time);
                }
                for (unsigned k = 0; k < values.Count; ++k)
                {
                    glm::dvec4 value(0);
                    for (int c = 0; c < dimensions; ++c)
                        value[c] = values.Read(k, c);
                    if (dimensions == 4 && (!cubic || k % 3 == 1))
                    {
                        Require(std::abs(glm::dot(value, value) - 1) < 0.0002, "Skeletal rotation key must be unit length");
                        value = glm::normalize(value);
                    }
                    curve.Values.push_back(value);
                }
                curves.push_back(std::move(curve));
            }
            std::sort(curves.begin(), curves.end(), [](const auto &a, const auto &b) {
                return std::tie(a.Track, a.Property) < std::tie(b.Track, b.Property);
            });
            std::ostringstream identity;
            identity.imbue(std::locale::classic());
            identity << std::hexfloat;
            for (const auto &curve : curves)
            {
                identity << curve.Track << ':' << int(curve.Property) << ':' << int(curve.Interpolation) << ' ';
                for (auto time : curve.Times) identity << time << ' ';
                identity << ':';
                for (const auto &value : curve.Values)
                    for (int axis = 0; axis < 4; ++axis) identity << value[axis] << ' ';
                identity << ';';
            }
            clips.push_back({Name(animation.name, "Clip", clipIndex), AssetHash(identity.str()), std::move(curves)});
        }
        if (clips.empty())
        {
            // Keep the rig usable through the same checked bind/pose path with no authored take.
            const glm::dvec4 translation(rest.front().Translation, 0);
            SkeletalCurve constant;
            constant.Track = 0;
            constant.Property = SkeletalProperty::Translation;
            constant.Interpolation = CurveInterpolation::Linear;
            constant.Times = {0, 1};
            constant.Values = {translation, translation};
            clips.push_back({"Rest Pose", AssetHash("Hazel.SkeletalRest.v1"), {std::move(constant)}});
        }
        const auto cookLibrary = [&](const std::vector<SkinJoint> &binding) {
            std::vector<SkeletalClipPayload> payloads;
            size_t retainedBytes = 0;
            for (const auto &clip : clips)
            {
                auto bytes = CookSkeletalClip(clip.Name, rest, binding, clip.Curves, cancel);
                retainedBytes += bytes.size();
                Require(retainedBytes <= SkeletalPayloadLimit, "Embedded clip library exceeds its byte budget");
                payloads.push_back({clip.ID, std::move(bytes)});
            }
            return EncodeSkeletalLibrary(payloads);
        };
        if (clipsOnly)
        {
            d.ClipLibrary = cookLibrary({{0, glm::mat4(1)}});
            CheckCancelled(cancel);
            return d;
        }
        std::vector<bool> bound(d.Meshes.size());
        bool hasSkin = false;
        for (unsigned i = 0; i < m.nodes_count; ++i)
        {
            const auto &source = m.nodes[i];
            if (trackForNode[i] < 0 || source.mesh < 0)
                continue;
            const auto track = trackOf(i);
            auto &node = d.Nodes[track];
            At(d.Meshes.data(), unsigned(d.Meshes.size()), source.mesh, "skeletal mesh");
            auto &mesh = d.Meshes[source.mesh];
            Require(!bound[source.mesh] && node.Children.empty(),
                "Skeletal mesh nodes must be leaves and use distinct mesh assets");
            bound[source.mesh] = true;
            node.AnimatedMesh = true;
            hasSkin |= source.skin == 0;
            for (auto &primitive : mesh.Primitives)
                for (auto &vertex : primitive.Vertices)
                {
                    const bool weighted = glm::dot(vertex.Weights, glm::vec4(1)) > 0;
                    Require(weighted == (source.skin == 0), "Skin attributes disagree with mesh node skin binding");
                    if (!weighted)
                        vertex.Weights.x = 1.f;
                }
            const auto binding = source.skin == 0 ? joints : std::vector<SkinJoint>{{track, glm::mat4(1)}};
            mesh.SkeletalBytes = cookLibrary(binding);
        }
        Require(hasSkin, "Selected scene has no bound skinned mesh");
        for (unsigned i = 0; i < d.Meshes.size(); ++i)
            Require(bound[i], "Skeletal import contains a mesh outside the selected scene");
    }
    CheckCancelled(cancel);
    ValidateImported(d);
    return d;
}

ImportedSceneData ReadGLB(std::string_view bytes, int scene, const Cancel &cancel)
{
    SourceResources resources;
    return ReadDocument(bytes, true, scene, cancel, resources);
}
} // namespace Hazel::Import
