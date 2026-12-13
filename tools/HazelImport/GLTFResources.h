#pragma once
#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace Hazel::Import
{
struct ImportedSceneData;
namespace GLBPrivate
{
inline constexpr size_t SourceByteLimit = 256 * 1024 * 1024;
using SourceDependencies = std::map<std::filesystem::path, std::string>;

struct SourceResources
{
    explicit SourceResources(const std::filesystem::path &source = {})
        : Directory(source.parent_path()), SourceName(source.filename()) {}

    const std::string &External(std::string_view uri);
    static int32_t ReadExternal(uint8_t **bytes, uint64_t *size, const char *uri,
                                uint32_t uriLength, void *context) noexcept;

    std::filesystem::path Directory, SourceName;
    SourceDependencies Dependencies;
    size_t RetainedBytes = 0;
    std::exception_ptr Error;
};

struct DataImage
{
    std::string_view MIME;
    std::string Bytes;
};
DataImage DecodeDataImage(std::string_view uri);
ImportedSceneData ReadDocument(std::string_view bytes, bool binary, int scene,
                               const std::function<bool()> &cancel, SourceResources &resources, bool clipsOnly = false);
}
}
