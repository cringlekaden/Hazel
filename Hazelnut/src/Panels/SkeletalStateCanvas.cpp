#include "SkeletalGraphPanel.h"
#include "GraphUI.h"
#include "Hazel/Assets/ProjectAssets.h"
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
    // Keep stable node and edge IDs for history and editor navigation.
    for (const auto& state : m_Draft.States) CanvasID('n',state.ID);
    for (const auto& edge : m_Draft.Transitions) CanvasID('e',edge.ID);
    m_StateMap.Reset(m_Draft);
    m_HoveredTransition = -1;
    m_ArrowSource.clear();
}

void SkeletalGraphPanel::CopySelection()
{
    Clipboard copy;
    std::map<unsigned,unsigned> indices;
    for (unsigned i = 0; i < m_Draft.States.size(); ++i)
    {
        const auto& state = m_Draft.States[i];
        if (!ed::IsNodeSelected(CanvasID('n',state.ID)) || (m_Draft.Poses && !m_Draft.Poses->States.count(state.ID))) continue;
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

bool SkeletalGraphPanel::DropStateClip(glm::vec2 position, int replace)
{
    if (!m_Draft.Poses || !m_Draft.LocomotionRoles.empty() || HasRuleDraft() ||
        (replace<0 && m_Draft.States.size()>=128) || !m_RootLabelMesh || !m_RootLabelMesh->Geometry.Skeleton ||
        !m_Assets || m_DragClip.empty() || !std::isfinite(position.x) || !std::isfinite(position.y))
        return false;
    try
    {
        // The source library can change during the drag. Look up the stable take
        // again and create a clean motion rather than copying another state's logic.
        const auto clips = m_DragClipSource.empty() ? m_RootLabelMesh->Geometry.Clips : m_Assets->SkeletalClips(m_DragClipSource);
        auto clip = std::find_if(clips.begin(), clips.end(), [&](const auto& c) { return c.ID == m_DragClip; });
        if (clip == clips.end() || !clip->Animation ||
            clip->Animation->RigFingerprint() != m_RootLabelMesh->Geometry.Skeleton->RigFingerprint())
        {
            m_Error = "This take is missing or its skeleton changed. Choose a compatible clip.";
            return false;
        }
        if (replace>=0)
        {
            if (size_t(replace)>=m_Draft.States.size()) return false;
            auto& destination = m_Draft.States[replace];
            const auto& body = m_Draft.Poses->States.at(destination.ID);
            if (destination.HasBlend() || body.Nodes.size()!=2 || body.Wires.size()!=1 ||
                !std::any_of(body.Nodes.begin(),body.Nodes.end(),[&](const auto& n) {
                    return n.Op==PoseOp::Player && n.Binding==destination.ID && body.Wires.front().Source==n.ID;
                }))
            {
                m_Error = "Open this state and drop the take on a player or blend sample.";
                return false;
            }
            if (destination.Clip==clip->ID && destination.ClipMesh==m_DragClipSource) return false;
            destination.Clip = clip->ID;
            destination.ClipMesh = m_DragClipSource;
            m_SelectedState = destination.ID;
            m_SelectedEdge.clear();
            m_Tool = Tool::Selection;
            return true;
        }
        SkeletalGraphState state;
        const auto& name = clip->Animation->Info().Name;
        state.Name = name.empty() ? "Clip" : name;
        const auto base = state.Name;
        for (unsigned n=2; std::any_of(m_Draft.States.begin(),m_Draft.States.end(),
                 [&](const auto& old) { return old.Name == state.Name; }); ++n)
            state.Name = base + " " + std::to_string(n);
        state.ID = "state-" + std::to_string(uint64_t(UUID()));
        state.Clip = clip->ID;
        state.ClipMesh = m_DragClipSource;
        auto body = EmptyPoseSubgraph();
        body.Nodes.push_back({"motion",PoseOp::Player,state.ID,PoseType::Pose,{}});
        body.Wires.push_back({"final","motion","output","Pose"});
        m_Draft.States.push_back(state);
        m_Draft.Poses->States.emplace(state.ID,std::move(body));
        m_StatePositions[state.ID] = glm::floor(position);
        m_SelectedState = state.ID;
        m_SelectedEdge.clear();
        m_Tool = Tool::Selection;
        return true;
    }
    catch (const std::exception& error) { m_Error = error.what(); return false; }
}

bool SkeletalGraphPanel::StateMenu(bool editable, int hoveredState, ImVec2 mouse)
{
    bool changed = false;
    auto& states = m_Draft.States;
    auto& edges = m_Draft.Transitions;
    ed::NodeId clicked;
    if (m_AddNode && editable && m_Draft.LocomotionRoles.empty())
    {
        m_AddNode = false;
        m_ContextPosition = {mouse.x,mouse.y};
        m_NodeSearch.Clear();
        ImGui::OpenPopup("Create state");
    }
    else if (ed::ShowNodeContextMenu(&clicked))
    {
        for (const auto& state : states)
            if (ed::NodeId(CanvasID('n',state.ID)) == clicked)
            {
                m_ContextState = state.ID;
                ImGui::OpenPopup("State commands");
                break;
            }
    }
    else if (ed::ShowBackgroundContextMenu())
    {
        if (m_HoveredTransition >= 0 && !HasRuleDraft())
        {
            ed::ClearSelection();
            SelectTransition(unsigned(m_HoveredTransition));
            ImGui::OpenPopup("Transition commands");
        }
        else if (editable && hoveredState < 0 && m_Draft.LocomotionRoles.empty())
        {
            m_ContextPosition = {mouse.x,mouse.y};
            m_NodeSearch.Clear();
            ImGui::OpenPopup("Create state");
        }
    }
    if (ImGui::BeginPopup("Transition commands"))
    {
        const int selected = EdgeIndex();
        if (selected >= 0)
        {
            auto& e = edges[selected];
            if (ImGui::MenuItem("Create reverse",nullptr,false,editable && CanConnect(e.To,e.From) && edges.size()<512))
                BeginTransition(e.To,e.From);
            if (ImGui::BeginMenu("Change destination",editable))
            {
                for (unsigned i=0; i<states.size(); ++i)
                {
                    if (!CanConnect(e.From,i)) continue;
                    ImGui::PushID(states[i].ID.c_str());
                    if (ImGui::MenuItem(GraphStateLabel(m_Draft,i).c_str(),nullptr,i==e.To,i!=e.To && (!e.MatchPhase || states[i].Loop)))
                    { e.To = i; changed = true; }
                    ImGui::PopID();
                }
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Delete transition","Delete",false,editable))
                changed |= DeleteTransition(unsigned(selected));
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("State commands"))
    {
        auto found = std::find_if(states.begin(),states.end(),[&](const auto& s) { return s.ID == m_ContextState; });
        if (found != states.end())
        {
            const auto index = unsigned(found - states.begin());
            if (ImGui::MenuItem("Open","Enter",false,!HasRuleDraft()))
            {
                ed::SelectNode(CanvasID('n',found->ID));
                OpenState(index);
            }
            auto eligible = [&](unsigned i) {
                return (m_Draft.LocomotionRoles.empty() || m_Draft.GroundRole(i)) &&
                       (!m_Draft.Poses || m_Draft.Poses->States.count(states[i].ID));
            };
            if (ImGui::BeginMenu("Make transition",editable && !found->Terminal && eligible(index) && edges.size()<512))
            {
                for (unsigned i=0; i<states.size(); ++i)
                {
                    if (i == index || !eligible(i)) continue;
                    ImGui::PushID(states[i].ID.c_str());
                    if (ImGui::MenuItem(GraphStateLabel(m_Draft,i).c_str())) BeginTransition(index,i);
                    ImGui::PopID();
                }
                ImGui::EndMenu();
            }
            if (!HasRuleDraft()) for (bool outgoing : {true,false})
                if (ImGui::BeginMenu(outgoing ? "Outgoing" : "Incoming"))
                {
                    bool any = false;
                    for (unsigned i=0; i<edges.size(); ++i)
                    {
                        const auto& edge = edges[i];
                        if ((outgoing ? edge.From : edge.To) != index) continue;
                        any = true;
                        const auto label = GraphStateLabel(m_Draft,outgoing ? edge.To : edge.From) +
                            "  ·  " + std::to_string(edge.Priority) + "  ·  " + TransitionSummary(edge);
                        ImGui::PushID(edge.ID.c_str());
                        if (ImGui::MenuItem(label.c_str())) { ed::ClearSelection(); SelectTransition(i); }
                        ImGui::PopID();
                    }
                    if (!any) ImGui::TextDisabled("No transitions");
                    ImGui::EndMenu();
                }
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("Create state"))
    {
        bool enter = GraphUI::Search(m_NodeSearch,"Find state or clip",13*ImGui::GetFontSize());
        auto choose = [&](const char* label) {
            if (!m_NodeSearch.PassFilter(label)) return false;
            const bool enabled = editable && states.size()<128;
            if (ImGui::MenuItem(label,nullptr,false,enabled)) return true;
            if (!enabled || !std::exchange(enter,false)) return false;
            ImGui::CloseCurrentPopup();
            return true;
        };
        for (const auto* kind : {"Clip state","Create blend from clips","Directional blend"})
        {
            if (!choose(kind)) continue;
            if (std::string_view(kind)=="Create blend from clips") { RequestBlendCreation(m_ContextPosition); continue; }
            InsertState(false);
            auto& state = states[StateIndex()];
            m_StatePositions[state.ID] = glm::floor(m_ContextPosition);
            if (std::string_view(kind)=="Directional blend")
            {
                state.Directional.emplace();
                if (m_Draft.Poses) m_Draft.Poses->States[state.ID] = MigratePoseGraph(m_Draft).States.at(state.ID);
            }
            changed = true;
            break;
        }
        if (m_RootLabelMesh && !changed)
            for (const auto& clip : m_RootLabelMesh->Geometry.Clips)
            {
                if (!clip.Animation) continue;
                ImGui::PushID(clip.ID.c_str());
                const bool selected = choose(clip.Animation->Info().Name.c_str());
                ImGui::PopID();
                if (!selected) continue;
                m_DragClip=clip.ID;
                m_DragClipSource.clear();
                changed |= DropStateClip(m_ContextPosition);
                break;
            }
        ImGui::EndPopup();
    }
    return changed;
}

namespace
{
void Arrowhead(ImDrawList* draw, ImVec2 start, ImVec2 end, ImU32 color, float size, bool filled = false)
{
    const float distance = StateLanes::Distance(start,end);
    if (distance < 1.f) return;
    size = std::min(size, distance*.75f);
    const float x = (end.x-start.x)*size/distance, y = (end.y-start.y)*size/distance;
    const ImVec2 left{end.x-x-y*.53f,end.y-y+x*.53f}, right{end.x-x+y*.53f,end.y-y-x*.53f};
    if (filled) draw->AddTriangleFilled(left,end,right,color);
    else
    {
        draw->AddLine(left,end,color,size*.2f);
        draw->AddLine(end,right,color,size*.2f);
    }
}
}

SkeletalGraphPanel::MachineActivity SkeletalGraphPanel::InspectMachine(
    const SkeletalGraph& graph, const SkeletalGraphPlayback::Evaluation& evaluation)
{
    MachineActivity result;
    if (!evaluation.MachineActive || evaluation.Active>=graph.States.size()) return result;
    result.Source = &graph.States[evaluation.Active];
    if (evaluation.Transitioning)
    {
        if (evaluation.Destination>=graph.States.size() || !(evaluation.Weight>=0 && evaluation.Weight<=1)) return {};
        result.Destination = &graph.States[evaluation.Destination];
        result.Transition = evaluation.TransitionID;
        result.Progress = evaluation.Weight;
    }
    return result;
}

bool SkeletalGraphPanel::DrawStateCanvas(const MachineActivity& activity, bool editable)
{
    HZ_PROFILE_SCOPE("Skeletal state canvas");
    const bool first = !m_Canvas;
    bool restoreView = false;
    if (first)
    {
        ed::Config config;
        m_StateViewFile = ViewSettingsPath("states");
        restoreView = !m_StateViewFile.empty() && std::filesystem::is_regular_file(m_StateViewFile);
        config.SettingsFile = m_StateViewFile.empty() ? nullptr : m_StateViewFile.c_str();
        config.CanvasSizeMode = ed::CanvasSizeMode::CenterOnly;
        m_Canvas.reset(ed::CreateEditor(&config),ed::DestroyEditor);
    }
    ed::SetCurrentEditor(m_Canvas.get());
    if (first)
    {
        auto& style = ed::GetStyle();
        style.NodeRounding = 5;
        style.NodePadding = {0,0,0,0};
        style.NodeBorderWidth = 1;
        style.SelectedNodeBorderWidth = 2;
        style.SelectedNodeBorderOffset = 1;
        style.Colors[ed::StyleColor_Bg] = style.Colors[ed::StyleColor_Grid] = {0,0,0,0};
        style.HoveredNodeBorderWidth = 1.5f;
        style.Colors[ed::StyleColor_HovNodeBorder] = {.64f,.81f,.93f,1};
        style.Colors[ed::StyleColor_SelNodeBorder] = {.94f,.76f,.43f,1};
    }
    const auto origin = ImGui::GetCursorScreenPos();
    const ImVec2 size{std::max(1.f,ImGui::GetContentRegionAvail().x),std::max(1.f,ImGui::GetContentRegionAvail().y)};
    const ImRect area(origin,{origin.x+size.x,origin.y+size.y});
    const bool inside = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                        ImGui::IsMouseHoveringRect(area.Min,area.Max);
    const bool keys = ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive();
    const bool frameSelected = inside && keys && ImGui::IsKeyPressed(ImGuiKey_F,false);
    const auto& states = m_Draft.States;
    auto& edges = m_Draft.Transitions;
    if (m_StateMap.Cards.size() != states.size() || m_StateMap.Paths.size() != edges.size())
        RefreshTransitionLanes();
    bool changed = false;
    const bool canEdit = editable && !HasRuleDraft();
    const auto inspectorID = [&] {
        return m_SelectedEdge.empty() ? CanvasID('n',m_SelectedState) : CanvasID('e',m_SelectedEdge);
    };
    // Reserve space for the path when the rule leaves a short map.
    // The grid spans both areas and stays attached to the view as it pans.
    const float scale = ImGui::GetFontSize()/18.f;
    const float inset = HasRule() ? std::clamp(size.y-305*scale,0.f,82*scale) : 0;
    const auto zero = ed::CanvasToScreen({0,0});
    GraphUI::Grid(origin,area.Max,48.f/ed::GetCurrentZoom(),{zero.x-origin.x,zero.y-origin.y});
    ImGui::SetCursorScreenPos({origin.x,origin.y+inset});
    ed::Begin("State machine canvas",{size.x,size.y-inset});
    ed::EnableShortcuts(!HasRuleDraft() && !ImGui::GetIO().WantTextInput && ImGui::IsWindowFocused());
    const auto mouse = ImGui::GetMousePos();
    const float pixel = ed::GetCurrentZoom();
    const ImVec2 cardSize{std::ceil(186.f*scale),std::ceil(48.f*scale)};
    const bool selecting = m_InspectorFocus != inspectorID();
    auto visible = [&](const auto& state) { return !m_Draft.Poses || m_Draft.Poses->States.count(state.ID); };
    const auto count = unsigned(std::count_if(states.begin(),states.end(),visible));
    const bool entryVisible = m_Draft.Entry<states.size() && visible(states[m_Draft.Entry]);
    unsigned nextSlot = entryVisible ? 1 : 0;
    const bool arrange = std::exchange(m_Arrange,false) && canEdit;
    if (arrange) m_FrameGraph = true;
    for (unsigned i=0; i<states.size(); ++i)
    {
        const auto& state = states[i];
        if (!visible(state)) { m_StateMap.Place(i,{},{}); continue; }
        const auto id = ed::NodeId(CanvasID('n',state.ID));
        const auto positionHint = StateLanes::InitialPosition(i==m_Draft.Entry ? 0 : nextSlot++,count);
        auto [at, inserted] = m_StatePositions.try_emplace(state.ID, positionHint);
        // A default placement on first display is not an authored layout edit.
        if (inserted) m_Baseline.Positions.try_emplace(state.ID, positionHint);
        auto& stored = at->second;
        if (arrange && stored!=positionHint)
        {
            stored = positionHint;
            m_LayoutEdit = m_LayoutDirty = changed = true;
        }
        if (m_Placed.insert(id.Get()).second || arrange) ed::SetNodePosition(id,{stored.x,stored.y});
        auto position = ed::GetNodePosition(id);
        // The node editor rounds its private bounds. Do not round the authored
        // positions on opening an existing document or returning from a pose.
        const glm::vec2 expected{std::trunc(stored.x),std::trunc(stored.y)};
        if (position.x != expected.x || position.y != expected.y)
        {
            if (!canEdit)
            {
                ed::SetNodePosition(id,{stored.x,stored.y});
                position = ed::GetNodePosition(id);
            }
            else
            {
                stored = {position.x,position.y};
                m_LayoutDirty = m_Moving = true;
            }
        }
        m_StateMap.Place(i,position,cardSize);
        if (!selecting && !HasRuleDraft() && ed::HasSelectionChanged() && ed::IsNodeSelected(id))
        {
            m_Tool = Tool::Selection;
            m_SelectedState = state.ID;
            m_SelectedEdge.clear();
        }
    }
    if (selecting && !first)
    {
        if (!m_SelectedEdge.empty()) ed::ClearSelection();
        else if (!m_SelectedState.empty()) ed::SelectNode(CanvasID('n',m_SelectedState));
    }
    if (m_Moving && !ImGui::IsMouseDown(0))
    {
        m_LayoutEdit = true;
        m_Moving = false;
        changed = true;
    }

    m_StateMap.Route();
    const int card = inside ? m_StateMap.At(mouse) : -1;
    m_HoveredTransition = inside && !m_ReplaceRule && card < 0 && !m_Moving && m_ArrowSource.empty()
        ? m_StateMap.Pick(mouse,8.f*pixel) : -1;
    if (inside && !HasRuleDraft() && card<0 && m_HoveredTransition<0 &&
        ImGui::IsMouseClicked(0) && !ImGui::IsAnyItemActive())
    {
        m_SelectedEdge.clear();
        ed::ClearSelection();
    }
    if (m_HoveredTransition >= 0 && ImGui::IsMouseClicked(0) && !ImGui::IsAnyItemActive())
    {
        // Claim the click before the node editor starts its rubber-band selection.
        const auto id = ImGui::GetID("##transition");
        ImGui::FocusWindow(ImGui::GetCurrentWindow());
        ImGui::SetActiveID(id,ImGui::GetCurrentWindow());
        ed::ClearSelection();
        SelectTransition(unsigned(m_HoveredTransition));
    }
    if (ImGui::GetActiveID()==ImGui::GetID("##transition"))
    {
        ImGui::KeepAliveID(ImGui::GetActiveID());
        if (!ImGui::IsMouseDown(0)) ImGui::ClearActiveID();
    }
    const int selected = EdgeIndex();
    const int highlight = m_HoveredTransition >= 0 ? m_HoveredTransition : selected;
    auto* ink = ImGui::GetWindowDrawList();
    const auto gold = GraphUI::Gold;
    const auto mint = GraphUI::Flow;
    const auto white = IM_COL32(245,246,247,255);
    constexpr auto shadow = IM_COL32(14,20,24,250);
    for (const auto& card : m_StateMap.Cards) if (card.Visible())
        ink->AddRectFilled({card.Min.x+scale,card.Min.y+3*scale},{card.Max.x+scale,card.Max.y+4*scale},
                           IM_COL32(0,0,0,150),5*scale);
    // Paint the running route last, including at crossings. Gold remains
    // visible around its track when the running transition is also selected.
    const auto drawLane = [&](int index, bool active) {
        const auto& points = m_StateMap.Paths[index].Points;
        if (points.size() < 2) return;
        const bool hot = index == highlight;
        const auto color = index == selected ? gold : hot ? white : IM_COL32(215,218,220,255);
        const float width = (hot ? 2.2f : 1.8f) * pixel;
        if (hot || active)
            ink->AddPolyline(points.data(),int(points.size()),shadow,0,width+4*pixel);
        if (!active)
        {
            ink->AddPolyline(points.data(),int(points.size()),color,0,width);
            Arrowhead(ink,points[points.size()-2],points.back(),color,(hot ? 12.f : 10.f)*pixel);
            return;
        }

        if (hot || index==selected)
            ink->AddPolyline(points.data(),int(points.size()),color,0,6*pixel);
        ink->AddPolyline(points.data(),int(points.size()),IM_COL32(46,129,111,255),0,3.5f*pixel);
        float length = 0;
        for (size_t i=1; i<points.size(); ++i) length += StateLanes::Distance(points[i-1],points[i]);
        float remaining = length*activity.Progress;
        for (size_t i=1; i<points.size(); ++i)
        {
            const auto a=points[i-1], b=points[i];
            const float part = StateLanes::Distance(a,b);
            const float t = std::min(1.f,remaining/std::max(part,.001f));
            const ImVec2 tip{a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t};
            ink->AddLine(a,tip,mint,3.5f*pixel);
            if (remaining <= part)
            {
                ink->AddCircleFilled(tip,5.5f*pixel,shadow);
                ink->AddCircleFilled(tip,4.f*pixel,GraphUI::Activity);
                break;
            }
            remaining -= part;
        }
        Arrowhead(ink,points[points.size()-2],points.back(),mint,13*pixel,true);
    };
    int running = -1;
    for (int i=0; i<int(edges.size()); ++i)
    {
        if (!activity.Transition.empty() && activity.Transition==edges[i].ID)
            running = i;
        else if (i!=highlight) drawLane(i,false);
    }
    if (highlight >= 0 && highlight!=running) drawLane(highlight,false);
    if (running >= 0) drawLane(running,true);
    if (m_RuleDraft)
    {
        const auto& draft = *m_RuleDraft;
        const auto existing = std::find_if(m_StateMap.Paths.begin(),m_StateMap.Paths.end(),[&](const auto& p){return p.ID==draft.ID;});
        const auto path = existing==m_StateMap.Paths.end() ? m_StateMap.Draft(draft.From,draft.To) : *existing;
        if (path.Points.size()>=2)
        {
            ink->AddPolyline(path.Points.data(),int(path.Points.size()),gold,0,2.1f*pixel);
            Arrowhead(ink,path.Points[path.Points.size()-2],path.Points.back(),gold,11*pixel);
        }
    }

    // A single hover target starts a transition, the whole destination accepts
    // it. The same hit regions are used for drawing and dragging at every zoom.
    if (!canEdit || ImGui::IsKeyPressed(ImGuiKey_Escape,false)) m_ArrowSource.clear();
    const auto canSend = [&](unsigned i) {
        return canEdit && edges.size()<512 && !states[i].Terminal &&
            (m_Draft.LocomotionRoles.empty() || m_Draft.GroundRole(i));
    };
    bool handle = false;
    if (card>=0 && !m_Moving && !HasRuleDraft())
    {
        const auto& box = m_StateMap.Cards[card];
        handle = canSend(card) && (mouse.x > box.Max.x-27*scale || ImGui::GetIO().KeyAlt);
        if (handle && ImGui::IsMouseClicked(0) && !ImGui::IsAnyItemActive())
        {
            ImGui::FocusWindow(ImGui::GetCurrentWindow());
            ImGui::SetActiveID(ImGui::GetID("##stateAction"),ImGui::GetCurrentWindow());
            m_ArrowSource = states[card].ID;
        }
        else if (!handle && ImGui::IsMouseDoubleClicked(0)) OpenState(unsigned(card));
    }
    if (ImGui::GetActiveID()==ImGui::GetID("##stateAction"))
    {
        ImGui::KeepAliveID(ImGui::GetActiveID());
        if (!ImGui::IsMouseDown(0)) ImGui::ClearActiveID();
    }
    bool destination = false;
    if (!m_ArrowSource.empty())
    {
        auto from = std::find_if(states.begin(),states.end(),[&](const auto& s){return s.ID==m_ArrowSource;});
        if (from == states.end()) m_ArrowSource.clear();
        else
        {
            const auto index = unsigned(from-states.begin());
            destination = card>=0 && unsigned(card)!=index && canSend(index) &&
                (m_Draft.LocomotionRoles.empty() || m_Draft.GroundRole(card));
            const auto& source = m_StateMap.Cards[index];
            const auto start = source.Boundary(source.Center(),mouse);
            const auto tip = destination ? m_StateMap.Cards[card].Boundary(mouse,start) : mouse;
            ink->AddLine(start,tip,destination ? mint : gold,2*pixel);
            Arrowhead(ink,start,tip,destination ? mint : gold,11*pixel);
            if (!ImGui::IsMouseDown(0))
            {
                m_ArrowSource.clear();
                if (destination && ImGui::IsMouseReleased(0)) BeginTransition(index,unsigned(card));
            }
        }
    }
    for (unsigned i=0; i<states.size(); ++i)
    {
        const auto& state = states[i];
        if (!visible(state)) continue;
        const auto id = ed::NodeId(CanvasID('n',state.ID));
        const auto& box = m_StateMap.Cards[i];
        const bool hovered = card==int(i) && !m_Moving && m_ArrowSource.empty() && !HasRuleDraft();
        const bool endpoint = highlight>=0 && (edges[highlight].From==i || edges[highlight].To==i);
        const bool active = activity.Source && activity.Source->ID==state.ID;
        const bool incoming = activity.Destination && activity.Destination->ID==state.ID;
        const bool draftEnd = m_RuleDraft && (m_RuleDraft->From==i || m_RuleDraft->To==i);
        const bool selectedEnd = selected>=0 && (edges[selected].From==i || edges[selected].To==i);
        const bool picked = ed::IsNodeSelected(id);
        const auto accent = draftEnd || selectedEnd || picked ? gold : endpoint ? white :
            (destination && card==int(i)) || incoming || active ? mint : IM_COL32(70,75,78,255);
        const auto* body = m_Draft.Poses ? &m_Draft.Poses->States.at(state.ID) : nullptr;
        const bool simple = !body || (body->Nodes.size()==2 && body->Wires.size()==1 &&
            std::any_of(body->Nodes.begin(),body->Nodes.end(),[&](const auto& n){ return n.Op==PoseOp::Player && n.Binding==state.ID; }));
        const auto tint = state.HasBlend() ? IM_COL32(66,95,78,255) : simple ?
            IM_COL32(33,88,122,255) : IM_COL32(93,76,113,255);
        ed::PushStyleColor(ed::StyleColor_NodeBg,ImGui::ColorConvertU32ToFloat4(tint));
        ed::PushStyleColor(ed::StyleColor_NodeBorder,ImGui::ColorConvertU32ToFloat4(accent));
        ed::PushStyleVar(ed::StyleVar_NodeBorderWidth,(draftEnd || selectedEnd || picked || destination || active || incoming) ? 1.6f*pixel : pixel);
        ed::BeginNode(id);
        const auto p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(cardSize);
        auto* draw = ImGui::GetWindowDrawList();
        const float center = box.Center().y, right = box.Max.x;
        const float contribution = activity.Contribution(state.ID);
        if (activity.Destination && (active || incoming))
        {
            const ImVec2 a{p.x+6*scale,box.Max.y-4*scale};
            const float track = cardSize.x-12*scale;
            draw->AddLine(a,{a.x+track,a.y},shadow,2.5f*pixel);
            draw->AddLine(a,{a.x+track*contribution,a.y},mint,2.5f*pixel);
        }
        const bool entry = i==m_Draft.Entry;
        const bool showHandle = hovered && canSend(i);
        const auto dark = IM_COL32(20,24,27,255);
        const ImVec2 dot{p.x+20*scale,center};
        GraphUI::ActivityDot(draw,dot,9.f*scale,contribution);
        const float labelSize = std::clamp(17.f*pixel,22.f*scale,30.f*scale);
        ImFont* bold = ImGui::GetIO().Fonts->Fonts[0];
        const auto* name = state.Name.empty() ? "Untitled" : state.Name.c_str();
        const float width = bold->CalcTextSizeA(labelSize,FLT_MAX,0,name).x;
        const float left = p.x+37*scale;
        const float limit = right-(showHandle ? 30.f : 9.f)*scale;
        const bool showEntry = entry && limit-left>=width+82*scale && pixel<1.5f*scale;
        const float end = std::min(left+width+19*scale,limit);
        draw->AddRectFilled({left,center-14.5f*scale},{end,center+14.5f*scale},dark,4*scale);
        const ImVec4 clip{left,p.y,end-4*scale,box.Max.y};
        draw->AddText(bold,labelSize,{left+8*scale,center-labelSize*.5f},white,name,nullptr,0,&clip);
        if (showEntry) draw->AddText(ImGui::GetFont(),20*scale,{end+9*scale,center-10*scale},white,"(entry)");
        else if (entry)
            draw->AddTriangleFilled({p.x+2*scale,center-5*scale},{p.x+9*scale,center},{p.x+2*scale,center+5*scale},white);
        if (showHandle)
        {
            const auto c = handle ? gold : white;
            const float x = right-15*scale;
            draw->AddCircleFilled({x,center},11*scale,dark);
            draw->AddLine({x-6*scale,center},{x+6*scale,center},c,1.7f*scale);
            Arrowhead(draw,{x-6*scale,center},{x+6*scale,center},c,7*scale);
        }
        ed::EndNode();
        ed::PopStyleVar();
        ed::PopStyleColor(2);
    }
    ed::Suspend();
    if (m_HoveredTransition>=0 && !ImGui::IsMouseDown(0))
    {
        const auto& edge = edges[m_HoveredTransition];
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize()*27);
        ImGui::Text("%s to %s",states[edge.From].Name.c_str(),states[edge.To].Name.c_str());
        ImGui::TextUnformatted(TransitionSummary(edge).c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    else if (card>=0 && !handle && m_ArrowSource.empty() && (ImGui::GetFontSize()<10.f*pixel || ImGui::CalcTextSize(states[card].Name.c_str()).x>99*scale))
        ImGui::SetTooltip("%s%s · Open with a double click",unsigned(card)==m_Draft.Entry ? "Entry · " : "",states[card].Name.c_str());
    else if (handle && m_ArrowSource.empty()) ImGui::SetTooltip("Drag to another state, or Alt/Option-drag anywhere on this card.");
    else if (card>=0 && !m_ArrowSource.empty() && !destination && states[card].ID == m_ArrowSource)
        ImGui::SetTooltip("Drag to a different state");
    if (keys && !HasRuleDraft() && ImGui::IsKeyPressed(ImGuiKey_M,false) && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeySuper && !m_SelectedState.empty())
    {
        m_ContextState = m_SelectedState;
        ImGui::OpenPopup("State commands");
    }
    changed |= StateMenu(canEdit,card,m_AddNode ? ed::ScreenToCanvas(area.GetCenter()) : mouse);
    ed::Resume();
    if (!changed && canEdit && keys && selected >= 0 && !ImGui::GetIO().KeyAlt &&
        (ImGui::IsKeyPressed(ImGuiKey_Delete,false) || ImGui::IsKeyPressed(ImGuiKey_Backspace,false)))
        changed |= DeleteTransition(unsigned(selected));
    if (canEdit && ed::BeginShortcut())
    {
        if (ed::AcceptCopy()) CopySelection();
        if (ed::AcceptDuplicate()) { CopySelection(); changed |= PasteStates(); }
        if (ed::AcceptPaste()) changed |= PasteStates();
    }
    if (canEdit) ed::EndShortcut();
    if (canEdit && ed::BeginDelete())
    {
        ed::NodeId node;
        while (ed::QueryDeletedNode(&node))
        {
            const auto found = std::find_if(states.begin(),states.end(),
                [&](const auto& state){return ed::NodeId(CanvasID('n',state.ID)) == node;});
            if (selected >= 0 || found == states.end() || !m_Draft.LocomotionRoles.empty() || states.size() <= 1)
            { ed::RejectDeletedItem(); continue; }
            m_SelectedState = found->ID;
            if (RemoveState()) { ed::AcceptDeletedItem(false); changed = true; }
            else ed::RejectDeletedItem();
        }
    }
    if (canEdit) ed::EndDelete();
    m_InspectorFocus = inspectorID();
    if ((first && !restoreView) || m_FrameGraph)
    {
        // Keep small machines at reading size. Include the full authored
        // geometry on a crowded map; framing must preserve current selection.
        std::vector<ed::NodeId> selectedNodes(ed::GetSelectedObjectCount());
        const int selectedCount = ed::GetSelectedNodes(selectedNodes.data(),int(selectedNodes.size()));
        ImRect bounds(FLT_MAX,FLT_MAX,-FLT_MAX,-FLT_MAX);
        for (unsigned i=0; i<m_StateMap.Cards.size() && i<states.size(); ++i)
        {
            const auto& box = m_StateMap.Cards[i];
            if (!box.Visible()) continue;
            bounds.Add(box.Min);
            bounds.Add(box.Max);
            ed::SelectNode(CanvasID('n',states[i].ID),true);
        }
        const bool fit = bounds.GetWidth()>size.x*.9f || bounds.GetHeight()>(size.y-inset)*.84f;
        ed::NavigateToSelection(fit,0);
        ed::ClearSelection();
        for (int i=0; i<selectedCount; ++i) ed::SelectNode(selectedNodes[i],true);
        m_FrameGraph = false;
    }
    if (frameSelected) ed::NavigateToSelection(false,0);
    ImGui::PushStyleColor(ImGuiCol_Border,0u);
    ed::End();
    ImGui::PopStyleColor();
    if (canEdit && !changed && ImGui::BeginDragDropTargetCustom(area,ImGui::GetID("##clip-drop")))
    {
        if (const auto* payload = ImGui::AcceptDragDropPayload("HZ_GRAPH_CLIP",ImGuiDragDropFlags_AcceptBeforeDelivery);
            payload && payload->DataSize == sizeof(m_Identity) &&
            std::memcmp(payload->Data,&m_Identity,sizeof(m_Identity)) == 0)
        {
            const auto pos = ed::ScreenToCanvas(ImGui::GetMousePos());
            const int target = m_StateMap.At(pos);
            const bool pair = !m_ClipPair.second.empty();
            if (target>=0)
            {
                if (pair) ImGui::SetTooltip("Drop both clips on empty space to create a blend.");
                else if (payload->IsDelivery()) changed |= DropStateClip({},target);
                else ImGui::SetTooltip("Replace the take in %s",states[target].Name.c_str());
            }
            else if (payload->IsDelivery())
            {
                const glm::vec2 at{pos.x-cardSize.x*.5f,pos.y-cardSize.y*.5f};
                const auto collides = [&](const auto& b) {
                    return b.Visible() && at.x < b.Max.x && at.y < b.Max.y &&
                           at.x+cardSize.x > b.Min.x && at.y+cardSize.y > b.Min.y;
                };
                if (std::any_of(m_StateMap.Cards.begin(),m_StateMap.Cards.end(),collides))
                    m_Error = "Leave space for the new state beside the existing cards.";
                else if (pair)
                {
                    RequestBlendCreation(m_ClipPair.first,m_ClipPair.second,at);
                }
                else changed |= DropStateClip(at);
            }
        }
        ImGui::EndDragDropTarget();
    }
    // Check actual projected bounds. A short detached window or a custom
    // pan can place a card under the optional instructions.
    const ImRect hint(origin,{origin.x+375*scale, origin.y+88*scale});
    m_StateHintFits=std::none_of(m_StateMap.Cards.begin(),m_StateMap.Cards.end(),[&](const auto& box) {
        return box.Visible() && hint.Overlaps(ImRect(ed::CanvasToScreen(box.Min),ed::CanvasToScreen(box.Max)));
    });
    ed::SetCurrentEditor(nullptr);
    return changed;
}
}
