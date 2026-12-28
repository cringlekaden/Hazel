#include "SkeletalGraphPanel.h"
#include "GraphUI.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Core/UUID.h"
#include "Hazel/Debug/Instrumentor.h"
#include <imgui_internal.h>
#include <imgui_node_editor.h>

namespace Hazel
{
namespace ed = ax::NodeEditor;
namespace
{
ImU32 PinColor(PoseType type)
{
    switch (type)
    {
        case PoseType::Pose: return GraphUI::Pose;
        case PoseType::Boolean: return GraphUI::Boolean;
        case PoseType::Integer: return IM_COL32(101,178,230,255);
        case PoseType::Trigger: return IM_COL32(255,178,87,255);
        case PoseType::Target: return IM_COL32(197,161,245,255);
        default: return GraphUI::Number;
    }
}

ImU32 PoseTint(const PoseNode& node)
{
    switch (node.Op)
    {
        case PoseOp::Output: return GraphUI::Output;
        case PoseOp::Machine: return IM_COL32(114,85,49,255);
        case PoseOp::Feet:
        case PoseOp::Reach: return IM_COL32(92,73,113,255);
        case PoseOp::Input:
        case PoseOp::Constant: return node.ValueType == PoseType::Boolean ? GraphUI::Output : GraphUI::Input;
        case PoseOp::Player: return IM_COL32(35,85,66,255);
        default: return IM_COL32(106,103,39,255);
    }
}

// Keep the first row of every operation on a common baseline. Additional
// inputs extend the body downwards, including when a live sample changes.
ImVec2 PoseSize(PoseOp op, bool finalChain)
{
    switch (op)
    {
        case PoseOp::Output: return {144,82};
        case PoseOp::Input: return {finalChain ? 202.f : 156.f,82};
        case PoseOp::Machine: return {202,82};
        case PoseOp::Feet: return {208,116};
        case PoseOp::Player: return {255,150};
        case PoseOp::Constant: return {184,116};
        default: return {237,48.f+34.f*float(PoseInputs(op).size())};
    }
}

const char* LinkIssue(const PoseNode& from, const PoseNode& to, PoseType type)
{
    if (&from == &to) return "Choose another node.";
    if (from.Op == PoseOp::Output || PoseOutput(from) != type) return "These pins have different types.";
    if (IsPostContact(from.Op) && !IsPostContact(to.Op) && to.Op != PoseOp::Output)
        return "Connect a final adjustment to Output or another final adjustment.";
    return nullptr;
}

// The compiler diagnoses cycles on load. Reject them at the gesture boundary
// too, before an existing connection could be replaced.
bool WouldCycle(const PoseSubgraph& graph, const PoseNode& from, const PoseNode& to)
{
    if (PoseInputs(from.Op).empty() || to.Op==PoseOp::Output) return false;
    std::vector<std::string_view> pending{from.ID};
    std::set<std::string_view> visited;
    while (!pending.empty())
    {
        const auto id = pending.back();
        pending.pop_back();
        if (!visited.insert(id).second) continue;
        for (const auto& w : graph.Wires)
            if (w.Destination==id)
            {
                if (w.Source==to.ID) return true;
                pending.push_back(w.Source);
            }
    }
    return false;
}

std::string NewID(const char* prefix) { return prefix + std::to_string(uint64_t(UUID())); }
}

void SkeletalGraphPanel::ArrangePoseGraph(const PoseSubgraph& graph)
{
    // Longest path to the sink gives each producer a column to the left of every
    // consumer. Cyclic drafts and disconnected work stay available below the flow.
    std::map<std::string,int> column;
    for (const auto& node : graph.Nodes) column[node.ID] = node.Op==PoseOp::Output ? 0 : -1;
    for (size_t pass=0;pass<graph.Nodes.size();++pass)
    {
        bool moved = false;
        for (const auto& wire : graph.Wires)
        {
            auto source = column.find(wire.Source), destination = column.find(wire.Destination);
            if (source==column.end() || destination==column.end() || destination->second<0) continue;
            if (source->second <= destination->second)
            { source->second = destination->second+1; moved = true; }
        }
        if (!moved) break;
        if (pass+1 == graph.Nodes.size()) { m_Error = "Repair the cycle before arranging the graph."; return; }
    }
    const auto prefix = "@pose/"+std::to_string(m_Scope.size())+"/"+m_Scope+"/";
    std::map<int,std::vector<const PoseNode*>> layers;
    for (const auto& n : graph.Nodes) layers[column[n.ID]].push_back(&n);
    // Measure each column independently. Feeders of later ports stack
    // below the first pose wire, in the same order as the schema.
    float x = 0, bottom = 0;
    const float scale = ImGui::GetFontSize()/18.f;
    std::map<std::string,float> rows;
    for (const auto& [depth,layer] : layers)
    {
        if (depth<0) continue;
        auto nodes = layer;
        auto order = [&](const PoseNode* node) {
            float sum = 0;
            int count = 0;
            for (const auto& w : graph.Wires)
                if (w.Source==node->ID && rows.count(w.Destination))
                {
                    const auto& targets = layers.at(column.at(w.Destination));
                    const auto target = std::find_if(targets.begin(),targets.end(),[&](auto n){ return n->ID==w.Destination; });
                    const auto& ports = PoseInputs((*target)->Op);
                    const auto port = std::find_if(ports.begin(),ports.end(),[&](const auto& p){ return w.Port==p.Key; });
                    sum += rows.at(w.Destination)+34.f*scale*float(port-ports.begin());
                    ++count;
                }
            return count ? sum/count : 0.f;
        };
        std::stable_sort(nodes.begin(),nodes.end(),[&](auto a,auto b){return order(a)<order(b);});
        float width = 0, y = 0;
        for (const auto* n : nodes)
            width = std::max(width,ed::GetNodeSize(CanvasID('N',prefix+n->ID)).x);
        x -= width+100.f*scale;
        for (const auto* n : nodes)
        {
            rows[n->ID] = y;
            m_StatePositions[prefix+n->ID] = glm::floor(glm::vec2(x,y));
            y += ed::GetNodeSize(CanvasID('N',prefix+n->ID)).y+35.f*scale;
        }
        bottom = std::max(bottom,y);
    }
    int orphan = 0;
    for (const auto* n : layers[-1])
    {
        m_StatePositions[prefix+n->ID] = glm::floor(glm::vec2(x+300.f*scale*float(orphan%4),bottom+float(orphan/4)*235.f*scale));
        ++orphan;
    }
    m_PosePlaced.clear();
    m_LayoutEdit = m_LayoutDirty = true;
    m_FitFrames = 3;
}

void SkeletalGraphPanel::ConnectFinalReach(PoseSubgraph& graph, const std::string& id)
{
    const auto sink = std::find_if(graph.Nodes.begin(),graph.Nodes.end(),[](const auto& n){return n.Op == PoseOp::Output;});
    if (sink == graph.Nodes.end()) return;
    auto final = std::find_if(graph.Wires.begin(),graph.Wires.end(),[&](const auto& w){return w.Destination == sink->ID && w.Port == "Pose";});
    if (final == graph.Wires.end()) graph.Wires.push_back({NewID("wire-"),id,sink->ID,"Pose"});
    else
    {
        const auto prior = std::exchange(final->Source,id);
        graph.Wires.push_back({NewID("wire-"),prior,id,"Pose"});
    }
    const auto added=std::find_if(graph.Nodes.begin(),graph.Nodes.end(),[&](const auto& n){return n.ID==id;});
    if (added!=graph.Nodes.end() && added->Op==PoseOp::Feet)
    {
        if (!m_Draft.Feet) m_Draft.Feet.emplace();
    }
    else if (!m_Draft.Reach) m_Draft.Reach.emplace().Space = ReachSpace::Model;
}

void SkeletalGraphPanel::RemoveFinalReach(PoseSubgraph& graph, const std::string& id)
{
    const auto input = std::find_if(graph.Wires.begin(),graph.Wires.end(),[&](const auto& w){return w.Destination==id && w.Port=="Pose";});
    if (input != graph.Wires.end())
        for (auto& wire : graph.Wires) if (wire.Source == id) wire.Source = input->Source;
    graph.Wires.erase(std::remove_if(graph.Wires.begin(),graph.Wires.end(),[&](const auto& w){return w.Source==id || w.Destination==id;}),graph.Wires.end());
    auto removed=std::find_if(graph.Nodes.begin(),graph.Nodes.end(),[&](const auto& n){return n.ID==id;});
    if (removed!=graph.Nodes.end() && removed->Op==PoseOp::Feet) m_Draft.Feet.reset();
    else m_Draft.Reach.reset();
}

bool SkeletalGraphPanel::AddOrRevealFeet()
{
    auto& root = m_Draft.Poses->Root;
    auto found = std::find_if(root.Nodes.begin(), root.Nodes.end(), [](const auto& n) { return n.Op == PoseOp::Feet; });
    const bool add = found == root.Nodes.end();
    if (add)
    {
        auto sink = std::find_if(root.Nodes.begin(), root.Nodes.end(), [](const auto& n) { return n.Op == PoseOp::Output; });
        if (sink == root.Nodes.end() || root.Nodes.size() >= 512 || root.Wires.size() >= 2048)
        {
            m_Error = "Foot Placement needs an Output Pose and space for one node and one wire.";
            return false;
        }
        const auto key = "@pose/0//" + sink->ID;
        glm::vec2 position = m_StatePositions.count(key) ? m_StatePositions.at(key) : glm::vec2(610, 0);
        position.x -= 310;
        for (size_t i = 0; i <= root.Nodes.size(); ++i)
        {
            const bool occupied = std::any_of(root.Nodes.begin(), root.Nodes.end(), [&](const auto& n) {
                const auto at = m_StatePositions.find("@pose/0//" + n.ID);
                const auto p = at == m_StatePositions.end() ? glm::vec2(0) : at->second;
                return std::abs(p.x - position.x) < 220 && std::abs(p.y - position.y) < 160;
            });
            if (!occupied) break;
            position.y += 180;
        }
        root.Nodes.push_back({NewID("node-"), PoseOp::Feet, {}, PoseType::Pose, {}});
        found = std::prev(root.Nodes.end());
        m_StatePositions["@pose/0//" + found->ID] = position;
        ConnectFinalReach(root, found->ID);
    }
    m_StateMachine = m_EditingBlend = m_AddNode = false;
    m_Scope.clear();
    m_InspectNode = found->ID;
    m_Tool = Tool::Selection;
    m_RevealNode = !add;
    if (add) m_FrameGraph = true;
    return add;
}

bool SkeletalGraphPanel::ConnectPose(PoseSubgraph& graph, const std::string& source,
                                     const std::string& destination, const std::string& port)
{
    const auto find = [&](const auto& id) {
        return std::find_if(graph.Nodes.begin(), graph.Nodes.end(), [&](const auto& n) { return n.ID == id; });
    };
    const auto from = find(source), to = find(destination);
    if (from == graph.Nodes.end() || to == graph.Nodes.end()) return false;
    const auto& pins = PoseInputs(to->Op);
    const auto pin = std::find_if(pins.begin(),pins.end(),[&](const auto& p){ return p.Key==port; });
    if (pin==pins.end() || LinkIssue(*from,*to,pin->Type) || WouldCycle(graph,*from,*to)) return false;
    auto wire = std::find_if(graph.Wires.begin(), graph.Wires.end(), [&](const auto& w) {
        return w.Destination == destination && w.Port == port;
    });
    if (wire == graph.Wires.end())
    {
        if (graph.Wires.size() >= 2048) return false;
        graph.Wires.push_back({NewID("wire-"), source, destination, port});
    }
    else
    {
        if (wire->Source == source) return false;
        wire->Source = source;
    }
    return true;
}

std::string SkeletalGraphPanel::PoseLabel(const PoseSubgraph& graph, const PoseNode& node) const
{
    std::string label = PoseOpName(node.Op);
    if (!node.Binding.empty())
    {
        const auto state = std::find_if(m_Draft.States.begin(), m_Draft.States.end(),
            [&](const auto& s) { return s.ID == node.Binding; });
        label += " · " + (node.Op == PoseOp::Input || state == m_Draft.States.end() ? node.Binding : state->Name);
    }
    if (std::count_if(graph.Nodes.begin(), graph.Nodes.end(), [&](const auto& n) {
            return n.Op == node.Op && n.Binding == node.Binding;
        }) > 1)
        label += " #" + std::to_string(&node - graph.Nodes.data() + 1);
    return label;
}

void SkeletalGraphPanel::SelectPoseNode(PoseSubgraph& graph)
{
    const auto selected = std::find_if(graph.Nodes.begin(), graph.Nodes.end(),
        [&](const auto& n) { return n.ID == m_InspectNode; });
    const auto label = selected == graph.Nodes.end() ? "Choose a node" : PoseLabel(graph, *selected);
    ImGui::SetNextItemWidth(-1);
    if (!ImGui::BeginCombo("##SelectNode", label.c_str())) return;
    for (const auto& node : graph.Nodes)
    {
        ImGui::PushID(node.ID.c_str());
        if (ImGui::Selectable(PoseLabel(graph, node).c_str(), m_InspectNode == node.ID))
        {
            m_InspectNode = node.ID;
            if (node.Op == PoseOp::Player || node.Op == PoseOp::Linear || node.Op == PoseOp::Directional)
                m_SelectedState = node.Binding;
            m_RevealNode = true;
        }
        ImGui::PopID();
    }
    ImGui::EndCombo();
}

bool SkeletalGraphPanel::DrawPoseConnections(PoseSubgraph& graph, const PoseNode& node)
{
    bool changed = false;
    if (node.Op != PoseOp::Output && ImGui::Button("Connect to..."))
        ImGui::OpenPopup("Destinations");
    if (ImGui::BeginPopup("Destinations"))
    {
        bool any = false;
        for (const auto& dest : graph.Nodes)
        {
            if (&dest == &node || (IsPostContact(node.Op) && !IsPostContact(dest.Op) && dest.Op != PoseOp::Output)) continue;
            for (const auto& port : PoseInputs(dest.Op))
            {
                if (port.Type != PoseOutput(node) || WouldCycle(graph,node,dest)) continue;
                any = true;
                const auto wire = std::find_if(graph.Wires.begin(), graph.Wires.end(), [&](const auto& w) {
                    return w.Destination == dest.ID && w.Port == port.Key;
                });
                const bool current = wire != graph.Wires.end() && wire->Source == node.ID;
                auto label = PoseLabel(graph, dest) + " / " + port.Key;
                if (!current && wire != graph.Wires.end()) label += " (replace)";
                ImGui::PushID(dest.ID.c_str());
                if (ImGui::Selectable(label.c_str(), current))
                    changed |= ConnectPose(graph, node.ID, dest.ID, port.Key);
                ImGui::PopID();
            }
        }
        if (!any) ImGui::TextDisabled("No compatible pins");
        ImGui::EndPopup();
    }
    for (const auto& pin : PoseInputs(node.Op))
    {
        const auto wire = std::find_if(graph.Wires.begin(), graph.Wires.end(), [&](const auto& w) {
            return w.Destination == node.ID && w.Port == pin.Key;
        });
        if (wire == graph.Wires.end())
        {
            if (pin.Type == PoseType::Pose && node.Op != PoseOp::Feet)
                ImGui::TextWrapped("%s needs a pose. Select a source node and choose Connect to...", pin.Key);
            continue;
        }
        const auto src = std::find_if(graph.Nodes.begin(), graph.Nodes.end(), [&](const auto& n) { return n.ID == wire->Source; });
        if (src == graph.Nodes.end()) continue;
        ImGui::TextWrapped("%s · %s", pin.Key, PoseLabel(graph, *src).c_str());
        ImGui::PushID(pin.Key);
        if (ImGui::SmallButton("Disconnect"))
        {
            graph.Wires.erase(wire);
            changed = true;
        }
        ImGui::PopID();
    }
    return changed;
}

bool SkeletalGraphPanel::DrawPoseCanvas(const SkeletalGraphPlayback* live, bool editable, const Ref<const MeshAsset>& mesh)
{
    HZ_PROFILE_SCOPE("Animation pose canvas");
    auto& poses = *m_Draft.Poses;
    if (!m_Scope.empty() && !poses.States.count(m_Scope)) m_Scope.clear();
    auto& graph = m_Scope.empty() ? poses.Root : poses.States.at(m_Scope);
    const bool first = !m_PoseCanvas || m_CanvasScope != m_Scope;
    if (first)
    {
        ed::Config config;
        auto& view = m_PoseViews[m_Scope];
        if (!view.Canvas)
        {
            view.File = ViewSettingsPath("pose/"+m_Scope);
            const bool restored = !view.File.empty() && std::filesystem::is_regular_file(view.File);
            config.SettingsFile = view.File.empty() ? nullptr : view.File.c_str();
            config.CanvasSizeMode = ed::CanvasSizeMode::CenterOnly;
            view.Canvas.reset(ed::CreateEditor(&config),ed::DestroyEditor);
            m_FitFrames = restored ? 0 : 3;
        }
        else m_FitFrames = 0;
        m_PoseCanvas = view.Canvas;
        m_CanvasScope = m_Scope;
        m_PosePlaced.clear();
        m_FromPort.reset();
    }
    ed::SetCurrentEditor(m_PoseCanvas.get());
    if (first)
    {
        auto& style = ed::GetStyle();
        style.NodePadding = {0,0,0,0};
        style.NodeRounding = 5;
        style.NodeBorderWidth = 0;
        style.HoveredNodeBorderWidth = 1.5f;
        style.SelectedNodeBorderWidth = 1.5f;
        style.HoverNodeBorderOffset = style.SelectedNodeBorderOffset = 1;
        style.LinkStrength = 60;
        style.Colors[ed::StyleColor_Bg] = style.Colors[ed::StyleColor_Grid] = {0,0,0,0};
        style.Colors[ed::StyleColor_NodeBg] = style.Colors[ed::StyleColor_NodeBorder] = {0,0,0,0};
        style.Colors[ed::StyleColor_HovNodeBorder] = {.52f,.82f,.77f,1};
        style.Colors[ed::StyleColor_SelNodeBorder] = ImGui::ColorConvertU32ToFloat4(GraphUI::Gold);
    }
    bool changed = false;
    const auto topLeft = ImGui::GetCursorScreenPos();
    const auto room = ImGui::GetContentRegionAvail();
    const float scale = ImGui::GetFontSize()/18.f;
    const bool finalChain = std::any_of(graph.Nodes.begin(),graph.Nodes.end(),[](const auto& n){return IsPostContact(n.Op);});
    const auto axes = ed::CanvasToScreen({0,0});
    GraphUI::Grid(topLeft,{topLeft.x+room.x,topLeft.y+room.y},48.f/ed::GetCurrentZoom(),{axes.x-topLeft.x,axes.y-topLeft.y});
    // Leave room for the breadcrumb above tall pose chains and their secondary inputs.
    const float inset = finalChain ? std::clamp(room.y-350*scale,0.f,74*scale) : 0;
    const ImVec2 origin{topLeft.x,topLeft.y+inset}, size{room.x,room.y-inset};
    ImGui::SetCursorScreenPos(origin);
    const auto* drag = editable ? ImGui::GetDragDropPayload() : nullptr;
    if (drag && (drag->DataSize!=sizeof(m_Identity) || std::memcmp(drag->Data,&m_Identity,sizeof(m_Identity)))) drag = nullptr;
    const auto* source = drag && drag->IsDataType("HZ_GRAPH_INPUT") ? BlendAuthoring::Parameter(m_Draft,m_DragInput) : nullptr;
    const bool clipDrag = drag && drag->IsDataType("HZ_GRAPH_CLIP");
    bool openSelection = false, chooseClip = false;
    const char* feedback = nullptr;
    ed::Begin("Pose canvas",{std::max(1.f,size.x),std::max(1.f,size.y)});
    ed::EnableShortcuts(m_Focused && !ImGui::GetIO().WantTextInput);
    struct Endpoint { ed::PinId ID; size_t Node; std::string Key; PoseType Type; bool Output, Active; };
    std::vector<Endpoint> endpoints;
    std::optional<size_t> hovered, dropPort;
    auto layoutKey = [&](const std::string& id) {return "@pose/"+std::to_string(m_Scope.size())+"/"+m_Scope+"/"+id;};
    auto nodeID = [&](const std::string& id){ return CanvasID('N',layoutKey(id)); };
    auto pinID = [&](const std::string& id, const std::string& pin){return CanvasID('P',layoutKey(id)+"/"+pin);};
    const auto draggedNode = m_FromPort ? std::find_if(graph.Nodes.begin(),graph.Nodes.end(),[&](const auto& n){
        return n.ID==m_FromPort->Node;
    }) : graph.Nodes.end();
    unsigned inputRow = 0;
    for (size_t i = 0; i < graph.Nodes.size(); ++i)
    {
        auto& n = graph.Nodes[i];
        const ed::NodeId id(nodeID(n.ID));
        auto [at,inserted] = m_StatePositions.try_emplace(layoutKey(n.ID));
        if (inserted)
        {
            // Only supply initial positions. Existing project layouts remain authoritative.
            if (n.Op == PoseOp::Output) at->second = {m_Scope.empty() ? 610.f : 340.f,0};
            else if (IsPostContact(n.Op)) at->second = {300,0};
            else if (n.Op == PoseOp::Input)
                at->second = {finalChain ? 0.f : -270.f,117.f*float(inputRow+(finalChain ? 1 : 0))};
            else at->second = {0,0};
            m_Baseline.Positions.try_emplace(at->first, at->second);
        }
        if (n.Op == PoseOp::Input) ++inputRow;
        if (m_PosePlaced.insert(id.Get()).second) ed::SetNodePosition(id,{at->second.x,at->second.y});
        auto active = live ? live->InspectNode(m_Scope,n.ID) : std::nullopt;
        const auto type = PoseOutput(n);
        const bool blend = n.Op==PoseOp::Linear || n.Op==PoseOp::Directional;
        auto motion = std::find_if(m_Draft.States.begin(),m_Draft.States.end(),[&](const auto& s){return s.ID==n.Binding;});
        ed::BeginNode(id);
        ImGui::PushID(n.ID.c_str());
        const auto top = ImGui::GetCursorScreenPos();
        const auto dim = PoseSize(n.Op,finalChain);
        auto point = [&](float x,float y) { return ImVec2(top.x+x*scale,top.y+y*scale); };
        auto place = [&](float x,float y) { ImGui::SetCursorScreenPos(point(x,y)); };
        const auto end = point(dim.x,dim.y);
        const bool underMouse = ImRect(top,end).Contains(ImGui::GetMousePos());
        if (underMouse) { hovered = i; dropPort.reset(); }
        auto* draw = ImGui::GetWindowDrawList();
        const auto text = ImGui::GetColorU32(ImGuiCol_Text);
        GraphUI::Card(top,end,n.Op==PoseOp::Output ? "Output" : PoseOpName(n.Op),PoseTint(n),false,scale);
        ImGui::Dummy({dim.x*scale,dim.y*scale});
        auto pin = [&](bool output, const char* key, PoseType pinType, float y, bool wired) {
            const ed::PinId port(pinID(n.ID,key));
            const ImVec2 center = point(output ? dim.x-14 : 14,y);
            const auto ink = PinColor(pinType);
            const bool hint = !output && source && PoseType(source->Type)==pinType;
            bool compatible = hint;
            if (draggedNode!=graph.Nodes.end() && output!=m_FromPort->Output && m_FromPort->Type==pinType)
                compatible = !(output ? LinkIssue(n,*draggedNode,pinType) : LinkIssue(*draggedNode,n,pinType));
            if (compatible) draw->AddCircle(center,10*scale,ink,0,1.5f);
            const float x = output ? dim.x-26 : 2;
            place(x,y-13);
            ed::BeginPin(port,output ? ed::PinKind::Output : ed::PinKind::Input);
            ImGui::Dummy({24*scale,26*scale});
            // Start the curve at the card edge. The stub under the pin is
            // visible even where the opaque card occludes the link channel.
            const auto edge = point(output ? dim.x : 0,y);
            ed::PinPivotRect(edge,edge);
            if (wired) draw->AddLine(center,edge,ink,2.3f);
            GraphUI::Pin(center,ink,wired,scale);
            ed::EndPin();
            // A shared source can feed both sides of a mixer. Only the
            // evaluated destination pin identifies the contributing branch.
            bool flowing=active.has_value();
            if (flowing && !output && (n.Op==PoseOp::Blend || n.Op==PoseOp::Conditional))
            {
                const std::string_view portName=key;
                if (portName=="A" || portName=="False") flowing=active->Value<1;
                if (portName=="B" || portName=="True") flowing=active->Value>0;
            }
            endpoints.push_back({port,i,key,pinType,output,flowing});
            if (!output && source && underMouse && ImRect(point(0,y-17),point(dim.x-30,y+17)).Contains(ImGui::GetMousePos()))
            {
                if (hint) dropPort = endpoints.size()-1;
                else feedback = "Drop onto a pin with the same type.";
            }
        };
        constexpr float line = 54;
        // Read the document for both directions. PinHadAnyLinks cannot
        // describe an output before BeginPin has made it live this frame.
        const bool used = n.Op!=PoseOp::Output && std::any_of(graph.Wires.begin(),graph.Wires.end(),
            [&](const auto& wire){ return wire.Source==n.ID; });
        if (n.Op != PoseOp::Output)
        {
            pin(true,"result",type,line,used);
            if (type==PoseType::Pose)
                draw->AddText(point(dim.x-31-ImGui::CalcTextSize("Pose").x/scale,line-9),text,"Pose");
        }
        if (n.Op == PoseOp::Input)
        {
            const auto* param = BlendAuthoring::Parameter(m_Draft,n.Binding);
            const char* label = param ? param->Label().c_str() : "Missing input";
            draw->PushClipRect(point(8,30),point(dim.x-30,dim.y),true);
            draw->AddText(point(14,line-9),text,label);
            draw->PopClipRect();
            if (underMouse && !drag && !m_FromPort && ImGui::CalcTextSize(label).x>(dim.x-44)*scale) feedback = label;
        }
        if (n.Op == PoseOp::Constant)
        {
            ImGui::BeginDisabled(!editable);
            place(14,line-12);
            ImGui::SetNextItemWidth(121*scale);
            const auto found = n.Defaults.find("Value");
            double v = found == n.Defaults.end() ? 0 : found->second;
            int kind = n.ValueType == PoseType::Boolean ? 1 : n.ValueType == PoseType::Integer ? 2 : 0;
            ImGui::BeginDisabled(used);
            if (ImGui::Combo("##kind",&kind,"Float\0Boolean\0Integer\0")) {
                n.ValueType = kind == 1 ? PoseType::Boolean : kind == 2 ? PoseType::Integer : PoseType::Float;
                n.Defaults["Value"] = v = 0; changed = true;
            }
            ImGui::EndDisabled();
            bool edited = false;
            place(14,line+22);
            ImGui::SetNextItemWidth(86*scale);
            if (n.ValueType == PoseType::Boolean) { bool b = v != 0; edited = ImGui::Checkbox("Value",&b); v = b; }
            else if (n.ValueType == PoseType::Integer) { int value = int(v); edited = ImGui::InputInt("Value",&value,0,0); v = value; }
            else edited = ImGui::InputDouble("Value",&v,0,0,"%.3g");
            if (edited && std::isfinite(v)) { n.Defaults["Value"] = v; changed = true; }
            ImGui::EndDisabled();
        }
        float row = n.Op==PoseOp::Player ? line+34 : line;
        for (const auto& port : PoseInputs(n.Op))
        {
            const bool wired = std::any_of(graph.Wires.begin(),graph.Wires.end(),[&](const auto& w){return w.Destination == n.ID && w.Port == port.Key;});
            pin(false,port.Key,port.Type,row,wired);
            draw->AddText(point(29,row-9),text,port.Key);
            if (!wired && port.Type != PoseType::Pose && port.Type != PoseType::Target)
            {
                place(blend ? 46 : 98,row-ImGui::GetFrameHeight()/(2*scale));
                ImGui::SetNextItemWidth((blend ? 51 : 68)*scale);
                ImGui::PushID(port.Key);
                ImGui::BeginDisabled(!editable);
                const auto found = n.Defaults.find(port.Key);
                double value = found == n.Defaults.end() ? port.Default : found->second;
                bool toggle = value != 0;
                const double low = 0, high = n.Op==PoseOp::Player ? 16 : 1;
                if (port.Type == PoseType::Boolean ? ImGui::Checkbox("##value",&toggle) :
                    ImGui::DragScalar("##value",ImGuiDataType_Double,&value,.01f,blend ? nullptr : &low,blend ? nullptr : &high,"%.2f",
                                      ImGuiSliderFlags_AlwaysClamp|ImGuiSliderFlags_NoRoundToFormat))
                {
                    if (std::isfinite(value))
                    {
                        n.Defaults[port.Key] = port.Type == PoseType::Boolean ? double(toggle) : value;
                        changed = true;
                    }
                }
                if (n.Op==PoseOp::Player && ImGui::IsItemHovered()) feedback = "Multiplies the motion rate.";
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            row += 34;
        }
        if (n.Op==PoseOp::Player && motion!=m_Draft.States.end())
        {
            if (underMouse && clipDrag) draw->AddRect(top,end,GraphUI::Gold,5,0,2);
            const auto* clip = mesh && motion->ClipMesh.empty() ? BlendAuthoring::Find(mesh->Geometry.Clips,motion->Clip) : nullptr;
            const char* label = clip ? clip->Animation->Info().Name.c_str() : motion->ClipMesh.empty() ? "Missing clip" : motion->Name.c_str();
            ImGui::BeginDisabled(!editable);
            place(14,line-12);
            if (ImGui::Button((std::string(label)+"###take").c_str(),{(dim.x-94)*scale,24*scale}))
            {
                m_InspectNode = n.ID;
                m_SelectedState = motion->ID;
                chooseClip = true;
            }
            place(177,line+54);
            const auto index = unsigned(motion-m_Draft.States.begin());
            ImGui::BeginDisabled(motion->Terminal || (m_Draft.HasAirborne() && index==m_Draft.Role(SkeletalGraph::Land)));
            changed |= ImGui::Checkbox("Loop",&motion->Loop);
            ImGui::EndDisabled();
            place(14,line+54);
            ImGui::SetNextItemWidth(80*scale);
            constexpr double start = 0, limit = 60;
            changed |= ImGui::DragScalar("Start (s)",ImGuiDataType_Double,&motion->Start,.01f,&start,&limit,"%.3f",ImGuiSliderFlags_AlwaysClamp);
            ImGui::EndDisabled();
        }
        if ((n.Op == PoseOp::Machine && m_Draft.Entry < m_Draft.States.size()) ||
            (blend && motion != m_Draft.States.end()))
        {
            const bool constant = blend && std::none_of(graph.Wires.begin(),graph.Wires.end(),
                [&](const auto& w){return w.Destination==n.ID && w.Port=="X";});
            place(blend ? (constant ? 104 : 70) : 13,line-12);
            if (ImGui::Button("Edit...",{(constant ? 56 : 67)*scale,24*scale}) || ed::GetDoubleClickedNode()==id)
            { m_InspectNode = n.ID; openSelection = true; }
        }
        if (active && !changed)
        {
            const auto mint = IM_COL32(124,224,188,255);
            if (type==PoseType::Pose)
                draw->AddCircleFilled(point(dim.x-14,14.5f),3.6f*scale,mint,12);
            if (n.Op==PoseOp::Player || n.Op==PoseOp::Machine || blend)
                draw->AddLine(point(5,dim.y-2),point(5+float(active->Phase)*(dim.x-10),dim.y-2),mint,2*scale);
            else if ((n.Op==PoseOp::Input && type!=PoseType::Target) || n.Op==PoseOp::Blend)
            {
                char value[32];
                std::snprintf(value,sizeof(value),type==PoseType::Integer ? "%.0f" : "%.5g",active->Value);
                const char* label=type==PoseType::Boolean ? (active->Value ? "true" : "false") :
                    type==PoseType::Trigger ? (active->Value ? "armed" : "idle") : value;
                const float x=dim.x-(n.Op==PoseOp::Blend ? 26 : 12)-ImGui::CalcTextSize(label).x/scale;
                if (x>(n.Op==PoseOp::Blend ? 147 : 60))
                    draw->AddText(point(x,5),IM_COL32(223,241,233,255),label);
            }
        }
        ImGui::PopID();
        ed::EndNode();
        const auto pos = ed::GetNodePosition(id);
        if (!m_RevealNode && ed::HasSelectionChanged() && ed::IsNodeSelected(id))
        { m_InspectNode = n.ID; m_Tool = Tool::Selection; }
        if (m_InspectNode==n.ID && (blend || n.Op==PoseOp::Player) && motion!=m_Draft.States.end())
            m_SelectedState = motion->ID;
        if (editable && (m_Moving || ImGui::IsMouseDragging(0)) && (pos.x != std::trunc(at->second.x) || pos.y != std::trunc(at->second.y)))
        { at->second = {pos.x,pos.y}; m_Moving = m_LayoutDirty = true; }
        else if (!editable) ed::SetNodePosition(id,{at->second.x,at->second.y});
    }
    if (ed::IsBackgroundClicked() && !m_RevealNode) m_InspectNode.clear();
    if (m_Moving && !ImGui::IsMouseDown(0)) { m_LayoutEdit = !changed; m_Moving = false; changed = true; }
    for (const auto& w : graph.Wires)
    {
        auto dest = std::find_if(endpoints.begin(),endpoints.end(),[&](const auto& p){
            return !p.Output && graph.Nodes[p.Node].ID == w.Destination && p.Key == w.Port;
        });
        if (dest == endpoints.end()) continue;
        const auto id = CanvasID('W',layoutKey(w.ID));
        const bool active = dest->Active && !changed && std::any_of(endpoints.begin(),endpoints.end(),[&](const auto& pin) {
            return pin.Output && pin.Active && graph.Nodes[pin.Node].ID==w.Source;
        });
        auto color = ImGui::ColorConvertU32ToFloat4(PinColor(dest->Type));
        if (live && !active && !changed) color.w*=.55f;
        ed::Link(id,pinID(w.Source,"result"),dest->ID,color,active ? 3.f : 2.3f);
    }
    bool portMenu = false, addFeetFromPose = false;
    if (ed::BeginCreate())
    {
        auto endpoint = [&](auto id) { return std::find_if(endpoints.begin(),endpoints.end(),[&](const auto& p){return p.ID==id;}); };
        auto remember = [&](const Endpoint& p) {
            m_FromPort = DragPort{graph.Nodes[p.Node].ID,p.Key,p.Type,p.Output};
        };
        ed::PinId a,b;
        if (!editable || !m_Focused || ImGui::GetIO().AppFocusLost)
            ed::RejectNewItem();
        else if (ed::QueryNewLink(&a,&b) && a && b)
        {
            auto from = endpoint(a), to = endpoint(b);
            if (from != endpoints.end() && to != endpoints.end())
            {
                remember(*from);
                if (!from->Output) std::swap(from,to);
                const auto& sourceNode = graph.Nodes[from->Node];
                const auto& destination = graph.Nodes[to->Node];
                const auto* issue = !from->Output || to->Output ? "Connect an output to an input." :
                    LinkIssue(sourceNode,destination,to->Type);
                if (!issue && WouldCycle(graph,sourceNode,destination)) issue = "This link would create a cycle.";
                if (issue)
                {
                    feedback = issue;
                    ed::RejectNewItem(ImVec4(.97f,.40f,.36f,1),3);
                }
                else if (ed::AcceptNewItem(ImGui::ColorConvertU32ToFloat4(PinColor(from->Type)),2.5f))
                    changed |= ConnectPose(graph,sourceNode.ID,destination.ID,to->Key);
            }
        }
        else if (ed::QueryNewNode(&a) && a)
        {
            const auto item = endpoint(a);
            if (item != endpoints.end())
            {
                remember(*item);
                if (graph.Nodes.size()>=512 || graph.Wires.size()>=2048)
                {
                    feedback = "There is no room for another node and wire.";
                    ed::RejectNewItem();
                }
                else if (ed::AcceptNewItem(ImGui::ColorConvertU32ToFloat4(PinColor(item->Type)),2.5f))
                    portMenu = true;
                else feedback = "Release to find compatible nodes.";
            }
        }
    }
    ed::EndCreate();
    if (editable && ed::BeginDelete())
    {
        ed::LinkId link;
        while (ed::QueryDeletedLink(&link))
        {
            auto w = std::find_if(graph.Wires.begin(),graph.Wires.end(),[&](const auto& v){return ed::LinkId(CanvasID('W',layoutKey(v.ID))) == link;});
            if (w != graph.Wires.end() && ed::AcceptDeletedItem()) { graph.Wires.erase(w); changed = true; }
        }
        ed::NodeId id;
        while (ed::QueryDeletedNode(&id))
        {
            auto n = std::find_if(graph.Nodes.begin(),graph.Nodes.end(),[&](const auto& v){return ed::NodeId(nodeID(v.ID)) == id;});
            if (n == graph.Nodes.end() || n->Op == PoseOp::Output) { ed::RejectDeletedItem(); continue; }
            if (!ed::AcceptDeletedItem(false)) continue;
            if (IsPostContact(n->Op)) RemoveFinalReach(graph,n->ID);
            graph.Wires.erase(std::remove_if(graph.Wires.begin(),graph.Wires.end(),[&](const auto& w){return w.Source == n->ID || w.Destination == n->ID;}),graph.Wires.end());
            m_StatePositions.erase(layoutKey(n->ID));
            const bool blend=n->Op==PoseOp::Linear || n->Op==PoseOp::Directional;
            const auto motion=n->Binding;
            graph.Nodes.erase(n);
            // A new private blend may have no samples yet. Leaving it behind
            // would keep validation broken even after deleting its only node.
            if (blend && !m_Draft.Poses->States.count(motion) && m_Draft.LocomotionRoles.empty() &&
                std::any_of(m_Draft.States.begin(),m_Draft.States.end(),[&](const auto& s) {
                    return s.ID==motion && s.HasBlend();
                }))
            {
                const auto previous=std::exchange(m_SelectedState,motion);
                const auto message=m_Error;
                // RemoveState retains motions still used by another graph or sample.
                if (!RemoveState() || previous!=motion) m_SelectedState=previous;
                m_Error=message;
            }
            m_InspectNode.clear();
            changed = true;
        }
    }
    if (editable) ed::EndDelete();
    ed::Suspend();
    if (chooseClip) ImGui::OpenPopup("Assign take");
    if (ImGui::BeginPopup("Assign take"))
    {
        const auto player = std::find_if(graph.Nodes.begin(),graph.Nodes.end(),[&](const auto& n){
            return n.ID==m_InspectNode && n.Op==PoseOp::Player;
        });
        auto motion = std::find_if(m_Draft.States.begin(),m_Draft.States.end(),[&](const auto& s){
            return player!=graph.Nodes.end() && s.ID==player->Binding;
        });
        if (!editable || !mesh || !mesh->Geometry.Skeleton || motion==m_Draft.States.end()) ImGui::CloseCurrentPopup();
        else
        {
            ImGui::TextDisabled("%s",motion->Name.c_str());
            for (const auto& clip : mesh->Geometry.Clips)
            {
                if (!clip.Animation || clip.Animation->RigFingerprint()!=mesh->Geometry.Skeleton->RigFingerprint()) continue;
                const auto& name = clip.Animation->Info().Name;
                const bool duplicate = std::count_if(mesh->Geometry.Clips.begin(),mesh->Geometry.Clips.end(),[&](const auto& c) {
                    return c.Animation && c.Animation->Info().Name==name;
                })>1;
                const auto label = duplicate ? name+" · "+clip.ID.substr(0,8) : name;
                ImGui::PushID(clip.ID.c_str());
                const bool current = motion->Clip==clip.ID && motion->ClipMesh.empty();
                if (ImGui::Selectable(label.c_str(),current) && !current)
                {
                    motion->Clip = clip.ID;
                    motion->ClipMesh.clear();
                    changed = true;
                }
                ImGui::PopID();
            }
        }
        ImGui::EndPopup();
    }
    if (!portMenu && !ImGui::IsMouseDown(0) && !ImGui::IsPopupOpen("Animation operations"))
        m_FromPort.reset();
    if (editable && (portMenu || ed::ShowBackgroundContextMenu() || m_AddNode))
    {
        m_PoseSearch.Clear();
        if (!portMenu) m_FromPort.reset();
        auto p = ed::ScreenToCanvas(m_AddNode ? ImVec2(origin.x+size.x*.35f,origin.y+size.y*.4f) : ImGui::GetMousePos());
        m_ContextPosition = {p.x,p.y};
        if (m_AddNode)
        {
            const auto occupied = [&](glm::vec2 at) {
                for (const auto& node : graph.Nodes)
                {
                    const auto id = ed::NodeId(nodeID(node.ID));
                    const auto pos = ed::GetNodePosition(id), extent = ed::GetNodeSize(id);
                    if (at.x < pos.x+extent.x+20 && at.x+195 > pos.x && at.y < pos.y+extent.y+22 && at.y+160 > pos.y)
                        return true;
                }
                return false;
            };
            for (unsigned cell=1;occupied(m_ContextPosition) && cell<550;++cell)
                m_ContextPosition = {p.x+float(int(cell%3)-1)*220,p.y+float((cell+1)/3)*175};
        }
        m_AddNode = false;
        ImGui::OpenPopup("Animation operations");
    }
    auto add = [&](PoseOp op, std::string binding, PoseType type, glm::vec2 pos) -> PoseNode& {
        if (m_FromPort && !drag)
        {
            if (!m_FromPort->Output) pos.x -= PoseSize(op,finalChain).x*scale;
            pos.y -= 54*scale;
        }
        graph.Nodes.push_back({NewID("node-"),op,std::move(binding),type,{}});
        auto& n = graph.Nodes.back();
        m_StatePositions[layoutKey(n.ID)] = pos;
        m_InspectNode = n.ID;
        m_Tool = Tool::Selection;
        changed = true;
        return n;
    };
    auto addMotion = [&](PoseOp op,const std::string& clip,const std::filesystem::path& source,const std::string& name,glm::vec2 pos) {
        SkeletalGraphState motion;
        motion.ID = NewID("motion-");
        motion.Name = name;
        for (unsigned suffix = 2; std::any_of(m_Draft.States.begin(),m_Draft.States.end(),[&](const auto& s){return s.Name == motion.Name;}); ++suffix)
            motion.Name = name + " " + std::to_string(suffix);
        motion.Clip = clip;
        motion.ClipMesh = source;
        if (op == PoseOp::Linear) motion.Blend.emplace();
        if (op == PoseOp::Directional) motion.Directional.emplace();
        m_Draft.States.push_back(motion);
        m_SelectedState = motion.ID;
        add(op,motion.ID,PoseType::Pose,pos);
    };
    if (editable && ImGui::BeginPopup("Animation operations"))
    {
        bool enter = GraphUI::Search(m_PoseSearch,"Find a node",13*ImGui::GetFontSize());
        bool any = false, chosen = false;
        auto choose = [&](const char* label, bool enabled) {
            if (chosen) return false;
            any = true;
            if (ImGui::MenuItem(label,nullptr,false,enabled)) return chosen=true;
            if (enabled && std::exchange(enter,false))
            {
                ImGui::CloseCurrentPopup();
                return chosen=true;
            }
            return false;
        };
        auto wire = [&](const PoseNode& added) {
            if (!m_FromPort) return;
            const auto& port = *m_FromPort;
            if (!port.Output) ConnectPose(graph,added.ID,port.Node,port.Key);
            else for (const auto& pin : PoseInputs(added.Op))
                if (pin.Type==port.Type) { ConnectPose(graph,port.Node,added.ID,pin.Key); break; }
        };
        for (auto op : {PoseOp::Player,PoseOp::Blend,PoseOp::Conditional,PoseOp::Linear,PoseOp::Directional,PoseOp::Machine,PoseOp::Feet,PoseOp::Reach,PoseOp::Constant})
        {
            if (IsPostContact(op) && std::any_of(graph.Nodes.begin(),graph.Nodes.end(),[op](const auto& n){return n.Op == op;})) continue;
            if (!m_Scope.empty() && (op == PoseOp::Machine || IsPostContact(op))) continue;
            if (!m_PoseSearch.PassFilter(PoseOpName(op))) continue;
            PoseType valueType = op == PoseOp::Constant ? PoseType::Float : PoseType::Pose;
            if (m_FromPort)
            {
                const auto originNode = std::find_if(graph.Nodes.begin(),graph.Nodes.end(),[&](const auto& n){return n.ID==m_FromPort->Node;});
                if (originNode==graph.Nodes.end()) continue;
                if (m_FromPort->Output && IsPostContact(originNode->Op) && !IsPostContact(op)) continue;
                if (!m_FromPort->Output && IsPostContact(op) && !IsPostContact(originNode->Op) && originNode->Op!=PoseOp::Output) continue;
                if (op==PoseOp::Constant && !m_FromPort->Output && m_FromPort->Type==PoseType::Boolean)
                    valueType = PoseType::Boolean;
                const auto& port = *m_FromPort;
                const auto& pins = PoseInputs(op);
                if (port.Output && std::none_of(pins.begin(),pins.end(),[&](const auto& p){return p.Type==port.Type;})) continue;
                if (!port.Output && port.Type!=valueType) continue;
            }
            const bool motion = op == PoseOp::Player || op == PoseOp::Linear || op == PoseOp::Directional;
            const bool hasClip = mesh && !mesh->Geometry.Clips.empty() && mesh->Geometry.Clips.front().Animation;
            if (!choose(PoseOpName(op),graph.Nodes.size() < 512 && (!motion || (hasClip && m_Draft.States.size()<128)) &&
               (op != PoseOp::Machine || ((!m_Draft.States.empty() || hasClip) && std::none_of(graph.Nodes.begin(),graph.Nodes.end(),[](const auto& n){return n.Op == PoseOp::Machine;}))))) continue;
            if (motion)
            {
                const auto& clip = mesh->Geometry.Clips.front();
                addMotion(op,clip.ID,{},op == PoseOp::Player ? clip.Animation->Info().Name : PoseOpName(op),m_ContextPosition);
            }
            else
            {
                if (op == PoseOp::Machine && poses.States.empty())
                {
                    if (m_Draft.States.empty())
                    {
                        const auto& clip = mesh->Geometry.Clips.front();
                        SkeletalGraphState state;
                        state.ID = NewID("state-");
                        state.Name = clip.Animation->Info().Name;
                        state.Clip = clip.ID;
                        m_Draft.States.push_back(std::move(state));
                    }
                    auto& entry = m_Draft.States[m_Draft.Entry];
                    poses.States.emplace(entry.ID,MigratePoseGraph(m_Draft).States.at(entry.ID));
                }
                auto& created = add(op,{},valueType,m_ContextPosition);
                if (IsPostContact(op))
                {
                    if (!m_FromPort) ConnectFinalReach(graph,created.ID);
                    else if (op==PoseOp::Feet && !m_Draft.Feet) m_Draft.Feet.emplace();
                    else if (op==PoseOp::Reach && !m_Draft.Reach) m_Draft.Reach.emplace().Space = ReachSpace::Model;
                }
            }
            wire(graph.Nodes.back());
            break;
        }
        if (mesh && (!m_FromPort || (!m_FromPort->Output && m_FromPort->Type==PoseType::Pose)))
            for (const auto& clip : mesh->Geometry.Clips)
            {
                if (!clip.Animation || !mesh->Geometry.Skeleton ||
                    clip.Animation->RigFingerprint()!=mesh->Geometry.Skeleton->RigFingerprint()) continue;
                const auto& name = clip.Animation->Info().Name;
                const auto label = "Play · " + name + "##" + clip.ID;
                if (m_PoseSearch.PassFilter(label.c_str()) && choose(label.c_str(),graph.Nodes.size()<512 && m_Draft.States.size()<128))
                {
                    addMotion(PoseOp::Player,clip.ID,{},name,m_ContextPosition);
                    wire(graph.Nodes.back());
                    break;
                }
            }
        if (!m_FromPort || !m_FromPort->Output)
            for (const auto& param : m_Draft.Parameters)
            {
                if (m_FromPort && PoseType(param.Type)!=m_FromPort->Type) continue;
                const auto label = "Input · " + param.ID;
                if (m_PoseSearch.PassFilter(label.c_str()) && choose(label.c_str(),graph.Nodes.size()<512))
                    wire(add(PoseOp::Input,param.ID,PoseType(param.Type),m_ContextPosition));
            }
        if (!m_Scope.empty() && m_PoseSearch.PassFilter("Foot Placement") && !m_FromPort &&
            choose("Foot Placement in Graph",true)) addFeetFromPose = true;
        if (!any) ImGui::TextDisabled(m_FromPort ? "No compatible nodes" : "No matching nodes");
        ImGui::EndPopup();
    }
    ed::Resume();
    if (std::exchange(m_Arrange,false)) { ArrangePoseGraph(graph); changed |= m_LayoutDirty; }
    if (std::exchange(m_RevealNode, false) && !m_InspectNode.empty())
    {
        m_FitFrames = 0;
        ed::SelectNode(ed::NodeId(nodeID(m_InspectNode)));
        ed::NavigateToSelection(false, 0);
    }
    else if (m_FrameGraph || (m_FitFrames && --m_FitFrames == 0))
    {
        m_FrameGraph = false;
        m_FitFrames = 0;
        // Centre small documents at reading size. Fitting a single node fills the screen with it.
        ImRect bounds(FLT_MAX,FLT_MAX,-FLT_MAX,-FLT_MAX);
        for (const auto& node : graph.Nodes)
        {
            const auto id = ed::NodeId(nodeID(node.ID));
            const auto pos = ed::GetNodePosition(id), extent = ed::GetNodeSize(id);
            bounds.Add(pos);
            bounds.Add({pos.x+extent.x,pos.y+extent.y});
            ed::SelectNode(id,true);
        }
        ed::NavigateToSelection(bounds.GetWidth() > size.x*.88f || bounds.GetHeight() > size.y*.88f,0);
        ed::ClearSelection();
    }
    ImGui::PushStyleColor(ImGuiCol_Border,0u);
    ed::End();
    ImGui::PopStyleColor();
    const ImRect bounds(origin,{origin.x+size.x,origin.y+size.y});
    if (editable && !changed && (source || clipDrag) && ImGui::BeginDragDropTargetCustom(bounds,ImGui::GetID("##pose-drop")))
    {
        const auto p = ed::ScreenToCanvas(ImGui::GetMousePos());
        const auto accepts = [&](const char* type){
            const auto* payload = ImGui::AcceptDragDropPayload(type,ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
            return payload && payload->DataSize == sizeof(m_Identity) && std::memcmp(payload->Data,&m_Identity,sizeof(m_Identity)) == 0;
        };
        if (source && graph.Nodes.size()<512 && accepts("HZ_GRAPH_INPUT"))
        {
            if (dropPort && graph.Wires.size()<2048)
            {
                // A drop on the row is one edit. The auto-created input belongs
                // to this scope, and replaces only this port's previous wire.
                const auto& pin = endpoints[*dropPort];
                const auto dest = graph.Nodes[pin.Node].ID;
                const auto here = ed::GetNodePosition(nodeID(dest));
                glm::vec2 position{here.x-300.f*scale,here.y};
                for (size_t row=0;row<=graph.Nodes.size();++row)
                {
                    const auto occupied = std::any_of(graph.Nodes.begin(),graph.Nodes.end(),[&](const auto& other) {
                        const auto id = ed::NodeId(nodeID(other.ID));
                        const auto at = ed::GetNodePosition(id), extent = ed::GetNodeSize(id);
                        return position.x<at.x+extent.x+14 && position.x+218*scale>at.x &&
                               position.y<at.y+extent.y+14 && position.y+96*scale>at.y;
                    });
                    if (!occupied) break;
                    position.y += 117.f*scale;
                }
                auto& input = add(PoseOp::Input,source->ID,PoseType(source->Type),glm::floor(position));
                ConnectPose(graph,input.ID,dest,pin.Key);
                m_FitFrames = 3;
            }
            else if (!hovered) add(PoseOp::Input,source->ID,PoseType(source->Type),{p.x,p.y});
        }
        if (clipDrag && accepts("HZ_GRAPH_CLIP") && mesh && mesh->Geometry.Skeleton)
        {
            try
            {
                const auto clips = m_DragClipSource.empty() ? mesh->Geometry.Clips : m_Assets->SkeletalClips(m_DragClipSource);
                const auto* take = BlendAuthoring::Find(clips,m_DragClip);
                if (!take || take->Animation->RigFingerprint()!=mesh->Geometry.Skeleton->RigFingerprint())
                    m_Error = "Choose an available take for this skeleton.";
                else if (hovered && graph.Nodes[*hovered].Op==PoseOp::Player)
                {
                    const auto& node = graph.Nodes[*hovered];
                    for (auto& state : m_Draft.States)
                    {
                        if (state.ID!=node.Binding || (state.Clip==m_DragClip && state.ClipMesh==m_DragClipSource)) continue;
                        state.Clip = m_DragClip;
                        state.ClipMesh = m_DragClipSource;
                        m_SelectedState = state.ID;
                        m_InspectNode = node.ID;
                        changed = true;
                    }
                }
                else if (!hovered && m_Draft.States.size()<128 && graph.Nodes.size()<512)
                    addMotion(PoseOp::Player,m_DragClip,m_DragClipSource,take->Animation->Info().Name,{p.x,p.y});
            }
            catch (const std::exception& e) { m_Error = e.what(); }
        }
        ImGui::EndDragDropTarget();
    }
    if (feedback && !changed && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup))
        ImGui::SetTooltip("%s",feedback);
    ed::SetCurrentEditor(nullptr);
    m_PoseViews[m_Scope].Selection = m_InspectNode;
    if (addFeetFromPose) changed |= AddOrRevealFeet();
    else if (openSelection) OpenSelection();
    return changed;
}
}
