#include "hzpch.h"
#include "ApplicationImage.h"
#include "Project.h"
#include "Hazel/Core/FileSystem.h"
#include <cmath>

namespace Hazel {
    TextureImage ReadApplicationImage(const std::filesystem::path& root,
                                      const std::filesystem::path& reference, bool icon)
    {
        try {
            auto path = Project::ResolveOwnedAsset(root, reference);
            auto ext = path.extension().string();
            for (auto& c : ext) if (c >= 'A' && c <= 'Z') c = char(c + ('a' - 'A'));
            if (ext != ".png" && ext != ".jpg" && ext != ".jpeg")
                throw std::runtime_error("Choose an 8-bit PNG or JPEG");
            if (!std::filesystem::is_regular_file(path)) throw std::runtime_error("File missing");
            if (std::filesystem::file_size(path) > 32 * 1024 * 1024)
                throw std::runtime_error("Choose an image under 32 MiB");
            ScopedBuffer bytes(FileSystem::ReadFileBinary(path));
            auto image = Texture2D::ReadImageBytes(bytes.Data(), size_t(bytes.Size()), ImageFormat::RGBA8,
                                                   icon ? 2048 * 2048 : 4096 * 4096, true);
            if (icon && (image.Width != image.Height || image.Width < 16))
                throw std::runtime_error("Choose a square icon, 16 to 2048 px");
            if (image.Width > 4096 || image.Height > 4096)
                throw std::runtime_error("Choose a splash up to 4096 px per side");
            return image;
        } catch (const std::exception& e) {
            throw std::runtime_error(std::string(icon ? "Application icon " : "Startup splash ") +
                reference.generic_u8string() + ": " + e.what() + ". Choose another image or restore defaults.");
        }
    }

    // Area sample in premultiplied alpha so invisible RGB never bleeds into small icons.
    // A one-pixel minimum footprint interpolates between neighbours when enlarging.
    TextureImage ResizeApplicationImage(const TextureImage& source, uint32_t width, uint32_t height)
    {
        if (source.Format != ImageFormat::RGBA8 || !width || !height || !source.Width || !source.Height ||
            source.Width > 4096 || source.Height > 4096 || width > 4096 || height > 4096 ||
            source.Pixels.size() != size_t(source.Width)*source.Height*4)
            throw std::invalid_argument("Expected RGBA application image");
        if (width == source.Width && height == source.Height) return source;
        TextureImage result{width, height, ImageFormat::RGBA8, std::vector<uint8_t>(size_t(width)*height*4)};
        const double dx = double(source.Width)/width, dy = double(source.Height)/height;
        const double padX = std::max(0., (1-dx)/2), padY = std::max(0., (1-dy)/2);
        for (uint32_t y = 0; y < height; ++y) {
            const double y0 = std::max(0., y*dy-padY), y1 = std::min(double(source.Height), (y+1)*dy+padY);
            for (uint32_t x = 0; x < width; ++x) {
                double rgb[3]{}, alpha = 0;
                const double x0 = std::max(0., x*dx-padX), x1 = std::min(double(source.Width), (x+1)*dx+padX);
                for (uint32_t j = uint32_t(y0); j < y1 && j < source.Height; ++j) {
                    double h = std::min(y1, j+1.) - std::max(y0, double(j));
                    for (uint32_t i = uint32_t(x0); i < x1 && i < source.Width; ++i) {
                        auto p = &source.Pixels[(size_t(j)*source.Width+i)*4];
                        double a = p[3]*h*(std::min(x1, i+1.) - std::max(x0, double(i)));
                        alpha += a;
                        for (int c = 0; c < 3; ++c) rgb[c] += a*p[c];
                    }
                }
                auto pixel = &result.Pixels[(size_t(y)*width+x)*4];
                if (alpha > 0)
                    for (int c = 0; c < 3; ++c) pixel[c] = uint8_t(std::lround(rgb[c]/alpha));
                pixel[3] = uint8_t(std::lround(alpha/((x1-x0)*(y1-y0))));
            }
        }
        return result;
    }
}
