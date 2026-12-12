#include "SkeletalGraphPanel.h"
#include "Hazel/Core/UUID.h"
#include "Hazel/Debug/Instrumentor.h"
#include <imgui_internal.h>
#include <imgui_node_editor.h>

namespace Hazel
{
namespace ed = ax::NodeEditor;
namespace
{
ImVec4 PinColor(PoseType type)
{
    switch (type)
    {
        case PoseType::Pose: return {.42f,.84f,.81f,1};
        case PoseType::Boolean: return {.92f,.55f,.62f,1};
        case PoseType::Integer: return {.45f,.70f,.95f,1};
        case PoseType::Trigger: return {1,.70f,.34f,1};
        case PoseType::Target: return {.77f,.63f,.96f,1};
        default: return {.70f,.83f,.49f,1};
    }
}
std::string NewID(const char* prefix) { return prefix + std::to_string(uint64_t(UUID())); }
void PinGlyph(PoseType type, bool filled)
{
    const auto a = ImGui::GetCursorScreenPos();
    const float r = 4.5f;
    const ImVec2 p{a.x+7,a.y+ImGui::GetFrameHeight()*.5f};
    const auto ink = ImGui::ColorConvertFloat4ToU32(PinColor(type));
    auto* draw = ImGui::GetWindowDrawList();
    if (type == PoseType::Pose)
    {
        const ImVec2 top{p.x,p.y-r-1},right{p.x+r+1,p.y},bottom{p.x,p.y+r+1},left{p.x-r-1,p.y};
        if (filled) draw->AddQuadFilled(top,right,bottom,left,ink);
        else draw->AddQuad(top,right,bottom,left,ink,1.7f);
    }
    else if (filled) draw->AddCircleFilled(p,r,ink);
    else draw->AddCircle(p,r,ink,0,1.7f);
    ImGui::Dummy({14,ImGui::GetFrameHeight()});
}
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
    float bottom = 0;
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
                    sum += rows.at(w.Destination)+(w.Port=="B" || w.Port=="Y" || w.Port=="True" ? 75.f : 0.f);
                    ++count;
                }
            return count ? sum/count : 0.f;
        };
        std::stable_sort(nodes.begin(),nodes.end(),[&](auto a,auto b){return order(a)<order(b);});
        float height = 0;
        for (const auto* n : nodes) height += std::max(70.f,ed::GetNodeSize(CanvasID('N',prefix+n->ID)).y)+44.f;
        float y = -height*.5f;
        for (const auto* n : nodes)
        {
            rows[n->ID] = y;
            m_StatePositions[prefix+n->ID] = {-float(depth)*247.f,y};
            y += std::max(70.f,ed::GetNodeSize(CanvasID('N',prefix+n->ID)).y)+44.f;
        }
        bottom = std::max(bottom,y);
    }
    int orphan = 0;
    for (const auto* n : layers[-1])
    {
        m_StatePositions[prefix+n->ID] = {-247.f*float(orphan%4),bottom+float(orphan/4)*190.f};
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
        m_PoseCanvas.reset();
        m_PoseViewFile=ViewSettingsPath("pose/"+m_Scope);
        const bool restored=!m_PoseViewFile.empty() && std::filesystem::is_regular_file(m_PoseViewFile);
        config.SettingsFile=m_PoseViewFile.empty() ? nullptr : m_PoseViewFile.c_str();
        config.CanvasSizeMode = ed::CanvasSizeMode::CenterOnly;
        m_PoseCanvas.reset(ed::CreateEditor(&config),ed::DestroyEditor);
        m_CanvasScope = m_Scope;
        m_PosePlaced.clear();
        m_FitFrames = restored ? 0 : 3;
    }
    ed::SetCurrentEditor(m_PoseCanvas.get());
    if (first)
    {
        auto& style = ed::GetStyle();
        style.NodePadding = {13,8,13,10};
        style.NodeRounding = 6;
        style.NodeBorderWidth = 1;
        style.Colors[ed::StyleColor_Bg] = {.065f,.084f,.095f,1};
        style.Colors[ed::StyleColor_Grid] = {.36f,.46f,.49f,.13f};
        style.Colors[ed::StyleColor_SelNodeBorder] = {.98f,.78f,.44f,1};
    }
    bool changed = false;
    const auto origin = ImGui::GetCursorScreenPos();
    const auto size = ImGui::GetContentRegionAvail();
    ed::Begin("Pose canvas",{std::max(1.f,size.x),std::max(1.f,size.y)});
    struct Endpoint { ed::PinId ID; size_t Node; std::string Key; PoseType Type; bool Output; };
    std::vector<Endpoint> endpoints;
    auto layoutKey = [&](const std::string& id) {return "@pose/"+std::to_string(m_Scope.size())+"/"+m_Scope+"/"+id;};
    auto nodeID = [&](const std::string& id){ return CanvasID('N',layoutKey(id)); };
    auto pinID = [&](const std::string& id, const std::string& pin){return CanvasID('P',layoutKey(id)+"/"+pin);};
    for (size_t i = 0; i < graph.Nodes.size(); ++i)
    {
        auto& n = graph.Nodes[i];
        const ed::NodeId id(nodeID(n.ID));
        auto [at,inserted] = m_StatePositions.try_emplace(layoutKey(n.ID));
        if (inserted)
        {
            const float x = n.Op == PoseOp::Output ? 490.f : n.Op == PoseOp::Reach ? 235.f : n.Op == PoseOp::Input ? -225.f : 0.f;
            at->second = {x,n.Op == PoseOp::Input ? float(i%2)*135 : 0.f};
        }
        if (m_PosePlaced.insert(id.Get()).second) ed::SetNodePosition(id,{at->second.x,at->second.y});
        auto active = live ? live->InspectNode(m_Scope,n.ID) : std::nullopt;
        const auto type = PoseOutput(n);
        auto accent = n.Op == PoseOp::Machine ? ImVec4(.61f,.69f,.95f,1) :
            IsPostContact(n.Op) ? ImVec4(.80f,.64f,.92f,1) : PinColor(type);
        ed::PushStyleColor(ed::StyleColor_NodeBg,{.105f,.138f,.16f,1});
        ed::PushStyleColor(ed::StyleColor_NodeBorder,active ? ImVec4(.35f,.94f,.67f,1) : ImVec4(.28f,.35f,.39f,1));
        ed::BeginNode(id);
        ImGui::PushID(n.ID.c_str());
        const auto header = ImGui::GetCursorScreenPos();
        ImGui::PushFont(ImGui::GetIO().Fonts->Fonts[0]);
        ImGui::TextColored(accent,"%s",PoseOpName(n.Op));
        ImGui::PopFont();
        const bool hasOutput = n.Op != PoseOp::Output;
        if (hasOutput)
        {
            ImGui::SameLine(std::max(148.f,ImGui::GetItemRectSize().x+20));
            const ed::PinId pin(pinID(n.ID,"result"));
            ed::BeginPin(pin,ed::PinKind::Output);
            PinGlyph(type,ed::PinHadAnyLinks(pin));
            ed::EndPin();
            endpoints.push_back({pin,i,{},type,true});
        }
        else ImGui::Dummy({125,1});
        const float bottom = ImGui::GetItemRectMax().y;
        ImGui::Spacing();
        auto motion = std::find_if(m_Draft.States.begin(),m_Draft.States.end(),[&](const auto& state){return state.ID == n.Binding;});
        if (motion != m_Draft.States.end()) ImGui::TextUnformatted(motion->Name.c_str());
        if (n.Op == PoseOp::Input)
        {
            const auto p = std::find_if(m_Draft.Parameters.begin(),m_Draft.Parameters.end(),[&](const auto& v){return v.ID == n.Binding;});
            ImGui::TextUnformatted(p == m_Draft.Parameters.end() ? "Missing input" : p->Label().c_str());
        }
        if (n.Op == PoseOp::Constant)
        {
            ImGui::BeginDisabled(!editable);
            ImGui::SetNextItemWidth(76);
            const auto found = n.Defaults.find("Value");
            double v = found == n.Defaults.end() ? 0 : found->second;
            int kind = n.ValueType == PoseType::Boolean ? 1 : n.ValueType == PoseType::Integer ? 2 : 0;
            if (ImGui::Combo("##kind",&kind,"Float\0Boolean\0Integer\0")) {
                n.ValueType = kind == 1 ? PoseType::Boolean : kind == 2 ? PoseType::Integer : PoseType::Float;
                n.Defaults["Value"] = v = 0; changed = true;
            }
            bool edited = false;
            ImGui::SetNextItemWidth(76);
            if (n.ValueType == PoseType::Boolean) { bool b = v != 0; edited = ImGui::Checkbox("Value",&b); v = b; }
            else if (n.ValueType == PoseType::Integer) { int i = int(v); edited = ImGui::InputInt("Value",&i,0,0); v = i; }
            else edited = ImGui::InputDouble("Value",&v,0,0,"%.3g");
            if (edited) { n.Defaults["Value"] = v; changed = true; }
            ImGui::EndDisabled();
        }
        for (const auto& port : PoseInputs(n.Op))
        {
            const ed::PinId pin(pinID(n.ID,port.Key));
            const bool wired = std::any_of(graph.Wires.begin(),graph.Wires.end(),[&](const auto& w){return w.Destination == n.ID && w.Port == port.Key;});
            ed::BeginPin(pin,ed::PinKind::Input);
            PinGlyph(port.Type,wired);
            ed::EndPin();
            endpoints.push_back({pin,i,port.Key,port.Type,false});
            ImGui::SameLine(0,5);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(port.Key);
            if (!wired && port.Type != PoseType::Pose && port.Type != PoseType::Target)
            {
                ImGui::SameLine(82);
                ImGui::SetNextItemWidth(61);
                ImGui::PushID(port.Key);
                ImGui::BeginDisabled(!editable);
                const auto found = n.Defaults.find(port.Key);
                float value = float(found == n.Defaults.end() ? port.Default : found->second);
                bool toggle = value != 0;
                if (port.Type == PoseType::Boolean ? ImGui::Checkbox("##value",&toggle) : ImGui::DragFloat("##value",&value,.01f,0,0,"%.2f"))
                { n.Defaults[port.Key] = port.Type == PoseType::Boolean ? double(toggle) : double(value); changed = true; }
                ImGui::EndDisabled();
                ImGui::PopID();
            }
        }
        if (n.Op == PoseOp::Machine && active)
        {
            const auto status = live->Inspect();
            ImGui::TextUnformatted(live->Graph().Definition.States[status.Active].Name.c_str());
        }
        if (n.Op == PoseOp::Machine && m_Draft.Entry < m_Draft.States.size() && ImGui::SmallButton("Open states"))
        { m_StateMachine = true; m_SelectedState = m_Draft.States[m_Draft.Entry].ID; m_Tool = Tool::Selection; }
        if ((n.Op == PoseOp::Linear || n.Op == PoseOp::Directional) && motion != m_Draft.States.end() && ImGui::SmallButton("Edit samples"))
        { m_SelectedState = motion->ID; m_InspectNode = n.ID; m_EditingBlend = true; m_Tool = Tool::Selection; }
        if (active && (n.Op == PoseOp::Player || n.Op == PoseOp::Machine || n.Op == PoseOp::Directional || n.Op == PoseOp::Linear))
            {
            char clock[32];
            std::snprintf(clock,sizeof(clock),"%.2f s",active->Time);
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram,{.20f,.58f,.43f,1});
            ImGui::ProgressBar(float(active->Phase),{138,16},clock);
            ImGui::PopStyleColor();
        }
        else if (active && (n.Op == PoseOp::Input || n.Op == PoseOp::Blend)) ImGui::TextDisabled("%.3g",active->Value);
        ImGui::PopID();
        ed::EndNode();
        auto* bg = ed::GetNodeBackgroundDrawList(id);
        const auto pos = ed::GetNodePosition(id);
        const auto extent = ed::GetNodeSize(id);
        accent.w = .22f;
        bg->AddRectFilled({pos.x+1,header.y-7},{pos.x+extent.x-1,bottom+2},ImGui::ColorConvertFloat4ToU32(accent),6,ImDrawFlags_RoundCornersTop);
        ed::PopStyleColor(2);
        if (ed::HasSelectionChanged() && ed::IsNodeSelected(id))
        { m_InspectNode = n.ID; m_Tool = Tool::Selection; if (motion != m_Draft.States.end()) m_SelectedState = motion->ID; }
        if (editable && (pos.x != at->second.x || pos.y != at->second.y))
        { at->second = {pos.x,pos.y}; m_Moving = m_LayoutDirty = true; }
        else if (!editable) ed::SetNodePosition(id,{at->second.x,at->second.y});
    }
    if (m_Moving && !ImGui::IsMouseDown(0)) { m_LayoutEdit = !changed; m_Moving = false; changed = true; }
    for (const auto& w : graph.Wires)
    {
        auto dest = std::find_if(endpoints.begin(),endpoints.end(),[&](const auto& p){
            return !p.Output && graph.Nodes[p.Node].ID == w.Destination && p.Key == w.Port;
        });
        if (dest == endpoints.end()) continue;
        const auto id = CanvasID('W',layoutKey(w.ID));
        const auto evaluated = live ? live->InspectNode(m_Scope,w.Destination) : std::nullopt;
        const auto operation = graph.Nodes[dest->Node].Op;
        const bool mixer = operation == PoseOp::Blend || operation == PoseOp::Conditional;
        const bool left = w.Port == "A" || w.Port == "False", right = w.Port == "B" || w.Port == "True";
        const bool active = evaluated && live->InspectNode(m_Scope,w.Source) &&
            (!mixer || ((!left || evaluated->Value < 1) && (!right || evaluated->Value > 0)));
        auto color = PinColor(dest->Type);
        color.w = active ? 1.f : .72f;
        ed::Link(id,pinID(w.Source,"result"),dest->ID,color,active ? 3.2f : 2.f);
    }
    if (editable && ed::BeginCreate())
    {
        ed::PinId a,b;
        if (ed::QueryNewLink(&a,&b) && a && b)
        {
            auto endpoint = [&](auto id){return std::find_if(endpoints.begin(),endpoints.end(),[&](const auto& p){return p.ID == id;});};
            auto from = endpoint(a), to = endpoint(b);
            if (from != endpoints.end() && to != endpoints.end())
            {
                if (!from->Output) std::swap(from,to);
                if (!from->Output || to->Output || from->Type != to->Type || from->Node == to->Node)
                    ed::RejectNewItem(ImVec4(.97f,.40f,.36f,1),3);
                else if (ed::AcceptNewItem())
                {
                    const auto& dest = graph.Nodes[to->Node].ID;
                    auto w = std::find_if(graph.Wires.begin(),graph.Wires.end(),[&](const auto& v){return v.Destination == dest && v.Port == to->Key;});
                    if (w == graph.Wires.end()) graph.Wires.push_back({NewID("wire-"),graph.Nodes[from->Node].ID,dest,to->Key});
                    else w->Source = graph.Nodes[from->Node].ID;
                    changed = true;
                }
            }
        }
    }
    if (editable) ed::EndCreate();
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
            graph.Nodes.erase(n);
            m_InspectNode.clear();
            changed = true;
        }
    }
    if (editable) ed::EndDelete();
    ed::Suspend();
    if (editable && (ed::ShowBackgroundContextMenu() || m_AddNode))
    {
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
    if (ImGui::BeginPopup("Animation operations"))
    {
        for (auto op : {PoseOp::Player,PoseOp::Blend,PoseOp::Conditional,PoseOp::Linear,PoseOp::Directional,PoseOp::Machine,PoseOp::Feet,PoseOp::Reach,PoseOp::Constant})
        {
            if (IsPostContact(op) && std::any_of(graph.Nodes.begin(),graph.Nodes.end(),[op](const auto& n){return n.Op == op;})) continue;
            if (!m_Scope.empty() && (op == PoseOp::Machine || IsPostContact(op))) continue;
            const bool motion = op == PoseOp::Player || op == PoseOp::Linear || op == PoseOp::Directional;
            const bool hasClip = mesh && !mesh->Geometry.Clips.empty();
            if (!ImGui::MenuItem(PoseOpName(op),nullptr,false,graph.Nodes.size() < 512 && (!motion || (hasClip && m_Draft.States.size()<128)) &&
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
                auto& created = add(op,{},op == PoseOp::Constant ? PoseType::Float : PoseType::Pose,m_ContextPosition);
                if (IsPostContact(op)) ConnectFinalReach(graph,created.ID);
            }
        }
        ImGui::EndPopup();
    }
    ed::Resume();
    if (std::exchange(m_Arrange,false)) { ArrangePoseGraph(graph); changed |= m_LayoutDirty; }
    if (m_FitFrames && --m_FitFrames == 0)
    {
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
    else if (m_FrameGraph) { ed::NavigateToContent(0); m_FrameGraph = false; }
    ed::End();
    const ImRect bounds(origin,{origin.x+size.x,origin.y+size.y});
    if (editable && graph.Nodes.size() < 512 && ImGui::BeginDragDropTargetCustom(bounds,ImGui::GetID("##pose-drop")))
    {
        const auto p = ed::ScreenToCanvas(ImGui::GetMousePos());
        const auto accepts = [&](const char* type){
            const auto* payload = ImGui::AcceptDragDropPayload(type);
            return payload && payload->DataSize == sizeof(m_Identity) && std::memcmp(payload->Data,&m_Identity,sizeof(m_Identity)) == 0;
        };
        if (accepts("HZ_GRAPH_INPUT"))
        {
            const auto it = std::find_if(m_Draft.Parameters.begin(),m_Draft.Parameters.end(),[&](const auto& param){return param.ID == m_DragInput;});
            if (it != m_Draft.Parameters.end()) add(PoseOp::Input,it->ID,PoseType(it->Type),{p.x,p.y});
        }
        if (m_Draft.States.size() < 128 && accepts("HZ_GRAPH_CLIP"))
            addMotion(PoseOp::Player,m_DragClip,m_DragClipSource,m_DragClipName,{p.x,p.y});
        ImGui::EndDragDropTarget();
    }
    ed::SetCurrentEditor(nullptr);
    return changed;
}
}
