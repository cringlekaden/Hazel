#include "hzpch.h"
#include "RelocationReferences.h"
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Project/Project.h"
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>

namespace Hazel
{
namespace
{
namespace fs = std::filesystem;
using Node = YAML::Node;

char LowerASCII(char c)
{
    return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c;
}

bool ASCII(const std::string& text)
{
    return std::all_of(text.begin(), text.end(), [](unsigned char c) { return c < 128; });
}

bool CouldAlias(const std::string& a, const std::string& b)
{
    return !ASCII(a) || !ASCII(b) || (a.size() == b.size() &&
        std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return LowerASCII(x) == LowerASCII(y); }));
}

Node Child(const Node& node, const char* key)
{
    return node && node.IsMap() ? node[key] : Node(YAML::NodeType::Undefined);
}

// Splice only the selected scalar tokens. Scene names, managed literals,
// comments, numeric precision and JSON syntax in V6 graphs survive untouched.
struct ReferenceEdits
{
    const fs::path& Root;
    const fs::path& From;
    const fs::path& To;
    const std::string& Bytes;
    struct Edit { size_t Length; std::string Value; };
    std::map<size_t, Edit, std::greater<size_t>> Edits;

    void Path(const Node& value)
    {
        if (!value || !value.IsScalar() || value.Scalar().empty()) return;
        const auto path = Project::NormalizeAssetPath(fs::u8path(value.Scalar())).lexically_normal();
        const auto tail = RelocationSuffix(Root, path, From);
        if (!tail) return;
        const auto replacement = (*tail == "." ? To : To / *tail).generic_u8string();
        const size_t bom = Bytes.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
        const size_t begin = bom + static_cast<size_t>(value.Mark().pos);
        if (begin >= Bytes.size() || Bytes.compare(0, 2, "\xFF\xFE") == 0 ||
            Bytes.compare(0, 2, "\xFE\xFF") == 0 || Bytes.substr(0, 4).find('\0') != std::string::npos)
            throw std::runtime_error("Relocating asset references requires a UTF-8 document");
        size_t end = begin;
        const char quote = Bytes[begin];
        if (quote == '"' || quote == '\'')
        {
            ++end;
            while (end < Bytes.size())
            {
                const char c = Bytes[end++];
                if (quote == '"' && c == '\\' && end < Bytes.size()) ++end;
                else if (c == quote)
                {
                    if (quote == '\'' && end < Bytes.size() && Bytes[end] == '\'') ++end;
                    else break;
                }
            }
        }
        else
        {
            if (Bytes.compare(begin, value.Scalar().size(), value.Scalar()) != 0)
                throw std::runtime_error("Asset path needs a plain or quoted scalar before it can be relocated");
            end += value.Scalar().size();
        }
        std::string quoted = "\"";
        for (char c : replacement)
        {
            if (c == '"' || c == '\\') quoted += '\\';
            quoted += c;
        }
        quoted += '"';
        Edits.emplace(begin, Edit{end - begin, std::move(quoted)});
    }
    void Field(const Node& node, const char* name) { Path(Child(node, name)); }
    void Sprite(const Node& node)
    {
        Field(node, "TexturePath");
        const auto source = Child(node, "Source");
        Field(source, "Texture");
        Field(source, "Sheet");
    }
    void Presentation(const Node& node) { Field(Child(node, "Environment"), "Asset"); }
    void Scene(const Node& doc)
    {
        Presentation(doc["Presentation"]);
        for (const auto& entity : doc["Entities"])
        {
            const auto mesh = entity["MeshRendererComponent"];
            Field(mesh, "Mesh");
            Field(mesh, "SkeletalGraph");
            for (const auto& item : Child(mesh, "Materials")) Field(item, "Material");
            const auto camera = entity["CameraComponent"];
            Field(Child(camera, "ColorGrade"), "LUT");
            Field(Child(camera, "LensEffects"), "DirtTexture");
            Field(entity["AudioSourceComponent"], "Clip");
            Field(entity["ReflectionProbeComponent"], "Environment");
            Field(entity["TextComponent"], "FontFamily");
            Field(entity["UIAppearanceComponent"], "Asset");
            Sprite(entity["SpriteRendererComponent"]);
            for (const auto& image : Child(entity["UIButtonComponent"], "Images")) Sprite(image);
            const auto animation = entity["SpriteAnimationComponent"];
            Field(animation, "Graph");
            Field(Child(animation, "DefaultClip"), "Sheet");
            for (const auto& field : Child(entity["ScriptComponent"], "ScriptFields"))
            {
                const auto type = field["Type"].as<std::string>();
                if (type == "Prefab") Field(field, "Data");
                if (type == "Sprite" || type == "SpriteAnimation") Field(field["Data"], "Sheet");
            }
        }
    }
};

const std::set<fs::path> Documents{".hproj", ".hazel", ".hprefab", ".hmesh", ".hmat",
    ".hskgraph", ".hsgraph", ".hsprites", ".hstyle", ".hfont", ".henv"};
}

std::optional<fs::path> RelocationSuffix(const fs::path& root, const fs::path& reference, const fs::path& source)
{
    if (reference.empty() || source.has_root_path()) return {};
    if (reference.is_absolute() && !root.empty())
    {
        // Legacy sprite textures can still hold an absolute path. Resolve its
        // directory spellings before deciding whether it belongs to this root.
        const auto physical = fs::weakly_canonical(reference);
        const auto project = fs::weakly_canonical(root);
        if (physical.root_name() != project.root_name() &&
            (!fs::exists(physical.root_path()) || !fs::equivalent(physical.root_path(), project.root_path()))) return {};
        const auto relative = RelocationSuffix(project.root_path(), physical.relative_path(), project.relative_path());
        return relative ? RelocationSuffix(project, *relative, source) : std::nullopt;
    }
    if (reference.has_root_path()) return {};
    auto part = reference.begin();
    fs::path directory = root;
    for (const auto& expected : source)
    {
        if (part == reference.end() || *part == ".." || expected == "..") return {};
        if (*part != expected)
        {
            if (root.empty() || !CouldAlias(part->generic_u8string(), expected.generic_u8string())) return {};
            const auto authored = directory / *part;
            const auto selected = directory / expected;
            if (!fs::exists(authored) || !fs::exists(selected) || fs::is_symlink(authored) ||
                fs::is_symlink(selected) || !fs::equivalent(authored, selected)) return {};
            // Equivalent hard links can be two independent names on a
            // case-sensitive filesystem. A case alias is only one entry.
            bool first = false, second = false;
            for (const auto& entry : fs::directory_iterator(directory))
            {
                first |= entry.path().filename() == *part;
                second |= entry.path().filename() == expected;
                if (first && second) return {};
            }
        }
        directory /= expected;
        ++part;
    }
    fs::path suffix;
    for (; part != reference.end(); ++part) suffix /= *part;
    return suffix.empty() ? fs::path(".") : suffix;
}

namespace
{
void ValidateManagedRelocation(const Node& project, const fs::path& root, const fs::path& from, const fs::path& to)
{
    if (root.empty()) return;
    const auto mapped = [&](const fs::path& path) {
        const auto tail = RelocationSuffix(root, path, from);
        if (!tail) return path;
        return *tail == "." ? to : to / *tail;
    };

    const fs::path recipe = "Scripts/HazelScripts.csproj";
    if (fs::is_regular_file(root / recipe) && mapped(recipe) != recipe)
        throw std::runtime_error("The managed build reads Scripts/HazelScripts.csproj at its fixed project location");

    const auto field = Child(project, "ScriptModulePath");
    if (!field || !field.IsScalar()) return;
    const auto module = Project::NormalizeAssetPath(fs::u8path(field.Scalar()));
    if (module.empty() || module.has_root_path()) return;
    const auto target = mapped(module);
    if (target.filename() != module.filename())
        throw std::runtime_error("The managed build publishes the configured assembly filename. Move its folder to preserve that name");
    const auto directory = root / module.parent_path();
    if (!fs::is_directory(directory)) return;
    // The SDK stages these files beside the module and Coral probes the same
    // directory. Inspect siblings only if the operation reaches that directory.
    if (!RelocationSuffix(root, from, module.parent_path()) && !RelocationSuffix(root, module, from)) return;
    for (const auto& entry : fs::directory_iterator(directory))
    {
        if (!entry.is_regular_file()) continue;
        const auto ext = entry.path().extension();
        if (ext != ".dll" && ext != ".pdb" && ext != ".mdb" && ext != ".config") continue;
        const auto sibling = module.parent_path() / entry.path().filename();
        if (mapped(sibling) != target.parent_path() / sibling.filename())
            throw std::runtime_error("Move the managed binary directory to keep the assembly, dependencies and debugging files together");
    }
}
}

std::optional<std::string> RelocateDocumentReferences(const fs::path& file, const fs::path& from,
    const fs::path& to, const fs::path& fileReference, const fs::path& assetRoot)
{
    const auto ext = file.extension();
    if (ext == ".cs" && !assetRoot.empty())
    {
        const auto tail = RelocationSuffix(assetRoot, fileReference, from);
        if (tail && RelocationSuffix(assetRoot, fileReference, "Scripts/Source") &&
            fs::is_regular_file(assetRoot / "Scripts/HazelScripts.csproj"))
        {
            const auto destination = *tail == "." ? to : to / *tail;
            const auto enrolled = destination.lexically_relative("Scripts/Source");
            if (enrolled.empty() || *enrolled.begin() == "..")
                throw std::runtime_error("Keep project script sources under Scripts/Source for the managed build");
        }
        return {};
    }
    const bool acceptance = ext == ".accepted" && file.stem().extension() == ".henv";
    if (!acceptance && !Documents.count(ext)) return {};
    if (ext == ".hproj" && !fileReference.empty()) return {}; // nested descriptor owns its own asset root
    auto bytes = FileDocument::Read(file);
    // Most documents do not name the moved entry. Every unescaped path token
    // must include its first filename word, even in a folded YAML scalar.
    // Escaped spellings and alternate encodings take the normal parser path.
    const auto filename = from.filename().generic_u8string();
    const auto firstWord = filename.substr(0, filename.find_first_of(" \t'"));
    const auto tail = fileReference.lexically_relative(from);
    const bool graphMoved = ext == ".hskgraph" && !fileReference.empty() &&
        !tail.empty() && *tail.begin() != "..";
    const bool legacyTextures = (ext == ".hazel" || ext == ".hprefab") && bytes.find("Texture") != std::string::npos;
    if (ext != ".hproj" && !legacyTextures && !graphMoved && !firstWord.empty() && bytes.find(firstWord) == std::string::npos &&
        bytes.find('\\') == std::string::npos && bytes.find('\0') == std::string::npos && ASCII(firstWord) && ASCII(bytes))
    {
        const auto match = std::search(bytes.begin(), bytes.end(), firstWord.begin(), firstWord.end(),
            [](char a, char b) { return LowerASCII(a) == LowerASCII(b); });
        if (match == bytes.end()) return {};
    }
    const Node doc = YAML::Load(bytes);
    ReferenceEdits plan{assetRoot, from, to, bytes, {}};
    if (ext == ".hproj")
    {
        const auto project = doc["Project"];
        ValidateManagedRelocation(project, assetRoot, from, to);
        for (auto key : {"StartScene", "CameraTour", "ScriptModulePath"}) plan.Field(project, key);
        for (auto key : {"Icon", "SplashImage"}) plan.Field(Child(project, "Application"), key);
        plan.Presentation(Child(Child(project, "NewSceneDefaults"), "Presentation"));
    }
    else if (ext == ".hazel" || ext == ".hprefab") plan.Scene(doc);
    else if (ext == ".hmesh")
    {
        const auto mesh = doc["Mesh"];
        plan.Field(mesh, "Import");
        for (const auto& slot : Child(mesh, "Slots")) plan.Field(slot, "Material");
    }
    else if (ext == ".hmat")
    {
        for (const auto& texture : Child(doc["Material"], "Textures")) plan.Field(texture.second, "Image");
    }
    else if (ext == ".hskgraph")
    {
        if (graphMoved && doc["Version"].as<unsigned>() < 5)
            throw std::runtime_error("Save this legacy graph in the graph editor to persist its identity before moving it: " + fileReference.generic_u8string());
        for (auto key : {"States", "Motions"})
            for (const auto& motion : doc[key]) plan.Field(motion, "ClipMesh");
    }
    else if (ext == ".hsprites") plan.Field(doc["SpriteSheet"], "Texture");
    else if (ext == ".hsgraph")
    {
        for (const auto& state : Child(doc["Evaluation"], "States")) plan.Field(state["Clip"], "Sheet");
    }
    else if (ext == ".hfont")
    {
        for (const auto& face : Child(doc["FontFamily"], "Faces"))
        {
            plan.Field(face.second, "File");
            for (const auto& notice : Child(face.second, "Notices")) plan.Path(notice);
        }
    }
    else if (ext == ".hstyle")
    {
        for (const auto& variant : Child(doc["UIStyle"], "Variants"))
        {
            const auto values = variant["Values"];
            plan.Field(Child(values, "Font"), "Family");
            plan.Sprite(Child(values, "Image"));
            for (const auto& image : Child(Child(values, "States"), "Images")) plan.Sprite(image);
        }
    }
    else if (ext == ".henv")
    {
        plan.Field(Child(doc["Environment"], "Source"), "Image");
        if (!plan.Edits.empty() && fs::exists(fs::path(file).concat(".accepted")))
            throw std::runtime_error("Prepared lighting binds this source path: " + file.generic_u8string());
    }
    else if (acceptance)
    {
        for (const auto& output : doc["Outputs"]) plan.Field(output.second, "Path");
        if (!plan.Edits.empty())
            throw std::runtime_error("Prepared lighting owns this generation path: " + file.generic_u8string());
    }
    if (plan.Edits.empty()) return {};
    for (const auto& [begin, edit] : plan.Edits) bytes.replace(begin, edit.Length, edit.Value);
    return bytes;
}
}
