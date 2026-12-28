#include "hzpch.h"
#include "ProjectAssets.h"
#include "AssetData.h"
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Core/FileLease.h"
#include "Hazel/Core/OperationProgress.h"
#include "Hazel/Project/Project.h"
#include <algorithm>
#include <cctype>
#include <climits>
#include <map>
#include <sstream>
#include <string_view>

namespace Hazel
{
namespace
{
namespace fs = std::filesystem;
struct ReviewedSheet
{
    ContentDigest Digest;
    fs::path Texture;
    bool UsesTarget;
};
using SheetInventory = std::map<fs::path, ReviewedSheet>;

std::string TextureBytes(const fs::path& path)
{
    // Ordinary image decoding takes a signed byte count. The separate decoded
    // limit is in pixels, not bytes. Neither is the text document limit.
    return ReadAssetBytes(path, path.extension() == ".htex" ? CookedTextureByteLimit : size_t(INT_MAX));
}

struct Extent
{
    uint32_t Width, Height;
    std::string Text() const { return std::to_string(Width) + " x " + std::to_string(Height); }
};

// The ordinary decoder tolerates short reads (including an entire missing
// TGA row). Check framing before handing the same immutable bytes to it.
constexpr uint64_t MaxPixels = 67108864;

bool CompleteRaster(std::string_view bytes, bool tga)
{
    const auto* data = reinterpret_cast<const uint8_t*>(bytes.data());
    const auto word = [&](size_t at) { return uint32_t(data[at]) | (uint32_t(data[at + 1]) << 8); };
    const auto dword = [&](size_t at) { return word(at) | (word(at + 2) << 16); };
    if (!tga)
    {
        if (bytes.size() < 26 || bytes.substr(0, 2) != "BM") return false;
        const bool core = dword(14) == 12;
        if (!core && bytes.size() < 54) return false;
        const uint64_t width = core ? word(18) : dword(18);
        const auto height = core ? word(20) : dword(22);
        const uint64_t rows = height > INT_MAX ? 0u - height : height;
        const uint64_t bits = core ? word(24) : word(28);
        if (!width || !rows || !bits || bits > 32 || width * rows > MaxPixels) return false;
        const uint64_t stride = ((width * bits + 31) / 32) * 4;
        return dword(10) >= (core ? 26u : 54u) && dword(10) + rows * stride <= bytes.size();
    }

    if (bytes.size() < 18 || data[1] > 1) return false;
    const bool indexed = data[1] != 0;
    const auto type = data[2];
    if (indexed ? (type != 1 && type != 9) : (type != 2 && type != 3 && type != 10 && type != 11))
        return false;
    uint64_t remaining = uint64_t(word(12)) * word(14);
    if (remaining > MaxPixels) throw std::runtime_error("Image exceeds remaining pixel decode budget");
    size_t at = 18 + data[0];
    if (indexed) at += word(3) + word(5) * ((data[7] + 7) / 8);
    const size_t pixel = (data[16] + 7) / 8;
    if (type < 8) return at + remaining * pixel <= bytes.size();
    while (remaining)
    {
        if (at >= bytes.size()) return false;
        const auto packet = data[at++];
        const size_t count = (packet & 127) + 1;
        if (count > remaining) return false;
        at += (packet & 128) ? pixel : count * pixel;
        remaining -= count;
    }
    return at <= bytes.size();
}

bool Framed(std::string_view bytes, const fs::path& extension)
{
    if (extension == ".png")
        return bytes.substr(0, 8) == "\x89PNG\r\n\x1a\n" &&
               bytes.find(std::string_view("\0\0\0\0IEND\xae\x42\x60\x82", 12)) != std::string_view::npos;
    if (extension == ".jpg" || extension == ".jpeg")
        return bytes.substr(0, 3) == "\xff\xd8\xff" && bytes.find("\xff\xd9") != std::string_view::npos;
    if (extension == ".bmp" || extension == ".tga")
        return CompleteRaster(bytes, extension == ".tga");
    throw std::runtime_error("Unsupported source image type");
}

Extent Decode(const std::string& bytes, const fs::path& extension)
{
    if (extension == ".htex")
    {
        std::istringstream stream(bytes);
        const auto info = ReadCookedTextureInfo(stream);
        (void)ReadCookedTextureLevel(stream, info.Levels.front().RGBA8);
        return {info.Width, info.Height};
    }
    if (!Framed(bytes, extension))
        throw std::runtime_error("Incomplete image or wrong format for " + extension.u8string() +
                                 ". Export a complete image in that format and retry.");
    const auto image = Texture2D::ReadImageBytes(reinterpret_cast<const uint8_t*>(bytes.data()),
                                                 bytes.size(), ImageFormat::RGBA8, MaxPixels);
    return {image.Width, image.Height};
}

// Compare physical files too. A case alias on a folding volume may be a
// genuinely distinct texture on another volume.
bool UsesTarget(const fs::path& root, const fs::path& texture, const fs::path& target)
{
    const auto image = Project::ResolveOwnedAsset(root, texture);
    return image == target || (fs::exists(image) && fs::equivalent(image, target));
}

template<typename Visitor>
void VisitSheets(const fs::path& root, Visitor visit)
{
    for (const auto& entry : fs::recursive_directory_iterator(root))
    {
        auto extension = entry.path().extension().u8string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return char(std::tolower(c)); });
        if (extension != ".hsprites") continue;
        const auto name = entry.path().lexically_relative(root);
        try
        {
            const auto file = Project::ResolveOwnedAsset(root, name);
            if (!fs::is_regular_file(file)) throw std::runtime_error("Expected a readable sheet file");
            visit(name, FileDocument::Read(file));
        }
        catch (const std::exception& error)
        {
            throw std::runtime_error("Cannot verify " + name.generic_u8string() + ". " + error.what());
        }
    }
}

SheetInventory CheckSheets(const fs::path& root, const fs::path& destination, const fs::path& target,
                           Extent proposed)
{
    SheetInventory inventory;
    std::string problems;
    try
    {
        VisitSheets(root, [&](const fs::path& name, const std::string& text) {
            const auto sheet = ReadSpriteSheetText(text);
            const bool bound = UsesTarget(root, sheet.Texture, target);
            inventory.emplace(name, ReviewedSheet{AssetSHA256(text.data(), text.size()), sheet.Texture, bound});
            if (bound && !sheet.MatchesExtent(proposed.Width, proposed.Height))
            {
                const Extent required{sheet.Sampling.Width, sheet.Sampling.Height};
                problems += "\n" + name.generic_u8string() + " requires " + required.Text() + ".";
            }
        });
    }
    catch (const std::exception& error)
    {
        problems += "\n" + std::string(error.what());
    }
    if (!problems.empty())
    {
        std::string current;
        try
        {
            Extent size{};
            Texture2D::InspectImage(target, size.Width, size.Height);
            current = " (" + size.Text() + ")";
        }
        catch (const std::exception&) {} // A missing or damaged image can itself need repair.
        throw std::runtime_error("Cannot replace " + destination.generic_u8string() + current + " with " + proposed.Text() +
            "." + problems + "\nImport separately at a new path. To redesign the atlas, update and verify "
            "the sheets and their regions against that image before switching.");
    }
    return inventory;
}

// Re-read bytes and resolve aliases after staging. Identical metadata needs
// no second YAML parse, keeping the interval before exchange short.
void RecheckSheets(const fs::path& root, const fs::path& target, const SheetInventory& reviewed)
{
    size_t count = 0;
    VisitSheets(root, [&](const fs::path& name, const std::string& text) {
        const auto found = reviewed.find(name);
        if (found == reviewed.end() || found->second.Digest != AssetSHA256(text.data(), text.size()) ||
            found->second.UsesTarget != UsesTarget(root, found->second.Texture, target))
            throw std::runtime_error("Sheet or texture binding changed during import. Review and retry.");
        ++count;
    });
    if (count != reviewed.size())
        throw std::runtime_error("A sprite sheet disappeared during import. Check the project and retry.");
}
}

std::string ProjectAssets::TextureFileHash(const std::filesystem::path& path)
{
    return AssetHash(TextureBytes(path));
}

void ProjectAssets::InvalidateTextures()
{
    m_Images.clear();
    m_Textures.clear();
    m_Sheets.clear();
    m_Sprites.clear();
    m_Clips.clear();
    m_Graphs.clear();
    ++m_Epoch;
}

void ProjectAssets::ImportTexture(const fs::path& source, const fs::path& destination,
                                  const std::string& expectedHash, const std::string& sourceHash)
{
    const auto path = Project::ResolveOwnedAsset(m_Root, destination);
    if (source.extension() != destination.extension() || path.extension() != destination.extension())
        throw std::runtime_error("Use the source image extension for the project destination");
    const auto lock = Project::ResolveOwnedAsset(m_Root, fs::path("Intermediates/ImageImports") /
                                                (AssetHash(destination.generic_u8string()) + ".lock"));
    fs::create_directories(lock.parent_path());
    auto lease = FileLease::Try(lock);
    if (!lease) throw std::runtime_error("Another import is publishing this texture");

    const bool replacing = !expectedHash.empty();
    std::string previous;
    if (replacing)
    {
        previous = TextureBytes(path);
        if (AssetHash(previous) != expectedHash)
            throw std::runtime_error("Destination image changed since review. Reopen Reimport to review the current image.");
    }
    OperationProgress::Report("Decoding image");
    const auto bytes = TextureBytes(source);
    if (!sourceHash.empty() && AssetHash(bytes) != sourceHash)
        throw std::runtime_error("Source image changed since review. Select the source again.");
    const auto proposed = Decode(bytes, path.extension());
    SheetInventory reviewed;
    if (replacing)
    {
        OperationProgress::Report("Checking sprite sheets");
        reviewed = CheckSheets(m_Root, destination, path, proposed);
    }
    OperationProgress::Report("Publishing validated texture");
    fs::create_directories(path.parent_path());
    try
    {
        if (replacing)
        {
            FileDocument::ReplaceBinary(path, previous, bytes, [&] {
                RecheckSheets(m_Root, path, reviewed);
                if (Project::ResolveOwnedAsset(m_Root, destination) != path)
                    throw std::runtime_error("Destination changed during import. Review and retry.");
            });
        }
        else
            FileSystem::WriteFileAtomically(path, [&](std::ostream& out) {
                out.write(bytes.data(), std::streamsize(bytes.size()));
            }, WriteMode::CreateNew);
    }
    catch (const PublicationError& error)
    {
        if (error.Reason != PublicationFailure::Conflict) InvalidateTextures();
        throw;
    }
    InvalidateTextures();
}
}
