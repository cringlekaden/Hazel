#include "BasisTexture.h"
#include "Hazel/Core/OperationProgress.h"
#include "Hazel/Renderer/Resources/Texture.h"
#include "transcoder/basisu_transcoder.h"

#include <algorithm>
#include <cstring>
#include <chrono>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string_view>

namespace Hazel::Import
{
namespace
{
void Require(bool valid, const char *reason)
{
    if (!valid)
        throw std::runtime_error(std::string("KHR_texture_basisu: ") + reason);
}

// The fixed KTX index and descriptor are validated before the transcoder may
// allocate from them. The codec remains responsible for the actual bitstreams.
class Container
{
public:
    Container(const uint8_t *data, size_t bytes) : Data(data), Size(bytes) {}

    uint64_t Integer(size_t offset, size_t width) const
    {
        Require(offset <= Size && width <= Size - offset, "truncated container field");
        uint64_t result = 0;
        for (size_t i = 0; i < width; ++i)
            result |= uint64_t(Data[offset + i]) << (8 * i);
        return result;
    }

    void Range(uint64_t offset, uint64_t length, uint64_t alignment)
    {
        Require(length && offset >= IndexEnd && offset <= Size && length <= Size - offset &&
                    offset % alignment == 0, "invalid container section range or alignment");
        Ranges.emplace_back(offset, offset + length);
    }

    void ValidateSections()
    {
        std::sort(Ranges.begin(), Ranges.end());
        for (size_t i = 1; i < Ranges.size(); ++i)
            Require(Ranges[i - 1].second <= Ranges[i].first, "overlapping container sections");
    }

    const uint8_t *Data;
    size_t Size, IndexEnd = 0;
    std::vector<std::pair<uint64_t, uint64_t>> Ranges;
};

void ValidateMetadata(const Container &source, size_t begin, size_t end)
{
    std::set<std::string_view> keys;
    while (begin < end)
    {
        Require(end - begin >= 4, "truncated key/value length");
        const auto count = size_t(source.Integer(begin, 4));
        begin += 4;
        Require(count >= 2 && count <= end - begin, "truncated key/value data");
        std::string_view entry(reinterpret_cast<const char *>(source.Data + begin), count);
        const auto split = entry.find('\0');
        Require(split != entry.npos && split && keys.insert(entry.substr(0, split)).second,
                "missing or duplicate key/value metadata name");
        const auto key = entry.substr(0, split);
        auto value = entry.substr(split + 1);
        if (!value.empty() && value.back() == '\0')
            value.remove_suffix(1);
        if (key == "KTXorientation")
            Require(value == "rd", "orientation must be top-left (rd)");
        if (key == "KTXswizzle")
            Require(value == "rgba", "texture swizzle must be rgba");
        if (key == "KTXanimData")
            Require(false, "animated textures are unsupported");
        const auto padded = (count + 3) & ~size_t(3);
        Require(padded <= end - begin, "truncated key/value padding");
        for (size_t i = count; i < padded; ++i)
            Require(source.Data[begin + i] == 0, "invalid key/value padding");
        begin += padded;
    }
}

void ValidateETC1S(const Container &source, uint64_t sgd, uint64_t length, uint32_t levels,
                   bool alpha)
{
    constexpr uint32_t globalHeader = 20, descriptor = 20;
    const auto descriptorsEnd = globalHeader + levels * descriptor;
    Require(length >= descriptorsEnd && source.Integer(size_t(sgd), 2) &&
                source.Integer(size_t(sgd + 2), 2), "invalid BasisLZ global header");
    uint64_t total = descriptorsEnd;
    for (size_t i = 4; i < globalHeader; i += 4)
        total += source.Integer(size_t(sgd + i), 4);
    Require(total == length, "BasisLZ table lengths do not match global data");
    for (uint32_t level = 0; level < levels; ++level)
    {
        const auto at = size_t(sgd + globalHeader + level * descriptor);
        const auto levelLength = source.Integer(88 + size_t(level) * 24, 8);
        const auto rgbAt = source.Integer(at + 4, 4), rgbBytes = source.Integer(at + 8, 4);
        const auto alphaAt = source.Integer(at + 12, 4), alphaBytes = source.Integer(at + 16, 4);
        Require(!source.Integer(at, 4) && rgbBytes && rgbAt <= levelLength &&
                    rgbBytes <= levelLength - rgbAt, "invalid BasisLZ RGB slice");
        if (alpha)
            Require(alphaBytes && alphaAt <= levelLength && alphaBytes <= levelLength - alphaAt &&
                        (rgbAt + rgbBytes <= alphaAt || alphaAt + alphaBytes <= rgbAt),
                    "invalid or overlapping BasisLZ second slice");
        else
            Require(!alphaAt && !alphaBytes, "unexpected BasisLZ second slice");
    }
}
}

CookedTexture DecodeBasisTexture(const uint8_t *data, size_t bytes, size_t retainedBudget, const Cancel &cancel)
{
    Require(data && bytes >= 80 && bytes <= 64 * 1024 * 1024 &&
                std::memcmp(data, basist::g_ktx2_file_identifier, 12) == 0, "invalid KTX2 signature or size");
    Container source(data, bytes);
    CookedTexture out;
    auto &info = out.Info;
    info.Width = uint32_t(source.Integer(20, 4));
    info.Height = uint32_t(source.Integer(24, 4));
    const auto levels = uint32_t(source.Integer(40, 4));
    const auto scheme = source.Integer(44, 4);
    Require(!source.Integer(12, 4) && source.Integer(16, 4) == 1 &&
                !source.Integer(28, 4) && !source.Integer(32, 4) && source.Integer(36, 4) == 1,
            "expected 2D, single-face Basis Universal texture with no array or depth");
    Require(info.Width && info.Height && info.Width % 4 == 0 && info.Height % 4 == 0 &&
                info.Width <= CookedTextureDimensionLimit && info.Height <= CookedTextureDimensionLimit,
            "base dimensions must be positive supported multiples of four");
    Require(levels && levels <= TextureLevelCount(info.Width, info.Height), "invalid mip count");
    source.IndexEnd = 80 + levels * 24;
    Require(source.IndexEnd <= bytes, "truncated mip index");

    const auto dfd = size_t(source.Integer(48, 4)), dfdLength = size_t(source.Integer(52, 4));
    source.Range(dfd, dfdLength, 4);
    Require((dfdLength == 44 || dfdLength == 60) && source.Integer(dfd, 4) == dfdLength &&
                !source.Integer(dfd + 4, 4) && source.Integer(dfd + 8, 2) == 2 &&
                source.Integer(dfd + 10, 2) == dfdLength - 4 &&
                source.Integer(dfd + 16, 4) == 0x0303, "invalid Basis Universal data format descriptor");
    const auto model = source.Integer(dfd + 12, 1);
    const auto primaries = source.Integer(dfd + 13, 1), transfer = source.Integer(dfd + 14, 1);
    Require(!source.Integer(dfd + 15, 1), "premultiplied alpha or unknown DFD flags");
    info.SRGB = transfer == 2;
    Require((info.SRGB && primaries == 1) || (transfer == 1 && primaries == 0),
            "expected BT.709/sRGB color or unspecified/linear data");
    const bool etc1s = model == 163;
    Require((etc1s && scheme == 1) || (model == 166 && (scheme == 0 || scheme == 2)),
            "expected ETC1S BasisLZ or UASTC LDR with optional Zstandard");
    info.Source = etc1s ? CookedTextureSource::ETC1S :
        scheme == 2 ? CookedTextureSource::UASTCZstandard : CookedTextureSource::UASTC;
    const auto planes = source.Integer(dfd + 20, 8);
    // Older KTX2 BasisLZ writers used zero for the supercompressed planes.
    Require(etc1s ? (!planes || planes == (dfdLength == 60 ? 0x0808u : 8u)) : planes == 16,
            "invalid DFD plane sizes");
    Require(!source.Integer(dfd + 28, 2) && source.Integer(dfd + 30, 1) == (etc1s ? 63 : 127) &&
                !source.Integer(dfd + 32, 4), "invalid DFD primary sample layout");
    if (dfdLength == 60)
        Require(etc1s && source.Integer(dfd + 44, 2) == 64 && source.Integer(dfd + 46, 1) == 63 &&
                    !source.Integer(dfd + 48, 4), "invalid DFD secondary sample layout");
    const auto first = source.Integer(dfd + 31, 1) & 15;
    const bool secondSample = dfdLength == 60;
    const auto second = secondSample ? source.Integer(dfd + 47, 1) & 15 : 0;
    if (etc1s)
    {
        if (first == 0 && (!secondSample || second == 15)) info.ChannelMask = secondSample ? 15 : 7;
        if (first == 3 && (!secondSample || second == 4)) info.ChannelMask = secondSample ? 3 : 1;
    }
    else if (!secondSample)
    {
        if (first == 0) info.ChannelMask = 7;
        if (first == 3) info.ChannelMask = 15;
        if (first == 4) info.ChannelMask = 1;
        if (first == 6) info.ChannelMask = 3;
    }
    Require(info.ChannelMask && (!info.SRGB || info.ChannelMask >= 7), "unsupported DFD channel layout");
    info.HasBC7 = info.ChannelMask >= 7;

    const auto kvd = size_t(source.Integer(56, 4)), kvdLength = size_t(source.Integer(60, 4));
    Require(kvdLength <= 64 * 1024, "key/value metadata exceeds 64 KiB");
    if (kvdLength)
    {
        source.Range(kvd, kvdLength, 4);
        ValidateMetadata(source, kvd, kvd + kvdLength);
    }
    else
        Require(!kvd, "unexpected key/value metadata offset");
    const auto sgd = source.Integer(64, 8), sgdLength = source.Integer(72, 8);
    if (etc1s)
        source.Range(sgd, sgdLength, 8);
    else
        Require(!sgd && !sgdLength, "unexpected UASTC global data");

    uint32_t width = info.Width, height = info.Height;
    uint64_t payload = 0, previousLevel = bytes;
    for (uint32_t i = 0; i < levels; ++i)
    {
        const size_t at = 80 + i * 24;
        const auto offset = source.Integer(at, 8), length = source.Integer(at + 8, 8);
        const auto uncompressed = source.Integer(at + 16, 8);
        const auto blockBytes = TextureLevelBytes(CookedTextureFormat::BC7, width, height);
        source.Range(offset, length, scheme == 0 ? 16 : 1);
        Require(offset + length <= previousLevel &&
                    (etc1s ? !uncompressed : uncompressed == blockBytes) &&
                    (scheme != 0 || length == blockBytes), "invalid mip ordering or uncompressed length");
        previousLevel = offset;
        payload += TextureLevelBytes(CookedTextureFormat::RGBA8, width, height) + (info.HasBC7 ? blockBytes : 0);
        Require(payload + 32 + 40 * levels <= CookedTextureByteLimit,
                "cooked texture exceeds the 256 MiB file budget (RGBA8 and optional BC7 mip chains)");
        Require(payload <= retainedBudget,
                "transcoded texture exceeds the remaining 256 MiB import image budget");
        Require(etc1s || blockBytes <= 64 * 1024 * 1024, "UASTC decode scratch exceeds 64 MiB");
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    source.ValidateSections();
    if (etc1s)
        ValidateETC1S(source, sgd, sgdLength, levels, secondSample);

    using Clock = std::chrono::steady_clock;
    const bool trace = Texture2D::TraceFileLoads();
    const auto started = trace ? Clock::now() : Clock::time_point{};
    Clock::duration rgbaTime{}, bc7Time{};
    static std::once_flag init;
    std::call_once(init, basist::basisu_transcoder_init);
    basist::ktx2_transcoder transcoder;
    Require(transcoder.init(data, uint32_t(bytes)) && transcoder.get_levels() == levels &&
                (etc1s ? transcoder.is_etc1s() : transcoder.is_uastc()) && transcoder.start_transcoding(),
            "transcoder rejected the KTX2 header or shared tables");
    const auto setupFinished = trace ? Clock::now() : Clock::time_point{};
    width = info.Width;
    height = info.Height;
    for (uint32_t i = 0; i < levels; ++i)
    {
        CheckCancelled(cancel);
        basist::ktx2_image_level_info level{};
        Require(transcoder.get_image_level_info(level, i, 0, 0) &&
                    level.m_orig_width == width && level.m_orig_height == height,
                "transcoder mip dimensions disagree with KTX2");
        auto &rgba = out.RGBA8.emplace_back(TextureLevelBytes(CookedTextureFormat::RGBA8, width, height));
        const auto beforeRGBA = trace ? Clock::now() : Clock::time_point{};
        Require(transcoder.transcode_image_level(i, 0, 0, rgba.data(), uint32_t(rgba.size() / 4),
                    basist::transcoder_texture_format::cTFRGBA32), "RGBA8 transcode failed");
        if (trace)
            rgbaTime += Clock::now() - beforeRGBA;
        if (info.HasBC7)
        {
            auto &bc = out.BC7.emplace_back(TextureLevelBytes(CookedTextureFormat::BC7, width, height));
            const auto beforeBC7 = trace ? Clock::now() : Clock::time_point{};
            Require(transcoder.transcode_image_level(i, 0, 0, bc.data(), uint32_t(bc.size() / 16),
                        basist::transcoder_texture_format::cTFBC7_RGBA), "BC7 transcode failed");
            if (trace)
                bc7Time += Clock::now() - beforeBC7;
        }
        else
            for (size_t p = 0; p < rgba.size(); p += 4)
            {
                // ETC1S RRR/GGG stores its second independent plane in alpha.
                rgba[p + 1] = info.ChannelMask == 3 ? rgba[p + (etc1s ? 3 : 1)] : 0;
                rgba[p + 2] = 0;
                rgba[p + 3] = 255;
            }
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    if (trace)
        OperationProgress::Report("Texture Basis setup_ms=" + std::to_string(
            std::chrono::duration<double, std::milli>(setupFinished - started).count()) +
            " rgba8_transcode_ms=" + std::to_string(std::chrono::duration<double, std::milli>(rgbaTime).count()) +
            " bc7_transcode_ms=" + std::to_string(std::chrono::duration<double, std::milli>(bc7Time).count()) +
            " payload_bytes=" + std::to_string(payload));
    return out;
}
}
