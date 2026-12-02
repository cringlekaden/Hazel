#pragma once

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <functional>
#include <string_view>
#include <string>
#include <vector>

namespace Hazel
{
enum class CookedTextureFormat { RGBA8, BC7 };
enum class CookedTextureSource : uint32_t { ETC1S = 1, UASTC = 2, UASTCZstandard = 3 };

inline constexpr uint32_t CookedTexturePolicyVersion = 1;
inline constexpr size_t CookedTextureByteLimit = 256 * 1024 * 1024;
inline constexpr uint32_t CookedTextureDimensionLimit = 16384;
struct CookedTextureRange
{
    uint64_t Offset = 0, Length = 0;
};
struct CookedTextureLevel
{
    uint32_t Width = 0, Height = 0;
    CookedTextureRange RGBA8, BC7;
};
struct CookedTextureInfo
{
    uint32_t Width = 0, Height = 0;
    bool SRGB = false, HasBC7 = false;
    uint32_t ChannelMask = 0; // Authored channels, R=1, G=2, B=4, A=8.
    CookedTextureSource Source = CookedTextureSource::ETC1S;
    std::vector<CookedTextureLevel> Levels; // All levels are authored, top-left, tightly packed.
    uint64_t PayloadBytes(CookedTextureFormat format) const;
};
struct CookedTexture
{
    CookedTextureInfo Info;
    std::vector<std::vector<uint8_t>> RGBA8, BC7;
};

uint32_t TextureLevelCount(uint32_t width, uint32_t height);
size_t TextureLevelBytes(CookedTextureFormat format, uint32_t width, uint32_t height);
size_t TextureRowBytes(CookedTextureFormat format, uint32_t width);
void EncodeCookedTexture(const CookedTexture &texture,
                         const std::function<void(std::string_view)> &write);
std::string EncodeCookedTexture(const CookedTexture &texture);
CookedTextureInfo ReadCookedTextureInfo(std::istream &stream);
std::vector<uint8_t> ReadCookedTextureLevel(std::istream &stream, CookedTextureRange range);
}
