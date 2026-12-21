// Modified in this fork from TheCherno/Hazel 1feb705.
#include "UI/MaterialPreview.h"
#include "Hazel/ImGui/ImGuiLayer.h"
#include "ContentBrowserPanel.h"
#include "Hazel/Core/Application.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Project/Project.h"
#include "UI/PropertyUI.h"
#include "UI/AssetPicker.h"
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <imgui.h>
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>
#include <string_view>
#include <utility>
#include <map>
#include <set>

namespace Hazel
{
namespace
{
constexpr const char* Types[] = {"All", "Texture", "Sprite Sheet", "Prefab", "Scene", "Script", "Other",
    "Font Family", "Font Face", "UI Style", "Material", "Mesh", "Model Import", "Environment",
    "Needs Import", "Sprite Graph", "Skeletal Graph", "Skeletal Clips"};
constexpr int NeedsImportFilter = 14;

float ButtonWidth(const char* label)
{
    return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2;
}

bool EnterPressed()
{
    return ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
}

bool KeyboardFocused()
{
    if (!ImGui::IsItemFocused())
        return false;
    auto& g = *ImGui::GetCurrentContext();
    // ImGui enables Tab for inputable items and suppresses their normal nav
    // highlight. A browser button needs the highlight without text activation.
    if (g.NavActivateInputId == g.LastItemData.ID && (g.NavActivateFlags & ImGuiActivateFlags_TryToPreserveState))
        g.NavDisableHighlight = false;
    return !g.NavDisableHighlight;
}

bool Invoked(bool pressed)
{
    const bool focused = KeyboardFocused();
    if (focused)
        ImGui::RenderNavHighlight({ImGui::GetItemRectMin(), ImGui::GetItemRectMax()}, ImGui::GetItemID());
    return pressed || (focused && !(ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) && EnterPressed());
}

bool SupportsPreview(std::string_view type)
{
    return type == "Material" || type == "Texture" || type == "Mesh" || type == "Sprite Sheet" ||
           type == "Environment";
}

void Label(ImDrawList* draw, ImVec2 min, ImVec2 max, const std::string& text, ImGuiCol color,
           float fontSize, bool center = false)
{
    if (max.x <= min.x || text.empty())
        return;
    const auto* font = ImGui::GetFont();
    const float width = max.x - min.x;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const float full = font->CalcTextSizeA(fontSize, FLT_MAX, 0, begin, end).x;
    const ImVec4 clip{min.x, min.y, max.x, max.y};
    const auto tint = ImGui::GetColorU32(color);
    if (full <= width)
    {
        if (center)
            min.x += std::floor((width - full) * .5f);
        draw->AddText(font, fontSize, min, tint, begin, end, 0, &clip);
        return;
    }
    const char* marker = "...";
    const float markerWidth = font->CalcTextSizeA(fontSize, FLT_MAX, 0, marker).x;
    if (width < markerWidth)
        return;
    const char* cutoff = begin;
    const float prefix = font->CalcTextSizeA(fontSize, width - markerWidth, 0, begin, end, &cutoff).x;
    draw->AddText(font, fontSize, min, tint, begin, cutoff, 0, &clip);
    draw->AddText(font, fontSize, {min.x + prefix, min.y}, tint, marker, nullptr, 0, &clip);
}

std::string Lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return char(std::tolower(c)); });
    return text;
}
const char *Type(const std::filesystem::path &path)
{
    const auto extension = Lower(path.extension().u8string());
    if (extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".bmp" ||
        extension == ".tga" || extension == ".htex")
        return "Texture";
    if (extension == ".henv" || extension == ".hdr")return "Environment";
    if (extension == ".hmat")return "Material";
    if (extension == ".hmesh")return "Mesh";
    if (extension == ".himport"||extension==".glb"||extension==".gltf")return "Model Import";
    if (extension == ".hstyle")return "UI Style";
    if (extension == ".hfont")return "Font Family";
    if (extension == ".ttf" || extension == ".otf")return "Font Face";
    if (extension == ".hclips") return "Skeletal Clips";
    if (extension == ".hskgraph") return "Skeletal Graph";
    if (extension == ".hsgraph")
        return "Sprite Graph";
    if (extension == ".hsprites")
        return "Sprite Sheet";
    if (extension == ".hprefab")
        return "Prefab";
    if (extension == ".hazel")
        return "Scene";
    if (extension == ".cs")
        return "Script";
    return "Other";
}
} // namespace
ContentBrowserPanel::ContentBrowserPanel() : ContentBrowserPanel(Project::GetAssetDirectory()) {}
ContentBrowserPanel::ContentBrowserPanel(const std::filesystem::path &assetRoot)
    : m_BaseDirectory(std::filesystem::weakly_canonical(assetRoot)), m_CurrentDirectory(m_BaseDirectory)
{
    m_DirectoryIcon =
        Texture2D::Create(Resources::Resolve("Icons/ContentBrowser/DirectoryIcon.png").generic_u8string(),TextureSpecification::ImGuiFile());
    m_FileIcon =
        Texture2D::Create(Resources::Resolve("Icons/ContentBrowser/FileIcon.png").generic_u8string(),TextureSpecification::ImGuiFile());
    Refresh();
}
bool ContentBrowserPanel::Allowed(EditorAction action) const
{
    return !Availability || bool(Availability(action));
}
bool ContentBrowserPanel::Navigate(const std::filesystem::path &path)
{
    try
    {
        const auto base = std::filesystem::weakly_canonical(m_BaseDirectory),
                   candidate = std::filesystem::weakly_canonical(path);
        const auto relative = candidate.lexically_relative(base);
        if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." ||
            !std::filesystem::is_directory(candidate))
            throw std::runtime_error("Folder must remain inside this project's Assets");
        m_CurrentDirectory = candidate;
        m_Selected.clear();
        m_Search.clear();
        m_Error.clear();
        return true;
    }
    catch (const std::exception &error)
    {
        m_Error = error.what();
        return false;
    }
}
bool ContentBrowserPanel::Restore(const std::filesystem::path& folder, const std::string& search,
                                  int type, float thumbnail, bool list)
{
    if (type < 0 || type >= int(std::size(Types)) || !Navigate(m_BaseDirectory / folder))
        return false;
    m_Search = search;
    m_Type = type;
    m_List = list;
    m_ThumbnailSize = std::isfinite(thumbnail) ? std::clamp(thumbnail, 32.f, 160.f) : 80.f;
    return true;
}
std::map<std::string,std::string> ContentBrowserPanel::ImportFailures() const
{
    std::map<std::string,std::string> result;
    for (const auto& [file,status] : m_ImportStatus)
    {
        const auto ref=file.lexically_relative(m_BaseDirectory);
        if (!ref.empty() && !ref.is_absolute() && *ref.begin()!="..")
            result.emplace(ref.generic_u8string(),status);
    }
    return result;
}
void ContentBrowserPanel::RestoreFailures(const std::map<std::string,std::string>& failures)
{
    m_ImportStatus.clear();
    for (const auto& [reference,status] : failures)
        m_ImportStatus[m_BaseDirectory/std::filesystem::u8path(reference)]=status;
}
void ContentBrowserPanel::Reveal(const std::filesystem::path &path, bool refresh)
{
    if (Navigate(path.parent_path()))
    {
        Visible = true;
        m_Type = 0;
        m_Selected = m_CurrentDirectory / path.filename();
        if (refresh)
            Refresh();
        m_Reveal = true;
    }
}
void ContentBrowserPanel::Refresh()
{
    m_ResultType = -1;
    m_Entries.clear();
    m_Error.clear();
    std::error_code error;
    const auto root = std::filesystem::weakly_canonical(m_BaseDirectory, error);
    if (error)
    {
        m_Error = error.message();
        return;
    }
    std::set<std::filesystem::path> hidden, prepared;
    std::map<std::filesystem::path, std::filesystem::path> models, outputs, missingSources;
    const auto sourceMissing = [&](const std::filesystem::path& source) {
        std::error_code sourceError;
        return !source.empty() && !std::filesystem::is_regular_file(root / source, sourceError);
    };
    for (auto it = std::filesystem::recursive_directory_iterator(
             m_BaseDirectory, std::filesystem::directory_options::skip_permission_denied, error);
         !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
    {
        auto canonical = std::filesystem::weakly_canonical(it->path(), error);
        if (error)
            break;
        auto relative = canonical.lexically_relative(root);
        if (relative.empty() || relative.is_absolute() || *relative.begin() == "..")
        {
            if (it->is_directory(error))
                it.disable_recursion_pending();
            continue;
        }
        const bool directory = it->is_directory(error);
        const auto filename = relative.filename();
        const bool environmentInternal = filename.stem().extension() == ".henv" &&
            (filename.extension() == ".prepared" || filename.extension() == ".accepted");
        const bool preparationLock = filename.extension()==".lock" && filename.stem().extension()==".prepare" &&
            filename.stem().stem().extension()==".henv";
        if (filename.u8string().front() == '.' || relative == "Intermediates" ||
            relative == "Prepared/BRDF" || environmentInternal || preparationLock)
        {
            if (directory) it.disable_recursion_pending();
            continue;
        }
        if (error)
            break;
        if (directory || it->is_regular_file(error))
        {
            auto reference = it->path().lexically_relative(m_BaseDirectory);
            if (!directory && reference.extension() == ".himport")
            {
                try
                {
                    auto manifest = ReadImport(it->path());
                    AuditImport(root, reference);
                    hidden.insert(manifest.Source);
                    // The initial owned snapshot remains on disk when a later import
                    // accepts a generation-specific copy from the project original.
                    const auto base = reference.parent_path();
                    if (manifest.Source.parent_path().parent_path().parent_path() == base/"generations")
                    {
                        auto snapshot = std::filesystem::path("Source").replace_extension(manifest.Source.extension());
                        hidden.insert(base/snapshot);
                        hidden.insert(base/"source");
                    }
                    if (!manifest.ProjectSource.empty()) hidden.insert(manifest.ProjectSource);
                    if (manifest.Source.parent_path() == reference.parent_path() / "source")
                        hidden.insert(manifest.Source.parent_path());
                    if (!manifest.Meshes.empty() && manifest.Meshes.front().Geometry.parent_path().parent_path()
                        == reference.parent_path()/"generations")
                        hidden.insert(reference.parent_path()/"generations");
                    models.emplace(manifest.Prefab, reference);
                    for (const auto& material : manifest.Materials) outputs.emplace(material.Output, manifest.Prefab);
                    for (const auto& mesh : manifest.Meshes) outputs.emplace(mesh.Output, manifest.Prefab);
                    if (sourceMissing(manifest.ProjectSource))
                        missingSources.emplace(manifest.Prefab, manifest.ProjectSource);
                    else if (sourceMissing(manifest.Source))
                        missingSources.emplace(manifest.Prefab, manifest.Source);
                }
                catch (const std::exception &e) { m_Error = reference.generic_u8string() + " — " + e.what(); }
                continue;
            }
            std::error_code acceptanceError;
            if (!directory && reference.extension() == ".henv" &&
                std::filesystem::is_regular_file(root / EnvironmentAcceptance(reference), acceptanceError))
            {
                try
                {
                    ReadPreparedEnvironment(root, reference);
                    const auto source = ReadEnvironment(it->path()).Image;
                    hidden.insert(source);
                    if (sourceMissing(source))
                        missingSources.emplace(reference, source);
                    prepared.insert(reference);
                }
                catch (const std::exception &e) { m_Error = reference.generic_u8string() + " — " + e.what(); }
            }
            m_Entries.push_back(
                {it->path(), reference.generic_u8string(),
                 AssetDisplayName(m_BaseDirectory, reference), directory ? "Folder" : Type(it->path()), directory});
        }
    }
    if (error)
        m_Error = "Cannot read asset directory: " + error.message();
    m_Entries.erase(std::remove_if(m_Entries.begin(), m_Entries.end(), [&](const Entry &entry) {
        for (auto ref = std::filesystem::u8path(entry.Relative); !ref.empty(); ref = ref.parent_path())
            if (hidden.count(ref)) return true;
        return false;
    }), m_Entries.end());
    for (auto &entry : m_Entries)
    {
        const auto reference = std::filesystem::u8path(entry.Relative);
        const auto ext = entry.Path.extension();
        entry.NeedsLighting = !entry.Directory && ext == ".henv" && !prepared.count(reference);
        entry.NeedsImport = !entry.Directory && (ext == ".hdr" || ext == ".gltf" || ext == ".glb");
        if (const auto missing = missingSources.find(reference); missing != missingSources.end())
            entry.MissingSource = missing->second;
        auto model = models.find(reference);
        if (model != models.end())
        {
            entry.Manifest = root / model->second;
            entry.Name = model->second.parent_path().filename().u8string();
        }
        else if (auto output = outputs.find(reference); output != outputs.end())
        {
            // A failed reimport leaves the last published outputs intact.
            // Use the original operation's status, including its recovery.
            entry.ImportOwner = root / output->second;
            entry.Manifest = root / models.at(output->second);
        }
    }
    std::sort(m_Entries.begin(), m_Entries.end(),
              [](const Entry &a, const Entry &b)
              {
                  if (a.Directory != b.Directory)
                      return a.Directory;
                  auto x = Lower(a.Relative), y = Lower(b.Relative);
                  return x == y ? a.Relative < b.Relative : x < y;
              });
}
void ContentBrowserPanel::DrawBreadcrumbs(float width, bool compact)
{
    std::vector<std::filesystem::path> ancestors{m_BaseDirectory};
    for (const auto& part : Folder())
        if (part != ".")
            ancestors.push_back(ancestors.back() / part);

    const auto caption = [&](const std::filesystem::path& path) {
        return path == m_BaseDirectory ? std::string("Assets") : path.filename().u8string();
    };
    const auto crumb = [&](const std::filesystem::path& path, float limit) {
        ImGui::PushID(path.generic_u8string().c_str());
        const auto name = caption(path);
        const auto size = ImGui::CalcTextSize(name.c_str());
        const auto padding = ImGui::GetStyle().FramePadding;
        ImGui::PushStyleColor(ImGuiCol_Button, path == m_CurrentDirectory ? ImGui::GetStyleColorVec4(ImGuiCol_Header) :
                                                                            ImVec4(0, 0, 0, 0));
        const bool open = Invoked(ImGui::Button("##folder", {std::min(limit, size.x + 2 * padding.x),
                                                            ImGui::GetFrameHeight()}));
        ImGui::PopStyleColor();
        DropInto(path);
        const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        Label(ImGui::GetWindowDrawList(), {min.x + padding.x, min.y + padding.y}, max,
              name, ImGuiCol_Text, ImGui::GetFontSize());
        const auto reference = path.lexically_relative(m_BaseDirectory).generic_u8string();
        PropertyUI::Help(reference == "." ? "Project Assets" : reference.c_str());
        ImGui::PopID();
        if (open && path != m_CurrentDirectory)
        {
            if (Navigate(path))
                m_Type = 0;
            return true;
        }
        return false;
    };
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float separator = ImGui::CalcTextSize("/").x + gap * 2;
    float fullWidth = separator * (ancestors.size() - 1);
    for (const auto& path : ancestors)
        fullWidth += ButtonWidth(caption(path).c_str());
    if (ancestors.size() > 1 && (compact || fullWidth > width))
    {
        const float disclosure = ButtonWidth("...");
        if (Invoked(ImGui::Button("...", {std::min(disclosure, width), 0})))
            ImGui::OpenPopup("Asset locations");
        PropertyUI::Help("Go to an ancestor folder");
        if (ImGui::BeginPopup("Asset locations"))
        {
            for (auto it = ancestors.begin(); it != ancestors.end() - 1; ++it)
            {
                ImGui::PushID(it->generic_u8string().c_str());
                const bool open = ImGui::MenuItem(caption(*it).c_str());
                ImGui::PopID();
                if (open && Navigate(*it))
                    m_Type = 0;
            }
            ImGui::EndPopup();
        }
        if (width > disclosure + gap + ImGui::GetFontSize() * 2)
        {
            ImGui::SameLine();
            crumb(ancestors.back(), width - disclosure - gap);
        }
        return;
    }
    for (const auto& path : ancestors)
    {
        if (path != ancestors.front())
        {
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("/");
            ImGui::SameLine();
        }
        if (crumb(path, width))
            break;
    }
}

void ContentBrowserPanel::DrawToolbar(bool canImport)
{
    auto& nav = *ImGui::GetCurrentContext();
    // The bundled ImGui starts Tab at the first text input whenever ActiveId
    // is empty. Continue from the focused toolbar button or result instead.
    if (nav.NavMoveScoringItems && (nav.NavMoveFlags & ImGuiNavMoveFlags_Tabbing) &&
        nav.NavTabbingDir == 0 && nav.NavId && nav.NavWindow &&
        nav.NavWindow->RootWindowForNav == ImGui::GetCurrentWindow()->RootWindowForNav)
        nav.NavTabbingDir = 1;

    const float width = ImGui::GetContentRegionAvail().x;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float font = ImGui::GetFontSize();
    const float importWidth = ButtonWidth("Import");
    const float createWidth = ButtonWidth("Create");
    const float actionsWidth = importWidth + gap + createWidth;
    const auto* filter = m_Type ? "Filter *###filter" : "Filter###filter";
    const float optionsWidth = ButtonWidth(filter) + gap + ButtonWidth("View");
    const float minSearch = font * 8;

    const auto searchAndOptions = [&](float room) {
        const bool inlineOptions = room >= optionsWidth + gap + font * 4;
        ImGui::SetNextItemWidth(std::max(1.f, inlineOptions ? room - optionsWidth - gap : room));
        ImGui::InputTextWithHint("##search", "Search Assets", &m_Search, ImGuiInputTextFlags_EscapeClearsAll);
        if (inlineOptions)
            ImGui::SameLine();
        if (Invoked(ImGui::Button(filter)))
            ImGui::OpenPopup("Asset filters");
        if (ImGui::BeginPopup("Asset filters"))
        {
            ImGui::SetNextItemWidth(font * 13);
            if (ImGui::BeginCombo("##type", Types[m_Type]))
            {
                for (int i = 0; i < int(std::size(Types)); ++i)
                {
                    if (ImGui::Selectable(Types[i], m_Type == i))
                        m_Type = i;
                    if (m_Type == i)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            if (Invoked(ImGui::Button("Clear search and filter")))
            {
                m_Search.clear();
                m_Type = 0;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (inlineOptions || width >= optionsWidth)
            ImGui::SameLine();
        if (Invoked(ImGui::Button("View")))
            ImGui::OpenPopup("Browser view");
        if (ImGui::BeginPopup("Browser view"))
        {
            if (Invoked(ImGui::RadioButton("Grid", !m_List)))
                m_List = false;
            ImGui::SameLine();
            if (Invoked(ImGui::RadioButton("List", m_List)))
                m_List = true;
            PropertyUI::SliderFloat("size", "Tile size", m_ThumbnailSize, 32, 160, "%.0f px");
            if (Invoked(ImGui::Button("Refresh")))
            {
                if (auto project = Project::GetActive())
                    project->GetAssets()->Refresh();
                Refresh();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    };
    const auto actions = [&] {
        ImGui::BeginDisabled(!canImport);
        if (Invoked(PropertyUI::PrimaryButton("Import")))
            ImGui::OpenPopup("Import asset");
        if (ImGui::BeginPopup("Import asset"))
        {
            if (ImGui::MenuItem("Mesh / glTF...", nullptr, false, bool(ImportGLB))) ImportGLB(Folder());
            if (ImGui::MenuItem("Import Environment...", nullptr, false, bool(ImportEnvironment))) ImportEnvironment(Folder());
            if (ImGui::MenuItem("Texture...", nullptr, false, bool(ImportTexture))) ImportTexture(false);
            if (ImGui::MenuItem("Sprite sheet from image...", nullptr, false, bool(ImportTexture))) ImportTexture(true);
            ImGui::EndPopup();
        }
        if (width >= actionsWidth)
            ImGui::SameLine();
        if (Invoked(ImGui::Button("Create")))
            ImGui::OpenPopup("Create asset");
        if (ImGui::BeginPopup("Create asset"))
        {
            if (ImGui::MenuItem("Skeletal Graph", nullptr, false, bool(CreateSkeletalGraph))) CreateSkeletalGraph(Folder());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Select the skinned Mesh Renderer in the scene. Creates a new graph in this folder.");
            if (ImGui::MenuItem("Sprite Graph...", nullptr, false, bool(CreateSpriteGraph))) CreateSpriteGraph(Folder());
            if (ImGui::MenuItem("Material...", nullptr, false, bool(CreateMaterial))) CreateMaterial(Folder());
            if (ImGui::MenuItem("Environment...", nullptr, false, bool(CreateEnvironment))) CreateEnvironment(Folder());
            if (ImGui::MenuItem("UI Style...", nullptr, false, bool(CreateUIStyle))) CreateUIStyle(Folder());
            if (ImGui::MenuItem("Font Family...", nullptr, false, bool(CreateFontFamily))) CreateFontFamily(Folder());
            ImGui::EndPopup();
        }
        ImGui::EndDisabled();
    };

    ImGui::PushItemFlag(ImGuiItemFlags_Inputable, true);
    const float reserved = optionsWidth + actionsWidth + minSearch + gap * 3;
    if (width >= reserved + font * 13)
    {
        const float start = ImGui::GetCursorPosX();
        DrawBreadcrumbs(width - reserved, false);
        ImGui::SameLine();
        const float searchRoom = width - (ImGui::GetCursorPosX() - start) - actionsWidth - gap;
        searchAndOptions(searchRoom);
        ImGui::SameLine();
        actions();
    }
    else
    {
        const bool inlineActions = width >= actionsWidth + gap + font * 4;
        DrawBreadcrumbs(inlineActions ? width - actionsWidth - gap : width, true);
        if (inlineActions)
        {
            const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            ImGui::SameLine(std::max(0.f, right - actionsWidth));
        }
        actions();
        searchAndOptions(width);
    }
    ImGui::PopItemFlag();
    ImGui::Separator();
}

void ContentBrowserPanel::DrawResults(const std::vector<Result>& results, bool reveal, bool canImport,
                                      std::filesystem::path& openPath)
{
    const auto project = Project::GetActive();
    const auto assets = project ? project->GetAssets() : nullptr;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(.085f, .096f, .115f, 1));
    const bool show = ImGui::BeginChild("Asset entries", {0, 0}, false,
        ImGuiWindowFlags_NavFlattened | ImGuiWindowFlags_AlwaysUseWindowPadding |
        ImGuiWindowFlags_AlwaysVerticalScrollbar);
    ImGui::PopStyleColor();
    if (!show)
    {
        m_Reveal |= reveal;
        ImGui::EndChild();
        return;
    }

    const float scroll = ImGui::GetScrollY();
    if (scroll != m_PreviousScroll)
        m_ScrollFrame = ImGui::GetFrameCount();
    m_PreviousScroll = scroll;
    const bool moving = ImGui::GetFrameCount() - m_ScrollFrame <= 2;
    const float font = ImGui::GetFontSize(), scale = font / ImGui::GetFont()->FontSize;
    const float padding = 7 * scale, gap = std::floor(7 * scale);
    const float previewSize = (m_List ? std::clamp(m_ThumbnailSize * .45f, 24.f, 64.f) : m_ThumbnailSize) * scale;
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const float minimum = std::max(108 * scale, previewSize + 2 * padding);
    const int columns = m_List ? 1 : std::max(1, int((width + gap) / (minimum + gap)));
    const float tileWidth = std::max(1.f, std::floor((width - (columns - 1) * gap) / columns));
    const bool gridDetails = m_Type || std::any_of(results.begin(), results.end(), [&](const Result& result) {
        const auto& entry = m_Entries[result.Index];
        return !result.Parent.empty() || (!entry.Directory && !SupportsPreview(entry.Type));
    });
    const float tileHeight = std::ceil(m_List ? std::max(previewSize + padding * 2, font * 3 + padding) :
                                      previewSize + padding * 3 + font * (gridDetails ? 2 : 1));
    const float stride = tileHeight + gap;
    const bool resized = m_LastColumns != columns || m_LastTileWidth != tileWidth || m_LastRowHeight != stride;
    m_LastColumns = columns;
    m_LastTileWidth = tileWidth;
    m_LastRowHeight = stride;

    auto& g = *ImGui::GetCurrentContext();
    auto* window = ImGui::GetCurrentWindow();
    const auto idSeed = window->IDStack.back();
    const auto idFor = [&](const Entry& entry) {
        return ImHashStr("##file", 0, ImHashStr(entry.Relative.c_str(), 0, idSeed));
    };
    const auto selected = std::find_if(results.begin(), results.end(),
        [&](const Result& result) { return m_Entries[result.Index].Path == m_Selected; });
    const int count = int(results.size());
    int anchor = selected == results.end() ? 0 : int(selected - results.begin());
    bool focus = reveal || std::exchange(m_FocusResults, false);
    const bool resultFocused = count != 0 && g.NavWindow == window && g.NavId == idFor(m_Entries[results[anchor].Index]);
    if (resultFocused && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
    {
        const int column = anchor % columns;
        int next = anchor;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
            next = std::max(0, anchor - 1);
        else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow))
            next = std::min(count - 1, anchor + 1);
        else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) && anchor >= columns)
            next -= columns;
        else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) && (anchor + columns - column) < count)
            next = std::min(count - 1, anchor + columns);
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_RightArrow) ||
            ImGui::IsKeyPressed(ImGuiKey_UpArrow) || ImGui::IsKeyPressed(ImGuiKey_DownArrow))
            ImGui::NavMoveRequestCancel();
        if (next != anchor)
        {
            anchor = next;
            focus = true;
        }
    }
    const bool tabbing = g.NavWindow && g.NavWindow->RootWindowForNav == window->RootWindowForNav &&
                         g.NavMoveScoringItems && (g.NavMoveFlags & ImGuiNavMoveFlags_Tabbing);
    const bool scrollToAnchor = focus || (resized && selected != results.end());
    const auto backing = Application::Get().GetImGuiLayer()->CurrentWindowFramebufferScale();
    const auto snap = [&](ImVec2 point) {
        return ImVec2{std::round(point.x * backing.first) / backing.first,
                      std::round(point.y * backing.second) / backing.second};
    };

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
    ImGuiListClipper clipper;
    clipper.Begin((count + columns - 1) / columns, stride);
    if (count && (scrollToAnchor || tabbing))
        clipper.ForceDisplayRangeByIndices(anchor / columns, anchor / columns + 1);
    while (clipper.Step())
    for (int index = clipper.DisplayStart * columns; index < std::min(count, clipper.DisplayEnd * columns); ++index)
    {
        if (index % columns)
            ImGui::SameLine();
        const auto& result = results[index];
        const auto& entry = m_Entries[result.Index];
        ImGui::PushID(entry.Relative.c_str());
        ImGui::PushItemFlag(ImGuiItemFlags_Inputable, index == anchor);
        const bool pressed = ImGui::InvisibleButton("##file", {tileWidth, tileHeight}, ImGuiButtonFlags_PressedOnClick);
        ImGui::PopItemFlag();
        const ImRect tile(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        const bool drawn = ImGui::IsItemVisible();
        if (index == anchor && scrollToAnchor)
            ImGui::ScrollToRect(window, tile, ImGuiScrollFlags_KeepVisibleEdgeY);
        if (index == anchor && focus)
        {
            ImGui::FocusWindow(window);
            ImGui::SetFocusID(ImGui::GetItemID(), window);
            g.NavInitRequest = false;
            g.NavInitResultId = 0;
            g.NavIdIsAlive = true;
            g.NavDisableHighlight = false;
        }
        const bool keyboardFocus = KeyboardFocused();
        const bool hovered = ImGui::IsItemHovered();
        if (pressed || keyboardFocus)
            m_Selected = entry.Path;
        if ((hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) ||
            (ImGui::IsItemFocused() && EnterPressed() && !focus &&
             !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)))
            openPath = entry.Path;

        const auto failure = m_ImportStatus.find(entry.ImportOwner.empty() ? entry.Path : entry.ImportOwner);
        const bool failed = failure != m_ImportStatus.end();
        const std::string state = !entry.MissingSource.empty() ? "Source missing" :
            entry.NeedsImport ? (failed ? failure->second : "Needs Import") :
            failed ? (failure->second == "Import failed" ? "Reimport failed" : failure->second) :
            entry.NeedsLighting ? "Unprepared" : "";
        const char* action = entry.NeedsImport ? (failed ? "Retry import" : "Import source") :
            !entry.Manifest.empty() && (!entry.MissingSource.empty() || failed) ? "Source details" :
            entry.NeedsLighting || (!state.empty() && entry.Type == "Environment") ? "Open preparation settings" : "";
        const bool selectedTile = m_Selected == entry.Path;
        const bool actionable = *action && canImport;
        const bool previewable = SupportsPreview(entry.Type);
        MaterialPreview::Result preview;
        if (drawn && previewable && assets)
            preview = moving ? MaterialPreview::Cached(assets, entry.Relative)
                             : MaterialPreview::Request(assets, entry.Relative, selectedTile ? 2 : 1);

        if (drawn)
        {
            auto* draw = ImGui::GetWindowDrawList();
            const float rounding = ImGui::GetStyle().FrameRounding;
            const ImU32 fill = selectedTile ? ImGui::GetColorU32(PropertyUI::Selected) :
                               hovered ? ImGui::GetColorU32(ImGuiCol_FrameBgHovered) : ImGui::GetColorU32(ImGuiCol_FrameBg);
            draw->AddRectFilled(tile.Min, tile.Max, fill, rounding);
            const float available = std::max(1.f, tileWidth - padding * 2);
            const float imageBox = std::min(previewSize, available);
            const float wellWidth = m_List ? imageBox : available;
            const ImVec2 wellMin{tile.Min.x + padding, tile.Min.y + padding};
            const ImVec2 wellMax{wellMin.x + wellWidth, wellMin.y + previewSize};
            draw->AddRectFilled(wellMin, wellMax, ImGui::GetColorU32(ImGuiCol_WindowBg), rounding - scale);
            auto icon = entry.Directory ? m_DirectoryIcon : m_FileIcon;
            const auto image = preview.Image.Handle ? preview.Image : icon->GetEditorTexture();
            const float imageWidth = preview.Image.Handle ? float(preview.Width) : float(icon->GetWidth());
            const float imageHeight = preview.Image.Handle ? float(preview.Height) : float(icon->GetHeight());
            const float extent = imageBox * (preview.Image.Handle ? 1.f : .57f);
            const float fit = extent / std::max(imageWidth, imageHeight);
            const auto imageMin = snap({wellMin.x + (wellWidth - imageWidth * fit) * .5f,
                                        wellMin.y + (previewSize - imageHeight * fit) * .5f});
            const auto imageMax = snap({imageMin.x + imageWidth * fit, imageMin.y + imageHeight * fit});
            const float u = preview.Image.Handle ? std::floor((MaterialPreview::Resolution - imageWidth) * .5f) / MaterialPreview::Resolution : 0.f;
            const float v = preview.Image.Handle ? std::floor((MaterialPreview::Resolution - imageHeight) * .5f) / MaterialPreview::Resolution : 0.f;
            const float uEnd = preview.Image.Handle ? u + imageWidth / MaterialPreview::Resolution : 1.f;
            const float vEnd = preview.Image.Handle ? v + imageHeight / MaterialPreview::Resolution : 1.f;
            if (image.Handle)
                draw->AddImage(ImGuiLayer::Texture(image), imageMin, imageMax,
                               {u, image.FlipY ? 1.f - v : v}, {uEnd, image.FlipY ? 1.f - vEnd : vEnd});
            const std::string metadata = !result.Parent.empty() ? result.Parent :
                (m_List || m_Type || (!entry.Directory && !previewable) ? entry.Type : "");
            const std::string badge = !state.empty() ? state :
                preview.DirectLights ? "Direct lights" :
                preview.Status == MaterialPreview::OnSelection ? MaterialPreview::OnSelection :
                (!preview.Status.empty() && preview.Status != "Loading" ? "Preview failed" : "");
            const std::string badgeLabel = actionable && selectedTile ? badge + " >" : badge;
            const float textX = m_List ? wellMax.x + padding : wellMin.x;
            const float textEnd = tile.Max.x - padding;
            const float textTop = m_List ? tile.Min.y + (tileHeight - font * (badge.empty() ? 2 : 3)) * .5f :
                wellMax.y + padding * .7f;
            Label(draw, {textX,textTop}, {textEnd,tile.Max.y}, entry.Name, ImGuiCol_Text, font);
            Label(draw, {textX,textTop+font}, {textEnd,tile.Max.y}, metadata, ImGuiCol_TextDisabled, font * .88f);
            if (!badge.empty())
            {
                const float badgeSize = font * .88f;
                const float badgeY = m_List ? textTop + font * 2 : wellMax.y - badgeSize - scale * 5;
                const float badgeX = m_List ? textX : wellMin.x + 3 * scale;
                const float badgeEnd = std::min(textEnd, badgeX + ImGui::CalcTextSize(badgeLabel.c_str()).x + padding);
                if (badgeEnd > badgeX)
                {
                    const ImRect badgeRect({badgeX, badgeY}, {badgeEnd, badgeY + badgeSize + scale * 4});
                    const bool overAction = actionable && hovered && badgeRect.Contains(ImGui::GetMousePos());
                    if (overAction && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                        badgeRect.Contains(ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left]))
                        openPath = entry.Manifest.empty() ? entry.Path : entry.Manifest;
                    draw->AddRectFilled(badgeRect.Min, badgeRect.Max,
                        overAction ? IM_COL32(106,70,34,255) : IM_COL32(76,52,29,255), 3 * scale);
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1,.79f,.47f,1));
                    Label(draw, {badgeX+3*scale,badgeY+2*scale}, {badgeEnd-2*scale,badgeY+badgeSize+4*scale},
                          badgeLabel, ImGuiCol_Text, badgeSize);
                    ImGui::PopStyleColor();
                }
            }
            if (keyboardFocus || selectedTile)
                draw->AddRect({tile.Min.x + 1,tile.Min.y + 1}, {tile.Max.x - 1,tile.Max.y - 1},
                    ImGui::GetColorU32(keyboardFocus ? ImGuiCol_Text : ImGuiCol_CheckMark), rounding, 0,
                    keyboardFocus ? 2 * scale : scale);
        }

        if ((keyboardFocus || ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) && drawn &&
            !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
        {
            if (keyboardFocus)
                ImGui::SetNextWindowPos({tile.Min.x, std::min(tile.Max.y, window->ClipRect.Max.y) + 3});
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34);
            ImGui::TextUnformatted(entry.Name.c_str());
            ImGui::TextDisabled("%s", entry.Relative.c_str());
            if (!entry.MissingSource.empty())
                ImGui::TextWrapped("Missing source: %s", entry.MissingSource.generic_u8string().c_str());
            if (!state.empty())
                ImGui::TextUnformatted(state.c_str());
            if (failed && preview.Image.Handle && !entry.ImportOwner.empty())
                ImGui::TextUnformatted("Showing the last saved output");
            if (failed && state != failure->second && entry.MissingSource.empty())
                ImGui::TextUnformatted(failure->second.c_str());
            if (preview.DirectLights)
                ImGui::TextUnformatted("Studio unavailable · Direct lights");
            if (!preview.Status.empty() && preview.Status != "Loading")
                ImGui::TextUnformatted(preview.Status.c_str());
            if (*action)
                ImGui::TextDisabled("%s  ·  Shift+F10 for actions", action);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        if (ImGui::BeginDragDropSource())
        {
            const auto path = entry.Path.generic_u8string();
            ImGui::SetDragDropPayload("CONTENT_BROWSER_ITEM", path.c_str(), path.size() + 1);
            ImGui::TextUnformatted(entry.Name.c_str());
            ImGui::EndDragDropSource();
        }
        if (entry.Directory)
            DropInto(entry.Path);
        if (keyboardFocus && ImGui::GetIO().KeyShift && ImGui::IsKeyPressed(ImGuiKey_F10, false))
            ImGui::OpenPopup("Asset actions");
        if (ImGui::BeginPopupContextItem("Asset actions"))
        {
            m_Selected = entry.Path;
            if (ImGui::MenuItem(entry.Directory ? "Open Folder" : entry.NeedsImport ? action : "Open / Inspect",
                                nullptr, false, !entry.NeedsImport || canImport))
                openPath = entry.Path;
            ImGui::BeginDisabled(!canImport);
            const bool rename = ImGui::MenuItem("Rename...", nullptr, false, bool(RequestRelocation));
            const bool move = ImGui::MenuItem("Move to folder...", nullptr, false, bool(RequestRelocation));
            if (rename || move)
            {
                m_RelocateFrom = std::filesystem::u8path(entry.Relative);
                m_Rename = rename;
                m_RelocateInput = rename ? entry.Path.filename().u8string() : m_RelocateFrom.parent_path().generic_u8string();
                m_RequestDialog = true;
            }
            if (!entry.Manifest.empty() && ImGui::MenuItem("Source details / Reimport..."))
                openPath = entry.Manifest;
            if (entry.Type == "Texture" && entry.Path.extension() != ".htex" && ReimportTexture &&
                ImGui::MenuItem("Reimport image..."))
                ReimportTexture(std::filesystem::u8path(entry.Relative));
            if (entry.Type == "Texture" && CreateSpriteSheet && ImGui::MenuItem("Create Sprite Sheet..."))
                CreateSpriteSheet(entry.Path);
            if (entry.Type == "Font Face" && CreateFontFamily && ImGui::MenuItem("Create Font Family..."))
                CreateFontFamily(entry.Path);
            ImGui::EndDisabled();
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    ImGui::PopStyleVar();

    if (results.empty())
    {
        ImGui::TextDisabled("%s", m_Search.empty() && !m_Type ? "This folder is empty." : "No matching assets.");
        if (!m_Search.empty() || m_Type)
        {
            ImGui::PushItemFlag(ImGuiItemFlags_Inputable, true);
            const bool clear = Invoked(ImGui::Button("Clear search and filter"));
            ImGui::PopItemFlag();
            if (clear)
            {
                m_Search.clear();
                m_Type = 0;
                m_FocusResults = true;
            }
        }
    }
    if (ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered() &&
        !ImGui::IsAnyItemActive() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        m_Selected.clear();
    ImGui::EndChild();
}

void ContentBrowserPanel::DropInto(const std::filesystem::path& folder)
{
    if (!RequestRelocation || !Allowed(EditorAction::EditAsset) || !ImGui::BeginDragDropTarget())
        return;
    if (const auto* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
    {
        const auto* text = static_cast<const char*>(payload->Data);
        if (payload->IsDelivery() && text && payload->DataSize > 1 && text[payload->DataSize - 1] == '\0')
        {
            const auto path = std::filesystem::u8path(text, text + payload->DataSize - 1);
            const auto from = path.lexically_relative(m_BaseDirectory);
            const auto to = (folder / path.filename()).lexically_relative(m_BaseDirectory);
            if (from != to)
                RequestRelocation(from, to);
        }
    }
    ImGui::EndDragDropTarget();
}

void ContentBrowserPanel::DrawRelocationDialog()
{
    const char* title = m_Rename ? "Rename asset" : "Move to folder";
    if (std::exchange(m_RequestDialog, false))
        ImGui::OpenPopup(title);
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    ImGui::TextDisabled("%s", m_RelocateFrom.generic_u8string().c_str());
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    const bool enter = ImGui::InputText(m_Rename ? "New name" : "Folder in Assets", &m_RelocateInput,
        ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_EnterReturnsTrue);
    if (!m_Rename && ImGui::BeginCombo("Choose folder", m_RelocateInput == "." ? "Assets" : m_RelocateInput.c_str()))
    {
        if (ImGui::Selectable("Assets", m_RelocateInput == "."))
            m_RelocateInput = ".";
        for (const auto& entry : m_Entries)
        {
            if (!entry.Directory) continue;
            const auto relative = entry.Path.lexically_relative(m_BaseDirectory / m_RelocateFrom);
            if (!relative.empty() && *relative.begin() != "..") continue;
            if (ImGui::Selectable(entry.Relative.c_str(), m_RelocateInput == entry.Relative))
                m_RelocateInput = entry.Relative;
        }
        ImGui::EndCombo();
    }
    const auto input = std::filesystem::u8path(m_RelocateInput);
    const bool valid = !input.empty() && !input.has_root_path() &&
        (!m_Rename || (input == input.filename() && input != "." && input != ".."));
    ImGui::BeginDisabled(!valid);
    if ((ImGui::Button(m_Rename ? "Rename" : "Move") || enter) && valid)
    {
        const auto to = m_Rename ? m_RelocateFrom.parent_path() / input : input / m_RelocateFrom.filename();
        RequestRelocation(m_RelocateFrom, to);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void ContentBrowserPanel::UpdateResults()
{
    if (m_ResultType == m_Type && m_ResultFolder == m_CurrentDirectory && m_ResultSearch == m_Search)
        return;
    m_ResultFolder = m_CurrentDirectory;
    m_ResultSearch = m_Search;
    m_ResultType = m_Type;
    m_Results.clear();
    const auto query = Lower(m_Search);
    std::map<std::string, int> names;
    for (size_t index = 0; index < m_Entries.size(); ++index)
    {
        const auto& entry = m_Entries[index];
        if (query.empty() && !m_Type)
        {
            if (entry.Path.parent_path() != m_CurrentDirectory)
                continue;
        }
        else
        {
            if (entry.Directory)
                continue;
            if (!query.empty() && Lower(entry.Relative).find(query) == std::string::npos &&
                Lower(entry.Name).find(query) == std::string::npos &&
                !(entry.NeedsImport && std::string_view("needs import").find(query) != std::string_view::npos))
                continue;
            if (m_Type == NeedsImportFilter ? !entry.NeedsImport : m_Type && entry.Type != Types[m_Type])
                continue;
        }
        ++names[Lower(entry.Name)];
        m_Results.push_back({index, {}});
    }
    for (auto& result : m_Results)
    {
        if (names[Lower(m_Entries[result.Index].Name)] <= 1)
            continue;
        const auto parent = std::filesystem::u8path(m_Entries[result.Index].Relative).parent_path();
        result.Parent = parent.empty() ? "Assets" : parent.generic_u8string();
    }
}

void ContentBrowserPanel::OnImGuiRender()
{
    if (!Visible)
        return;
    if (m_Reveal)
        ImGui::SetNextWindowFocus();
    const bool show = ImGui::Begin("Content Browser", &Visible);
    if (!show)
    {
        ImGui::End();
        return;
    }
    const bool canImport = Allowed(EditorAction::EditAsset);
    DrawToolbar(canImport);
    PropertyUI::Validation(m_Error.c_str());

    UpdateResults();
    std::filesystem::path openPath;
    DrawResults(m_Results, std::exchange(m_Reveal, false), canImport, openPath);
    DrawRelocationDialog();
    if (!openPath.empty())
    {
        const auto found = std::find_if(m_Entries.begin(), m_Entries.end(),
            [&](const Entry& entry) { return entry.Path == openPath; });
        if (found != m_Entries.end() && found->Directory)
        {
            if (Navigate(openPath))
                m_FocusResults = true;
        }
        else if (SelectAsset && (found == m_Entries.end() || !found->NeedsImport || canImport))
            SelectAsset(openPath);
    }
    ImGui::End();
}
} // namespace Hazel
