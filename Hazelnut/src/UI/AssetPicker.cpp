#include "Hazel/ImGui/ImGuiLayer.h"
#include "UI/MaterialPreview.h"
#include "AssetPicker.h"
#include "PropertyUI.h"
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <algorithm>
#include <cctype>
namespace Hazel
{
namespace
{
bool Matches(const std::filesystem::path &path, const std::string &kind)
{
    auto ext = path.extension();
    if (kind == "ApplicationIcon" || kind == "SplashImage") {
        auto text = ext.generic_u8string();
        for (auto& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
        return text == ".png" || text == ".jpg" || text == ".jpeg";
    }
    return kind == "Image" ? (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" ||
                              ext == ".tga" || ext == ".htex")
                           : ext == kind;
}
} // namespace
std::string AssetDisplayName(const std::filesystem::path &root, const std::filesystem::path &path)
{
    try
    {
        if (path.extension() == ".hprefab" && path.filename()=="Model.hprefab" &&
            std::filesystem::is_regular_file(root/path.parent_path()/"Import.himport"))
        {
            auto manifest = ReadImport(root/path.parent_path()/"Import.himport");
            if (manifest.Prefab==path) return path.parent_path().filename().u8string();
        }
        if (path.extension() == ".henv")return ReadEnvironment(root/path).Name;
        if (path.extension() == ".hmat")
            return ReadMaterial(root / path).Name;
        if (path.extension() == ".hmesh")
            return ReadMesh(root / path).Name;
    }
    catch (const std::exception &)
    {
    }
    return path.filename().u8string();
}
bool AssetPicker(const char *key, const char *label, std::filesystem::path &value, const char *kind,
                 const Ref<ProjectAssets> &assets, AssetPickerState &state,
                 const std::function<void(const std::filesystem::path &)> &open)
{
    if (state.Assets != assets || state.Epoch != (assets ? assets->Epoch() : 0) ||
        state.Kind != kind)
    {
        state = {};
        state.Assets = assets;
        state.Epoch = assets ? assets->Epoch() : 0;
        state.Kind = kind;
    }
    bool changed = false;
    {
        PropertyUI::Row row(key, label);
        if (value != state.Selected)
        {
            state.Selected = value;
            state.SelectedLabel = value.empty() ? "None"
                                  : assets      ? AssetDisplayName(assets->Root(), value)
                                                : value.generic_u8string();
        }
        const bool application = state.Kind == "ApplicationIcon" || state.Kind == "SplashImage";
        auto empty = state.Kind == "ApplicationIcon" ? "Hazel default" :
                     state.Kind == "SplashImage" ? "Choose image..." : "None";
        auto selected = value.empty() ? std::string(empty) : state.SelectedLabel;
        const bool materialPicker = state.Kind == ".hmat";
        bool openPicker = false;
        if (materialPicker)
        {
            const auto* viewport = ImGui::GetWindowViewport();
            const auto anchor = ImGui::GetCursorScreenPos();
            if (ImGui::Button("Choose material...###value",{-1,0})) ImGui::OpenPopup("Material library");
            const float pad = 8.f;
            const float w = std::min(440.f,std::max(1.f,viewport->WorkSize.x-2*pad));
            const float h = std::min(540.f,std::max(1.f,viewport->WorkSize.y-2*pad));
            ImVec2 pos{std::clamp(anchor.x-w,viewport->WorkPos.x+pad,
                                  std::max(viewport->WorkPos.x+pad,viewport->WorkPos.x+viewport->WorkSize.x-w-pad)),
                       std::clamp(anchor.y-h*.5f,viewport->WorkPos.y+pad,
                                  std::max(viewport->WorkPos.y+pad,viewport->WorkPos.y+viewport->WorkSize.y-h-pad))};
            ImGui::SetNextWindowViewport(viewport->ID);
            ImGui::SetNextWindowPos(pos);
            ImGui::SetNextWindowSize({w,h});
            openPicker = ImGui::BeginPopup("Material library");
            if(openPicker) ImGui::SeparatorText("Material library");
        }
        else openPicker = ImGui::BeginCombo("##value",selected.c_str());
        if (openPicker)
        {
            if (!state.Scanned && assets)
                try
                {
                    state.Scanned = true;
                    size_t visited = 0;
                    for (auto it = std::filesystem::recursive_directory_iterator(assets->Root());
                         it != std::filesystem::recursive_directory_iterator(); ++it)
                    {
                        if (++visited > 10000)
                            throw std::runtime_error(
                                "Asset picker scan limit (10,000 entries); use Content Browser to "
                                "reduce the project inventory");
                        if (it->is_symlink())
                        {
                            if (it->is_directory())
                                it.disable_recursion_pending();
                            continue;
                        }
                        const auto file = it->path().filename();
                        const bool bundleInternals = (file=="source" || file=="generations") &&
                            std::filesystem::is_regular_file(it->path().parent_path()/"Import.himport");
                        if (it->is_directory() && (file=="Intermediates" || file.u8string().front()=='.' ||
                            file.extension()==".prepared" || bundleInternals))
                        {
                            it.disable_recursion_pending();
                            continue;
                        }
                        if (!it->is_regular_file() || !Matches(it->path(), kind))
                            continue;
                        if (state.Choices.size() >= 2048)
                            throw std::runtime_error("Asset picker choice limit (2,048)");
                        auto ref = it->path().lexically_relative(assets->Root());
                        state.Choices.push_back(
                            {ref, AssetDisplayName(assets->Root(), ref) + " — " + ref.generic_u8string()});
                    }
                    std::sort(state.Choices.begin(), state.Choices.end(),
                              [](auto &a, auto &b) { return a.Label < b.Label; });
                }
                catch (const std::exception &e)
                {
                    state.Error = e.what();
                }
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::InputTextWithHint("##filter", "Search names or paths", &state.Search);
            // A mesh slot has its own explicit Restore inheritance action.
            if (!materialPicker && ImGui::Selectable(empty, value.empty()))
            {
                value.clear();
                changed = true;
            }
            for (auto &choice : state.Choices)
                if (state.Search.empty() ||
                    std::search(choice.Label.begin(), choice.Label.end(), state.Search.begin(), state.Search.end(),
                                [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); })
                        != choice.Label.end())
                {
                    ImGui::PushID(choice.Path.generic_u8string().c_str());
                    const bool illustrated = application || state.Kind == ".hmat" || state.Kind == ".hmesh" ||
                        state.Kind == "Image" || state.Kind == ".hsprites" || state.Kind == ".hdr" || state.Kind == ".henv";
                    const float side = ImGui::GetFontSize()*3.1f;
                    const auto origin = ImGui::GetCursorScreenPos();
                    bool picked = ImGui::Selectable(illustrated ? "##material-choice" : choice.Label.c_str(),
                                                    choice.Path == value,0,{0,illustrated ? side : 0});
                    if (illustrated && ImGui::IsItemVisible())
                    {
                        const auto* end = choice.Label.c_str() + choice.Label.find(" — ");
                        const auto preview = MaterialPreview::Request(assets,choice.Path,
                            choice.Path == value || ImGui::IsItemFocused() ? 2 : 1);
                        auto* draw = ImGui::GetWindowDrawList();
                        if (preview.Image.Handle)
                            draw->AddImage(ImGuiLayer::Texture(preview.Image),origin,{origin.x+side,origin.y+side},
                                           {0,preview.Image.FlipY?1.f:0.f},{1,preview.Image.FlipY?0.f:1.f});
                        else draw->AddText(origin,ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                           preview.Status == MaterialPreview::OnSelection ? "Select" :
                                           preview.Status == "Loading" ? "..." : "!");
                        if (preview.DirectLights && ImGui::IsItemHovered())
                            ImGui::SetTooltip("Studio unavailable · Direct lights");
                        if (preview.Status == MaterialPreview::OnSelection && ImGui::IsItemHovered())
                            ImGui::SetTooltip("%s", MaterialPreview::OnSelection);
                        draw->AddText({origin.x+side+8,origin.y+2},ImGui::GetColorU32(ImGuiCol_Text),choice.Label.c_str(),end);
                        draw->AddText({origin.x+side+8,origin.y+ImGui::GetTextLineHeight()+4},
                                      ImGui::GetColorU32(ImGuiCol_TextDisabled),choice.Path.generic_u8string().c_str());
                    }
                    if (picked)
                    {
                        value = choice.Path;
                        changed = true;
                    }
                    ImGui::PopID();
                }
            if (ImGui::SmallButton("Refresh choices"))
            {
                state.Choices.clear();
                state.Error.clear();
                state.Scanned = false;
            }
            PropertyUI::Validation(state.Error.c_str());
            if (materialPicker) ImGui::EndPopup(); else ImGui::EndCombo();
        }
        row.Result(changed, true);
    }
    if (open && assets && !value.empty())
    {
        PropertyUI::Row link("open", "Asset");
        if (ImGui::SmallButton("Open selected"))
            open(assets->Root() / value);
    }
    return changed;
}
} // namespace Hazel
