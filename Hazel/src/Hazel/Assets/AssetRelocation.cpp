#include "hzpch.h"
#include "Hazel/Core/FileDocument.h"
#include "AssetRelocation.h"
#include "AssetData.h"
#include "Hazel/Animation/SkeletalGraph.h"
#include "RelocateImport.h"
#include "RelocationReferences.h"
#include "Hazel/Core/Log.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Project/Project.h"
#include <fstream>
#include <map>
#include <yaml-cpp/yaml.h>

namespace Hazel
{
namespace
{
namespace fs = std::filesystem;
constexpr auto Journal = ".hazel-relocation";
constexpr auto Lock = ".hazel-relocation.lock";

void Require(bool valid, const char* message)
{
    if (!valid)
        throw std::runtime_error(message);
}

bool Within(const fs::path& path, const fs::path& parent)
{
    const auto tail = path.lexically_relative(parent);
    return !tail.empty() && *tail.begin() != "..";
}

fs::path Moved(const fs::path& path, const fs::path& from, const fs::path& to)
{
    if (path == from) return to;
    return Within(path, from) ? to / path.lexically_relative(from) : path;
}

void CheckAsset(const fs::path& root, const fs::path& path)
{
    AssetPath(path);
    Require(*path.begin() != "Intermediates", "Choose an authored asset outside Intermediates");
    for (const auto& part : path)
        Require(part.u8string().front() != '.', "Hidden entries cannot be relocated");
    auto current = root;
    for (const auto& part : path)
    {
        current /= part;
        Require(!fs::is_symlink(fs::symlink_status(current)), "Cannot relocate through a symbolic link");
    }
}

void Write(const fs::path& path, const std::string& bytes)
{
    std::ofstream file;
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.open(path, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    file.close();
}

bool ExactEntry(const fs::path& path)
{
    for (const auto& entry : fs::directory_iterator(path.parent_path()))
        if (entry.path().filename() == path.filename()) return true;
    return false;
}

fs::path Descriptor(const fs::path& root, const fs::path& file)
{
    Require(file.is_absolute() && file == file.lexically_normal() && file.extension() == ".hproj" &&
            Within(root, fs::canonical(file.parent_path())) && !fs::is_symlink(file),
            "Unexpected project descriptor location");
    const auto descriptor = YAML::Load(ReadAssetBytes(file, 8 * 1024 * 1024));
    const auto directory = Project::NormalizeAssetPath(fs::u8path(descriptor["Project"]["AssetDirectory"].as<std::string>()));
    Require(!directory.is_absolute() && fs::equivalent(file.parent_path() / directory, root),
            "Project descriptor does not own this asset directory");
    return fs::canonical(file.parent_path()) / file.filename();
}

bool JournalMarker(const fs::path& directory)
{
    const auto marker = directory / "hazel-relocation-v1";
    return !fs::is_symlink(marker) && fs::is_directory(marker) && fs::is_empty(marker);
}

void RemoveRetired(const fs::path& retired)
{
    const auto marker = retired / "hazel-relocation-v1";
    Require(!fs::is_symlink(retired) && fs::is_directory(retired) &&
            (fs::is_empty(retired) || JournalMarker(retired)), "Unrecognized retired relocation journal");
    for (const auto& entry : fs::directory_iterator(retired))
        if (entry.path() != marker) fs::remove_all(entry.path());
    fs::remove(marker);
    fs::remove(retired);
}

void Recover(const fs::path& root)
{
    const auto journal = root / Journal;
    if (!fs::exists(journal)) return;
    Require(!fs::is_symlink(journal) && fs::is_directory(journal) &&
            (fs::is_empty(journal) || JournalMarker(journal)), "Invalid relocation journal");
    // The ledger is published before the first project mutation. Keep it until
    // recovery has finished, including if recovery is itself interrupted.
    if (fs::exists(journal / "plan") && !fs::exists(journal / "committed"))
    {
        Require(!fs::is_symlink(journal / "plan"), "Invalid relocation ledger");
        const auto plan = YAML::Load(ReadAssetBytes(journal / "plan", 8 * 1024 * 1024));
        const auto from = fs::u8path(plan["from"].as<std::string>());
        const auto to = fs::u8path(plan["to"].as<std::string>());
        CheckAsset(root, from);
        CheckAsset(root, to);
        size_t i = 0;
        for (const auto& node : plan["files"])
        {
            auto path = fs::u8path(node.as<std::string>());
            if (path.is_absolute()) path = Descriptor(root, path);
            else
            {
                CheckAsset(root, path);
                const auto relocated = Moved(path, from, to);
                CheckAsset(root, relocated);
                path = root / relocated;
            }
            const auto original = journal / ("original-" + std::to_string(i++));
            if (!fs::exists(original)) continue;
            Require(!fs::is_symlink(original) && fs::is_regular_file(original), "Invalid relocation backup");
            fs::rename(original, path);
        }
        auto restoreMove = [&](const fs::path& oldPath, const fs::path& newPath, const std::string& name) {
            const auto transit = journal / name;
            if (!fs::exists(transit) && fs::exists(journal / (name + "-started")) && ExactEntry(root / newPath))
                FileSystem::PublishDirectoryNew(root / newPath, transit);
            if (fs::exists(transit))
                FileSystem::PublishDirectoryNew(transit, root / oldPath);
        };
        if (plan["markers"].as<bool>(false))
            restoreMove(ClipMarkerPath(from), ClipMarkerPath(to), "markers");
        restoreMove(from, to, "moving");
        fs::remove(journal / "plan");
    }
    // Detach committed/rolled-back debris first, so deletion order cannot
    // turn a committed operation into a rollback on the next launch.
    const auto retired = root / ".hazel-relocation-retired";
    Require(!fs::exists(retired), "Retired relocation journal needs cleanup");
    fs::rename(journal, retired);
    RemoveRetired(retired);
}

auto Lease(const fs::path& root)
{
    Require(!fs::is_symlink(root / Lock), "Invalid relocation lock");
    auto lease = FileLease::Try(root / Lock);
    Require(bool(lease), "Another editor is relocating project assets");
    const auto retired = root / ".hazel-relocation-retired";
    if (fs::exists(retired)) RemoveRetired(retired);
    return lease;
}

void Inject(const char* boundary)
{
    const auto* step = std::getenv("HAZEL_TEST_RELOCATION_FAILURE");
    if (!step) return;
    if (std::string(step) == std::string("exit-") + boundary) std::_Exit(86);
    if (std::string(step) == boundary) throw std::runtime_error(std::string("Injected relocation failure at ") + boundary);
}
}

bool RecoverAssetRelocation(const fs::path& assetRoot)
{
    const auto root = fs::canonical(assetRoot);
    if (!fs::exists(root / Journal) && !fs::exists(root / ".hazel-relocation-retired")) return false;
    const auto lease = Lease(root);
    Recover(root);
    return true;
}

std::unique_ptr<FileLease> AcquireAssetRelocationLease(const fs::path& assetRoot)
{
    const auto root = fs::canonical(assetRoot);
    auto lease = Lease(root);
    Recover(root);
    return lease;
}

void RelocateAsset(const fs::path& assetRoot, const fs::path& from, const fs::path& to, const fs::path& projectFile)
{
    const auto root = fs::canonical(assetRoot);
    const auto lease = AcquireAssetRelocationLease(root);
    CheckAsset(root, from);
    CheckAsset(root, to);
    for (const auto& relative : {from.parent_path(), to.parent_path()})
    {
        auto parent = root;
        for (const auto& part : relative)
        {
            parent /= part;
            Require(ExactEntry(parent), "Use the existing folder spelling");
        }
    }
    Require(from != to && ExactEntry(root / from), "Select an existing asset and a different destination");
    Require(fs::is_directory((root / to).parent_path()), "Destination folder does not exist");
    Require(!Within(fs::canonical((root / to).parent_path()), fs::canonical(root / from)),
            "Cannot move a folder into itself");
    if (fs::exists(root / to))
        Require(!ExactEntry(root / to) && fs::equivalent((root / to).parent_path(), (root / from).parent_path()) &&
                fs::equivalent(root / from, root / to), "Destination already exists");
    if (fs::is_regular_file(root / from))
        Require(from.extension() == to.extension(), "Keep the asset file extension");

    Require(from.extension() != ".hmarkers", "Move the mesh or clip library that owns these markers");
    bool moveMarkers = false;
    if (from.extension() == ".hmesh" || from.extension() == ".hclips")
    {
        const auto sourceMarkers = ClipMarkerPath(from);
        const auto targetMarkers = ClipMarkerPath(to);
        CheckAsset(root, sourceMarkers);
        CheckAsset(root, targetMarkers);
        moveMarkers = fs::is_regular_file(root / sourceMarkers);
        if (fs::exists(root / targetMarkers))
            Require(moveMarkers && !ExactEntry(root / targetMarkers) &&
                    fs::equivalent(root / sourceMarkers, root / targetMarkers), "Destination markers already exist");
    }

    std::map<fs::path, std::string> changed;
    std::vector<fs::path> manifests;
    for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it)
    {
        const auto relative = it->path().lexically_relative(root);
        if (it->is_symlink())
        {
            Require(!Within(relative, from), "Cannot relocate a tree containing symbolic links");
            const auto target = fs::weakly_canonical(it->path()).lexically_relative(root);
            Require(target.empty() || *target.begin() == ".." ||
                    (!RelocationSuffix(root, target, from) && !RelocationSuffix(root, from, target)),
                    "A project symbolic link depends on the selected asset location");
            continue;
        }
        if (relative == "Intermediates")
        {
            it.disable_recursion_pending();
            continue;
        }
        if (relative.filename().u8string().front() == '.')
        {
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file()) continue;
        if (Within(relative, from) && relative.extension() == ".accepted" &&
            relative.stem().extension() == ".henv")
            throw std::runtime_error("Prepared environments cannot be relocated");
        if (relative.extension() == ".henv" && Within(relative, from))
            Require(!fs::exists(it->path().string() + ".accepted"), "Prepared environments cannot be relocated");
        if (relative.extension() == ".himport") manifests.push_back(relative);
        else if (auto bytes = RelocateDocumentReferences(it->path(), from, to, relative, root))
            changed.emplace(relative, std::move(*bytes));
    }
    // Spliced references bypass the codecs. Check before deriving accepted hashes
    // or creating any journal entry. WriteImportText checks the changed manifests.
    for (const auto& [path, bytes] : changed)
    {
        const auto ext = path.extension();
        size_t limit = FileDocument::MaximumBytes;
        if (ext == ".hmat" || ext == ".hstyle" || ext == ".hfont" || ext == ".henv") limit = 65536;
        else if (ext == ".hskgraph") limit = 1024 * 1024;
        else if (ext == ".hmesh") limit = 4 * 1024 * 1024;
        try { FileDocument::Admit(bytes.size(), limit); }
        catch (const std::runtime_error& error) {
            throw std::runtime_error(path.generic_u8string() + ": " + error.what());
        }
    }
    for (const auto& path : manifests)
        if (auto bytes = RelocateImportReferences(root, path, from, to, changed))
            changed.emplace(path, std::move(*bytes));
    if (!projectFile.empty())
    {
        const auto path = Descriptor(root, fs::absolute(projectFile).lexically_normal());
        for (const auto& sibling : Project::Discover(path.parent_path()))
        {
            if (sibling != path)
            {
                const auto other = Project::LoadCandidate(sibling);
                if (!other || !fs::is_directory(other->GetAssetRoot()) ||
                    !fs::equivalent(other->GetAssetRoot(), root)) continue;
            }
            if (auto bytes = RelocateDocumentReferences(sibling, from, to, {}, root))
            {
                Descriptor(root, sibling);
                FileDocument::Admit(bytes->size(), 8 * 1024 * 1024);
                changed.emplace(sibling, std::move(*bytes));
            }
        }
    }

    const auto journal = root / Journal;
    Require(fs::create_directory(journal), "Cannot reserve relocation journal");
    try
    {
        fs::create_directory(journal / "hazel-relocation-v1");
        YAML::Node plan;
        plan["from"] = from.generic_u8string();
        plan["to"] = to.generic_u8string();
        plan["markers"] = moveMarkers;
        size_t i = 0;
        for (const auto& [path, bytes] : changed)
        {
            plan["files"].push_back(path.generic_u8string());
            Write(journal / ("new-" + std::to_string(i++)), bytes);
        }
        const auto ledger = YAML::Dump(plan);
        Require(ledger.size() <= 8 * 1024 * 1024, "Too many affected files for one relocation");
        Write(journal / "preparing", ledger);
        fs::rename(journal / "preparing", journal / "plan");
        fs::rename(root / from, journal / "moving");
        Write(journal / "moving-started", "1");
        Inject("transit");
        FileSystem::PublishDirectoryNew(journal / "moving", root / to);
        Inject("moved");
        if (moveMarkers)
        {
            fs::rename(root / ClipMarkerPath(from), journal / "markers");
            Write(journal / "markers-started", "1");
            FileSystem::PublishDirectoryNew(journal / "markers", root / ClipMarkerPath(to));
            Inject("markers");
        }
        i = 0;
        for (const auto& [path, bytes] : changed)
        {
            const auto target = path.is_absolute() ? path : root / Moved(path, from, to);
            const auto suffix = std::to_string(i++);
            const auto replacement = journal / ("new-" + suffix);
            fs::permissions(replacement, fs::status(target).permissions());
            fs::copy_file(target, journal / "copying");
            fs::rename(journal / "copying", journal / ("original-" + suffix));
            Inject("backup");
            if (target.extension() == ".himport")
            {
                Inject("manifest");
                // Exercise the filesystem error path at accepted-manifest publication.
                const auto* failure = std::getenv("HAZEL_TEST_RELOCATION_FAILURE");
                if (failure && std::string(failure) == "missing-manifest-stage")
                    fs::remove(replacement);
            }
            fs::rename(replacement, target);
            Inject("document");
        }
        Inject("publication");
        Write(journal / "commit-ready", "1");
        fs::rename(journal / "commit-ready", journal / "committed");
        if (const auto* failure = std::getenv("HAZEL_TEST_RELOCATION_FAILURE"))
            if (std::string(failure) == "exit-committed") std::_Exit(86);
    }
    catch (...)
    {
        Recover(root);
        throw;
    }
    // The commit marker is the publication boundary. A cleanup failure must
    // still publish the new workspace in the editor. Open retries cleanup.
    try { Recover(root); }
    catch (const std::exception& error)
    {
        if (Log::GetCoreLogger()) HZ_CORE_WARN("Asset relocation committed; cleanup pending: {}", error.what());
    }
}
}
