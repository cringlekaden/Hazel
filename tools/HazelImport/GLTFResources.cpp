#include "GLTFResources.h"
#include "Hazel/Assets/AssetData.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Utils/UTF8.h"
#include <stdexcept>

namespace Hazel::Import::GLBPrivate
{
namespace
{
int Hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

std::filesystem::path LocalPath(std::string_view uri)
{
    if (uri.empty() || uri.size() >= 4096 || uri.find_first_of("?#:\\") != uri.npos)
        throw std::runtime_error("source resource URI must be a relative local path");
    std::string path;
    path.reserve(uri.size());
    for (size_t i = 0; i < uri.size(); ++i)
    {
        char ch = uri[i];
        if (ch == '%')
        {
            if (uri.size() - i < 3 || Hex(uri[i + 1]) < 0 || Hex(uri[i + 2]) < 0)
                throw std::runtime_error("invalid percent escape in source resource URI");
            ch = char(Hex(uri[i + 1]) * 16 + Hex(uri[i + 2]));
            i += 2;
            if (ch == '/')
                throw std::runtime_error("encoded path separator in source resource URI");
        }
        if (ch == '\\' || static_cast<unsigned char>(ch) < 32)
            throw std::runtime_error("invalid character in source resource URI");
        path += ch;
    }
    UTF8::Validate(path);
    const auto relative = std::filesystem::u8path(path);
    AssetPath(relative);
    return relative.lexically_normal();
}

int Base64(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
}

const std::string &SourceResources::External(std::string_view uri)
{
    if (Directory.empty())
        throw std::runtime_error("external resource requires an on-disk source directory");
    const auto path = LocalPath(uri);
    if (auto found = Dependencies.find(path); found != Dependencies.end())
        return found->second;
    const auto file = Project::ResolveOwnedAsset(Directory, path);
    if (file == Project::ResolveOwnedAsset(Directory, SourceName) ||
        file.extension() == ".gltf" || file.extension() == ".glb")
        throw std::runtime_error("source dependency references a glTF document");
    try
    {
        auto bytes = ReadAssetBytes(file, SourceByteLimit - RetainedBytes);
        RetainedBytes += bytes.size();
        return Dependencies.emplace(path, std::move(bytes)).first->second;
    }
    catch (const std::exception &error)
    {
        throw std::runtime_error("source dependency " + path.generic_u8string() + ": " + error.what());
    }
}

int32_t SourceResources::ReadExternal(uint8_t **bytes, uint64_t *size, const char *uri,
                                     uint32_t uriLength, void *context) noexcept
{
    auto &resources = *static_cast<SourceResources *>(context);
    if (resources.Error)
        return 0;
    try
    {
        const auto &contents = resources.External({uri, uriLength});
        *bytes = reinterpret_cast<uint8_t *>(const_cast<char *>(contents.data()));
        *size = contents.size();
        return 1;
    }
    catch (...)
    {
        resources.Error = std::current_exception();
        return 0;
    }
}

DataImage DecodeDataImage(std::string_view uri)
{
    const auto separator = uri.find(";base64,");
    if (separator == uri.npos || separator <= 5)
        throw std::runtime_error("image data URI requires a MIME type and base64 payload");
    DataImage image{uri.substr(5, separator - 5), {}};
    const auto payload = uri.substr(separator + 8);
    if (payload.empty() || payload.size() % 4 || payload.size() / 4 > SourceByteLimit / 3)
        throw std::runtime_error("invalid or excessive image data URI length");
    const auto padding = payload.back() == '=' ? (payload[payload.size() - 2] == '=' ? 2u : 1u) : 0u;
    image.Bytes.resize(payload.size() / 4 * 3 - padding);
    for (size_t i = 0, out = 0; i < payload.size(); i += 4)
    {
        const auto a = Base64(payload[i]), b = Base64(payload[i + 1]);
        const bool last = i + 4 == payload.size();
        const auto c = last && padding == 2 ? 0 : Base64(payload[i + 2]);
        const auto d = last && padding ? 0 : Base64(payload[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0 ||
            (last && ((padding == 2 && (b & 15)) || (padding == 1 && (c & 3)))))
            throw std::runtime_error("invalid base64 image data");
        image.Bytes[out++] = char((a << 2) | (b >> 4));
        if (out < image.Bytes.size()) image.Bytes[out++] = char((b << 4) | (c >> 2));
        if (out < image.Bytes.size()) image.Bytes[out++] = char((c << 6) | d);
    }
    return image;
}
}
