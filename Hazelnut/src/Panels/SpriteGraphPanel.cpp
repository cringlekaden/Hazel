#include "SpriteGraphPanel.h"

#include "Hazel/Core/Resources.h"
#include "Hazel/Core/UUID.h"
#include "Hazel/ImGui/ImGuiLayer.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Utils/PlatformUtils.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>
#include <algorithm>
#include <cmath>

namespace Hazel
{
namespace
{
constexpr ImU32 Blue = IM_COL32(114, 178, 248, 255);
constexpr ImU32 Cyan = IM_COL32(90, 222, 199, 255);
constexpr ImU32 Amber = IM_COL32(250, 184, 104, 255);
constexpr ImU32 Muted = IM_COL32(148, 160, 176, 255);
constexpr ImU32 Ink = IM_COL32(233, 240, 250, 255);

ImVec2 V(glm::vec2 point) { return {point.x, point.y}; }
glm::vec2 G(ImVec2 point) { return {point.x, point.y}; }
glm::vec2 ClampCanvas(glm::vec2 value) { return glm::clamp(value, glm::vec2(-100000), glm::vec2(100000)); }

void DrawSprite(ImDrawList& draw, const ResolvedSprite* sprite, glm::vec2 top, glm::vec2 size)
{
    draw.AddRectFilled(V(top), V(top + size), IM_COL32(21, 25, 33, 255), 4);
    if (!sprite || !sprite->Texture) return;
    const auto source = sprite->PixelSize();
    if (source.x <= 0 || source.y <= 0) return;
    const float scale = std::min(size.x / source.x, size.y / source.y);
    const auto extent = source * scale;
    const auto origin = top + (size - extent) * .5f;
    draw.AddImage(ImGuiLayer::Texture(sprite->Texture->GetEditorTexture()), V(origin), V(origin + extent),
                  V(sprite->UV[3]), V(sprite->UV[1]));
}

const ResolvedSprite* Frame(const Ref<const ResolvedClip>& clip, size_t frame)
{
    return clip && frame < clip->Frames.size() ? clip->Frames[frame].get() : nullptr;
}

void DrawArrow(ImDrawList& draw, glm::vec2 from, glm::vec2 to, ImU32 color, float scale)
{
    draw.AddLine(V(from), V(to), color, std::max(1.0f, 1.8f * scale));
    const auto delta = to - from;
    if (glm::length(delta) < 1) return;
    const auto dir = glm::normalize(delta);
    const glm::vec2 normal{-dir.y, dir.x};
    draw.AddTriangleFilled(V(to), V(to - dir * 9.0f * scale + normal * 4.5f * scale),
                          V(to - dir * 9.0f * scale - normal * 4.5f * scale), color);
}

bool NearSegment(glm::vec2 point, glm::vec2 from, glm::vec2 to, float radius)
{
    const auto segment = to - from;
    const float length = glm::dot(segment, segment);
    if (length <= 0) return false;
    const float at = std::clamp(glm::dot(point - from, segment) / length, 0.f, 1.f);
    return glm::distance(point, from + at * segment) <= radius;
}
}

void SpriteGraphPanel::Bind(Ref<ProjectAssets> assets)
{
    Close();
    m_CreateRequested = false;
    m_CreateFolder.clear();
    m_Assets = std::move(assets);
}

void SpriteGraphPanel::Open(const std::filesystem::path& path)
{
    const auto reference = SpriteGraphReference(path.is_absolute() ? Project::MakeAssetReference(m_Assets->Root(), path) : path);
    FileDocument file;
    file.Open(Project::ResolveOwnedAsset(m_Assets->Root(), reference));
    Draft draft;
    std::string recovery;
    try { draft.Graph = ReadSpriteGraphText(file.Original(), &draft.Layout); }
    catch (const UnsupportedSpriteGraph& error) { recovery = error.what(); }
    Close();
    m_File = std::move(file);
    m_Draft = std::move(draft);
    m_Reference = reference;
    m_ReadOnly = std::move(recovery);
    m_Saved = CopyDraftText();
    m_Identity = UUID();
    m_Visible = true;
}

void SpriteGraphPanel::Create(const std::filesystem::path& path)
{
    const auto reference = SpriteGraphReference(path);
    FileSystem::WriteNewFile(Project::ResolveOwnedAsset(m_Assets->Root(), reference),
                             WriteSpriteGraphText(SpriteStateGraph{}, SpriteGraphLayout{}));
    Open(reference);
}

void SpriteGraphPanel::BeginCreate(const std::filesystem::path& folder)
{
    m_CreateFolder = folder;
    m_CreateName = "Sprite States";
    m_CreateRequested = true;
}

void SpriteGraphPanel::Close()
{
    CancelGesture();
    m_Visible = m_Focused = m_Dirty = false;
    m_Identity = m_AssetEpoch = m_Selection = 0;
    m_File = {};
    m_Draft = {};
    m_Reference.clear();
    m_ReadOnly.clear();
    m_Error.clear();
    m_Search.clear();
    m_Saved.clear();
    m_Undo.clear();
    m_Redo.clear();
    m_Choices.clear();
    m_Clips.clear();
    m_ReplaceClip = false;
    m_PreviewValid = false;
    m_RecheckPreview = true;
    ResetPreview();
}

void SpriteGraphPanel::Save()
{
    if (!HasDocument() || !m_ReadOnly.empty()) throw std::runtime_error("The sprite graph is read-only.");
    CancelGesture();
    const auto text = CopyDraftText();
    m_File.Save(text, Resources::Get().UserData / "recovery");
    m_Saved = text;
    m_Dirty = false;
    m_Assets->Reload(m_Reference);
}

std::string SpriteGraphPanel::CopyDraftText() const
{
    return m_ReadOnly.empty() ? WriteSpriteGraphText(m_Draft.Graph, m_Draft.Layout) : m_File.Original();
}

void SpriteGraphPanel::Commit(Draft before, bool evaluationChanged)
{
    const auto after = CopyDraftText();
    if (after == WriteSpriteGraphText(before.Graph, before.Layout)) return;
    if (m_Undo.size() == 64) m_Undo.erase(m_Undo.begin());
    m_Undo.push_back(std::move(before));
    m_Redo.clear();
    m_Dirty = after != m_Saved;
    if (evaluationChanged) m_RecheckPreview = true;
}

void SpriteGraphPanel::UpdateDirty()
{
    m_Dirty = CopyDraftText() != m_Saved;
}

bool SpriteGraphPanel::UndoRedo(bool redo)
{
    CancelGesture();
    auto& source = redo ? m_Redo : m_Undo;
    auto& destination = redo ? m_Undo : m_Redo;
    if (source.empty() || !m_ReadOnly.empty()) return false;
    destination.push_back(std::move(m_Draft));
    m_Draft = std::move(source.back());
    source.pop_back();
    m_Selection = 0;
    m_ReplaceClip = false;
    m_Error.clear();
    m_RecheckPreview = true;
    UpdateDirty();
    return true;
}

void SpriteGraphPanel::CancelGesture()
{
    if (m_Gesture) m_Draft = std::move(*m_Gesture);
    m_Gesture.reset();
    m_ConnectionFrom.reset();
    m_Panning = false;
}

void SpriteGraphPanel::RefreshAssets()
{
    if (m_AssetEpoch == m_Assets->Epoch()) return;
    m_AssetEpoch = m_Assets->Epoch();
    m_Clips.clear();
    m_Choices.clear();
    m_RecheckPreview = true;
    std::vector<std::filesystem::path> sheets;
    std::error_code error;
    for (std::filesystem::recursive_directory_iterator entry(m_Assets->Root(),
             std::filesystem::directory_options::skip_permission_denied, error), end;
         !error && entry != end; entry.increment(error))
        if (entry->path().extension() == ".hsprites" && entry->is_regular_file(error))
            sheets.push_back(entry->path().lexically_relative(m_Assets->Root()));
    std::sort(sheets.begin(), sheets.end());
    for (const auto& path : sheets)
    {
        try {
            for (const auto& clip : m_Assets->Sheet(path)->Clips)
                m_Choices.push_back({{path, clip.ID}, clip.Name});
        } catch (const std::exception&) {
            // Bound states surface failures with their full reference in the inspector.
        }
    }
}

const SpriteGraphPanel::ClipResult& SpriteGraphPanel::Resolve(const AnimationReference& reference)
{
    auto [found, fresh] = m_Clips.try_emplace(std::make_pair(reference.Sheet, reference.Clip));
    if (fresh && reference.Clip)
    {
        try { found->second.Clip = m_Assets->Clip(reference); }
        catch (const std::exception& error) { found->second.Error = error.what(); }
    }
    return found->second;
}

std::vector<SpriteGraphIssue> SpriteGraphPanel::Diagnostics()
{
    auto issues = m_Draft.Graph.Diagnose();
    for (const auto& state : m_Draft.Graph.States)
    {
        const auto& result = Resolve(state.Clip);
        if (!result.Error.empty())
            issues.push_back({state.ID, state.Name + " · " + state.Clip.Sheet.generic_u8string() +
                              ": " + result.Error + ". Choose Replace clip."});
    }
    return issues;
}

void SpriteGraphPanel::ResetPreview()
{
    m_Preview.Reset(m_Draft.Graph, m_Playback, false);
}

void SpriteGraphPanel::RefreshPreview()
{
    if (!m_RecheckPreview) return;
    m_RecheckPreview = false;
    m_PreviewValid = Diagnostics().empty();
    ResetPreview();
}

void SpriteGraphPanel::Tick(double timestep)
{
    if (!m_Visible || !m_ReadOnly.empty() || m_RecheckPreview || !m_PreviewValid || m_AssetEpoch != m_Assets->Epoch()) return;
    if (const auto* state = m_Draft.Graph.Find(m_Preview.Active))
        if (const auto& clip = Resolve(state->Clip).Clip)
            m_Preview.Advance(m_Draft.Graph, clip->Definition(), m_Playback, timestep);
}

glm::vec2 SpriteGraphPanel::Position(SpriteID id) const
{
    if (const auto found = m_Draft.Layout.Positions.find(id); found != m_Draft.Layout.Positions.end())
        return found->second;
    auto state = std::find_if(m_Draft.Graph.States.begin(), m_Draft.Graph.States.end(),
                              [id](const auto& candidate) { return candidate.ID == id; });
    return {150 + 198.0f * static_cast<float>(state - m_Draft.Graph.States.begin()), 56};
}

void SpriteGraphPanel::AddState(const ClipChoice& choice)
{
    const auto* state = m_Draft.Graph.Find(m_Selection);
    if (m_ReplaceClip && state)
    {
        auto before = m_Draft;
        for (auto& candidate : m_Draft.Graph.States)
            if (candidate.ID == m_Selection) candidate.Clip = choice.Reference;
        m_ReplaceClip = false;
        Commit(std::move(before), true);
        return;
    }
    if (m_Draft.Graph.States.size() >= 2) return;
    auto before = m_Draft;
    const auto id = m_Draft.Graph.NewID();
    m_Draft.Layout.Positions[id] = {150 + 198.0f * static_cast<float>(m_Draft.Graph.States.size()), 56};
    m_Draft.Graph.States.push_back({id, choice.Name, choice.Reference});
    m_Selection = id;
    m_Error.clear();
    Commit(std::move(before), true);
}

void SpriteGraphPanel::Connect(SpriteID from, SpriteID to)
{
    auto& graph = m_Draft.Graph;
    if (!graph.Find(to) || (from && !graph.Find(from)) || from == to)
    {
        m_Error = "Connect an output port to a different clip state's input.";
        return;
    }
    if (from && !graph.Transitions.empty())
    {
        m_Error = "A Boolean transition already exists. Select and delete it before reconnecting.";
        return;
    }
    if (from && graph.Entry != from)
    {
        m_Error = "Connect Entry to the source clip state before adding the Boolean transition.";
        return;
    }
    if (!from && !graph.Transitions.empty() && graph.Transitions.front().From != to)
    {
        m_Error = "Delete the Boolean transition before changing its Entry state.";
        return;
    }
    auto before = m_Draft;
    if (!from)
    {
        graph.Entry = to;
        m_Selection = 0;
    }
    else
    {
        m_Selection = graph.NewID();
        graph.Transitions.push_back({m_Selection, from, to, true});
    }
    m_ReplaceClip = false;
    m_Error.clear();
    Commit(std::move(before), true);
}

void SpriteGraphPanel::DeleteSelection()
{
    auto before = m_Draft;
    auto& graph = m_Draft.Graph;
    if (m_Selection == 0 || graph.Entry == m_Selection) graph.Entry = 0;
    if (m_Selection) m_Draft.Layout.Positions.erase(m_Selection);
    graph.States.erase(std::remove_if(graph.States.begin(), graph.States.end(), [&](const auto& state)
                        { return m_Selection && state.ID == m_Selection; }), graph.States.end());
    graph.Transitions.erase(std::remove_if(graph.Transitions.begin(), graph.Transitions.end(), [&](const auto& link)
                             { return link.ID == m_Selection || link.From == m_Selection || link.To == m_Selection; }),
                             graph.Transitions.end());
    m_Selection = 0;
    m_ReplaceClip = false;
    m_Error.clear();
    Commit(std::move(before), true);
}

void SpriteGraphPanel::FrameSelection(glm::vec2 canvasSize)
{
    if (canvasSize.x <= 0 || canvasSize.y <= 0) return;
    auto center = Position(m_Selection) + (m_Selection ? glm::vec2(77, 44) : glm::vec2(43, 21));
    for (const auto& edge : m_Draft.Graph.Transitions)
        if (edge.ID == m_Selection) center = (Position(edge.From) + Position(edge.To)) * .5f + glm::vec2(77, 44);
    auto before = m_Draft;
    m_Draft.Layout.Pan = ClampCanvas(canvasSize * (.5f / m_CanvasUIScale) - center * m_Draft.Layout.Zoom);
    Commit(std::move(before), false);
}

void SpriteGraphPanel::FitGraph()
{
    if (m_CanvasSize.x <= 0 || m_CanvasSize.y <= 0) return;
    auto minimum = Position(0);
    auto maximum = minimum + glm::vec2(86, 42);
    for (const auto& state : m_Draft.Graph.States)
    {
        minimum = glm::min(minimum, Position(state.ID));
        maximum = glm::max(maximum, Position(state.ID) + glm::vec2(154, 122));
    }
    const auto viewport = m_CanvasSize / m_CanvasUIScale;
    const auto span = maximum - minimum + glm::vec2(36);
    auto before = m_Draft;
    m_Draft.Layout.Zoom = std::clamp(std::min(viewport.x / span.x, viewport.y / span.y), .25f, 1.f);
    m_Draft.Layout.Pan = ClampCanvas(viewport * .5f - (minimum + maximum) * (.5f * m_Draft.Layout.Zoom));
    Commit(std::move(before), false);
}

void SpriteGraphPanel::Canvas(float height, bool editable, SpriteID active)
{
    ImGui::TextUnformatted("State canvas");
    ImGui::SameLine();
    ImGui::BeginDisabled(!editable);
    if (ImGui::SmallButton("Frame selection")) FrameSelection(m_CanvasSize);
    ImGui::SameLine();
    if (ImGui::SmallButton("Fit graph")) FitGraph();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("%d%%", int(m_Draft.Layout.Zoom * 100));
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Wheel to zoom. Middle-drag to pan. F frames the selection.");

    const auto top = m_CanvasTop = G(ImGui::GetCursorScreenPos());
    const glm::vec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), height};
    m_CanvasSize = size;
    ImGui::InvisibleButton("Canvas", V(size));
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    const bool hovered = ImGui::IsItemHovered();
    const bool focused = ImGui::IsItemFocused();
    auto& draw = *ImGui::GetWindowDrawList();
    const auto bottom = top + size;
    draw.AddRectFilled(V(top), V(bottom), IM_COL32(27, 33, 43, 255), 6);
    draw.PushClipRect(V(top), V(bottom), true);
    const float ui = m_CanvasUIScale = ImGui::GetFontSize() / 14.f;
    const float zoom = m_Draft.Layout.Zoom * ui;
    const auto origin = top + m_Draft.Layout.Pan * ui;
    const auto mouse = G(ImGui::GetMousePos());
    const auto at = [&](SpriteID id) { return origin + Position(id) * zoom; };
    const auto extent = [&](SpriteID id) { return (id ? glm::vec2(154, 88) : glm::vec2(86, 42)) * zoom; };
    const auto input = [&](SpriteID id) { return at(id) + glm::vec2(0, 43) * zoom; };
    const auto output = [&](SpriteID id) { return at(id) + extent(id) * glm::vec2(1, .5f); };
    const float grid = std::max(12.f, 24.f * zoom);
    for (float x = top.x + std::fmod(origin.x - top.x, grid); x < bottom.x; x += grid)
        for (float y = top.y + std::fmod(origin.y - top.y, grid); y < bottom.y; y += grid)
            draw.AddCircleFilled({x, y}, .8f, IM_COL32(74, 87, 105, 170));

    std::optional<SpriteID> hitEdge, hitNode, hitInput, hitOutput;
    if (m_Draft.Graph.Find(m_Draft.Graph.Entry))
        DrawArrow(draw, output(0), input(m_Draft.Graph.Entry), active == m_Draft.Graph.Entry ? Cyan : Muted, zoom);
    for (const auto& edge : m_Draft.Graph.Transitions)
    {
        if (!m_Draft.Graph.Find(edge.From) || !m_Draft.Graph.Find(edge.To) || edge.From == edge.To) continue;
        const auto start = output(edge.From);
        const auto end = input(edge.To);
        const float bend = std::max(start.y, end.y) + 64 * zoom;
        const glm::vec2 a{start.x + 8 * zoom, bend}, b{end.x - 8 * zoom, bend};
        const char* parameter = m_Draft.Graph.Parameter.c_str();
        const std::string caption = std::string(parameter) + (edge.Equals ? " = true" : " = false");
        const float textSize = std::clamp(ImGui::GetFontSize() * m_Draft.Layout.Zoom, 9.f, ImGui::GetFontSize());
        const auto textWidth = ImGui::GetFont()->CalcTextSizeA(textSize, 180 * ui, 0, caption.c_str()).x;
        const glm::vec2 label{(a.x + b.x - textWidth) * .5f, bend - textSize * .5f};
        const glm::vec2 labelMin = label - glm::vec2(5, 3) * ui;
        const glm::vec2 labelMax = label + glm::vec2(textWidth + 5 * ui, textSize + 3 * ui);
        const bool over = hovered && (NearSegment(mouse, start, a, 5 * ui) ||
                          NearSegment(mouse, a, b, 5 * ui) || NearSegment(mouse, b, end, 5 * ui) ||
                          (mouse.x >= labelMin.x && mouse.x <= labelMax.x && mouse.y >= labelMin.y && mouse.y <= labelMax.y));
        if (over) hitEdge = edge.ID;
        const auto color = edge.ID == m_Selection || over ? Blue : active == edge.To ? Cyan : Muted;
        draw.AddLine(V(start), V(a), color, 1.6f * ui);
        draw.AddLine(V(a), V(b), color, 1.6f * ui);
        DrawArrow(draw, b, end, color, zoom);
        draw.AddRectFilled(V(labelMin), V(labelMax), IM_COL32(42, 52, 68, 255), 4);
        draw.AddRect(V(labelMin), V(labelMax), color, 4);
        const ImVec4 clip{labelMin.x, labelMin.y, labelMax.x, labelMax.y};
        draw.AddText(ImGui::GetFont(), textSize, V(label), Ink, caption.c_str(), nullptr, 0, &clip);
    }

    auto node = [&](SpriteID id, const std::string& name, const ResolvedSprite* thumbnail, bool broken)
    {
        const auto min = at(id);
        const auto max = min + extent(id);
        const bool current = id != 0 && id == active;
        const bool selected = id == m_Selection;
        const auto border = current ? Cyan : selected ? Blue : broken ? Amber : IM_COL32(80, 94, 112, 255);
        draw.AddRectFilled(V(min), V(max), current ? IM_COL32(31, 64, 67, 255) : IM_COL32(43, 53, 70, 255), 7 * zoom);
        draw.AddRect(V(min), V(max), border, 7 * zoom, 0, (current || selected) ? 2 * ui : ui);
        const auto title = min + glm::vec2(11, id ? 8 : 12) * zoom;
        const float textSize = ImGui::GetFontSize() * m_Draft.Layout.Zoom;
        const ImVec4 clip{min.x, min.y, max.x - 4 * zoom, max.y};
        draw.AddText(ImGui::GetFont(), textSize, V(title), Ink, name.c_str(), nullptr, 0, &clip);
        if (id)
        {
            DrawSprite(draw, thumbnail, min + glm::vec2(12, 28) * zoom, glm::vec2(48) * zoom);
            const char* status = broken ? "Missing clip" : current ? "Active" : "Clip state";
            draw.AddText(ImGui::GetFont(), textSize * .8f, V(min + glm::vec2(67, 43) * zoom),
                         broken ? Amber : current ? Cyan : Muted, status, nullptr, 0, &clip);
            draw.AddCircleFilled(V(input(id)), 4.8f * zoom, IM_COL32(24, 29, 38, 255));
            draw.AddCircle(V(input(id)), 4.8f * zoom, Blue, 0, ui);
        }
        draw.AddCircleFilled(V(output(id)), 4.8f * zoom, Blue);
        if (!hovered) return;
        const float radius = std::max(7.f * ui, 7.f * zoom);
        if (id && glm::distance(input(id), mouse) <= radius) hitInput = id;
        if (glm::distance(output(id), mouse) <= radius) hitOutput = id;
        if (mouse.x >= min.x && mouse.y >= min.y && mouse.x <= max.x && mouse.y <= max.y) hitNode = id;
    };
    node(0, "Entry", nullptr, false);
    for (const auto& state : m_Draft.Graph.States)
    {
        const auto& clip = Resolve(state.Clip).Clip;
        node(state.ID, state.Name, Frame(clip, 0), !clip);
    }
    if (m_ConnectionFrom) DrawArrow(draw, output(*m_ConnectionFrom), mouse, Blue, zoom);
    draw.PopClipRect();
    draw.AddRect(V(top), V(bottom), focused ? Blue : IM_COL32(63, 74, 92, 255), 6);

    if (hitNode && *hitNode && !m_Gesture && !m_ConnectionFrom)
        if (const auto* state = m_Draft.Graph.Find(*hitNode)) ImGui::SetTooltip("%s", state->Name.c_str());
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        if (editable && hitOutput) m_ConnectionFrom = hitOutput;
        else if (hitNode || hitEdge)
        {
            m_Selection = hitNode ? *hitNode : *hitEdge;
            m_ReplaceClip = false;
            if (editable && hitNode) m_Gesture = m_Draft;
        }
    }
    if (!editable || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) { CancelGesture(); return; }
    if (m_ConnectionFrom && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
    {
        if (hitInput) Connect(*m_ConnectionFrom, *hitInput);
        else m_Error = "Drop onto a clip state's input port, or use Connect to in the inspector.";
        m_ConnectionFrom.reset();
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle) && !m_Gesture)
    {
        m_Gesture = m_Draft;
        m_Panning = true;
    }
    if (m_Gesture)
    {
        const int button = m_Panning ? ImGuiMouseButton_Middle : ImGuiMouseButton_Left;
        if (ImGui::IsMouseDown(button) && ImGui::IsMouseDragging(button, 0))
        {
            const auto delta = G(ImGui::GetMouseDragDelta(button, 0));
            if (m_Panning) m_Draft.Layout.Pan = ClampCanvas(m_Gesture->Layout.Pan + delta / ui);
            else
            {
                const auto found = m_Gesture->Layout.Positions.find(m_Selection);
                const auto start = found == m_Gesture->Layout.Positions.end() ? Position(m_Selection) : found->second;
                m_Draft.Layout.Positions[m_Selection] = ClampCanvas(start + delta / zoom);
            }
        }
        if (ImGui::IsMouseReleased(button) || !ImGui::IsMouseDown(button))
        {
            auto before = std::move(*m_Gesture);
            m_Gesture.reset();
            m_Panning = false;
            Commit(std::move(before), false);
        }
    }
    if (hovered && !m_Gesture && !m_ConnectionFrom && ImGui::GetIO().MouseWheel != 0)
    {
        auto before = m_Draft;
        m_Draft.Layout.Zoom = std::clamp(m_Draft.Layout.Zoom * std::pow(1.15f, ImGui::GetIO().MouseWheel), .25f, 2.f);
        m_Draft.Layout.Pan = ClampCanvas((mouse - top) / ui - (mouse - origin) / zoom * m_Draft.Layout.Zoom);
        Commit(std::move(before), false);
    }
    if (focused && ImGui::IsKeyPressed(ImGuiKey_F, false)) FrameSelection(size);
    if (focused && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) DeleteSelection();
}

void SpriteGraphPanel::Palette(bool editable, float height)
{
    ImGui::TextUnformatted(m_ReplaceClip ? "Replace selected clip" : "Clip palette");
    ImGui::SameLine();
    if (ImGui::SmallButton("Reload clips")) m_Assets->Refresh();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##Clip search", "Filter clips by name or sheet", &m_Search);
    ImGui::BeginChild("Clip palette results", {0, height}, true);
    const auto lower = [](std::string value) {
        for (auto& c : value) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        return value;
    };
    const auto query = lower(m_Search);
    const float size = ImGui::GetFrameHeight() * 1.45f;
    size_t matches = 0;
    for (const auto& choice : m_Choices)
    {
        const auto path = choice.Reference.Sheet.generic_u8string();
        if (lower(choice.Name + " " + path).find(query) == std::string::npos) continue;
        ++matches;
        const auto id = SpriteIDText(choice.Reference.Clip);
        ImGui::PushID(path.c_str());
        ImGui::PushID(id.c_str());
        const auto top = G(ImGui::GetCursorScreenPos());
        const bool canDraw = ImGui::IsRectVisible({ImGui::GetContentRegionAvail().x, size});
        const auto* sprite = canDraw ? Frame(Resolve(choice.Reference).Clip, 0) : nullptr;
        ImGui::BeginDisabled(!editable || (!m_ReplaceClip && m_Draft.Graph.States.size() >= 2));
        if (ImGui::Selectable("##Add clip state", false, 0, {0, size})) AddState(choice);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) || ImGui::IsItemFocused())
            ImGui::SetTooltip("%s\n%s", choice.Name.c_str(), path.c_str());
        if (canDraw)
        {
            DrawSprite(*ImGui::GetWindowDrawList(), sprite, top + glm::vec2(2, 0), glm::vec2(size));
            const auto pos = top + glm::vec2(size + 10, 0);
            ImGui::GetWindowDrawList()->AddText(V(pos), Ink, choice.Name.c_str());
            ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize() * .82f,
                V(pos + glm::vec2(0, ImGui::GetTextLineHeight())), Muted, path.c_str());
        }
        ImGui::PopID();
        ImGui::PopID();
    }
    if (!matches) ImGui::TextDisabled("No matching sprite clips");
    ImGui::EndChild();
}

void SpriteGraphPanel::Inspector(bool editable)
{
    auto& graph = m_Draft.Graph;
    ImGui::SeparatorText("Inspector");
    ImGui::SetNextItemWidth(-1);
    const auto inspected = m_Selection;
    const auto* selected = graph.Find(m_Selection);
    auto edge = std::find_if(graph.Transitions.begin(), graph.Transitions.end(),
                             [&](const auto& transition) { return transition.ID == m_Selection; });
    const std::string selection = selected ? selected->Name : edge != graph.Transitions.end() ? "Transition" : "Entry";
    if (ImGui::BeginCombo("##Selection", selection.c_str()))
    {
        if (ImGui::Selectable("Entry", m_Selection == 0)) { m_Selection = 0; m_ReplaceClip = false; }
        for (const auto& state : graph.States)
            if (ImGui::Selectable((state.Name + "###" + SpriteIDText(state.ID)).c_str(), state.ID == m_Selection))
            { m_Selection = state.ID; m_ReplaceClip = false; }
        for (const auto& link : graph.Transitions)
            if (ImGui::Selectable(("Transition###" + SpriteIDText(link.ID)).c_str(), link.ID == m_Selection))
            { m_Selection = link.ID; m_ReplaceClip = false; }
        ImGui::EndCombo();
    }
    if (inspected != m_Selection) return;

    ImGui::BeginDisabled(!editable);
    if (selected)
    {
        auto name = selected->Name;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputTextWithHint("##State name", "State name", &name, ImGuiInputTextFlags_EnterReturnsTrue) &&
            name.size() <= 80 && !name.empty())
        {
            auto before = m_Draft;
            for (auto& state : graph.States) if (state.ID == m_Selection) state.Name = name;
            Commit(std::move(before), true);
        }
        ImGui::TextDisabled("Clip");
        const auto& resolution = Resolve(selected->Clip);
        ImGui::TextWrapped("%s", resolution.Clip ? resolution.Clip->Definition().Name.c_str() : "Unavailable");
        if (ImGui::Button("Replace clip")) { m_ReplaceClip = true; m_Search.clear(); }
        ImGui::SameLine();
        if (!selected->Clip.Sheet.empty() && ImGui::Button("Open sheet") && OpenAsset)
            OpenAsset(m_Assets->Root() / selected->Clip.Sheet);
    }
    else if (edge != graph.Transitions.end())
    {
        const auto* source = graph.Find(edge->From);
        const auto* destination = graph.Find(edge->To);
        ImGui::TextWrapped("%s → %s", source ? source->Name.c_str() : "Missing source",
                           destination ? destination->Name.c_str() : "Missing destination");
        ImGui::TextWrapped("%s equals", graph.Parameter.c_str());
        bool value = edge->Equals;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##Condition", value ? "true" : "false"))
        {
            if (ImGui::Selectable("true", value)) value = true;
            if (ImGui::Selectable("false", !value)) value = false;
            ImGui::EndCombo();
        }
        if (value != edge->Equals)
        {
            auto before = m_Draft;
            edge->Equals = value;
            Commit(std::move(before), true);
        }
    }
    else
    {
        ImGui::TextDisabled("Boolean parameter · false initially");
        auto parameter = graph.Parameter;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputText("##Boolean name", &parameter, ImGuiInputTextFlags_EnterReturnsTrue) &&
            parameter.size() <= 80 && !parameter.empty())
        {
            auto before = m_Draft;
            graph.Parameter = parameter;
            Commit(std::move(before), true);
        }
    }
    if (selected || m_Selection == 0)
    {
        const auto from = m_Selection;
        const auto* entry = graph.Find(graph.Entry);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##Connect to", from || !entry ? "Connect to…" : entry->Name.c_str()))
        {
            for (const auto& destination : graph.States)
            {
                ImGui::PushID(SpriteIDText(destination.ID).c_str());
                if (ImGui::Selectable(destination.Name.c_str(), !from && graph.Entry == destination.ID))
                    Connect(from, destination.ID);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }
    ImGui::BeginDisabled(!m_Selection && !graph.Entry);
    if (ImGui::Button(m_Selection ? "Delete selection" : "Disconnect Entry")) DeleteSelection();
    ImGui::EndDisabled();
    ImGui::EndDisabled();
}

void SpriteGraphPanel::Preview(const std::optional<RunningSample>& running)
{
    ImGui::SeparatorText(running ? "Running entity" : "Editor preview");
    auto clip = running ? running->Clip : Ref<const ResolvedClip>{};
    const auto* state = m_Draft.Graph.Find(m_Preview.Active);
    if (!running && state) clip = Resolve(state->Clip).Clip;
    const auto frame = running ? running->Frame : m_Playback.Frame;
    const float height = ImGui::GetFrameHeight() * 4.5f;
    const glm::vec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), height};
    DrawSprite(*ImGui::GetWindowDrawList(), Frame(clip, frame), G(ImGui::GetCursorScreenPos()), size);
    ImGui::Dummy(V(size));
    if (running) ImGui::TextWrapped("%s · Frame %zu", running->EntityName.c_str(), frame + 1);
    else if (clip && state) ImGui::TextWrapped("%s · Frame %zu / %zu", state->Name.c_str(), frame + 1, clip->Frames.size());
    else ImGui::TextDisabled("Connect valid clip states");
    if (running) return;
    ImGui::BeginDisabled(!m_PreviewValid);
    if (ImGui::Button(m_Preview.Running ? "Pause preview" : "Play preview"))
    {
        m_Preview.Running = !m_Preview.Running;
        m_Playback.Playing = m_Preview.Running && !m_Playback.Finished;
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset preview")) ResetPreview();
    auto value = m_Preview.Value;
    if (ImGui::Checkbox((m_Draft.Graph.Parameter + "###Preview Bool").c_str(), &value))
        m_Preview.SetBool(m_Draft.Graph, m_Draft.Graph.Parameter, value);
    if (clip)
    {
        float seconds = static_cast<float>(m_Playback.Time);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderFloat("##Preview time", &seconds, 0, static_cast<float>(SpritePlayback::Duration(clip->Definition())), "%.3f s"))
        {
            m_Playback.Scrub(clip->Definition(), seconds);
            m_Playback.Finished = false;
            m_Playback.Playing = m_Preview.Running;
        }
    }
    ImGui::EndDisabled();
}

void SpriteGraphPanel::DrawCreationDialog(bool editable)
{
    if (m_CreateRequested)
    {
        ImGui::OpenPopup("New Sprite Graph");
        m_CreateRequested = false;
    }
    if (!ImGui::BeginPopupModal("New Sprite Graph", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool enter = ImGui::InputText("Name", &m_CreateName, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::BeginDisabled(!editable || m_CreateName.empty());
    if (ImGui::Button("Create graph") || (enter && editable && !m_CreateName.empty()))
    {
        if (m_CreateName.find_first_of("/\\:\r\n") != std::string::npos || m_CreateName == "." || m_CreateName == "..")
        {
            if (ReportError) ReportError("Use a plain filename for the sprite graph.");
        }
        else if (RequestCreate)
        {
            RequestCreate(m_CreateFolder / std::filesystem::u8path(m_CreateName + ".hsgraph"));
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void SpriteGraphPanel::Render(bool editable, bool canSave, const std::string& target,
                             const std::optional<RunningSample>& running)
{
    DrawCreationDialog(editable);
    m_Focused = false;
    if (!m_Visible) return;
    const std::string title = m_Reference.stem().u8string() + " · Sprite Graph###Sprite Graph";
    bool open = true;
    if (const auto* viewport = ImGui::FindWindowByName("Viewport"); viewport && viewport->DockId)
        ImGui::SetNextWindowDockID(viewport->DockId, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({895, 635}, ImGuiCond_FirstUseEver);
    const bool content = ImGui::Begin(title.c_str(), &open, m_Dirty ? ImGuiWindowFlags_UnsavedDocument : 0);
    m_Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (content && !m_ReadOnly.empty())
    {
        ImGui::TextWrapped("%s", m_ReadOnly.c_str());
        if (ImGui::Button("Save recovery copy…"))
        {
            const auto path = FileDialogs::SaveFile("Sprite graph\0*.hsgraph\0");
            try { if (!path.empty()) FileSystem::WriteNewFile(std::filesystem::u8path(path), m_File.Original()); }
            catch (const std::exception& error) { if (ReportError) ReportError(error.what()); }
        }
    }
    else if (content)
    {
        RefreshAssets();
        RefreshPreview();
        ImGui::BeginDisabled(!canSave || !m_Dirty);
        if (ImGui::Button("Save graph") && RequestSave) RequestSave();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!editable || m_Dirty || target.empty() || !m_PreviewValid);
        if (ImGui::Button("Assign graph") && Assign) Assign(m_Reference);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Save a valid graph and select a scene entity to assign it.");
        ImGui::SameLine();
        ImGui::TextDisabled("%s", target.empty() ? "No scene entity selected" : target.c_str());
        const float ui = ImGui::GetFontSize() / 14.f;
        const bool wide = ImGui::GetContentRegionAvail().x >= 690 * ui;
        const auto active = running ? running->State : m_PreviewValid ? m_Preview.Active : 0;
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(Cyan), "%s", running ? "Active state · selected running entity" : "Active state · editor preview");
        if (wide)
        {
            ImGui::BeginTable("Graph panes", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV);
            ImGui::TableSetupColumn("Canvas", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthFixed, 242 * ui);
            ImGui::TableNextColumn();
        }
        Canvas(245 * ui, editable, active);
        Palette(editable, 136 * ui);
        if (wide) ImGui::TableNextColumn();
        Preview(running);
        Inspector(editable);
        if (wide) ImGui::EndTable();

        if (!m_Error.empty())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, Amber);
            ImGui::TextWrapped("%s", m_Error.c_str());
            ImGui::PopStyleColor();
        }
        const auto issues = Diagnostics();
        if (!issues.empty())
        {
            ImGui::SeparatorText("Repair graph");
            for (size_t index = 0; index < issues.size(); ++index)
            {
                ImGui::PushID(static_cast<int>(index));
                ImGui::PushStyleColor(ImGuiCol_Text, Amber);
                if (ImGui::SmallButton("Inspect"))
                {
                    m_Selection = issues[index].Subject;
                    m_ReplaceClip = false;
                    if (editable) FrameSelection(m_CanvasSize);
                }
                ImGui::SameLine();
                ImGui::TextWrapped("%s", issues[index].Message.c_str());
                ImGui::PopStyleColor();
                ImGui::PopID();
            }
        }
    }
    ImGui::End();
    if (!open && RequestClose) RequestClose();
}
}
