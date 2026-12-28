#include "Hazel/ImGui/ImGuiLayer.h"
#include "SpriteSheetPanel.h"
#include "Hazel/Core/Resources.h"
#include "ContentBrowserPayload.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Utils/PlatformUtils.h"
#include "SpriteWidgets.h"
#include "UI/PropertyUI.h"
#include "UI/MaterialPreview.h"
#include <algorithm>
#include <numeric>
#include <optional>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>
#include <imgui.h>
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>
namespace Hazel
{
namespace
{
ImVec2 V(glm::vec2 p) { return {p.x, p.y}; }
glm::vec2 P(ImVec2 p) { return {p.x, p.y}; }
bool UInt(const char *label, uint32_t &v)
{
    return PropertyUI::Scalar(label, label, ImGuiDataType_U32, &v);
}
template <class Sheet>
auto FindRegion(Sheet &sheet, SpriteID id)
{
    auto it = std::find_if(sheet.Regions.begin(), sheet.Regions.end(),
                           [id](const auto &region) { return region.ID == id; });
    return it == sheet.Regions.end() ? nullptr : &*it;
}
template <class Sheet>
auto FindClip(Sheet &sheet, SpriteID id)
{
    auto it = std::find_if(sheet.Clips.begin(), sheet.Clips.end(),
                           [id](const auto &clip) { return clip.ID == id; });
    return it == sheet.Clips.end() ? nullptr : &*it;
}
template <class Item>
std::string DefaultName(const char *prefix, const std::vector<Item> &items)
{
    for (size_t i = items.size() + 1;; ++i)
    {
        auto name = std::string(prefix) + std::to_string(i);
        if (std::none_of(items.begin(), items.end(), [&](const Item &item) { return item.Name == name; }))
            return name;
    }
}
bool ValidRect(const SpriteSheetDefinition &sheet, const PixelRect &rect)
{
    return rect.Width && rect.Height &&
           uint64_t(rect.X) + rect.Width <= sheet.Sampling.Width &&
           uint64_t(rect.Y) + rect.Height <= sheet.Sampling.Height;
}
glm::vec2 RectEnd(const PixelRect &rect)
{
    return {uint64_t(rect.X) + rect.Width, uint64_t(rect.Y) + rect.Height};
}
bool CommitScalar(const char *label, ImGuiDataType type, void *value, const char *format = nullptr)
{
    PropertyUI::Row row(label, label);
    row.Width();
    return ImGui::InputScalar("##value", type, value, nullptr, nullptr, format, ImGuiInputTextFlags_EnterReturnsTrue);
}
bool CommitName(const char *label, std::string &value)
{
    return PropertyUI::Text(label, label, value, {}, ImGuiInputTextFlags_EnterReturnsTrue).Changed;
}
std::string DurationText(double time)
{
    char text[48]{};
    std::snprintf(text, sizeof(text), "%.4g s", time);
    return text;
}
} // namespace
bool SpriteSheetPanel::CanEdit() const
{
    return !Availability || bool(Availability(EditorAction::EditAsset));
}
void SpriteSheetPanel::Close()
{
    m_Document.reset();
    m_Texture.reset();
    m_Open = m_Focused = false;
    m_Selected = m_SelectedClip = 0;
    m_SelectedFrame = 0;
    m_AssignedTo.clear();
    m_RegionSearch.clear();
    m_ClipSearch.clear();
    m_Playback.Reset();
    m_Gesture = 0;
    ++m_Identity;
}
bool SpriteSheetPanel::Assign(bool clip, SpriteID id)
{
    return Assign(clip, id, CaptureTarget ? CaptureTarget() : SceneTarget{});
}
bool SpriteSheetPanel::Assign(bool clip, SpriteID id, SceneTarget target)
{
    if (!CanEdit() || !m_Document)
        return false;
    const auto sceneEdit = Availability ? Availability(EditorAction::EditScene) : ActionAvailability{};
    if (!sceneEdit || !target.Entity || !TargetName || TargetName(target).empty())
    {
        m_Error = sceneEdit.Reason ? sceneEdit.Reason : "Select an available scene entity before assigning.";
        return false;
    }
    if (clip && Dirty())
    {
        m_Error = "Save the sheet before assigning the clip.";
        return false;
    }
    if (Dirty() && !Save())
        return false;
    const bool applied = clip ? AssignClip && AssignClip({m_Document->Reference(), id}, target)
                              : AssignSprite && AssignSprite({m_Document->Reference(), id}, target);
    if (applied)
        m_Error.clear();
    else
        m_Error = "Assignment failed. Check the clip or region and select the scene entity again.";
    return applied;
}
void SpriteSheetPanel::Bind(const Ref<ProjectAssets> &assets)
{
    m_ImagePending=m_FinishImage=false;
    m_Assets = assets;
    m_ReplaceHash.clear();
    m_SourceHash.clear();
    m_Document.reset();
    m_Texture.reset();
    m_Open = m_Focused = m_Create = m_Import = m_Recovery = m_ResumeImport = m_ResumeCreate = false;
    m_Selected = m_SelectedClip = m_DeleteID = 0;
    m_SelectedFrame = 0;
    m_AssignedTo.clear();
    m_GridPreview.clear();
    m_DeleteUses.clear();
    m_Playback.Reset();
    m_Gesture = 0;
    m_PreviewStale = true;
    m_Error.clear();
    m_RecoveryPath.clear();
    m_RecoveryError.clear();
    ++m_Identity;
}
void SpriteSheetPanel::Fail(const std::exception &e)
{
    m_Error = e.what();
    if (ReportError)
        ReportError(m_Error);
}
bool SpriteSheetPanel::Open(const std::filesystem::path &path)
{
    auto doc = CreateScope<SpriteSheetDocument>(m_Assets);
    try
    {
        doc->Open(Project::MakeAssetReference(m_Assets->Root(), path));
    }
    catch (const std::exception &e)
    {
        m_RecoveryPath = path;
        m_Recovery = true;
        Fail(e);
        m_RecoveryError = m_Error;
        return false;
    }
    m_Document = std::move(doc);
    m_Selected = m_SelectedClip = 0;
    m_SelectedFrame = 0;
    m_AssignedTo.clear();
    m_RegionSearch.clear();
    m_ClipSearch.clear();
    SelectDefaults();
    m_GridPreview.clear();
    m_Playback.Reset();
    m_Gesture = 0;
    m_PreviewStale = true;
    m_Open = true;
    m_Recovery = false;
    m_RecoveryPath.clear();
    m_RecoveryError.clear();
    m_Error.clear();
    m_Fit = true;
    ++m_Identity;
    return true;
}
ActionAvailability SpriteSheetPanel::RetryOpenAvailability() const
{
    if (GuardPending && GuardPending())
        return {"Resolve the pending document operation first"};
    if (!m_Recovery || m_RecoveryPath.empty())
        return {"No failed sheet open to retry"};
    if (!ReplaceDocument)
        return {"Sheet replacement is unavailable"};
    return Availability ? Availability(EditorAction::OpenAsset) : ActionAvailability{};
}
void SpriteSheetPanel::RequestRetryOpen()
{
    if (!RetryOpenAvailability())
        return;
    // ReplaceDocument uses the controller's OpenSheet guard and apply-time policy.
    // Keep recovery visible on cancel/save failure, and freeze the requested path.
    ReplaceDocument([this, path = m_RecoveryPath] { return Open(path); });
}
void SpriteSheetPanel::BeginCreate(const std::filesystem::path &path)
{
    if (!CanEdit())
        return;
    m_CreateTexture = Project::MakeAssetReference(m_Assets->Root(), path).generic_u8string();
    auto destination = std::filesystem::u8path(m_CreateTexture);
    destination.replace_extension(".hsprites");
    m_CreateDestination = destination.generic_u8string();
    m_Create = true;
}
void SpriteSheetPanel::BeginImport(const std::filesystem::path& folder, bool sheetAsset,
                                 const std::filesystem::path& replace,const std::filesystem::path& input)
{
    if (!CanEdit())
        return;
    auto source = input.empty() ? FileDialogs::OpenFile("Images\0*.png;*.jpg;*.jpeg;*.bmp;*.tga\0") : input.generic_u8string();
    if (source.empty())
        return;
    m_ReplaceHash.clear();
    m_SourceHash.clear();
    if (!replace.empty())
    {
        try
        {
            m_ReplaceHash = ProjectAssets::TextureFileHash(Project::ResolveOwnedAsset(m_Assets->Root(), replace));
            m_SourceHash = ProjectAssets::TextureFileHash(std::filesystem::u8path(source));
        }
        catch (const std::exception& e) { Fail(e); return; }
    }
    m_ImportCreateSheet = sheetAsset;
    MaterialPreview::SelectSource(m_Assets,std::filesystem::u8path(source));
    m_ImportSource = source;
    m_ImportDestination =
        (replace.empty() ? (folder / std::filesystem::u8path(source).filename()).lexically_normal() : replace)
            .generic_u8string();
    m_Import = true;
    const auto existing=Project::MakeAssetReference(m_Assets->Root(),std::filesystem::u8path(source));
    m_ExistingImage=replace.empty() && !existing.is_absolute();
    m_Imported=m_ExistingImage;
    if (m_ExistingImage) m_ImportDestination=existing.generic_u8string();
    m_Error.clear();
    auto sheet = std::filesystem::u8path(m_ImportDestination);
    sheet.replace_extension(".hsprites");
    m_CreateDestination = sheet.generic_u8string();
}
void SpriteSheetPanel::StartImageImport()
{
    try
    {
        const auto destination = std::filesystem::u8path(m_ImportDestination);
        if (!m_ReplaceHash.empty() && m_Document)
        {
            const auto target = Project::ResolveOwnedAsset(m_Assets->Root(), destination);
            const auto draft = Project::ResolveOwnedAsset(m_Assets->Root(), m_Document->Draft().Texture);
            if (draft == target || (std::filesystem::exists(draft) && std::filesystem::equivalent(draft, target)))
            {
                if (Dirty() || GestureActive())
                    throw std::runtime_error("Save edits to " + Name() + " before replacing " +
                                             m_ImportDestination + ", or import separately.");
                m_Document->File().Check();
            }
        }
        m_Error.clear();
        m_ImagePending = ImportImage(std::filesystem::u8path(m_ImportSource), destination, m_ReplaceHash, m_SourceHash);
        if (!m_ImagePending) m_Error = "Import could not start. Check the destination and retry.";
    }
    catch (const std::exception& error) { Fail(error); }
}
void SpriteSheetPanel::FinishImageImport(bool success,const std::string& diagnostic)
{
    m_ImagePending=false;
    m_FinishImage=success;
    m_Imported=success;
    m_Error=success ? "" : diagnostic;
    if (success)
    {
        m_ReplaceHash.clear();
        m_SourceHash.clear();
        if (RevealPublished) RevealPublished(std::filesystem::u8path(m_ImportDestination));
    }
}
bool SpriteSheetPanel::Save()
{
    if (!m_Document)
        return false;
    if (!CanEdit())
    {
        m_Error = Availability ? Availability(EditorAction::SaveAsset).Reason : "Editing unavailable";
        return false;
    }
    CancelGesture();
    try
    {
        m_Document->Save(Resources::Get().UserData/"recovery");
        m_Error.clear();
        if (AssetsChanged)
            AssetsChanged();
        return true;
    }
    catch (const std::exception &e)
    {
        Fail(e);
        return false;
    }
}
bool SpriteSheetPanel::Discard()
{
    if (m_Document && Dirty())
    {
        try
        {
            m_Document->Discard();
            m_PreviewStale = true;
            m_Playback.Reset();
            m_Selected = m_SelectedClip = 0;
            SelectDefaults();
                    m_Error.clear();
        }
        catch (const std::exception &e)
        {
            Fail(e);
            return false;
        }
    }
    return true;
}
void SpriteSheetPanel::Tick(double timestep)
{
    if (!m_Open || !m_Document || !m_SelectedClip || !m_Playback.Playing)
        return;
    try
    {
        m_Playback.Advance(m_Document->Draft().Clip(m_SelectedClip), timestep);
    }
    catch (const std::exception &e)
    {
        m_Playback.Playing = false;
        Fail(e);
    }
}
void SpriteSheetPanel::PreviewTexture()
{
    if (!m_Document || (!m_PreviewStale && m_PreviewEpoch == m_Assets->Epoch()))
        return;
    m_PreviewStale = false;
    m_PreviewEpoch = m_Assets->Epoch();
    m_Texture.reset();
    m_TextureError.clear();
    try
    {
        auto &s = m_Document->Draft();
        s.Sampling.Validate(true);
        auto preview=s.Sampling;preview.Encoding=TextureEncoding::Linear;
        m_Texture = m_Assets->Texture(s.Texture, preview);
    }
    catch (const std::exception &e)
    {
        m_TextureError = e.what();
    }
}
void SpriteSheetPanel::Sampling()
{
    auto &s = m_Document->Draft();
    bool changed = false, committed = false;
    PropertyUI::ReadOnly("texture", "Texture", s.Texture.generic_u8string().c_str());
    const auto dimensions =
        std::to_string(s.Sampling.Width) + " x " + std::to_string(s.Sampling.Height) + " px";
    PropertyUI::ReadOnly("dimensions", "Dimensions", dimensions.c_str());
    if (ImGui::Button("Select / repair texture...") && CanEdit())
    {
        auto path = FileDialogs::OpenFile("Images\0*.png;*.jpg;*.jpeg;*.bmp;*.tga\0");
        if (!path.empty() && CanEdit())
            try
            {
                m_Document->SelectTexture(
                    Project::MakeAssetReference(m_Assets->Root(), std::filesystem::u8path(path)));
                m_PreviewStale = true;
            }
            catch (const std::exception &e)
            {
                Fail(e);
            }
    }
    if (ImGui::BeginDragDropTarget())
    {
        if (auto *payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"); payload && CanEdit())
            try
            {
                m_Document->SelectTexture(Project::MakeAssetReference(
                    m_Assets->Root(), ContentBrowserPath(payload->Data, payload->DataSize)));
                m_PreviewStale = true;
            }
            catch (const std::exception &e)
            {
                Fail(e);
            }
        ImGui::EndDragDropTarget();
    }
    auto filter = [&](const char *key, const char *label, TextureFilter &value, bool min)
    {
        PropertyUI::Row row(key, label);
        if (ImGui::BeginCombo("##value", TextureFilterName(value)))
        {
            for (unsigned i = 0; i < (min ? 6u : 2u); ++i)
            {
                auto choice = static_cast<TextureFilter>(i);
                if (ImGui::Selectable(TextureFilterName(choice), choice == value) && CanEdit())
                {
                    value = choice;
                    changed = committed = true;
                }
            }
            ImGui::EndCombo();
        }
    };
    int interpretation=s.Sampling.Encoding==TextureEncoding::SRGB?0:1;
    if(PropertyUI::Combo("encoding","Interpretation",interpretation,"Color (sRGB)\0Data (linear)\0")) {
        s.Sampling.Encoding=interpretation==0?TextureEncoding::SRGB:TextureEncoding::Linear;
        changed=committed=true;
    }
    filter("min", "Minification", s.Sampling.MinFilter, true);
    filter("mag", "Magnification", s.Sampling.MagFilter, false);
    auto wrap = [&](const char *key, const char *label, TextureWrap &value)
    {
        int w = static_cast<int>(value);
        if (PropertyUI::Combo(key, label, w, "Repeat\0ClampToEdge\0MirroredRepeat\0"))
        {
            value = static_cast<TextureWrap>(w);
            changed = committed = true;
        }
    };
    wrap("wrap-x", "Wrap X", s.Sampling.WrapS);
    wrap("wrap-y", "Wrap Y", s.Sampling.WrapT);
    if (PropertyUI::Checkbox("mips", "Mipmaps", s.Sampling.GenerateMips))
        changed = committed = true;
    int format = s.Sampling.Format == ImageFormat::R8     ? 0
                 : s.Sampling.Format == ImageFormat::RGB8 ? 1
                                                          : 2;
    if (PropertyUI::Combo("format", "Byte format", format, "R8 (red data)\0RGB8\0RGBA8\0"))
    {
        s.Sampling.Format = format == 0   ? ImageFormat::R8
                            : format == 1 ? ImageFormat::RGB8
                                          : ImageFormat::RGBA8;
        changed = committed = true;
    }
    if (ImGui::CollapsingHeader("Sampling help"))
        ImGui::TextWrapped("Regions never repeat. Linear filtering needs padding; mipmaps can blend "
                           "neighbors. Nearest / no "
                           "mipmaps is the pixel-art default. Color RGB decodes sRGB before filtering; alpha and data stay linear. R8 requires Data / linear.");
    if (changed)
        m_Document->Changed();
    if (committed)
        m_PreviewStale = true;
}
void SpriteSheetPanel::SelectDefaults()
{
    const auto &sheet = m_Document->Draft();
    if (!FindRegion(sheet, m_Selected))
        m_Selected = sheet.Regions.empty() ? 0 : sheet.Regions.front().ID;
    const auto *clip = FindClip(sheet, m_SelectedClip);
    if (!clip)
    {
        m_SelectedClip = sheet.Clips.empty() ? 0 : sheet.Clips.front().ID;
        m_SelectedFrame = 0;
    }
    else
        m_SelectedFrame = clip->Frames.empty() ? 0 : std::min(m_SelectedFrame, clip->Frames.size() - 1);
}
bool SpriteSheetPanel::UndoRedo(bool redo)
{
    if (!CanEdit() || !m_Document || m_Gesture || !m_Document->UndoRedo(redo))
        return false;
    SelectDefaults();
    m_Playback.Reset();
    m_GridPreview.clear();
    m_PreviewStale = true;
    m_Error.clear();
    return true;
}
void SpriteSheetPanel::DeleteItem(SpriteID id, bool clip)
{
    m_DeleteID = id;
    m_DeleteClip = clip;
    try
    {
        m_DeleteUses = m_Document->References(id, clip);
    }
    catch (const std::exception &e)
    {
        m_DeleteUses = {"Reference scan failed: " + std::string(e.what())};
    }
    m_DeleteRequested = true;
}
void SpriteSheetPanel::Assignment(bool editable)
{
    const auto target = CaptureTarget ? CaptureTarget() : SceneTarget{};
    const auto name = TargetName ? TargetName(target) : std::string{};
    const auto *clip = FindClip(m_Document->Draft(), m_SelectedClip);
    const auto sceneEdit = Availability ? Availability(EditorAction::EditScene) : ActionAvailability{};
    const auto clipLabel = std::string("Clip  ") + (clip ? clip->Name : "Choose a clip below");
    const auto targetLabel = name.empty() ? std::string("Target  Select a scene entity")
        : "Target  " + name + " (#" + std::to_string(target.Entity) + ")";
    ImGui::AlignTextToFramePadding();
    ImGui::TextWrapped("%s", clipLabel.c_str());
    PropertyUI::WrapButton(targetLabel.c_str());
    ImGui::AlignTextToFramePadding();
    ImGui::TextWrapped("%s", targetLabel.c_str());
    bool assignable = false;
    if (clip && !clip->Frames.empty())
    {
        try { m_Document->PreviewClip(clip->ID); assignable = true; }
        catch (const std::exception &) { }
    }
    const bool dirty = Dirty();
    PropertyUI::WrapButton("Save sheet");
    ImGui::BeginDisabled(!editable);
    if (dirty ? PropertyUI::PrimaryButton("Save sheet") : ImGui::Button("Save sheet"))
        Save();
    ImGui::EndDisabled();
    PropertyUI::WrapButton("Assign clip");
    ImGui::BeginDisabled(!editable || !sceneEdit || !assignable || name.empty() || dirty);
    if (dirty ? ImGui::Button("Assign clip") : PropertyUI::PrimaryButton("Assign clip"))
        if (Assign(true, clip->ID, target))
            m_AssignedTo = "Assigned " + clip->Name + " to " + name + ". Save the scene to keep the assignment.";
    ImGui::EndDisabled();
    if (sceneEdit.Reason)
        PropertyUI::Help(sceneEdit.Reason);
    else if (dirty)
        PropertyUI::Help("Save the sheet to publish changes before assigning the clip.");
    if (!m_AssignedTo.empty())
        ImGui::TextWrapped("%s", m_AssignedTo.c_str());
}
void SpriteSheetPanel::Regions(bool editable)
{
    auto &sheet = m_Document->Draft();
    const auto *selected = FindRegion(sheet, m_Selected);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##selected-region", selected ? selected->Name.c_str() : "Choose region"))
    {
        if (sheet.Regions.size() > 8 || !m_RegionSearch.empty())
            ImGui::InputTextWithHint("##find-region", "Find region", &m_RegionSearch);
        for (const auto &region : sheet.Regions)
        {
            if (region.Name.find(m_RegionSearch) == std::string::npos) continue;
            ImGui::PushID(SpriteIDText(region.ID).c_str());
            if (ImGui::Selectable(region.Name.c_str(), region.ID == m_Selected))
                m_Selected = region.ID;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    selected = FindRegion(sheet, m_Selected);
    if (!selected)
    {
        ImGui::TextWrapped("Draw a region on the sheet or use grid slicing.");
        return;
    }
    auto &region = *FindRegion(sheet, m_Selected);
    ImGui::PushID(SpriteIDText(region.ID).c_str());
    ImGui::SmallButton("Drag region to scene");
    if (ImGui::BeginDragDropSource())
    {
        auto text = SpriteDragText(m_Document->Reference(), region.ID);
        ImGui::SetDragDropPayload("HAZEL_SPRITE", text.c_str(), text.size() + 1);
        ImGui::TextUnformatted(region.Name.c_str());
        ImGui::EndDragDropSource();
    }
    ImGui::BeginDisabled(!editable || m_Gesture);
    PixelRect rect = region.Rect;
    PropertyUI::ReadOnly("units", "Bounds", "Pixels from top left");
    bool changed = CommitScalar("X", ImGuiDataType_U32, &rect.X);
    changed |= CommitScalar("Y", ImGuiDataType_U32, &rect.Y);
    changed |= CommitScalar("Width", ImGuiDataType_U32, &rect.Width);
    changed |= CommitScalar("Height", ImGuiDataType_U32, &rect.Height);
    if (changed)
    {
        if (ValidRect(sheet, rect))
        {
            region.Rect = rect;
            m_Document->Changed();
            m_Error.clear();
        }
        else
            m_Error = "Enter positive bounds inside the source image.";
    }
    if (ImGui::TreeNode("Region details"))
    {
        auto name = region.Name;
        if (CommitName("Region name", name)) Rename(region.ID, false, name);
        const std::string id = SpriteIDText(region.ID);
        PropertyUI::ReadOnly("id", "ID", id.c_str());
        auto pivot = region.Pivot;
        bool pivotChanged = CommitScalar("Pivot X", ImGuiDataType_Float, &pivot.x, "%.3f");
        pivotChanged |= CommitScalar("Pivot Y", ImGuiDataType_Float, &pivot.y, "%.3f");
        if (ImGui::SmallButton("Center pivot")) { pivot = {.5f, .5f}; pivotChanged = true; }
        PropertyUI::WrapButton("Feet pivot");
        if (ImGui::SmallButton("Feet pivot")) { pivot = {.5f, 1.f}; pivotChanged = true; }
        if (pivotChanged)
        {
            if (std::isfinite(pivot.x) && std::isfinite(pivot.y) &&
                pivot.x >= 0 && pivot.x <= 1 && pivot.y >= 0 && pivot.y <= 1)
            {
                region.Pivot = pivot;
                m_Document->Changed();
                m_Error.clear();
            }
            else
                m_Error = "Pivot coordinates must be between 0 and 1.";
        }
        const auto target = CaptureTarget ? CaptureTarget() : SceneTarget{};
        const auto nameOfTarget = TargetName ? TargetName(target) : std::string{};
        ImGui::BeginDisabled(nameOfTarget.empty());
        if (ImGui::Button(Dirty() ? "Save sheet & assign region" : "Assign region"))
            Assign(false, region.ID, target);
        ImGui::EndDisabled();
        if (ImGui::SmallButton("Delete region...")) DeleteItem(region.ID, false);
        ImGui::TreePop();
    }
    ImGui::EndDisabled();
    ImGui::PopID();
}
void SpriteSheetPanel::SelectFrame(const SpriteClip &clip, size_t frame)
{
    m_SelectedFrame = frame;
    m_RevealFrame = true;
    m_Playback.Reset();
    if (clip.Frames.empty())
        return;
    const double start = std::accumulate(clip.Frames.begin(), clip.Frames.begin() + frame, 0.0,
        [](double time, const SpriteFrame &entry) { return time + entry.Duration; });
    m_Playback.Scrub(clip, start);
}
void SpriteSheetPanel::MoveFrame(SpriteClip &clip, size_t from, size_t to)
{
    if (from == to || from >= clip.Frames.size() || to >= clip.Frames.size())
        return;
    auto &frames = clip.Frames;
    if (from < to)
        std::rotate(frames.begin() + from, frames.begin() + from + 1, frames.begin() + to + 1);
    else
        std::rotate(frames.begin() + to, frames.begin() + from, frames.begin() + from + 1);
    m_Document->Changed();
    SelectFrame(clip, to);
}
void SpriteSheetPanel::Filmstrip(SpriteClip &clip, bool editable)
{
    const auto &sheet = m_Document->Draft();
    const float cardWidth = ImGui::GetFontSize() * 8.4f;
    const float height = ImGui::GetFontSize() * 6.7f;
    struct FrameDrag { uint64_t Document; SpriteID Clip; size_t Index; };
    std::optional<std::pair<size_t, size_t>> move;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float stripWidth = (cardWidth + spacing) * clip.Frames.size() - spacing;
    const float bar = stripWidth > ImGui::GetContentRegionAvail().x ? ImGui::GetStyle().ScrollbarSize : 0.f;
    if (ImGui::BeginChild("Filmstrip", {0, height + bar + 5}, false, ImGuiWindowFlags_HorizontalScrollbar))
    {
        const auto texture = m_Texture ? ImGuiLayer::Texture(m_Texture->GetEditorTexture()) : ImTextureID{};
        for (size_t i = 0; i < clip.Frames.size(); ++i)
        {
            if (i != 0) ImGui::SameLine();
            ImGui::PushID(static_cast<int>(i));
            const auto &frame = clip.Frames[i];
            const auto *region = FindRegion(sheet, frame.Region);
            const bool selected = i == m_SelectedFrame;
            const bool playhead = i == m_Playback.Frame;
            if (ImGui::InvisibleButton("Frame", {cardWidth, height}))
                SelectFrame(clip, i);
            auto *draw = ImGui::GetWindowDrawList();
            const auto min = P(ImGui::GetItemRectMin()), max = P(ImGui::GetItemRectMax());
            if (ImGui::IsItemVisible())
            {
                const float line = ImGui::GetTextLineHeight();
                const auto fill = selected ? ImGuiCol_HeaderActive : ImGui::IsItemHovered() ? ImGuiCol_HeaderHovered : ImGuiCol_FrameBg;
                draw->AddRectFilled(V(min), V(max), ImGui::GetColorU32(fill), 5);
                draw->AddText(V(min + glm::vec2(6, 4)), ImGui::GetColorU32(ImGuiCol_Text),
                              std::to_string(i + 1).c_str());
                if (playhead)
                {
                    draw->AddRectFilled(V(min), V({max.x, min.y + 3}), IM_COL32(104, 220, 246, 255), 4);
                    draw->AddText(V({max.x - ImGui::CalcTextSize("Preview").x - 6, min.y + 4}),
                                  IM_COL32(175, 236, 255, 255), "Preview");
                }
                const glm::vec2 cropMin{min.x + 5, min.y + line + 6};
                const glm::vec2 cropMax{max.x - 5, max.y - line * 2 - 7};
                draw->AddRectFilled(V(cropMin), V(cropMax), IM_COL32(24, 27, 33, 255), 3);
                if (texture && region && ValidRect(sheet, region->Rect))
                {
                    const auto uv = SpriteUV(region->Rect, sheet.Sampling.Width, sheet.Sampling.Height);
                    auto extent = glm::vec2(region->Rect.Width, region->Rect.Height);
                    extent *= std::min((cropMax.x - cropMin.x) / extent.x, (cropMax.y - cropMin.y) / extent.y);
                    const auto corner = (cropMin + cropMax - extent) * .5f;
                    draw->AddImage(texture, V(corner), V(corner + extent), V(uv[3]), V(uv[1]));
                }
                const char *name = region ? region->Name.c_str() : "Missing region";
                const ImVec4 clipText{min.x + 6, min.y, max.x - 6, max.y};
                draw->AddText(nullptr, 0, V({min.x + 6, max.y - line * 2 - 4}),
                              region ? IM_COL32_WHITE : IM_COL32(255, 193, 101, 255), name, nullptr, 0, &clipText);
                const auto seconds = DurationText(frame.Duration);
                draw->AddText(V({min.x + 6, max.y - line - 4}), ImGui::GetColorU32(ImGuiCol_Text), seconds.c_str());
                if (ImGui::IsItemFocused())
                    draw->AddRect(V(min), V(max), IM_COL32(185, 226, 255, 255), 5, 0, 2);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", region ? region->Name.c_str() : SpriteIDText(frame.Region).c_str());
            if (editable && ImGui::BeginDragDropSource())
            {
                const FrameDrag source{m_Identity, clip.ID, i};
                ImGui::SetDragDropPayload("HZ_FILMSTRIP_FRAME", &source, sizeof(source));
                ImGui::Text("Move frame %zu", i + 1);
                ImGui::EndDragDropSource();
            }
            if (editable && ImGui::BeginDragDropTarget())
            {
                if (const auto *payload = ImGui::AcceptDragDropPayload("HZ_FILMSTRIP_FRAME");
                    payload && payload->DataSize == sizeof(FrameDrag))
                {
                    FrameDrag source;
                    std::memcpy(&source, payload->Data, sizeof(source));
                    if (source.Document == m_Identity && source.Clip == clip.ID)
                        move = {source.Index, i};
                }
                ImGui::EndDragDropTarget();
            }
            if (selected && std::exchange(m_RevealFrame, false))
                ImGui::SetScrollHereX();
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if (move)
        MoveFrame(clip, move->first, move->second);
}
void SpriteSheetPanel::Transport(const SpriteClip &clip, bool playable, const char *reason)
{
    if (clip.Frames.empty())
        return;
    const double total = SpritePlayback::Duration(clip);
    auto toggle = [&]
    {
        if (m_Playback.Time >= total) m_Playback.Reset();
        m_Playback.Playing = !m_Playback.Playing;
    };
    auto scrub = [&](double time)
    {
        m_Playback.Playing = m_Playback.Finished = false;
        m_Playback.Scrub(clip, time);
        m_SelectedFrame = m_Playback.Frame;
        m_RevealFrame = true;
    };
    auto step = [&](bool forward)
    {
        const auto frame = m_Playback.Frame;
        if (forward && frame + 1 < clip.Frames.size()) SelectFrame(clip, frame + 1);
        else if (!forward && frame > 0) SelectFrame(clip, frame - 1);
        else if (clip.Loop) SelectFrame(clip, forward ? 0 : clip.Frames.size() - 1);
        else SelectFrame(clip, frame);
    };
    const auto &sheet = m_Document->Draft();
    const auto *region = FindRegion(sheet, clip.Frames[m_Playback.Frame].Region);
    ImGui::BeginGroup();
    ImGui::BeginDisabled(!playable);
    if (ImGui::Button(m_Playback.Playing ? "Pause preview###preview-toggle" : "Play preview###preview-toggle"))
        toggle();
    const bool transportFocused = ImGui::IsItemFocused();
    PropertyUI::Help("Space or Enter toggles playback here. Left / Right steps.");
    PropertyUI::WrapButton("Previous");
    if (ImGui::Button("Previous")) step(false);
    const bool previousFocused = ImGui::IsItemFocused();
    PropertyUI::WrapButton("Next");
    if (ImGui::Button("Next")) step(true);
    if (playable && (transportFocused || previousFocused || ImGui::IsItemFocused()) &&
        !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
    {
        if (ImGui::Shortcut(ImGuiKey_LeftArrow)) step(false);
        if (ImGui::Shortcut(ImGuiKey_RightArrow)) step(true);
    }
    ImGui::EndDisabled();
    double time = m_Playback.Time;
    const double zero = 0;
    ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 6));
    if (ImGui::SliderScalar("##preview-time", ImGuiDataType_Double, &time, &zero, &total, "%.3f s",
                           ImGuiSliderFlags_AlwaysClamp))
        scrub(time);
    ImGui::TextDisabled("Frame %zu of %zu   %s / %s%s", m_Playback.Frame + 1, clip.Frames.size(),
                        DurationText(m_Playback.Time).c_str(), DurationText(total).c_str(),
                        m_Playback.Finished ? "  •  Finished" : "");
    if (!playable)
        PropertyUI::Validation(reason);
    ImGui::EndGroup();
    if (m_Texture && region && ValidRect(sheet, region->Rect) &&
        ImGui::GetContentRegionAvail().x > ImGui::GetFontSize() * 29)
    {
        ImGui::SameLine();
        const auto uv = SpriteUV(region->Rect, sheet.Sampling.Width, sheet.Sampling.Height);
        const float limit = ImGui::GetFontSize() * 5;
        auto size = glm::vec2(region->Rect.Width, region->Rect.Height);
        size *= limit / std::max(size.x, size.y);
        ImGui::Image(ImGuiLayer::Texture(m_Texture->GetEditorTexture()), V(size), V(uv[3]), V(uv[1]));
    }
}
void SpriteSheetPanel::Clips(bool editable)
{
    auto &sheet = m_Document->Draft();
    auto *clip = FindClip(sheet, m_SelectedClip);
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 15));
    if (ImGui::BeginCombo("##active-clip", clip ? clip->Name.c_str() : "Choose clip"))
    {
        if (sheet.Clips.size() > 8 || !m_ClipSearch.empty())
            ImGui::InputTextWithHint("##find-clip", "Find clip", &m_ClipSearch);
        for (const auto &entry : sheet.Clips)
        {
            if (entry.Name.find(m_ClipSearch) == std::string::npos) continue;
            ImGui::PushID(SpriteIDText(entry.ID).c_str());
            if (ImGui::Selectable(entry.Name.c_str(), entry.ID == m_SelectedClip))
            {
                m_SelectedClip = entry.ID;
                SelectFrame(entry, 0);
            }
            if (ImGui::BeginDragDropSource())
            {
                auto text = SpriteDragText(m_Document->Reference(), entry.ID);
                ImGui::SetDragDropPayload("HAZEL_CLIP", text.c_str(), text.size() + 1);
                ImGui::TextUnformatted(entry.Name.c_str());
                ImGui::EndDragDropSource();
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    PropertyUI::WrapButton("New clip");
    ImGui::BeginDisabled(!editable);
    if (ImGui::Button("New clip"))
    {
        SpriteClip entry;
        entry.ID = sheet.NewID(true);
        entry.Name = DefaultName("Clip ", sheet.Clips);
        sheet.Clips.push_back(std::move(entry));
        m_SelectedClip = sheet.Clips.back().ID;
        SelectFrame(sheet.Clips.back(), 0);
        m_Document->Changed();
    }
    ImGui::EndDisabled();
    clip = FindClip(sheet, m_SelectedClip);
    if (!clip)
    {
        ImGui::TextDisabled("Create a clip to sequence regions from this sheet.");
        return;
    }
    ImGui::PushID(SpriteIDText(clip->ID).c_str());
    const auto *region = FindRegion(sheet, m_Selected);
    PropertyUI::WrapButton("Add selected region");
    ImGui::BeginDisabled(!editable || !region);
    if (ImGui::Button("Add selected region"))
    {
        clip->Frames.push_back({region->ID, .1});
        m_Document->Changed();
        SelectFrame(*clip, clip->Frames.size() - 1);
    }
    ImGui::EndDisabled();
    if (!region)
        PropertyUI::Help("Select a region on the sheet first.");
    PropertyUI::WrapButton("Loop");
    ImGui::BeginDisabled(!editable);
    if (ImGui::Checkbox("Loop", &clip->Loop))
    {
        m_Document->Changed();
        m_Playback.Finished = false;
    }
    ImGui::EndDisabled();
    if (clip->Frames.empty())
        ImGui::TextWrapped("This clip is empty. Select a region on the sheet and add it as the first frame.");
    else
    {
        std::string reason;
        try { m_Document->PreviewClip(clip->ID); }
        catch (const std::exception &e) { reason = e.what(); m_Playback.Playing = false; }
        m_SelectedFrame = std::min(m_SelectedFrame, clip->Frames.size() - 1);
        Filmstrip(*clip, editable);
        Transport(*clip, reason.empty(), reason.c_str());
        ImGui::BeginDisabled(!editable);
        auto &frame = clip->Frames[m_SelectedFrame];
        double duration = frame.Duration;
        if (CommitScalar("Frame duration (s)", ImGuiDataType_Double, &duration, "%.6g"))
        {
            const double total = SpritePlayback::Duration(*clip) - frame.Duration + duration;
            if (std::isfinite(duration) && duration > 0 && std::isfinite(total))
            {
                frame.Duration = duration;
                m_Document->Changed();
                SelectFrame(*clip, m_SelectedFrame);
                m_Error.clear();
            }
            else
                m_Error = "Enter a positive finite duration.";
        }
        ImGui::BeginDisabled(m_SelectedFrame == 0);
        if (ImGui::Button("Move left")) MoveFrame(*clip, m_SelectedFrame, m_SelectedFrame - 1);
        ImGui::EndDisabled();
        PropertyUI::WrapButton("Move right");
        ImGui::BeginDisabled(m_SelectedFrame + 1 == clip->Frames.size());
        if (ImGui::Button("Move right")) MoveFrame(*clip, m_SelectedFrame, m_SelectedFrame + 1);
        ImGui::EndDisabled();
        PropertyUI::WrapButton("Remove frame");
        if (ImGui::Button("Remove frame"))
        {
            clip->Frames.erase(clip->Frames.begin() + m_SelectedFrame);
            m_Document->Changed();
            SelectFrame(*clip, clip->Frames.empty() ? 0 : std::min(m_SelectedFrame, clip->Frames.size() - 1));
        }
        if (!clip->Frames.empty())
        {
            auto &current = clip->Frames[m_SelectedFrame];
            if (!FindRegion(sheet, current.Region))
            {
                ImGui::TextWrapped("Frame %zu references missing region %s.", m_SelectedFrame + 1,
                                   SpriteIDText(current.Region).c_str());
            }
            const auto *currentRegion = FindRegion(sheet, current.Region);
            PropertyUI::Row row("frame-region", "Replace frame region");
            row.Width();
            if (ImGui::BeginCombo("##value", currentRegion ? currentRegion->Name.c_str() : "Choose replacement"))
            {
                for (const auto &replacement : sheet.Regions)
                {
                    ImGui::PushID(SpriteIDText(replacement.ID).c_str());
                    if (ImGui::Selectable(replacement.Name.c_str(), replacement.ID == current.Region))
                    {
                        current.Region = replacement.ID;
                        m_Document->Changed();
                        SelectFrame(*clip, m_SelectedFrame);
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        }
        ImGui::EndDisabled();
    }
    if (ImGui::TreeNode("Clip details"))
    {
        ImGui::BeginDisabled(!editable);
        auto name = clip->Name;
        if (CommitName("Clip name", name)) Rename(clip->ID, true, name);
        const auto id = SpriteIDText(clip->ID);
        PropertyUI::ReadOnly("id", "ID", id.c_str());
        if (ImGui::Button("Delete clip...")) DeleteItem(clip->ID, true);
        ImGui::EndDisabled();
        ImGui::TreePop();
    }
    ImGui::PopID();
}
void SpriteSheetPanel::Canvas(bool editable, float height)
{
    if (!m_Texture)
    {
        CancelGesture();
        ImGui::TextWrapped("Source image unavailable. Choose a texture under Texture and grid.");
        PropertyUI::Validation(m_TextureError.c_str());
        if (ImGui::Button("Retry texture"))
            m_PreviewStale = true;
        return;
    }
    auto &sheet = m_Document->Draft();
    const auto textureSize = glm::vec2(sheet.Sampling.Width, sheet.Sampling.Height);
    if (ImGui::Button("Fit sheet"))
        m_Fit = true;
    PropertyUI::WrapButton("Draw region");
    ImGui::BeginDisabled(!editable || m_Gesture);
    bool creating = m_Tool == Tool::Create;
    if (ImGui::Checkbox("Draw region", &creating))
    {
        m_Tool = creating ? Tool::Create : Tool::Select;
        m_PivotTool = false;
    }
    PropertyUI::WrapButton("Move pivot");
    if (ImGui::Checkbox("Move pivot", &m_PivotTool))
        m_Tool = Tool::Select;
    ImGui::EndDisabled();
    ImGui::BeginChild("Pixel canvas", {0, height}, true,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const auto origin = P(ImGui::GetCursorScreenPos());
    const auto avail = ImGui::GetContentRegionAvail();
    const glm::vec2 size{std::max(avail.x, 1.f), std::max(avail.y, 1.f)};
    ImGui::InvisibleButton("Canvas", V(size),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const bool focused = ImGui::IsItemFocused();
    const auto mouse = P(ImGui::GetMousePos());
    auto &io = ImGui::GetIO();
    if (m_Fit && !m_Gesture)
    {
        const auto space = glm::max(size - glm::vec2(24), glm::vec2(1));
        m_Zoom = std::min({space.x / textureSize.x, space.y / textureSize.y, 32.f});
        m_Pan = (size - textureSize * m_Zoom) * .5f;
    }
    if (hovered && io.MouseWheel != 0 && !m_Gesture)
    {
        const float next = std::clamp(m_Zoom * std::pow(1.2f, io.MouseWheel), std::min(.125f, m_Zoom), 32.f);
        m_Pan = mouse - origin - (mouse - origin - m_Pan) * (next / m_Zoom);
        m_Zoom = next;
        m_Fit = false;
    }
    if (!m_Gesture && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
    {
        m_Pan += P(io.MouseDelta);
        m_Fit = false;
    }
    const auto top = origin + m_Pan;
    auto *draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(V(origin), V(origin + size), IM_COL32(23, 26, 31, 255));
    const auto imageEnd = top + textureSize * m_Zoom;
    const auto min = glm::max(origin, top);
    const auto max = glm::min(origin + size, imageEnd);
    if (min.x < max.x && min.y < max.y)
    {
        constexpr float cell = 12.f;
        draw->AddRectFilled(V(min), V(max), IM_COL32(55, 61, 71, 255));
        for (float y = min.y; y < max.y; y += cell)
            for (float x = min.x; x < max.x; x += cell)
                if ((int((x - min.x) / cell) + int((y - min.y) / cell)) % 2)
                    draw->AddRectFilled(V({x, y}), V(glm::min(glm::vec2(x + cell, y + cell), max)),
                                        IM_COL32(65, 71, 81, 255));
        draw->AddImage(ImGuiLayer::Texture(m_Texture->GetEditorTexture()), V(top), V(imageEnd));
    }
    const auto point = (mouse - top) / m_Zoom;
    const bool inside = point.x >= 0 && point.y >= 0 && point.x < textureSize.x && point.y < textureSize.y;
    const auto pixel = glm::clamp(glm::floor(point), glm::vec2(0), textureSize - 1.f);
    auto begin = [&](const SpriteRegion &region, int gesture)
    {
        m_Selected = region.ID;
        m_Original = m_GestureRect = region.Rect;
        m_GesturePivot = region.Pivot;
        m_Gesture = editable ? gesture : 0;
        m_DragStart = point;
    };
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        m_DragStart = pixel;
        CancelGesture();
        if (m_Tool == Tool::Create && inside && editable)
        {
            m_Gesture = 1;
            m_GestureRect = {uint32_t(pixel.x), uint32_t(pixel.y), 1, 1};
        }
        else if (m_Tool == Tool::Select)
        {
            if (const auto *selected = FindRegion(sheet, m_Selected);
                selected && !m_PivotTool && ValidRect(sheet, selected->Rect) &&
                glm::length(mouse - top - RectEnd(selected->Rect) * m_Zoom) <= 9.f)
                begin(*selected, 3);
            if (!m_Gesture && inside)
                for (auto it = sheet.Regions.rbegin(); it != sheet.Regions.rend(); ++it)
                {
                    const auto end = RectEnd(it->Rect);
                    if (pixel.x >= it->Rect.X && pixel.y >= it->Rect.Y && pixel.x < end.x && pixel.y < end.y)
                    {
                        begin(*it, ValidRect(sheet, it->Rect) ? (m_PivotTool ? 4 : 2) : 0);
                        break;
                    }
                }
        }
    }
    const bool inputLost = io.AppFocusLost || !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (m_Gesture && (!editable || inputLost || ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
        CancelGesture();
    auto *selected = FindRegion(sheet, m_Selected);
    if (m_Gesture && (ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseReleased(ImGuiMouseButton_Left)))
    {
        if (m_Gesture == 1)
        {
            const auto first = glm::min(pixel, m_DragStart);
            const auto extent = glm::abs(pixel - m_DragStart) + 1.f;
            m_GestureRect = {uint32_t(first.x), uint32_t(first.y), uint32_t(extent.x), uint32_t(extent.y)};
        }
        else if (m_Gesture == 2)
        {
            const auto extent = glm::vec2(m_Original.Width, m_Original.Height);
            const auto first = glm::clamp(glm::vec2(m_Original.X, m_Original.Y) + glm::round(point - m_DragStart),
                                          glm::vec2(0), textureSize - extent);
            m_GestureRect.X = uint32_t(first.x);
            m_GestureRect.Y = uint32_t(first.y);
        }
        else if (m_Gesture == 3)
        {
            // Use the original inclusive size plus snapped motion. Clicking a
            // handle at the exclusive edge must not grow the selection by a pixel.
            const auto first = glm::vec2(m_Original.X, m_Original.Y);
            const auto extent = glm::clamp(glm::vec2(m_Original.Width, m_Original.Height) + glm::round(point - m_DragStart),
                                           glm::vec2(1), textureSize - first);
            m_GestureRect.Width = uint32_t(extent.x);
            m_GestureRect.Height = uint32_t(extent.y);
        }
        else
        {
            m_GesturePivot = glm::clamp((point - glm::vec2(m_Original.X, m_Original.Y)) /
                                           glm::vec2(m_Original.Width, m_Original.Height),
                                       glm::vec2(0), glm::vec2(1));
        }
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        {
            if (m_Gesture == 1)
            {
                SpriteRegion region;
                region.ID = sheet.NewID();
                region.Name = DefaultName("Region ", sheet.Regions);
                region.Rect = m_GestureRect;
                sheet.Regions.push_back(region);
                m_Selected = region.ID;
                m_Tool = Tool::Select;
            }
            else if (selected)
            {
                selected->Rect = m_GestureRect;
                selected->Pivot = m_GesturePivot;
            }
            m_Document->Changed();
            m_Error.clear();
            CancelGesture();
        }
    }
    else if (m_Gesture)
        CancelGesture();

    auto outline = [&](const PixelRect &rect, ImU32 color, float line)
    {
        const auto a = top + glm::vec2(rect.X, rect.Y) * m_Zoom;
        const auto b = top + RectEnd(rect) * m_Zoom;
        draw->AddRect(V(a), V(b), IM_COL32(19, 23, 30, 240), 0, 0, line + 2);
        draw->AddRect(V(a), V(b), color, 0, 0, line);
    };
    for (const auto &region : sheet.Regions)
        if (region.ID != m_Selected)
            outline(region.Rect, IM_COL32(136, 155, 176, 225), 1);
    if (const auto *active = FindRegion(sheet, m_Selected))
    {
        const PixelRect &rect = m_Gesture > 1 ? m_GestureRect : active->Rect;
        const auto normalizedPivot = m_Gesture > 1 ? m_GesturePivot : active->Pivot;
        const auto a = top + glm::vec2(rect.X, rect.Y) * m_Zoom;
        const auto b = top + RectEnd(rect) * m_Zoom;
        const auto tag = active->Name + "  ·  " + std::to_string(rect.Width) + " × " + std::to_string(rect.Height);
        const auto label = glm::vec2(a.x, std::max(origin.y + 2, a.y - ImGui::GetTextLineHeight() - 5));
        const auto accent = IM_COL32(140, 211, 255, 255);
        outline(rect, accent, 2);
        draw->AddRectFilled(V(label), V(label + P(ImGui::CalcTextSize(tag.c_str())) + glm::vec2(12, 4)),
                            IM_COL32(25, 51, 74, 250), 3);
        draw->AddText(V(label + glm::vec2(6, 2)), IM_COL32_WHITE, tag.c_str());
        draw->AddRectFilled(V(b - glm::vec2(4)), V(b + glm::vec2(4)), accent);
        const auto pivot = a + (b - a) * normalizedPivot;
        draw->AddCircleFilled(V(pivot), 4, IM_COL32(24, 29, 34, 255));
        draw->AddCircle(V(pivot), 4, IM_COL32(255, 203, 125, 255), 0, 1.5f);
    }
    for (const auto &region : m_GridPreview)
        outline(region.Rect, IM_COL32(149, 239, 164, 255), 1);
    if (m_Gesture == 1)
        outline(m_GestureRect, IM_COL32_WHITE, 2);
    if (focused)
        draw->AddRect(V(origin), V(origin + size), IM_COL32(185, 226, 255, 255), 0, 0, 2);
    if (!m_Gesture)
        PropertyUI::Help("Scroll to zoom, middle-drag to pan. Drag a region to move it or pull its lower-right handle to resize. Escape cancels.");
    ImGui::EndChild();
}
void SpriteSheetPanel::Rename(SpriteID id, bool clip, const std::string &name)
{
    try
    {
        auto next = m_Document->Draft();
        auto &label = clip ? FindClip(next, id)->Name : FindRegion(next, id)->Name;
        label = name;
        next.Validate();
        auto &sheet = m_Document->Draft();
        (clip ? FindClip(sheet, id)->Name : FindRegion(sheet, id)->Name) = name;
        m_Document->Changed();
        m_Error.clear();
    }
    catch (const std::exception &error)
    {
        m_Error = error.what();
    }
}
void SpriteSheetPanel::Grid()
{
    auto &s = m_Document->Draft();
    if (ImGui::CollapsingHeader("Grid slicing"))
    {
        bool changed = false;
        changed |= UInt("Cell width", m_Grid.CellWidth);
        changed |= UInt("Cell height", m_Grid.CellHeight);
        changed |= UInt("Left offset", m_Grid.Left);
        changed |= UInt("Top offset", m_Grid.Top);
        changed |= UInt("Right margin", m_Grid.Right);
        changed |= UInt("Bottom margin", m_Grid.Bottom);
        changed |= UInt("Spacing X", m_Grid.SpacingX);
        changed |= UInt("Spacing Y", m_Grid.SpacingY);
        changed |= UInt("Columns (0 = derive)", m_Grid.Columns);
        changed |= UInt("Rows (0 = derive)", m_Grid.Rows);
        changed |= PropertyUI::Text("prefix", "Name prefix", m_Grid.Prefix);
        changed |= UInt("Starting number", m_Grid.Start);
        if (changed)
            m_GridPreview.clear();
        if (ImGui::Button("Preview grid"))
            try
            {
                m_GridPreview = GenerateGridPreview(s, m_Grid);
                m_Error.clear();
            }
            catch (const std::exception &e)
            {
                Fail(e);
            }
        ImGui::TextWrapped("%zu proposed cells. Incomplete edge cells are omitted. Apply appends new "
                           "rectangles and skips "
                           "exact existing rectangles; identities and edits are preserved.",
                           m_GridPreview.size());
        ImGui::BeginDisabled(m_GridPreview.empty());
        if (ImGui::Button("Apply grid") && CanEdit())
        {
            AddGridRegions(s, m_GridPreview);
            m_GridPreview.clear();
            m_Document->Changed();
        }
        ImGui::EndDisabled();
    }
    SelectDefaults();
}
void SpriteSheetPanel::FileControls(bool editable)
{
    if (ImGui::Button("Close sheet") && RequestClose)
        RequestClose();
    const auto &file = m_Document->File();
    ImGui::TextWrapped("%s", m_Document->Reference().generic_u8string().c_str());
    if (file.NeedsBackup())
        ImGui::TextWrapped("Save preserves the original legacy metadata before writing the explicit values.");
    if (!file.Backup().empty())
        ImGui::TextWrapped("Original file  %s", file.Backup().generic_u8string().c_str());
    ImGui::BeginDisabled(!editable);
    if (ImGui::Button(Dirty() ? "Discard sheet changes..." : "Reload from disk"))
    {
        if (Dirty())
            ImGui::OpenPopup("Discard sprite edits");
        else
        {
            try
            {
                m_Document->Discard();
                SelectDefaults();
                m_Assets->Reload(m_Document->Reference());
                m_PreviewStale = true;
                m_Playback.Reset();
            }
            catch (const std::exception &error)
            {
                Fail(error);
            }
        }
    }
    if (ImGui::BeginPopupModal("Discard sprite edits", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("Reload the saved sheet and discard this draft?");
        if (ImGui::Button("Discard") && CanEdit() && Discard())
            ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        if (ImGui::Button("Keep editing"))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::EndDisabled();
}
void SpriteSheetPanel::Render(bool editable)
{
    editable = editable && CanEdit();
    if (!GuardPending || !GuardPending())
    {
        if (m_ResumeImport)
            m_Import = true;
        if (m_ResumeCreate)
            m_Create = true;
    }
    if (m_Recovery)
    {
        ImGui::Begin("Sprite Sheet Recovery", &m_Recovery);
        ImGui::TextWrapped("Original metadata preserved: %s", m_RecoveryPath.generic_u8string().c_str());
        ImGui::TextWrapped("%s", m_RecoveryError.c_str());
        ImGui::TextWrapped(
            "Repair malformed or future-version metadata in a text editor. The current sheet "
            "and scene stay intact; no blank replacement is created.");
        if (ImGui::Button("Open file"))
            FileDialogs::OpenPath(m_RecoveryPath.u8string());
        ImGui::SameLine();
        if (ImGui::Button("Open folder"))
            FileDialogs::OpenPath(m_RecoveryPath.parent_path().u8string());
        if (ImGui::Button("Copy path"))
            ImGui::SetClipboardText(m_RecoveryPath.u8string().c_str());
        ImGui::SameLine();
        const auto retry = RetryOpenAvailability();
        ImGui::BeginDisabled(!retry);
        if (ImGui::Button("Retry open"))
            RequestRetryOpen();
        ImGui::EndDisabled();
        if (retry.Reason)
            ImGui::TextWrapped("%s", retry.Reason);
        ImGui::End();
    }
    if (m_Import)
        ImGui::OpenPopup("Import project texture");
    const auto room = ImGui::GetMainViewport()->WorkSize;
    const float width = std::min(580.f, room.x * .94f);
    ImGui::SetNextWindowSizeConstraints({width, 0}, {width, room.y * .9f});
    if (ImGui::BeginPopupModal("Import project texture", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::BeginDisabled(!editable || m_ImagePending);
        MaterialPreview::SourceReview(m_Assets, std::filesystem::u8path(m_ImportSource), m_SourceHash);
        PropertyUI::ReadOnly("source", "Source", m_ImportSource.c_str());
        if (!m_ReplaceHash.empty())
        {
            ImGui::TextWrapped("Reimport replaces %s. Keep the same dimensions for every sheet using it.",
                               m_ImportDestination.c_str());
            if (ImGui::Button("Import separately"))
            {
                const auto source = std::filesystem::u8path(m_ImportSource);
                auto copy = std::filesystem::u8path(m_ImportDestination).parent_path() /
                    std::filesystem::u8path(source.stem().u8string() + "-copy" + source.extension().u8string());
                m_ImportDestination = copy.generic_u8string();
                m_CreateDestination = copy.replace_extension(".hsprites").generic_u8string();
                m_ReplaceHash.clear();
                m_Error.clear();
                ImGui::SetKeyboardFocusHere();
            }
        }
        const char* hint = m_ReplaceHash.empty() ? "New path under Assets. Import will not replace an existing file."
                                                : "This existing project image will be replaced.";
        PropertyUI::Text("destination", "Texture path", m_ImportDestination, {hint, nullptr, nullptr, 180.f},
                         m_Imported || !m_ReplaceHash.empty() ? ImGuiInputTextFlags_ReadOnly : 0);
        PropertyUI::Checkbox("create-sheet", "Create sheet", m_ImportCreateSheet);
        if (m_ImportCreateSheet)
            PropertyUI::Text("sheet", "Sheet path", m_CreateDestination,
                             {"Assets-relative .hsprites destination"});
        if (m_ExistingImage) ImGui::TextWrapped("This project image is ready to use.");
        else if (m_Imported)
            ImGui::TextWrapped(
                "Texture already imported to %s. Retrying creates only the sheet; the texture "
                "stays even if you cancel.",
                m_ImportDestination.c_str());
        const bool submit=ImGui::Button(m_ExistingImage ? (m_ImportCreateSheet ? "Create sheet" : "Use texture") : m_Imported ? "Retry Create Sheet / Finish" :
            m_ReplaceHash.empty() ? "Import and Open" : "Reimport image");
        if ((submit || std::exchange(m_FinishImage,false)) && CanEdit())
        {
            if (!m_Imported && ImportImage)
                StartImageImport();
            if (m_Imported)
            {
                bool done = !m_ImportCreateSheet;
                if (m_ImportCreateSheet)
                {
                    const auto texture = m_ImportDestination, destination = m_CreateDestination;
                    m_Import = false;
                    m_ResumeImport = true;
                    ImGui::CloseCurrentPopup();
                    const auto create = [this, texture, destination]
                    {
                        if (!CanEdit())
                            return false;
                        try
                        {
                            auto doc = CreateScope<SpriteSheetDocument>(m_Assets);
                            doc->Create(std::filesystem::u8path(texture),
                                        std::filesystem::u8path(destination));
                            m_Document = std::move(doc);
                            m_Open = true;
                            m_PreviewStale = true;
                            m_Selected = m_SelectedClip = 0;
                            m_SelectedFrame = 0;
                            m_AssignedTo.clear();
                            m_Fit = true;
                            m_GridPreview.clear();
                            m_Playback.Reset();
                            m_Gesture = 0;
                            ++m_Identity;
                            m_Error.clear();
                            m_ResumeImport = false;
                            if (RevealPublished) RevealPublished(std::filesystem::u8path(destination));
                            if (AssetsChanged)
                                AssetsChanged();
                            return true;
                        }
                        catch (const std::exception &e)
                        {
                            m_Error =
                                "Texture imported successfully to " + texture +
                                ". Sheet creation failed: " + e.what() +
                                ". Cancel the operation to correct the sheet path and retry, or finish "
                                "with the imported texture.";
                            if (ReportError)
                                ReportError(m_Error);
                            return false;
                        }
                    };
                    if (ReplaceDocument)
                        ReplaceDocument(create);
                    else
                        create();
                }
                if (done)
                {
                    if (m_ExistingImage && RevealPublished) RevealPublished(std::filesystem::u8path(m_ImportDestination));
                    m_Import = false;
                    ImGui::CloseCurrentPopup();
                }
            }
        }
        ImGui::EndDisabled();
        if (m_ImagePending)
        {
            if (ImageStatus) ImGui::TextWrapped("%s",ImageStatus().c_str());
            if (OpenImageOperation && ImGui::SmallButton("Show operation in Console")) OpenImageOperation();
            PropertyUI::WrapButton("Cancel import");
            if (CancelImage && (ImGui::SmallButton("Cancel import") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
                CancelImage();
        }
        else if (ImGui::Button(m_Imported ? "Finish with Imported Texture" : "Cancel import") ||
                 (!ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
        {
            m_Import = m_ResumeImport = false;
            ImGui::CloseCurrentPopup();
        }
        PropertyUI::Validation(m_Error.c_str());
        ImGui::EndPopup();
    }
    if (m_Create)
        ImGui::OpenPopup("Create sprite sheet");
    if (ImGui::BeginPopupModal("Create sprite sheet", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::BeginDisabled(!editable);
        PropertyUI::Text("source", "Texture path", m_CreateTexture);
        PropertyUI::Text("sheet", "Sheet path", m_CreateDestination);
        if (ImGui::Button("Create") && CanEdit())
        {
            const auto texture = m_CreateTexture, destination = m_CreateDestination;
            m_Create = false;
            m_ResumeCreate = true;
            ImGui::CloseCurrentPopup();
            const auto create = [this, texture, destination]
            {
                if (!CanEdit())
                    return false;
                try
                {
                    auto document = CreateScope<SpriteSheetDocument>(m_Assets);
                    document->Create(std::filesystem::u8path(texture),
                                     std::filesystem::u8path(destination));
                    m_Document = std::move(document);
                    m_Open = true;
                    m_PreviewStale = true;
                    m_Selected = m_SelectedClip = 0;
                    m_SelectedFrame = 0;
                    m_AssignedTo.clear();
                    m_GridPreview.clear();
                    m_Playback.Reset();
                    m_Gesture = 0;
                    m_Fit = true;
                    m_Recovery = false;
                    m_Error.clear();
                    ++m_Identity;
                    m_ResumeCreate = false;
                    if (AssetsChanged)
                        AssetsChanged();
                    return true;
                }
                catch (const std::exception &e)
                {
                    Fail(e);
                    return false;
                }
            };
            if (ReplaceDocument)
                ReplaceDocument(create);
            else
                create();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            m_Create = m_ResumeCreate = false;
            ImGui::CloseCurrentPopup();
        }
        if (!m_Error.empty())
            ImGui::TextWrapped("%s", m_Error.c_str());
        ImGui::EndPopup();
    }
    if (!m_Open || !m_Document)
        return;
    ImGui::SetNextWindowSize({1000, 720}, ImGuiCond_FirstUseEver);
    const std::string title = "Sprite Sheet · " + m_Document->Reference().filename().u8string() +
                              (Dirty() ? " *" : "") + "###Sprite Sheet";
    bool open = true;
    if (!ImGui::Begin(title.c_str(), &open))
    {
        m_Focused = false;
        CancelGesture();
        ImGui::End();
        if (!open && RequestClose)
            RequestClose();
        return;
    }
    ImGui::PushID(std::to_string(m_Identity).c_str());
    m_Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (!editable)
        CancelGesture();

    Assignment(editable);
    if (!m_Error.empty())
        PropertyUI::Validation(m_Error.c_str());
    ImGui::Separator();
    PreviewTexture();
    const float font = ImGui::GetFontSize();
    const bool narrow = ImGui::GetContentRegionAvail().x < font * 51;
    const float height = std::clamp(ImGui::GetContentRegionAvail().y * (narrow ? .38f : .45f),
                                    font * 12, font * 29);
    ImGui::BeginChild("Sheet workspace", {0, 0}, false);
    if (!narrow)
    {
        const float regionWidth = font * 18;
        ImGui::BeginChild("Source", {-regionWidth - ImGui::GetStyle().ItemSpacing.x,
                                    height + ImGui::GetFrameHeightWithSpacing() + 2}, false);
        Canvas(editable, height);
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("Region properties", {0, height + ImGui::GetFrameHeightWithSpacing() + 2}, true);
        Regions(editable);
        ImGui::EndChild();
    }
    else
        Canvas(editable, height);
    Clips(editable && !m_Gesture);
    if (narrow && ImGui::CollapsingHeader("Region properties", ImGuiTreeNodeFlags_DefaultOpen))
        Regions(editable);
    if (ImGui::CollapsingHeader("Texture and grid"))
    {
        ImGui::BeginDisabled(!editable || m_Gesture);
        Sampling();
        Grid();
        ImGui::EndDisabled();
    }
    if (ImGui::CollapsingHeader("Sheet file"))
        FileControls(editable);
    if (m_DeleteRequested)
    {
        ImGui::OpenPopup("Delete authored item");
        m_DeleteRequested = false;
    }
    if (ImGui::BeginPopupModal("Delete authored item", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextWrapped(
            "Deleting preserves authored references and reserves this ID forever. Existing "
            "uses will report missing content until explicitly reassigned.");
        for (auto &use : m_DeleteUses)
            ImGui::BulletText("%s", use.c_str());
        if (m_DeleteUses.empty())
            ImGui::TextDisabled("No saved uses found; unsaved scene/script references may still exist.");
        if (ImGui::Button("Delete") && editable && CanEdit())
        {
            if (m_DeleteClip)
            {
                m_Document->DeleteClip(m_DeleteID);
                m_SelectedClip = 0;
                m_Playback.Reset();
            }
            else
            {
                m_Document->DeleteRegion(m_DeleteID);
                m_Selected = 0;
            }
            SelectDefaults();
            m_Playback.Reset();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel deletion"))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::End();
    if (!open && RequestClose)
        RequestClose();
}
} // namespace Hazel
