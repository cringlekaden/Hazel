#pragma once
#include "Hazel/Assets/ProjectAssets.h"
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace CookedTextureChecks
{
inline float DecodeSRGB(float value)
{
    return value <= .04045f ? value / 12.92f : std::pow((value + .055f) / 1.055f, 2.4f);
}

template<class Sample>
void Run(const std::filesystem::path& asset, Sample sample)
{
    using namespace Hazel;
    std::ifstream file(asset, std::ios::binary);
    const auto info = ReadCookedTextureInfo(file);
    if (info.Width != 16 || info.Height != 8 || info.Levels.size() != 5)
        throw std::runtime_error("Expected 16x8 five-mip texture qualification input");
    auto assets = CreateRef<ProjectAssets>(asset.parent_path());
    auto spec = TextureSpecification::FileDefaults();
    spec.Encoding = info.SRGB ? TextureEncoding::SRGB : TextureEncoding::Linear;
    spec.MinFilter = TextureFilter::NearestMipmapNearest;
    spec.MagFilter = TextureFilter::Nearest;
    auto image = assets->Texture(asset.filename(), spec);
    spec.WrapS = TextureWrap::MirroredRepeat;
    auto alternate = assets->Texture(asset.filename(), spec);
    if (alternate == image || alternate->GetEditorTexture().Handle != image->GetEditorTexture().Handle ||
        !(assets->Texture(asset.filename(), spec) == alternate))
        throw std::runtime_error("Cooked image and sampler identities were not shared correctly");

    const auto& storage = *alternate->GetCookedStorage();
    const auto pixels = sample(alternate);
    float nativeError = 0, sourceError = 0;
    for (size_t i = 0; i < info.Levels.size(); ++i)
    {
        const auto fallback = ReadCookedTextureLevel(file, info.Levels[i].RGBA8);
        const bool alpha = (info.ChannelMask & 8) != 0;
        const std::array<float,4> authored = {float(40+40*i), float(200-30*i), float(70+20*i),
                                               alpha ? float(64+40*i) : 255.f};
        for (size_t c = 0; c < 4; ++c)
        {
            const bool srgb = info.SRGB && c < 3;
            const auto decode = [srgb](float value) {return srgb ? DecodeSRGB(value/255.f) : value/255.f;};
            nativeError = std::max(nativeError, std::abs(pixels[i][c] - decode(fallback[0+c])));
            sourceError = std::max(sourceError, std::abs(decode(fallback[c]) - decode(authored[c])));
            if (!std::isfinite(pixels[i][c])) throw std::runtime_error("Invalid cooked GPU sample");
        }
    }
    // 1/255 accommodates GPU conversion precision. BC7 permits additional
    // endpoint quantization and sRGB expansion from a second block codec.
    const float limit = storage.Format == CookedTextureFormat::BC7 ? .045f : .005f;
    std::cout << asset.filename().string() << " max GPU error " << nativeError
              << ", max source error " << sourceError << ", payload " << storage.PayloadBytes
              << ", allocation " << storage.AllocatedBytes << " (" << storage.Selection << ")\n";
    if (nativeError > limit || sourceError > .085f)
        throw std::runtime_error("Authored mip GPU sample exceeded qualification tolerance");
}
}
