#pragma once
#include "Hazel/Assets/AssetData.h"
#include "Hazel/Assets/AssetRelocation.h"
#include "Hazel/Assets/FontFamily.h"
#include "Hazel/Assets/RelocationReferences.h"
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Project/ProjectSerializer.h"
#include "Hazel/Scene/Prefab.h"
#include "Hazel/Scene/SceneSerializer.h"
#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>

namespace DocumentBudget {
using namespace Hazel;
namespace fs = std::filesystem;
// Independent oracles for the documented limits. Exercise the real reader at each edge.
constexpr size_t Limit = 64 * 1024 * 1024;
constexpr uint64_t Root = 10000000000000000000ULL;
const std::string Escaped = u8"café 🚀\n\"tag\"\\tail";

inline void Require(bool ok, const char* why) { if (!ok) throw std::runtime_error(why); }

template<class F> bool Attempt(const char* label, F operation) {
    try {
        operation();
        std::cout << label << " accepted\n";
        return true;
    } catch (const std::exception& e) {
        std::cout << label << " rejected " << e.what() << '\n';
        return false;
    }
}

// Evidence only. Use the actual bounded readers below to decide admission.
inline std::string Fingerprint(const fs::path& file, const char* label) {
    if (!fs::exists(file)) { std::cout << label << " absent\n"; return {}; }
    const auto raw = ReadAssetBytes(file, Limit + 8 * 1024 * 1024);
    const auto hash = AssetHash(raw);
    std::cout << label << " " << file.filename().generic_u8string() << " bytes=" << raw.size()
              << " sha256=" << hash << '\n';
    return hash;
}

inline auto History(const fs::path& folder, const char* label) {
    std::map<std::string, std::string> copies;
    if (fs::is_directory(folder))
        for (const auto& e : fs::directory_iterator(folder))
            copies.emplace(e.path().filename().generic_u8string(), Fingerprint(e.path(), label));
    std::cout << label << " recovery-entries=" << copies.size() << '\n';
    return copies;
}

inline Ref<Scene> Small() {
    auto scene = CreateRef<Scene>();
    scene->CreateEntityWithUUID(Root, "Root");
    return scene;
}

inline bool Reopen(const fs::path& file, const std::string& tag, const std::string& hash) {
    FileDocument disk;
    const bool opened = Attempt("FileDocument::Open", [&] { disk.Open(file); });
    auto scene = CreateRef<Scene>();
    SceneSerializer loader(scene, file.parent_path());
    const bool parsed = loader.Deserialize(file.generic_u8string());
    std::cout << "scene reopened=" << parsed << " " << loader.Report().Error << '\n';
    return opened && parsed && AssetHash(disk.Original()) == hash &&
           scene->IsEntityValid(Root) && scene->GetEntityByUUID(Root).GetName() == tag;
}

// Use one escaped scalar with exactly one byte of adjustable ASCII per additional byte.
// No dependence on formatter overhead, UUID width, Unicode code point count or history cost.
inline void SizeScene(const Ref<Scene>& scene, size_t target, size_t extra = 0) {
    auto& tag = scene->GetEntityByUUID(Root).GetComponent<TagComponent>().Tag;
    tag = Escaped;
    const auto sample = SceneSerializer(scene).SerializeText();
    Require(sample.find("\\n") != std::string::npos && sample.size() + extra <= target, "No escaped scalar");
    tag.append(target - sample.size() - extra, 'A');
}

inline std::string Padded(std::string bytes, size_t size) {
    bytes += "\n#";
    Require(bytes.size() <= size, "Fixture too large");
    bytes.resize(size, 'p'); // Valid trailing YAML comment. Avoid constructing large object graphs.
    return bytes;
}

inline void OriginalSizeWitness(const Ref<Scene>& scene) {
    // Reproduce the total decimal UUID widths of the original synthetic witness deterministically.
    for (unsigned i = 0; i != 8192; ++i) {
        const uint64_t id = (i < 3282 ? Root : Root / 10) + i + 1;
        scene->CreateEntityWithUUID(id, std::string(8192, 'A') + std::to_string(i));
    }
}

inline void TestSave(const fs::path& root, const std::string& name) {
    const auto path = root / "Budget.hazel", recovery = root / "recovery";
    auto scene = Small();
    SceneSerializer writer(scene);
    writer.Serialize(path.generic_u8string());
    const bool backup = name == "byte-cap" || name == "backup" || name == "backup-ok" || name == "backup-fails" || name == "stale";
    const bool valid = name == "below" || name == "exact" || name == "backup-ok";
    const size_t target = name == "below" ? Limit - 1 : name == "exact" ? Limit : Limit + 1;
    FileDocument file;
    file.Open(path, backup);
    const auto original = file.Original();
    Require(Reopen(path, "Root", AssetHash(original)), "Fixture source did not reopen");
    std::cout << "original=" << original.size() << " preserve=" << file.NeedsBackup() << '\n';
    if (backup && name != "backup-fails") {
        fs::create_directory(recovery);
        for (int i = 0; i < (name == "byte-cap" ? 2 : 20); ++i) {
            const auto seed = std::to_string(i) + ".original";
            FileSystem::WriteNewFile(recovery / seed, original + "\n# " + seed);
            if (name == "byte-cap") fs::resize_file(recovery / seed, Limit);
            FileSystem::WriteNewFile(recovery / (seed + ".path"), seed);
        }
    }
    if (name == "backup-fails") FileSystem::WriteNewFile(recovery, "occupied");
    if (name == "stale") FileSystem::WriteFileAtomically(path, [&](auto& out) { out << original << "\n# newer"; });
    const auto before = Fingerprint(path, "before");
    const auto history = History(recovery, "before");
    std::string bytes;
    auto& tag = scene->GetEntityByUUID(Root).GetComponent<TagComponent>().Tag;
    if (name == "full") {
        OriginalSizeWitness(scene);
        bytes = writer.SerializeText();
        Require(bytes.size() == 68912526, "Full scene witness changed");
    } else if (name == "below" || name == "exact" || name == "above") {
        SizeScene(scene, target);
        bytes = writer.SerializeText();
        Require(bytes.size() == target, "Final encoded size differs from target");
    } else {
        tag = Escaped;
        bytes = writer.SerializeText();
        if (name != "backup-ok" && name != "backup-fails") bytes = Padded(std::move(bytes), target);
    }
    const auto digest = AssetHash(bytes);
    std::cout << "candidate=" << bytes.size() << " sha256=" << digest << " limit=" << Limit << std::endl;
    const bool accepted = Attempt("FileDocument::Save", [&] { file.Save(bytes, recovery); });
    const auto after = Fingerprint(path, "after");
    const auto copies = History(recovery, "after");
    const bool reopens = Reopen(path, valid ? tag : "Root", valid ? digest : before);
    std::cout << "accepted-image=" << file.Original().size() << " backup=" << !file.Backup().empty()
              << " preserve=" << file.NeedsBackup() << " history-unchanged=" << (copies == history) << '\n';
    if (valid) {
        Require(accepted && after == digest && file.Original() == bytes && reopens, "Admissible save was not readable");
        if (backup) Require(!file.NeedsBackup() && FileDocument::Read(file.Backup()) == original &&
                            copies.size() == 40 && copies != history, "Accepted backup or rotation failed");
    } else {
        Require(!accepted && after == before && reopens && file.Original() == original &&
                file.Path() == path && file.NeedsBackup() == backup && file.Backup().empty() && copies == history,
                "Rejected save must preserve bytes, accepted state and recovery history");
        if (name == "stale") return;
        // Retry on the same owner without a reopen or discarding the draft.
        scene = Small();
        scene->GetEntityByUUID(Root).GetComponent<TagComponent>().Tag = "Reduced";
        const auto reduced = SceneSerializer(scene).SerializeText();
        file.Save(reduced, root / "retry");
        for (int i = 0; i < 2; ++i)
            Require(Reopen(path, "Reduced", AssetHash(reduced)), "Reduced save failed to reopen");
    }
}

inline void Direct(const fs::path& root, const std::string& name) {
    const auto split = name.find('-');
    const auto kind = name.substr(0, split), operation = name.substr(split + 1);
    const bool prefab = kind == "prefab", project = kind == "project";
    Require((prefab || project || kind == "scene") &&
            (operation == "exact" || operation == "replace" || operation == "new"), "Unknown direct case");
    const bool existing = operation == "replace", valid = operation == "exact";
    const size_t target = valid ? Limit : Limit + 1;
    const fs::path ref = prefab ? "Budget.hprefab" : project ? "Budget.hproj" : "Budget.hazel";
    const auto file = root / ref;
    auto scene = Small();
    auto entity = scene->GetEntityByUUID(Root);
    auto proj = CreateRef<Project>();
    auto& config = proj->GetConfig();
    config.AssetDirectory = "Assets";
    config.ScriptProject = "Budget";
    config.ScriptModulePath = "Scripts/Budget.dll";
    config.StartScene = "Scenes/Main.hazel";
    // ExtractSubtree repeats the root tag in Scene. Size a child tag that occurs once.
    auto sized = prefab ? scene->CreateEntityWithUUID(Root + 1, "Child") : entity;
    if (prefab) scene->Reparent(sized, entity);
    auto& value = project ? config.Name : sized.GetComponent<TagComponent>().Tag;
    value = "Root";
    auto save = [&](bool replace) {
        if (project) Require(ProjectSerializer(proj).Serialize(file), "Project save returned false");
        else if (prefab) Prefab::Save(root, ref, scene, entity, true, replace ? WriteMode::Replace : WriteMode::CreateNew);
        else SceneSerializer(scene).Serialize(file.generic_u8string());
    };
    auto reopen = [&](const std::string& expected) {
        if (project) {
            auto other = CreateRef<Project>();
            ProjectSerializer loader(other);
            if (!loader.Deserialize(file)) throw std::runtime_error(loader.Report().Error);
            Require(other->GetConfig().Name == expected, "Different project reopened");
        } else if (prefab) {
            Require(Prefab::Load(root, ref, true)->GetEntityByUUID(Root + 1).GetName() == expected, "Different prefab reopened");
        } else {
            auto other = CreateRef<Scene>();
            SceneSerializer loader(other);
            if (!loader.Deserialize(file.generic_u8string())) throw std::runtime_error(loader.Report().Error);
            Require(other->GetEntityByUUID(Root).GetName() == expected, "Different scene reopened");
        }
    };
    if (existing) { save(false); reopen("Root"); }
    const auto before = Fingerprint(file, "before");
    value = Escaped;
    const auto sample = project ? ProjectSerializer(proj).SerializeText() : prefab ?
        Prefab::Serialize(root, scene, entity, true) : SceneSerializer(scene).SerializeText();
    Require(sample.find("\\n") != std::string::npos, "YAML did not escape the test string");
    value.append(target - sample.size(), 'a');
    std::cout << "target=" << target << " decoded=" << value.size() << " framing=" << sample.size() - Escaped.size() << '\n';
    const bool saved = Attempt("direct", [&] { save(existing); });
    const auto after = Fingerprint(file, "after");
    const bool reads = fs::exists(file) && Attempt("reopen", [&] { reopen(saved ? value : "Root"); });
    if (valid) Require(saved && reads && fs::file_size(file) == target, "Direct save did not accept and reopen at limit");
    else Require(!saved && before == after && (existing ? reads : !fs::exists(file)),
                 "Direct publication created or replaced a file past its reader limit");
}

// Exercise the independent journal writer. Even a one-byte increase in a reference
// must be checked after quoting, against the consuming format, before moving assets.
inline void Relocation(const fs::path& root, const std::string& name) {
    const bool font = name.rfind("font-", 0) == 0;
    const bool valid = name == "font-exact" || name == "move-exact";
    const auto limit = font ? 65536u : Limit;
    const fs::path file = root / (font ? "Budget.hfont" : "Budget.hazel");
    const fs::path from = font ? "a.ttf" : "a.wav", to = font ? "longer.ttf" : "longer.wav";
    std::string text;
    if (font) {
        fs::copy_file("assets/fonts/opensans/OpenSans-Regular.ttf", root / from);
        fs::copy_file("assets/fonts/opensans/LICENSE.txt", root / "LICENSE.txt");
        FontFamilyDefinition family;
        family.Faces[0] = {from, {"LICENSE.txt"}};
        family.Required = u8"café";
        text = WriteFontFamilyText(family);
    } else {
        // A valid mono 8-bit PCM sample pair. No playback or audio device required.
        const unsigned char pcm[] = {'R','I','F','F',38,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,
            1,0,1,0,64,31,0,0,64,31,0,0,1,0,8,0,'d','a','t','a',2,0,0,0,128,128};
        FileSystem::WriteNewFile(root / from, std::string(reinterpret_cast<const char*>(pcm), sizeof(pcm)));
        auto scene = Small();
        scene->GetEntityByUUID(Root).AddComponent<AudioSourceComponent>().Clip = from;
        text = SceneSerializer(scene, root).SerializeText();
    }
    FileSystem::WriteNewFile(file, text);
    const auto sample = RelocateDocumentReferences(file, from, to, file.filename(), root);
    Require(sample && sample->size() > text.size(), "Relocation did not lengthen reference");
    const auto delta = sample->size() - text.size();
    const size_t target = valid ? limit : limit + 1;
    text = Padded(std::move(text), target - delta);
    FileSystem::WriteFileAtomically(file, [&](auto& out) { out << text; });
    auto check = [&](const fs::path& expected) {
        if (font) Require(ReadFontFamily(file).Faces[0].File == expected, "Family path did not round trip");
        else {
            auto scene = CreateRef<Scene>();
            SceneSerializer loader(scene, root);
            if (!loader.Deserialize(file.generic_u8string())) throw std::runtime_error(loader.Report().Error);
            Require(scene->GetEntityByUUID(Root).GetComponent<AudioSourceComponent>().Clip == expected, "Wrong relocated clip");
        }
    };
    check(from);
    const auto before = Fingerprint(file, "before"), asset = Fingerprint(root / from, "source");
    std::cout << "target=" << target << " growth=" << delta << " limit=" << limit << '\n';
    const bool moved = Attempt("RelocateAsset", [&] { RelocateAsset(root, from, to); });
    Require(!fs::exists(root / ".hazel-relocation"), "Unexpected relocation journal");
    const auto after = Fingerprint(file, "after");
    const auto path = root / (moved ? to : from);
    const auto content = Fingerprint(path, "asset");
    const bool reads = Attempt("reopen", [&] { check(moved ? to : from); });
    Require(moved == valid && reads && content == asset && !fs::exists(root / (valid ? from : to)) &&
            (valid ? fs::file_size(file) == target : after == before), "Relocation bypassed the consuming document budget");
}

inline void DescriptorMove(const fs::path& root, bool valid) {
    const auto assets = root / "Assets", descriptor = root / "Budget.hproj";
    fs::create_directory(assets);
    const fs::path from = "a.hazel", to = "longer.hazel";
    SceneSerializer(Small()).Serialize((assets / from).generic_u8string());
    auto project = CreateRef<Project>();
    auto& config = project->GetConfig();
    config.AssetDirectory = "Assets";
    config.ScriptProject = "Budget";
    config.ScriptModulePath = "Scripts/Budget.dll";
    config.StartScene = from;
    auto text = ProjectSerializer(project).SerializeText();
    FileSystem::WriteNewFile(descriptor, text);
    auto sample = RelocateDocumentReferences(descriptor, from, to, {}, assets);
    Require(sample && sample->size() > text.size(), "Descriptor growth");
    const size_t target = 8 * 1024 * 1024 + (valid ? 0 : 1);
    text = Padded(text, target - (sample->size() - text.size()));
    FileSystem::WriteFileAtomically(descriptor, [&](auto& out){ out << text; });
    const auto scene = FileDocument::Read(assets / from);
    bool moved = Attempt("descriptor", [&]{ RelocateAsset(assets, from, to, descriptor); });
    auto reopened = Project::LoadCandidate(descriptor);
    Require(moved == valid && reopened && reopened->GetConfig().StartScene == (valid ? to : from) &&
            !fs::exists(assets / ".hazel-relocation") && !fs::exists(assets / (valid ? from : to)) &&
            FileDocument::Read(assets / (valid ? to : from)) == scene &&
            (valid ? fs::file_size(descriptor) == target : FileDocument::Read(descriptor) == text),
            "Descriptor relocation mismatch");
}

inline void Run(const std::string& name, const fs::path& root) {
    if (name == "reopen-reduced") {
        const auto path = root / "Budget.hazel";
        Require(root.is_absolute() && Reopen(path, "Reduced", Fingerprint(path, "cold")), "Cold reopen");
        return;
    }
    Require(root.is_absolute() && fs::create_directory(root), "Pass a fresh, absolute test directory");
    if (name == "descriptor-exact" || name == "descriptor-over") DescriptorMove(root, name == "descriptor-exact");
    else if (name == "byte-cap") TestSave(root, name);
    else if (name == "font-exact" || name == "font-over" || name == "move-exact" || name == "move-over")
        Relocation(root, name);
    else if (name == "below" || name == "exact" || name == "above" || name == "full" ||
             name == "backup" || name == "backup-ok" || name == "backup-fails" || name == "stale" || name == "fast-over")
        TestSave(root, name);
    else Direct(root, name);
    std::cout << "PASS document budget " << name << '\n';
}
} // namespace DocumentBudget
