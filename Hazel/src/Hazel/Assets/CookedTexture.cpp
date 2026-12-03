#include "hzpch.h"
#include "CookedTexture.h"

#include <algorithm>
#include <istream>
#include <stdexcept>
#include <string_view>

namespace Hazel
{
namespace
{
constexpr std::string_view Magic = "HZTEX001";
constexpr uint32_t HeaderBytes = 32, LevelBytes = 40;

void Require(bool condition, const char *reason)
{
    if (!condition)
        throw std::runtime_error(std::string("Cooked texture: ") + reason);
}

uint64_t ReadInteger(std::istream &stream, unsigned bytes)
{
    uint64_t result = 0;
    for (unsigned i = 0; i < bytes; ++i)
    {
        const int byte = stream.get();
        Require(byte != std::char_traits<char>::eof(), "truncated descriptor");
        result |= uint64_t(byte) << (i * 8);
    }
    return result;
}

void WriteInteger(std::string &out, uint64_t value, unsigned bytes)
{
    for (unsigned i = 0; i < bytes; ++i)
        out.push_back(char(uint8_t(value >> (i * 8))));
}

void ValidateInfo(const CookedTextureInfo &texture, uint32_t levels)
{
    Require(texture.Width && texture.Height && texture.Width <= CookedTextureDimensionLimit &&
                texture.Height <= CookedTextureDimensionLimit, "invalid base dimensions");
    Require(levels && levels <= TextureLevelCount(texture.Width, texture.Height), "invalid level count");
    Require(texture.ChannelMask == 1 || texture.ChannelMask == 3 || texture.ChannelMask == 7 ||
                texture.ChannelMask == 15, "invalid channel mask");
    Require(texture.Source == CookedTextureSource::ETC1S || texture.Source == CookedTextureSource::UASTC ||
                texture.Source == CookedTextureSource::UASTCZstandard, "unknown encoding provenance");
    Require(!texture.SRGB || texture.ChannelMask >= 7, "sRGB requires color channels");
    Require(!texture.HasBC7 || texture.ChannelMask >= 7, "BC7 requires RGB or RGBA channels");
}

void ValidateRange(CookedTextureRange range, size_t expected, uint64_t &offset, uint64_t end)
{
    if (!expected)
    {
        Require(!range.Offset && !range.Length, "unexpected representation");
        return;
    }
    Require(range.Offset == offset && range.Length == expected && offset <= end && expected <= end - offset,
            "mip payload is inconsistent, truncated, or overlaps another mip");
    offset += expected;
}
}

uint32_t TextureLevelCount(uint32_t width, uint32_t height)
{
    uint32_t levels = 1;
    for (uint32_t extent = std::max(width, height); extent > 1; extent /= 2)
        ++levels;
    return levels;
}

size_t TextureRowBytes(CookedTextureFormat format, uint32_t width)
{
    return format == CookedTextureFormat::BC7 ? ((size_t(width) + 3) / 4) * 16 : size_t(width) * 4;
}

size_t TextureLevelBytes(CookedTextureFormat format, uint32_t width, uint32_t height)
{
    if (!width || !height || width > CookedTextureDimensionLimit || height > CookedTextureDimensionLimit)
        throw std::runtime_error("Cooked texture: invalid mip dimensions");
    return TextureRowBytes(format, width) *
        (format == CookedTextureFormat::BC7 ? (size_t(height) + 3) / 4 : height);
}

uint64_t CookedTextureInfo::PayloadBytes(CookedTextureFormat format) const
{
    uint64_t bytes = 0;
    for (const auto &level : Levels)
        bytes += format == CookedTextureFormat::BC7 ? level.BC7.Length : level.RGBA8.Length;
    return bytes;
}

CookedTextureInfo ReadCookedTextureInfo(std::istream &stream)
{
    stream.seekg(0, std::ios::end);
    const auto length = stream.tellg();
    Require(length >= HeaderBytes, "invalid file size");
    Require(uint64_t(length) <= CookedTextureByteLimit, "file exceeds the 256 MiB cooked texture budget");
    stream.seekg(0);
    char magic[8];
    stream.read(magic, sizeof(magic));
    Require(bool(stream) && std::string_view(magic, sizeof(magic)) == Magic, "unknown schema");
    CookedTextureInfo texture;
    texture.Width = uint32_t(ReadInteger(stream, 4));
    texture.Height = uint32_t(ReadInteger(stream, 4));
    const auto levels = uint32_t(ReadInteger(stream, 4));
    const auto flags = uint32_t(ReadInteger(stream, 4));
    Require(flags < 64, "unknown flags");
    texture.SRGB = (flags & 1) != 0;
    texture.HasBC7 = (flags & 2) != 0;
    texture.ChannelMask = flags >> 2;
    texture.Source = CookedTextureSource(ReadInteger(stream, 4));
    Require(ReadInteger(stream, 4) == CookedTexturePolicyVersion, "unknown cooking policy");
    ValidateInfo(texture, levels);

    uint64_t offset = HeaderBytes + levels * LevelBytes;
    uint32_t width = texture.Width, height = texture.Height;
    for (uint32_t i = 0; i < levels; ++i)
    {
        CookedTextureLevel level;
        level.Width = uint32_t(ReadInteger(stream, 4));
        level.Height = uint32_t(ReadInteger(stream, 4));
        Require(level.Width == width && level.Height == height, "mip dimensions disagree with base dimensions");
        level.RGBA8 = {ReadInteger(stream, 8), ReadInteger(stream, 8)};
        level.BC7 = {ReadInteger(stream, 8), ReadInteger(stream, 8)};
        ValidateRange(level.RGBA8, TextureLevelBytes(CookedTextureFormat::RGBA8, width, height), offset, uint64_t(length));
        ValidateRange(level.BC7, texture.HasBC7 ? TextureLevelBytes(CookedTextureFormat::BC7, width, height) : 0,
                      offset, uint64_t(length));
        texture.Levels.push_back(level);
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    Require(offset == uint64_t(length), "trailing payload");
    return texture;
}

std::vector<uint8_t> ReadCookedTextureLevel(std::istream &stream, CookedTextureRange range)
{
    Require(range.Offset <= CookedTextureByteLimit && range.Length &&
                range.Length <= CookedTextureByteLimit - range.Offset, "invalid requested mip range");
    std::vector<uint8_t> data(size_t(range.Length));
    stream.seekg(std::streamoff(range.Offset));
    stream.read(reinterpret_cast<char *>(data.data()), std::streamsize(data.size()));
    Require(bool(stream), "cannot read complete mip");
    return data;
}

void EncodeCookedTexture(const CookedTexture &texture,
                         const std::function<void(std::string_view)> &write)
{
    const auto &info = texture.Info;
    Require(texture.RGBA8.size() <= TextureLevelCount(info.Width, info.Height), "invalid level count");
    const auto levels = uint32_t(texture.RGBA8.size());
    ValidateInfo(info, levels);
    Require(texture.BC7.size() == (info.HasBC7 ? levels : 0), "invalid alternative count");
    std::string out(Magic);
    WriteInteger(out, info.Width, 4);
    WriteInteger(out, info.Height, 4);
    WriteInteger(out, levels, 4);
    WriteInteger(out, (info.ChannelMask << 2) | (info.HasBC7 ? 2 : 0) | (info.SRGB ? 1 : 0), 4);
    WriteInteger(out, uint32_t(info.Source), 4);
    WriteInteger(out, CookedTexturePolicyVersion, 4);
    uint64_t offset = HeaderBytes + levels * LevelBytes;
    uint32_t width = info.Width, height = info.Height;
    for (uint32_t i = 0; i < levels; ++i)
    {
        WriteInteger(out, width, 4);
        WriteInteger(out, height, 4);
        for (auto format : {CookedTextureFormat::RGBA8, CookedTextureFormat::BC7})
        {
            if (format == CookedTextureFormat::BC7 && !info.HasBC7)
            {
                WriteInteger(out, 0, 8);
                WriteInteger(out, 0, 8);
                continue;
            }
            const auto &payload = format == CookedTextureFormat::BC7 ? texture.BC7[i] : texture.RGBA8[i];
            Require(payload.size() == TextureLevelBytes(format, width, height), "wrong mip byte count");
            Require(payload.size() <= CookedTextureByteLimit - offset, "payload exceeds file budget");
            WriteInteger(out, offset, 8);
            WriteInteger(out, payload.size(), 8);
            offset += payload.size();
        }
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    write(out);
    for (uint32_t i = 0; i < levels; ++i)
    {
        const auto &rgba = texture.RGBA8[i];
        write({reinterpret_cast<const char *>(rgba.data()), rgba.size()});
        if (info.HasBC7)
        {
            const auto &bc = texture.BC7[i];
            write({reinterpret_cast<const char *>(bc.data()), bc.size()});
        }
    }
}

std::string EncodeCookedTexture(const CookedTexture &texture)
{
    std::string bytes;
    EncodeCookedTexture(texture, [&](std::string_view chunk) { bytes.append(chunk); });
    return bytes;
}
}
