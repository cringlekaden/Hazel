#include "GLBMeshopt.h"
#include "meshoptimizer.h"
#include <stdexcept>

namespace Hazel::Import::GLBPrivate
{
namespace
{
int SignedChannel(const uint8_t *bytes, size_t width)
{
    const int value = width == 1 ? bytes[0] : bytes[0] | (int(bytes[1]) << 8);
    const int sign = width == 1 ? 128 : 32768;
    return value >= sign ? value - sign * 2 : value;
}

void ValidateFilter(const MeshoptView &view, const std::vector<uint8_t> &bytes)
{
    const auto invalid = [] { throw std::runtime_error("invalid meshopt filter input"); };
    if (view.Filter == MeshoptFilter::Exponential)
    {
        for (size_t i = 3; i < bytes.size(); i += 4)
        {
            const auto exp = SignedChannel(bytes.data() + i, 1);
            if (exp < -100 || exp > 100)
                invalid();
        }
        return;
    }

    const auto width = view.Stride / 4;
    for (size_t offset = 0; offset < bytes.size(); offset += view.Stride)
    {
        const auto row = bytes.data() + offset;
        const int x = SignedChannel(row, width), y = SignedChannel(row + width, width);
        const int z = SignedChannel(row + width * 2, width);
        if (view.Filter == MeshoptFilter::Color)
        {
            const auto alpha = row + width * 3;
            unsigned max = width == 1 ? alpha[0] : alpha[0] | (unsigned(alpha[1]) << 8);
            if (max < 2)
                invalid();
            max |= max >> 1;
            max |= max >> 2;
            max |= max >> 4;
            max |= max >> 8;
            const int luma = width == 1 ? row[0] : row[0] | (int(row[1]) << 8);
            const int chromaLimit = int(max / 2);
            if (unsigned(luma) > max || y < -chromaLimit || y > chromaLimit ||
                z < -chromaLimit || z > chromaLimit || unsigned(luma + y - z) > max ||
                unsigned(luma + z) > max || unsigned(luma - y - z) > max)
                invalid();
        }
        else
        {
            const int max = view.Filter == MeshoptFilter::Octahedral ? z :
                SignedChannel(row + width * 3, width) | 3;
            if (max <= 0 || (max & (max + 1)) || x < -max || x > max ||
                y < -max || y > max ||
                (view.Filter == MeshoptFilter::Quaternion && (max < 7 || z < -max || z > max)))
                invalid();
        }
    }
}
}

std::vector<uint8_t> DecodeMeshopt(const MeshoptView &view, const uint8_t *source)
{
    const auto decodeFailed = [] { throw std::runtime_error("invalid meshopt bitstream"); };
    const auto expectedHeader = view.Mode == MeshoptMode::Attributes ? 0xa0 :
        view.Mode == MeshoptMode::Triangles ? 0xe1 : 0xd1;
    if (!view.Length || (source[0] != expectedHeader &&
        !(view.Khronos && view.Mode == MeshoptMode::Attributes && source[0] == 0xa1)))
        decodeFailed();

    if (view.Mode != MeshoptMode::Attributes)
    {
        // Decode to the full index width so a malformed stream cannot wrap an index
        // when the declared decoded component type is UNSIGNED_SHORT.
        std::vector<uint32_t> indices(view.Count);
        const int status = view.Mode == MeshoptMode::Triangles ?
            meshopt_decodeIndexBuffer(indices.data(), view.Count, sizeof(uint32_t), source, view.Length) :
            meshopt_decodeIndexSequence(indices.data(), view.Count, sizeof(uint32_t), source, view.Length);
        if (status)
            decodeFailed();
        std::vector<uint8_t> result(view.Count * view.Stride);
        for (size_t i = 0; i < indices.size(); ++i)
        {
            if (view.Stride == 2 && indices[i] > UINT16_MAX)
                decodeFailed();
            for (size_t byte = 0; byte < view.Stride; ++byte)
                result[i * view.Stride + byte] = uint8_t(indices[i] >> (8 * byte));
        }
        return result;
    }

    std::vector<uint8_t> result(view.Count * view.Stride);
    if (meshopt_decodeVertexBuffer(result.data(), view.Count, view.Stride, source, view.Length))
        decodeFailed();
    if (view.Filter == MeshoptFilter::None)
        return result;

    ValidateFilter(view, result);
    switch (view.Filter)
    {
    case MeshoptFilter::Octahedral: meshopt_decodeFilterOct(result.data(), view.Count, view.Stride); break;
    case MeshoptFilter::Quaternion: meshopt_decodeFilterQuat(result.data(), view.Count, view.Stride); break;
    case MeshoptFilter::Exponential: meshopt_decodeFilterExp(result.data(), view.Count, view.Stride); break;
    case MeshoptFilter::Color: meshopt_decodeFilterColor(result.data(), view.Count, view.Stride); break;
    case MeshoptFilter::None: break;
    }
    return result;
}
}
