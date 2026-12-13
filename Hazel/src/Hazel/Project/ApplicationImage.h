#pragma once
#include "Hazel/Renderer/Resources/Texture.h"

namespace Hazel {
    // CPU-only path shared by Project Settings, player startup and the package auditor.
    TextureImage ReadApplicationImage(const std::filesystem::path& root,
                                      const std::filesystem::path& reference, bool icon);
    TextureImage ResizeApplicationImage(const TextureImage& source, uint32_t width, uint32_t height);
}
