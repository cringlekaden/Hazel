#include "SkeletalGraphPanel.h"
#include <imgui_node_editor.h>
#include <imgui_internal.h>
#include "Hazel/Debug/Instrumentor.h"
#include "Hazel/Core/UUID.h"

namespace Hazel
{
namespace ed = ax::NodeEditor;

// Stable domain strings can be wider than a native ID. Keep collisions distinct
// inside the context and persist only the original domain strings.
uintptr_t SkeletalGraphPanel::CanvasID(char kind, std::string_view id)
{
    auto& ids = m_CanvasIDs[kind];
    if (auto it = ids.find(id); it != ids.end()) return it->second;
    uintptr_t value = (14695981039346656037ull ^ uintptr_t(kind)) * 1099511628211ull;
    for (unsigned char c : id) value = (value ^ c) * 1099511628211ull;
    while (!value || !m_UsedCanvasIDs.insert(value).second) ++value;
    ids.emplace(std::string(id), value);
    return value;
}

void SkeletalGraphPanel::RefreshTransitionLanes()
{
    // Register a document batch in canonical order, including pins that may
    // become parallel lanes later. Retain prior assignments through history.
    std::vector<std::string_view> states, edges;
    for (const auto& state : m_Draft.States) states.push_back(state.ID);
    for (const auto& edge : m_Draft.Transitions) edges.push_back(edge.ID);
    std::sort(states.begin(),states.end());
    std::sort(edges.begin(),edges.end());
    for (const auto id : states)
        for (char kind : {'n','i','o','r','t'}) CanvasID(kind,id);
    for (const auto id : edges)
        for (char kind : {'e','p'}) CanvasID(kind,id);
    m_ParallelEdges.clear();
    m_ParallelInputs.clear();
    m_ReturnEdges.clear();
    m_ReturnTargets.clear();
    m_ReturnSources.clear();
    std::map<std::pair<unsigned,unsigned>, std::vector<std::string>> pairs;
    for (const auto& e : m_Draft.Transitions) pairs[{e.From,e.To}].push_back(e.ID);
    for (auto& group : pairs)
    {
        auto& edges = group.second;
        const auto from = group.first.first, to = group.first.second;
        auto x = [&](unsigned i) {
            auto it = m_StatePositions.find(m_Draft.States[i].ID);
            return it == m_StatePositions.end() ? float(i%3)*234 : it->second.x;
        };
        const bool reverse = pairs.count({to,from}) && (x(from) > x(to) ||
            (x(from) == x(to) && m_Draft.States[from].ID > m_Draft.States[to].ID));
        if (reverse)
        {
            m_ReturnSources.insert(from);
            m_ReturnTargets.insert(to);
            m_ReturnEdges.insert(edges.begin(),edges.end());
        }
        std::sort(edges.begin(), edges.end());
        for (size_t i = 1; i < edges.size(); ++i)
        {
            m_ParallelInputs[group.first.second].push_back(edges[i]);
            m_ParallelEdges.insert(edges[i]);
        }
    }
}

void SkeletalGraphPanel::CopySelection()
{
    Clipboard copy;
    std::map<unsigned,unsigned> indices;
    for (unsigned i = 0; i < m_Draft.States.size(); ++i)
    {
        const auto& state = m_Draft.States[i];
        if (!ed::IsNodeSelected(CanvasID('n',state.ID))) continue;
        indices[i] = unsigned(copy.States.size());
        copy.States.push_back(state);
        if (m_Draft.Poses) copy.Bodies.emplace(state.ID,m_Draft.Poses->States.at(state.ID));
        copy.Positions[state.ID] = m_StatePositions.at(state.ID);
    }
    for (auto edge : m_Draft.Transitions)
        if (indices.count(edge.From) && indices.count(edge.To))
        {
            edge.From = indices.at(edge.From);
            edge.To = indices.at(edge.To);
            copy.Edges.push_back(std::move(edge));
        }
    if (!copy.States.empty()) m_Clipboard = std::move(copy);
}

bool SkeletalGraphPanel::PasteStates()
{
    if (m_Clipboard.States.empty() || !m_Draft.LocomotionRoles.empty() ||
        m_Draft.States.size()+m_Clipboard.States.size() > 128 ||
        m_Draft.Transitions.size()+m_Clipboard.Edges.size() > 512) return false;
    auto candidate = m_Draft;
    std::map<std::string,std::string> remap;
    auto unique = [](const char* prefix){ return prefix + std::to_string(uint64_t(UUID())); };
    for (const auto& state : m_Clipboard.States) remap[state.ID] = unique("state-");
    const auto base = unsigned(candidate.States.size());
    for (auto state : m_Clipboard.States)
    {
        if (candidate.Poses)
        {
            auto body = m_Clipboard.Bodies.at(state.ID);
            for (auto& node : body.Nodes)
                if (node.Op != PoseOp::Input && remap.count(node.Binding)) node.Binding = remap.at(node.Binding);
            candidate.Poses->States.emplace(remap.at(state.ID),std::move(body));
        }
        state.ID = remap.at(state.ID);
        const auto name = state.Name;
        unsigned suffix = 1;
        do { state.Name = name + " copy " + std::to_string(suffix++); }
        while (std::any_of(candidate.States.begin(),candidate.States.end(),[&](const auto& s){return s.Name == state.Name;}));
        if (state.Blend)
            for (auto& p : state.Blend->Points) if (remap.count(p.ClipState)) p.ClipState = remap.at(p.ClipState);
        if (state.Directional)
            for (auto& p : state.Directional->Points)
            {
                p.ID = unique("sample-");
                if (remap.count(p.ClipState)) p.ClipState = remap.at(p.ClipState);
            }
        candidate.States.push_back(std::move(state));
    }
    for (auto edge : m_Clipboard.Edges)
    {
        edge.ID = unique("edge-");
        edge.From += base;
        edge.To += base;
        candidate.Transitions.push_back(std::move(edge));
    }
    try { candidate.Validate(); }
    catch (const std::exception& e) { m_Error = e.what(); return false; }
    m_Draft = std::move(candidate);
    for (const auto& item : m_Clipboard.Positions)
        m_StatePositions[remap.at(item.first)] = item.second + glm::vec2(40,54);
    m_SelectedState = m_Draft.States[base].ID;
    m_SelectedEdge.clear();
    return true;
}

bool SkeletalGraphPanel::DrawStateCanvas(const SkeletalGraphPlayback* playback, bool editable)
{
    HZ_PROFILE_SCOPE("Skeletal state canvas");
    const bool first = !m_Canvas;
    bool restoreView=false;
    if (first)
    {
        ed::Config config;
        m_StateViewFile=ViewSettingsPath("states");
        restoreView=!m_StateViewFile.empty() && std::filesystem::is_regular_file(m_StateViewFile);
        config.SettingsFile=m_StateViewFile.empty() ? nullptr : m_StateViewFile.c_str();
        m_Canvas.reset(ed::CreateEditor(&config), ed::DestroyEditor);
    }
    ed::SetCurrentEditor(m_Canvas.get());
    if (first)
    {
        auto& style = ed::GetStyle();
        style.NodeRounding = 7;
        style.NodePadding = {12, 9, 12, 9};
        style.NodeBorderWidth = 1;
        style.SelectedNodeBorderWidth = 2;
        style.Colors[ed::StyleColor_Bg] = {.063f,.079f,.094f,1};
        style.Colors[ed::StyleColor_Grid] = {.26f,.34f,.40f,.24f};
        style.Colors[ed::StyleColor_SelNodeBorder] = {.94f,.76f,.43f,1};
    }
    const bool frameAll = ImGui::SmallButton("Frame all");
    ImGui::SameLine();
    const bool frameSelected = ImGui::SmallButton("Frame selected");
    const auto canvasOrigin = ImGui::GetCursorScreenPos();
    const ImVec2 canvasSize(std::max(1.f,ImGui::GetContentRegionAvail().x),
        std::max(1.f,ImGui::GetContentRegionAvail().y));
    ed::Begin("State machine canvas", canvasSize);
    bool changed = false;
    const auto evaluation = playback ? playback->Inspect() : SkeletalGraphPlayback::Evaluation{};
    auto inspectorID = [&] {
        return m_SelectedEdge.empty() ? CanvasID('n',m_SelectedState) : CanvasID('e',m_SelectedEdge);
    };
    if (m_InspectorFocus != inspectorID())
    {
        if (!m_SelectedEdge.empty()) ed::SelectLink(inspectorID());
        else ed::SelectNode(inspectorID());
    }
    for (unsigned i = 0; i < m_Draft.States.size(); ++i)
    {
        auto& state = m_Draft.States[i];
        if (m_Draft.Poses && !m_Draft.Poses->States.count(state.ID)) continue;
        auto node = CanvasID('n', state.ID);
        if (m_Placed.insert(node).second)
        {
            auto pos = m_StatePositions.try_emplace(state.ID, float(i % 3) * 234, float(i / 3) * 202).first->second;
            ed::SetNodePosition(node, {pos.x, pos.y});
        }
        const bool active = playback && playback->Graph().Definition.States[evaluation.Active].ID == state.ID;
        const bool fadingIn = playback && evaluation.Transitioning &&
            playback->Graph().Definition.States[evaluation.Destination].ID == state.ID;
        ImVec4 accent = state.HasBlend() ? ImVec4(.68f,.58f,.92f,1) : ImVec4(.48f,.74f,.86f,1);
        if (active || fadingIn) accent = {.36f,.89f,.70f,1};
        if (state.Clip.empty()) accent = {.99f,.57f,.36f,1};
        ed::PushStyleColor(ed::StyleColor_NodeBg, ImVec4(.10f,.13f,.16f,1));
        ed::PushStyleColor(ed::StyleColor_NodeBorder, accent);
        ed::BeginNode(node);
        ImGui::PushID(state.ID.c_str());
        const auto headerTop = ImGui::GetCursorScreenPos().y;
        const auto header = ImGui::GetCursorScreenPos();
        const auto middle = ImVec2(header.x + 7, header.y + ImGui::GetTextLineHeight() * .5f);
        const auto ink = ImGui::ColorConvertFloat4ToU32(accent);
        auto* icons = ImGui::GetWindowDrawList();
        if (state.Directional)
            icons->AddQuad({middle.x,middle.y-5},{middle.x+5,middle.y},{middle.x,middle.y+5},{middle.x-5,middle.y},ink,1.5f);
        else if (state.Blend)
        {
            icons->AddLine({middle.x-5,middle.y},{middle.x+5,middle.y},ink,1.5f);
            for (float offset : {-5.f,0.f,5.f}) icons->AddCircleFilled({middle.x+offset,middle.y},2,ink);
        }
        else if (state.Terminal) icons->AddRectFilled({middle.x-4,middle.y-4},{middle.x+4,middle.y+4},ink,1);
        else icons->AddTriangleFilled({middle.x-3,middle.y-5},{middle.x+5,middle.y},{middle.x-3,middle.y+5},ink);
        ImGui::Dummy({14,ImGui::GetTextLineHeight()});
        ImGui::SameLine(0,5);
        ImGui::TextColored(accent, "%s%s", i == m_Draft.Entry ? "ENTRY  /  " : "",
            state.Directional ? "DIRECTIONAL" : state.Blend ? "BLEND" : state.Terminal ? "TERMINAL" : "CLIP");
        const auto headerBottom = ImGui::GetItemRectMax().y;
        ImGui::Spacing();
        auto pin = [&](char kind, ed::PinKind direction) {
            ed::PushStyleVar(ed::StyleVar_PinArrowSize, direction == ed::PinKind::Input ? 8.f : 0.f);
            ed::PushStyleVar(ed::StyleVar_PinArrowWidth, 7.f);
            const bool reverse = kind == 'r' || kind == 't';
            ed::PushStyleVar(ed::StyleVar_SourceDirection, reverse ? ImVec2(-1,0) : ImVec2(1,0));
            ed::PushStyleVar(ed::StyleVar_TargetDirection, reverse ? ImVec2(1,0) : ImVec2(-1,0));
            const ed::PinId id(CanvasID(kind,state.ID));
            ed::BeginPin(id, direction);
            auto at = ImGui::GetCursorScreenPos();
            ImGui::Dummy({16,16});
            const float base = at.x + (reverse ? 13 : 3), tip = at.x + (reverse ? 3 : 13);
            const ImVec2 a(base,at.y+3), b(tip,at.y+8), c(base,at.y+13);
            if (ed::PinHadAnyLinks(id)) icons->AddTriangleFilled(a,b,c,ink);
            else icons->AddTriangle(a,b,c,ink,1.6f);
            ed::EndPin();
            ed::PopStyleVar(4);
        };
        pin('i', ed::PinKind::Input);
        ImGui::SameLine();
        ImGui::TextUnformatted(state.Name.c_str());
        if (fadingIn) ImGui::ProgressBar(evaluation.Weight, {112,3}, "");
        else if (state.Clip.empty()) ImGui::TextColored(accent, "Choose a clip");
        else if (active)
        {
            const auto duration = playback->Graph().Clips[evaluation.Active]->Info().Duration;
            ImGui::ProgressBar(float(evaluation.SourceTime/duration),{112,4},"");
        }
        if (!state.Terminal && m_Draft.LocomotionRoles.empty())
        {
            ImGui::BeginDisabled(!editable);
            changed |= ImGui::Checkbox("Loop", &state.Loop);
            ImGui::EndDisabled();
        }
        ImGui::Dummy({100,1});
        ImGui::SameLine();
        pin('o', ed::PinKind::Output);
        if (m_ReturnSources.count(i) || m_ReturnTargets.count(i))
        {
            if (m_ReturnSources.count(i)) pin('r',ed::PinKind::Output);
            else ImGui::Dummy({16,16});
            if (m_ReturnTargets.count(i)) { ImGui::SameLine(0,88); pin('t',ed::PinKind::Input); }
        }
        if (const auto lanes = m_ParallelInputs.find(i); lanes != m_ParallelInputs.end())
            for (const auto& edge : lanes->second)
            {
                ed::BeginPin(CanvasID('p', edge), ed::PinKind::Input);
                ImGui::TextDisabled("›  Alternate entry");
                ed::EndPin();
            }
        if (state.HasBlend())
        {
            if (ImGui::SmallButton("Edit blend")) { m_SelectedState = m_Draft.States[i].ID; m_SelectedEdge.clear(); m_EditingBlend = true; }
        }
        ImGui::PopID();
        ed::EndNode();
        if (auto* background = ed::GetNodeBackgroundDrawList(node))
        {
            auto origin = ed::GetNodePosition(node);
            auto size = ed::GetNodeSize(node);
            auto tint = accent;
            tint.w = .14f;
            background->AddRectFilled({origin.x+1, headerTop-8}, {origin.x+size.x-1, headerBottom+2},
                ImGui::ColorConvertFloat4ToU32(tint), 6, ImDrawFlags_RoundCornersTop);
        }
        ed::PopStyleColor(2);
        auto pos = ed::GetNodePosition(node);
        auto& saved = m_StatePositions.at(state.ID);
        if (!editable && (pos.x != saved.x || pos.y != saved.y)) ed::SetNodePosition(node, {saved.x,saved.y});
        if (editable && (pos.x != saved.x || pos.y != saved.y))
        {
            saved = {pos.x,pos.y};
            m_LayoutDirty = true;
            m_Moving = true;
        }
        if (ed::GetDoubleClickedNode() == ed::NodeId(node)) { m_Scope = state.ID; m_StateMachine = false; m_InspectNode.clear(); }
        if (ed::HasSelectionChanged() && ed::IsNodeSelected(node)) { m_Tool = Tool::Selection; m_SelectedState = m_Draft.States[i].ID; m_SelectedEdge.clear(); }
    }
    for (size_t i = 0; i < m_Draft.Transitions.size(); ++i)
    {
        const auto& edge = m_Draft.Transitions[i];
        const auto link = CanvasID('e', edge.ID);
        ed::Link(link, CanvasID(m_ReturnEdges.count(edge.ID) ? 'r' : 'o', m_Draft.States[edge.From].ID), m_ParallelEdges.count(edge.ID) ? CanvasID('p',edge.ID) : CanvasID(m_ReturnEdges.count(edge.ID) ? 't' : 'i', m_Draft.States[edge.To].ID),
                 evaluation.TransitionID == edge.ID ? ImVec4(.38f,.90f,.70f,1) : ImVec4(.49f,.69f,.78f,1),
                 evaluation.TransitionID == edge.ID ? 3.f : 2.f);
        if (ed::HasSelectionChanged() && ed::IsLinkSelected(link)) m_SelectedEdge = m_Draft.Transitions[i].ID;
    }
    if (m_Moving && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        m_LayoutEdit = !changed;
        m_Moving = false;
        changed = true;
    }
    if (editable && ed::BeginCreate())
    {
        ed::PinId a,b;
        if (ed::QueryNewLink(&a,&b) && a && b)
        {
            unsigned from = unsigned(m_Draft.States.size()), to = from;
            for (unsigned i = 0; i < m_Draft.States.size(); ++i)
            {
                auto& id = m_Draft.States[i].ID;
                const ed::PinId input(CanvasID('i', id)), output(CanvasID('o', id));
                const ed::PinId returnInput(CanvasID('t',id)), returnOutput(CanvasID('r',id));
                if (a == input || b == input || a == returnInput || b == returnInput) to = i;
                if (a == output || b == output || a == returnOutput || b == returnOutput) from = i;
            }
            if (from < m_Draft.States.size() && to < m_Draft.States.size() && from != to &&
                !m_Draft.States[from].Terminal && m_Draft.Transitions.size() < 512 &&
                (m_Draft.LocomotionRoles.empty() || (m_Draft.GroundRole(from) && m_Draft.GroundRole(to))))
            {
                if (ed::AcceptNewItem()) { AddTransition(from, to); changed = true; }
            }
            else ed::RejectNewItem(ImVec4(.9f,.35f,.3f,1));
        }
        ed::PinId emptyEnd;
        if (ed::QueryNewNode(&emptyEnd) && emptyEnd && m_Draft.LocomotionRoles.empty() &&
            m_Draft.States.size() < 128 && m_Draft.Transitions.size() < 512)
        {
            for (unsigned i = 0; i < m_Draft.States.size(); ++i)
            {
                const auto& state = m_Draft.States[i];
                bool outgoing = emptyEnd == ed::PinId(CanvasID('o',state.ID));
                if (!outgoing && emptyEnd != ed::PinId(CanvasID('i',state.ID))) continue;
                if (outgoing && state.Terminal) ed::RejectNewItem();
                else if (ed::AcceptNewItem())
                {
                    m_SelectedState = m_Draft.States[i].ID;
                    InsertState(false);
                    auto pos = ImGui::GetMousePos();
                    m_StatePositions[m_Draft.States[StateIndex()].ID] = {pos.x,pos.y};
                    AddTransition(outgoing ? i : StateIndex(), outgoing ? StateIndex() : i);
                    changed = true;
                }
                break;
            }
        }
    }
    if (editable) ed::EndCreate();
    if (editable && ed::BeginShortcut())
    {
        if (ed::AcceptCopy()) CopySelection();
        if (ed::AcceptDuplicate()) { CopySelection(); changed |= PasteStates(); }
        if (ed::AcceptPaste()) changed |= PasteStates();
    }
    if (editable) ed::EndShortcut();
    if (editable && ed::BeginDelete())
    {
        ed::LinkId link;
        while (ed::QueryDeletedLink(&link))
        {
            const auto edge = std::find_if(m_Draft.Transitions.begin(),m_Draft.Transitions.end(),
                [&](const auto& e){return ed::LinkId(CanvasID('e',e.ID)) == link;});
            if (edge == m_Draft.Transitions.end()) { ed::RejectDeletedItem(); continue; }
            if (ed::AcceptDeletedItem()) { m_Draft.Transitions.erase(edge); m_SelectedEdge.clear(); changed = true; }
        }
        ed::NodeId node;
        while (ed::QueryDeletedNode(&node))
        {
            const auto found = std::find_if(m_Draft.States.begin(),m_Draft.States.end(),
                [&](const auto& state){return ed::NodeId(CanvasID('n',state.ID)) == node;});
            if (found == m_Draft.States.end() || !m_Draft.LocomotionRoles.empty() || m_Draft.States.size() <= 1)
            { ed::RejectDeletedItem(); continue; }
            m_SelectedState = found->ID;
            if (RemoveState()) { ed::AcceptDeletedItem(false); changed = true; }
            else ed::RejectDeletedItem();
        }
    }
    if (editable) ed::EndDelete();
    ed::Suspend();
    if (editable && m_Draft.LocomotionRoles.empty() && ed::ShowBackgroundContextMenu())
    {
        const auto position = ed::ScreenToCanvas(ImGui::GetMousePos());
        m_ContextPosition = {position.x,position.y};
        m_NodeSearch[0] = 0;
        ImGui::OpenPopup("Create state");
    }
    if (ImGui::BeginPopup("Create state"))
    {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::InputTextWithHint("##kind", "Find state type", m_NodeSearch, sizeof(m_NodeSearch));
        for (const auto* kind : {"Clip state", "1D blend", "Directional blend"})
            if (ImStristr(kind,nullptr,m_NodeSearch,nullptr) != nullptr &&
                ImGui::MenuItem(kind, nullptr, false, editable && m_Draft.States.size() < 128))
            {
                InsertState(false);
                auto& state = m_Draft.States[StateIndex()];
                m_StatePositions[state.ID] = {m_ContextPosition.x, m_ContextPosition.y};
                if (std::string_view(kind) == "1D blend") state.Blend.emplace();
                if (std::string_view(kind) == "Directional blend") state.Directional.emplace();
                if (state.HasBlend() && m_Draft.Poses)
                    m_Draft.Poses->States[state.ID] = MigratePoseGraph(m_Draft).States.at(state.ID);
                changed = true;
            }
        ImGui::EndPopup();
    }
    ed::Resume();
    m_InspectorFocus = inspectorID();
    if (first && !restoreView)
    {
        ed::SelectNode(CanvasID('n',m_Draft.States[StateIndex()].ID));
        ed::NavigateToSelection(false,0);
    }
    if (frameAll) ed::NavigateToContent(0);
    if (frameSelected) ed::NavigateToSelection();
    ed::End();
    const ImRect bounds(canvasOrigin,ImVec2(canvasOrigin.x+canvasSize.x,canvasOrigin.y+canvasSize.y));
    if (editable && ImGui::BeginDragDropTargetCustom(bounds,ImGui::GetID("##clip-drop")))
    {
        if (const auto* payload = ImGui::AcceptDragDropPayload("HZ_GRAPH_CLIP");
            payload && payload->DataSize == sizeof(m_Identity) &&
            std::memcmp(payload->Data,&m_Identity,sizeof(m_Identity)) == 0)
        {
            const auto hovered = ed::GetHoveredNode();
            const auto target = std::find_if(m_Draft.States.begin(),m_Draft.States.end(),
                [&](const auto& state){return hovered == ed::NodeId(CanvasID('n',state.ID));});
            if (target != m_Draft.States.end()) m_SelectedState = target->ID;
            else if (m_Draft.LocomotionRoles.empty() && m_Draft.States.size() < 128)
            {
                InsertState(false);
                const auto pos = ed::ScreenToCanvas(ImGui::GetMousePos());
                m_StatePositions[m_Draft.States[StateIndex()].ID] = {pos.x,pos.y};
                changed = true;
            }
            if (hovered || changed)
            {
                auto& state = m_Draft.States[StateIndex()];
                state.Clip = m_DragClip;
                state.ClipMesh = m_DragClipSource;
                m_SelectedEdge.clear();
                changed = true;
            }
        }
        ImGui::EndDragDropTarget();
    }
    ed::SetCurrentEditor(nullptr);
    return changed;
}
}
