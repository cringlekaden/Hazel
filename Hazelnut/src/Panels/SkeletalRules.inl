// Included inside namespace Hazel. Drafts live only in this panel. Published
// rules are the graph edges themselves, using its existing revision history.
namespace
{
const GraphParameter* RuleInput(const SkeletalGraph& graph, const std::string& id)
{
    for (const auto& input : graph.Parameters)
        if (input.ID == id) return &input;
    return nullptr;
}

std::string RuleNumber(double value)
{
    char text[48];
    std::snprintf(text,sizeof(text),"%.9g",value);
    return text;
}

const char* RuleOperator(GraphComparison op)
{
    switch (op)
    {
        case GraphComparison::Equal: return "=";
        case GraphComparison::NotEqual: return "!=";
        case GraphComparison::Less: return "<";
        case GraphComparison::AtLeast: return ">=";
    }
    return "?";
}

bool SameRule(const SkeletalGraph& graph, const SkeletalGraphTransition& edge,
              const SkeletalGraph& active, const SkeletalGraphTransition& running)
{
    if (graph.ID != active.ID || edge.ID != running.ID || edge.Priority != running.Priority ||
        graph.States[edge.From].ID != active.States[running.From].ID ||
        graph.States[edge.To].ID != active.States[running.To].ID ||
        edge.Fade != running.Fade || edge.MatchPhase != running.MatchPhase ||
        edge.ExitTime != running.ExitTime || edge.Conditions.size()!=running.Conditions.size()) return false;
    for (size_t i=0; i<edge.Conditions.size(); ++i)
    {
        const auto& a = edge.Conditions[i];
        const auto& b = running.Conditions[i];
        auto param = RuleInput(graph,a.Parameter);
        auto observed = RuleInput(active,b.Parameter);
        if (a.Parameter!=b.Parameter || a.Value!=b.Value || a.Comparison!=b.Comparison ||
            !param || !observed || param->Type!=observed->Type) return false;
    }
    return true;
}
}

std::string GraphStateLabel(const SkeletalGraph& graph, unsigned index)
{
    const auto& state = graph.States[index];
    for (const auto& other : graph.States)
        if (other.ID != state.ID && other.Name == state.Name)
            return state.Name + " (" + std::to_string(index+1) + ")";
    return state.Name;
}

bool SkeletalGraphPanel::CanConnect(unsigned from, unsigned to) const
{
    const auto& states = m_Draft.States;
    return from<states.size() && to<states.size() && from!=to && !states[from].Terminal &&
        (m_Draft.LocomotionRoles.empty() || (m_Draft.GroundRole(from) && m_Draft.GroundRole(to))) &&
        (!m_Draft.Poses || (m_Draft.Poses->States.count(states[from].ID) && m_Draft.Poses->States.count(states[to].ID)));
}

void SkeletalGraphPanel::BeginTransition(unsigned from, unsigned to)
{
    if (HasRuleDraft() || !CanConnect(from,to) || m_Draft.Transitions.size()>=512) return;
    m_ReplaceRule = false;
    m_LooseTests.clear();
    m_RulePriorEdge = m_SelectedEdge;
    m_RulePriorState = m_SelectedState;
    m_RuleSource = m_Draft.States[from].ID;
    m_RuleTarget = m_Draft.States[to].ID;
    auto& edge = m_RuleDraft.emplace();
    edge.From = from;
    edge.To = to;
    edge.ID = "edge-" + std::to_string(uint64_t(UUID()));
    std::set<unsigned> occupied;
    for (const auto& other : m_Draft.Transitions)
        if (other.From==from) occupied.insert(other.Priority);
    if (!occupied.empty()) edge.Priority = *occupied.rbegin() + 1;
    while (occupied.count(edge.Priority)) ++edge.Priority;
    m_SelectedState = m_RuleSource;
    m_SelectedEdge.clear();
    m_RuleAlways = false;
    if (m_Tool!=Tool::Preview) m_Tool = Tool::Selection;
}

void SkeletalGraphPanel::SelectTransition(unsigned index)
{
    if (index>=m_Draft.Transitions.size()) return;
    CancelRuleGesture();
    const auto& edge = m_Draft.Transitions[index];
    m_SelectedState = m_Draft.States[edge.From].ID;
    m_SelectedEdge = edge.ID;
    if (m_Tool!=Tool::Preview) m_Tool = Tool::Selection;
}

bool SkeletalGraphPanel::DeleteTransition(unsigned index)
{
    if (index>=m_Draft.Transitions.size() || HasRuleDraft()) return false;
    if (m_SelectedEdge == m_Draft.Transitions[index].ID) m_SelectedEdge.clear();
    m_Draft.Transitions.erase(m_Draft.Transitions.begin()+index);
    return true;
}

void SkeletalGraphPanel::CancelRule()
{
    CancelRuleGesture();
    if (!HasRuleDraft()) return;
    if (!m_ReplaceRule) m_RuleViews.erase(m_RuleDraft->ID);
    else m_RuleViews[m_RuleDraft->ID]=std::move(m_RewireView);
    m_LooseTests.clear();
    m_ReplaceRule = false;
    m_RuleDraft.reset();
    m_RuleAlways = false;
    m_SelectedState = m_RulePriorState;
    m_SelectedEdge = m_RulePriorEdge;
}

std::string SkeletalGraphPanel::RuleIssue(const SkeletalGraphTransition& edge) const
{
    if (!CanConnect(edge.From,edge.To)) return "Choose two valid states with a non-terminal source.";
    for (const auto& other : m_Draft.Transitions)
        if (other.From==edge.From && other.Priority==edge.Priority && other.ID!=edge.ID)
            return "Priority taken by "+GraphStateLabel(m_Draft,other.To)+". Choose another number.";
    if (edge.MatchPhase && (!m_Draft.Poses || !m_Draft.States[edge.From].Loop || !m_Draft.States[edge.To].Loop))
        return "Match phase needs looping states.";
    for (const auto& c : edge.Conditions)
    {
        auto input = RuleInput(m_Draft,c.Parameter);
        if (!input || input->Type==GraphParameterType::Target) return "Replace the missing or incompatible input.";
    }
    return {};
}

bool SkeletalGraphPanel::CommitRule()
{
    if (!m_RuleDraft || !m_LooseTests.empty() || (!m_ReplaceRule && m_Draft.Transitions.size()>=512)) return false;
    const auto& edge = *m_RuleDraft;
    if ((!m_RuleAlways && edge.Conditions.empty() && !edge.ExitTime) ||
        !RuleIssue(edge).empty() || m_Draft.States[edge.From].ID!=m_RuleSource ||
        m_Draft.States[edge.To].ID!=m_RuleTarget) return false;
    unsigned index = unsigned(m_Draft.Transitions.size());
    if (m_ReplaceRule)
    {
        const auto found = std::find_if(m_Draft.Transitions.begin(),m_Draft.Transitions.end(),
                                        [&](const auto& saved) { return saved.ID==edge.ID; });
        if (found==m_Draft.Transitions.end()) return false;
        index = unsigned(found-m_Draft.Transitions.begin());
        if (SameRule(m_Draft,*found,m_Draft,edge))
        {
            CancelRule();
            return false;
        }
        *found = edge;
    }
    else m_Draft.Transitions.push_back(edge);
    m_ReplaceRule = false;
    m_RuleDraft.reset();
    m_RuleAlways = false;
    SelectTransition(index);
    return true;
}

std::string SkeletalGraphPanel::TransitionSummary(const SkeletalGraphTransition& edge) const
{
    std::string result;
    if (edge.Conditions.size()>1) result = "ALL  ";
    for (size_t i=0; i<edge.Conditions.size(); ++i)
    {
        const auto& test = edge.Conditions[i];
        auto p = RuleInput(m_Draft,test.Parameter);
        if (i) result += " and ";
        result += test.Parameter;
        if (p && p->Type==GraphParameterType::Trigger) result += " fires";
        else if (p && p->Type==GraphParameterType::Boolean)
        {
            result += test.Comparison==GraphComparison::NotEqual ? " is not " : " is ";
            result += test.Value ? "true" : "false";
        }
        else result += " " + std::string(RuleOperator(test.Comparison)) + " " + RuleNumber(test.Value);
    }
    if (edge.ExitTime)
        result += std::string(result.empty() ? "Exit at " : " after ") + RuleNumber(*edge.ExitTime*100) + "%";
    return result.empty() ? "Always" : result;
}

void SkeletalGraphPanel::DrawRuleLinks(unsigned source, bool editable)
{
    if (source>=m_Draft.States.size()) return;
    ImGui::PushID("rule-links");
    if (editable && !HasRuleDraft() && !m_Draft.States[source].Terminal && m_Draft.Transitions.size()<512)
    {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##make","Make transition..."))
        {
            bool any = false;
            for (unsigned i=0; i<m_Draft.States.size(); ++i)
                if (CanConnect(source,i))
                {
                    any = true;
                    ImGui::PushID(m_Draft.States[i].ID.c_str());
                    if (ImGui::Selectable(GraphStateLabel(m_Draft,i).c_str())) BeginTransition(source,i);
                    ImGui::PopID();
                }
            if (!any) ImGui::TextDisabled("Add another state first.");
            ImGui::EndCombo();
        }
    }
    for (bool outgoing : {true,false})
    {
        bool started = false;
        for (unsigned i=0; i<m_Draft.Transitions.size(); ++i)
        {
            const auto& edge = m_Draft.Transitions[i];
            if ((outgoing ? edge.From : edge.To)!=source) continue;
            if (!started) ImGui::SeparatorText(outgoing ? "Outgoing" : "Incoming");
            started = true;
            const auto target = GraphStateLabel(m_Draft,outgoing ? edge.To : edge.From);
            const auto rule = TransitionSummary(edge);
            ImGui::PushID(edge.ID.c_str());
            const auto text = "P"+std::to_string(edge.Priority)+"  "+target+"   "+rule;
            if (ImGui::Selectable(text.c_str(),edge.ID==m_SelectedEdge)) SelectTransition(i);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",text.c_str());
            ImGui::PopID();
        }
    }
    ImGui::PopID();
}

namespace
{
const char* RuleType(GraphParameterType type)
{
    switch (type)
    {
        case GraphParameterType::Boolean: return "Bool";
        case GraphParameterType::Float: return "Float";
        case GraphParameterType::Integer: return "Int";
        case GraphParameterType::Trigger: return "Trigger";
        case GraphParameterType::Target: return "Target";
    }
    return "?";
}

const GraphParameter* RulePicker(const SkeletalGraph& graph, const char* id, const char* caption, ImGuiComboFlags flags = 0)
{
    const GraphParameter* result = nullptr;
    const float font = ImGui::GetFontSize();
    ImGui::SetNextWindowSizeConstraints({font*17,0},{font*26,font*18});
    if (ImGui::BeginCombo(id,caption,flags))
    {
        bool any = false;
        for (const auto& p : graph.Parameters)
        {
            if (p.Type==GraphParameterType::Target) continue;
            any = true;
            ImGui::PushID(p.ID.c_str());
            auto name = p.Label();
            if (name != p.ID) name += "  ("+p.ID+")";
            const auto origin = ImGui::GetCursorScreenPos();
            const auto width = std::max(1.f,ImGui::GetContentRegionAvail().x);
            const float indent = ImGui::GetFontSize()*4.5f;
            const auto row = ImGui::CalcTextSize(name.c_str(),nullptr,false,std::max(1.f,width-indent));
            if (ImGui::Selectable("##input",false,0,{width,row.y})) result = &p;
            if (ImGui::IsItemVisible())
            {
                auto draw = ImGui::GetWindowDrawList();
                draw->AddText(origin,ImGui::GetColorU32(ImGuiCol_TextDisabled),RuleType(p.Type));
                draw->AddText(nullptr,0,{origin.x+indent,origin.y},ImGui::GetColorU32(ImGuiCol_Text),
                              name.c_str(),nullptr,std::max(1.f,width-indent));
            }
            ImGui::PopID();
        }
        if (!any) ImGui::TextWrapped("Add a Float, Int, Bool or Trigger in Inputs.");
        ImGui::EndCombo();
    }
    return result;
}

GraphCondition InitialTest(const GraphParameter& p)
{
    if (p.Type==GraphParameterType::Trigger || p.Type==GraphParameterType::Boolean)
        return {p.ID,GraphComparison::Equal,1};
    return {p.ID,GraphComparison::AtLeast,p.Default};
}

bool RuleScalar(const char* id, double& value, double low, double high, const char* format)
{
    auto proposed = value;
    if (!ImGui::DragScalar(id,ImGuiDataType_Double,&proposed,.01f,&low,&high,format,
            ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoRoundToFormat) ||
        !std::isfinite(proposed) || proposed==value) return false;
    value = proposed;
    return true;
}

// Inspect only the exact transition that ran. A compiled definition may be a
// previous valid graph, and its transitions are sorted independently of YAML.
struct RuleReadout
{
    SkeletalGraphPlayback::RuleObservation Decision;
    std::string Caption;
};

RuleReadout ObserveRule(const SkeletalGraph& graph, const SkeletalGraphTransition& edge,
                        const SkeletalGraphPlayback& playback, bool preview)
{
    using Observation = SkeletalGraphPlayback::RuleObservation;
    const auto& compiled = playback.Graph();
    const auto& definition = compiled.Definition;
    const auto& edges = definition.Transitions;
    const auto edgeIt = std::find_if(edges.begin(),edges.end(),[&](const auto& e){return e.ID==edge.ID;});
    if (edgeIt==edges.end() || !SameRule(graph,edge,definition,*edgeIt)) return {};
    const auto result = playback.InspectRule(size_t(edgeIt-edges.begin()));
    const auto evaluation = playback.Inspect();
    if (!evaluation.MachineActive) return {};
    std::string state;
    if (evaluation.Transitioning && evaluation.TransitionID==edge.ID)
    {
        char percent[24];
        std::snprintf(percent,sizeof(percent),"Blending %.0f%%",evaluation.Weight*100.f);
        state=percent;
    }
    else switch (result.State)
    {
        case Observation::Inactive: state="Source inactive"; break;
        case Observation::Exit: state="Waiting for exit phase"; break;
        case Observation::Rejected: state="Condition "+std::to_string(result.Condition+1)+" is false"; break;
        case Observation::Chosen: state="Transition taken"; break;
        case Observation::Preempted:
        {
            auto first = std::find_if(edges.begin(),edges.end(),[&](const auto& e){return e.ID==result.Winner;});
            if (first!=edges.end())
                state="Priority "+std::to_string(first->Priority)+" to "+GraphStateLabel(definition,first->To)+" won";
            break;
        }
        case Observation::Unknown: state=evaluation.Transitioning ? "Blending another transition" : "No decision observed"; break;
    }
    return {result,(preview ? "Preview · " : "Play · ")+state};
}
}

namespace
{
// The header and operator use vector glyphs in place of icon fonts. Retain
// keyboard focus feedback on their otherwise invisible hit regions.
bool RuleButton(const char* id, ImVec2 size)
{
    const bool pressed=ImGui::InvisibleButton(id,size);
    ImGui::RenderNavHighlight(ImGui::GetCurrentContext()->LastItemData.Rect,ImGui::GetItemID());
    return pressed;
}
}

void SkeletalGraphPanel::CancelRuleGesture()
{
    if (m_RuleMove>=0)
    {
        const auto& id = m_RuleDraft ? m_RuleDraft->ID : m_SelectedEdge;
        m_RuleViews[id].Offsets[m_RuleMove] = m_RuleMoveStart;
    }
    m_RuleMove = -1;
    m_RuleWire.reset();
}

void SkeletalGraphPanel::EditRuleConnections(const SkeletalGraphTransition& edge)
{
    if (m_RuleDraft) return;
    m_RulePriorEdge = m_SelectedEdge;
    m_RulePriorState = m_SelectedState;
    m_RuleSource = m_Draft.States[edge.From].ID;
    m_RuleTarget = m_Draft.States[edge.To].ID;
    m_RewireView = m_RuleViews[edge.ID];
    m_RuleDraft = edge;
    m_ReplaceRule = true;
    m_RuleAlways = false;
    m_SelectedEdge.clear();
}

bool SkeletalGraphPanel::DrawRuleDetails(bool editable)
{
    const int index = EdgeIndex();
    const bool draft = index<0;
    if (draft && !m_RuleDraft) return false;
    auto& edge = draft ? *m_RuleDraft : m_Draft.Transitions[index];
    ImGui::PushID(edge.ID.c_str());
    ImGui::BeginDisabled(!editable || (!draft && HasRuleDraft()));
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Priority");
    ImGui::SameLine(std::max(width*.5f,ImGui::GetCursorPosX()));
    ImGui::SetNextItemWidth(-1);
    bool changed = ImGui::DragScalar("##priority",ImGuiDataType_U32,&edge.Priority,1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Lowest number first. Use a distinct priority per source.");
    bool exit = edge.ExitTime.has_value();
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_FrameBg,IM_COL32(22,25,27,255));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,1.f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{5,0});
    const bool exitChanged=ImGui::Checkbox("Exit phase",&exit);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    if (exitChanged)
    {
        if (!exit && !draft && edge.Conditions.empty()) ImGui::OpenPopup("Exit only");
        else
        {
            edge.ExitTime = exit ? std::optional<double>(1) : std::nullopt;
            m_RuleAlways = false;
            changed = true;
        }
    }
    if (ImGui::BeginPopup("Exit only"))
    {
        ImGui::TextUnformatted("Without an exit phase this transition is unconditional.");
        if (ImGui::Button("Use Always"))
        {
            edge.ExitTime.reset();
            changed = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (edge.ExitTime)
    {
        ImGui::SetNextItemWidth(-1);
        changed |= RuleScalar("##phase",*edge.ExitTime,0,1,"%.5g");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Minimum normalized phase. 1 waits for a full cycle.");
    }
    ImGui::EndDisabled();
    if (const auto issue=RuleIssue(edge); !issue.empty()) ImGui::TextWrapped("%s",issue.c_str());
    ImGui::PopID();
    return !draft && changed;
}

bool SkeletalGraphPanel::DrawRulePanel(const SkeletalGraphPlayback* playback,bool editable)
{
    using namespace GraphUI;
    const int selected = EdgeIndex();
    const bool draft = selected<0;
    if (draft && !m_RuleDraft) return false;
    auto& edge = draft ? *m_RuleDraft : m_Draft.Transitions[selected];
    if (edge.From>=m_Draft.States.size() || edge.To>=m_Draft.States.size() ||
        (draft && (m_Draft.States[edge.From].ID!=m_RuleSource || m_Draft.States[edge.To].ID!=m_RuleTarget)))
    {
        CancelRule();
        return false;
    }
    const bool parked = !draft && HasRuleDraft();
    if (parked) editable=false;
    const auto from = GraphStateLabel(m_Draft,edge.From), to = GraphStateLabel(m_Draft,edge.To);
    ImGui::PushID(edge.ID.c_str());
    const float s = ImGui::GetFontSize()/18.f;
    const auto top = ImGui::GetCursorScreenPos(), available = ImGui::GetContentRegionAvail();
    const float w = available.x;
    auto* header = ImGui::GetWindowDrawList();
    Grid(top,{top.x+w,top.y+available.y},48*s);
    const auto text = ImGui::GetColorU32(ImGuiCol_Text);
    const auto quiet = IM_COL32(163,168,171,255);
    auto& view = m_RuleViews[edge.ID];
    bool changed=false, create=false, cancel=false, reverse=false, erase=false, resume=false;
    const float padding=ImGui::GetStyle().FramePadding.x;
    const float buttons=draft ? ImGui::CalcTextSize("Create").x+ImGui::CalcTextSize("Cancel").x+
        4*padding+ImGui::GetStyle().ItemSpacing.x+22*s :
        parked ? ImGui::CalcTextSize("Resume draft").x+2*padding+18*s : (editable ? 80.f : 18.f)*s;
    const float limit = top.x+std::max(20*s,w-buttons);
    const auto title = (draft ? "Draft    " : std::string{})+from;
    auto* bold=ImGui::GetIO().Fonts->Fonts[0];
    const float titleSize=21*s;
    const auto titleWidth=[&](const std::string& str) { return bold->CalcTextSizeA(titleSize,FLT_MAX,0,str.c_str()).x; };
    ImGui::PushClipRect(top,{limit,top.y+43*s},true);
    const auto y=top.y+24*s;
    header->AddText(bold,titleSize,{top.x+18*s,y-titleSize*.5f},text,title.c_str());
    const float x=top.x+25*s+titleWidth(title);
    DirectionArrow(header,{x,y},text,s);
    header->AddText(bold,titleSize,{x+18*s,y-titleSize*.5f},text,to.c_str());
    ImGui::PopClipRect();
    const float hintX=x+titleWidth(to)+38*s;
    if (editable)
    {
        ImGui::SetCursorScreenPos({top.x+12*s,top.y+7*s});
        if (RuleButton("Change destination",{std::min(hintX,limit)-top.x-12*s,31*s}))
            ImGui::OpenPopup("Destination");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s -> %s · click to change destination",from.c_str(),to.c_str());
        if (ImGui::BeginPopup("Destination"))
        {
            ImGui::TextDisabled("Change destination");
            for (unsigned i=0;i<m_Draft.States.size();++i)
            {
                if (!CanConnect(edge.From,i)) continue;
                ImGui::PushID(m_Draft.States[i].ID.c_str());
                const bool compatible=!edge.MatchPhase || m_Draft.States[i].Loop;
                if (ImGui::MenuItem(GraphStateLabel(m_Draft,i).c_str(),nullptr,edge.To==i,compatible) && edge.To!=i)
                {
                    edge.To=i;
                    if (draft) m_RuleTarget=m_Draft.States[i].ID;
                    changed=true;
                }
                if (!compatible && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Turn off Match phase for a non-looping destination.");
                ImGui::PopID();
            }
            ImGui::EndPopup();
        }
    }
    ImGui::SetCursorScreenPos({limit,top.y+10*s});
    if (parked) resume=ImGui::Button("Resume draft");
    else if (draft)
    {
        const auto issue = RuleIssue(edge);
        ImGui::BeginDisabled(!editable || !issue.empty() || !m_LooseTests.empty() ||
                             (edge.Conditions.empty() && !edge.ExitTime && !m_RuleAlways));
        create=PropertyUI::PrimaryButton(m_ReplaceRule ? "Apply" : "Create");
        ImGui::EndDisabled();
        ImGui::SameLine();
        cancel=ImGui::Button("Cancel");
    }
    else if (editable)
    {
        ImGui::BeginDisabled(!CanConnect(edge.To,edge.From) || m_Draft.Transitions.size()>=512);
        reverse = RuleButton("Create reverse",{28*s,26*s});
        const bool hot = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
        const auto ink = hot ? text : quiet;
        for (int d : {-1,1})
        {
            const float a=limit+14*s, b=y+4*d*s;
            header->AddLine({a-7*s,b},{a+7*s,b},ink,1.5f*s);
            header->AddLine({a+7*d*s,b},{a+3*d*s,b+4*d*s},ink,1.5f*s);
        }
        if (hot) ImGui::SetTooltip("Create reverse · start an independent rule from %s to %s",to.c_str(),from.c_str());
        ImGui::EndDisabled();
        ImGui::SameLine();
        erase=RuleButton("Delete",{28*s,26*s});
        const auto a = ImGui::GetItemRectMin();
        for (int d : {-1,1}) header->AddLine({a.x+9*s,y+5*d*s},{a.x+19*s,y-5*d*s},ImGui::IsItemHovered()?Gold:quiet,1.5f*s);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Delete transition");
    }
    // Keep the rule canvas fixed as the character enters and leaves the source state.
    const bool preview=playback && playback==m_Preview.get();
    const auto observed=playback && !draft && !parked && !m_EditPending && !changed ?
        ObserveRule(m_Draft,edge,*playback,preview) : RuleReadout{};
    const char* hint = !observed.Caption.empty() ? observed.Caption.c_str() :
        draft && !m_LooseTests.empty() ? "Finish the highlighted connections." :
        "Drag an input here to add a condition.";
    const auto hintWidth = ImGui::CalcTextSize(hint).x;
    if ((!observed.Caption.empty() || editable) && limit-hintX>hintWidth+16*s)
        header->AddText({limit-hintWidth-16*s,y-9*s},quiet,hint);

    ImGui::SetCursorScreenPos({top.x,top.y+45*s});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ImGui::BeginChild("##rule-body",{0,0},false,ImGuiWindowFlags_HorizontalScrollbar|ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();
    auto* window=ImGui::GetCurrentWindow();
    const auto size=window->InnerRect.GetSize();
    const auto origin=ImGui::GetCursorScreenPos();
    auto* ink=ImGui::GetWindowDrawList();
    const bool hovered=ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const auto mouse=ImGui::GetMousePos();
    const int count=int(edge.Conditions.size());
    if (view.Selection>=2+2*count) view.Selection=-1;
    const bool multiple=count>1;
    const float rowHeight=122;
    const float contentHeight=std::max(154.f,count*rowHeight);
    const float margin=std::max(3.f,(size.y/s-contentHeight)*.5f+(multiple ? 5 : 7));
    const float minWidth=multiple ? 730.f : count ? 574.f : 259.f;
    const float room=std::max(minWidth,size.x/s);
    const float span=std::clamp(room-32,minWidth-32,752.f);
    const float gap=(span-(multiple ? 604 : 501))/(multiple ? 3 : 2);
    const float left=std::max(16.f,(room-span)*.5f-8);
    const auto pos=[&](int key,float dx,float dy) {
        auto& offset=view.Offsets[key];
        return ImVec2{origin.x+(dx+offset.x)*s,origin.y+(dy+offset.y)*s};
    };
    const auto pt=[&](ImVec2 a,float dx,float dy) { return ImVec2{a.x+dx*s,a.y+dy*s}; };
    const auto out=pos(0,count ? left+span-227 : (room-227)*.5f,margin);
    const auto all=pos(1,left+span-227-gap-103,margin);
    const auto outputPin=pt(out,14,53);
    const auto allPin=pt(all,89,53);
    int hit=-1, hitRow=-1, remove=-1;
    bool looseAdd=false;
    const GraphParameter* add=nullptr;
    int replace=-1;
    m_RulePorts.clear();
    const auto pin=[&](int row,RuleSocket kind,ImVec2 point,ImU32 color,bool connected) {
        m_RulePorts.push_back({row,kind,point});
        if (connected)
        {
            const bool right=kind==RuleSocket::Input || kind==RuleSocket::Result || kind==RuleSocket::Join;
            const float inset=kind==RuleSocket::Input || kind==RuleSocket::Join ||
                (kind==RuleSocket::Transition && row<0) ? 14.f : 12.f;
            ink->AddLine(point,pt(point,right ? inset+1 : -inset-1,0),color,2.4f*s);
        }
        Pin(point,color,connected,s);
    };
    const auto wire=[&](ImVec2 a,ImVec2 b,ImU32 color) {
        const float step=std::max(26*s,std::abs(b.x-a.x)*.5f);
        ink->AddBezierCubic(a,{a.x+step,a.y},{b.x-step,b.y},b,color,2.4f*s);
    };
    const auto card=[&](int key,ImVec2 a,float width,float height,const char* label,ImU32 color) {
        const auto b=pt(a,width,height);
        Card(a,b,label,color,view.Selection==key,s);
        if (hovered && ImRect(a,b).Contains(mouse)) { hit=key; hitRow=key<2?-1:key/2-1; }
        ImGui::SetCursorScreenPos(a);
        ImGui::Dummy({width*s,height*s});
    };
    const auto at=[&](ImVec2 base,float dx,float dy,float width) {
        ImGui::SetCursorScreenPos(pt(base,dx,dy));
        ImGui::SetNextItemWidth(width*s);
    };
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{6*s,2*s});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,3*s);
    ImGui::PushStyleColor(ImGuiCol_FrameBg,IM_COL32(22,25,27,255));
    ImGui::BeginDisabled(!editable);
    if (multiple)
    {
        const auto height=std::max(83.f,72.f+24.f*(count-1));
        card(1,all,103,height,"All",GraphUI::Input);
        wire(pt(allPin,14,0),pt(outputPin,-14,0),Boolean);
        pin(-1,RuleSocket::Join,allPin,Boolean,true);
        if (hit==1) ImGui::SetTooltip("Every connected test must pass at the same time.");
    }
    for (int row=0; row<count; ++row)
    {
        ImGui::PushID(row);
        auto& test=edge.Conditions[row];
        const auto* param=RuleInput(m_Draft,test.Parameter);
        const bool trigger=param && param->Type==GraphParameterType::Trigger;
        const bool boolean=param && param->Type==GraphParameterType::Boolean;
        const auto tint=boolean || trigger ? Boolean : Number;
        const auto loose=draft && m_LooseTests.count(row) ? m_LooseTests.at(row) : 0;
        const auto rowY=margin+row*rowHeight;
        const auto source=pos(2+2*row,left,rowY);
        const auto cmp=pos(3+2*row,left+156+gap,rowY+27);
        const auto head=pt(source,142,53), lhs=pt(cmp,12,26), result=pt(cmp,106,26);
        const auto dest=multiple?pt(all,12,53+row*24):outputPin;
        if (!(loose&MissingInput)) wire(pt(head,14,0),pt(lhs,-12,0),tint);
        if (!(loose&MissingResult)) wire(pt(result,12,0),pt(dest,multiple ? -12 : -14,0),Boolean);
        card(2+2*row,source,156,83,"Input",boolean || trigger ? Output : GraphUI::Input);
        card(3+2*row,cmp,118,boolean || trigger ? 54 : 83,nullptr,GraphUI::Input);
        pin(row,RuleSocket::Input,head,tint,!(loose&MissingInput));
        pin(row,RuleSocket::Left,lhs,tint,!(loose&MissingInput));
        pin(row,RuleSocket::Result,result,Boolean,!(loose&MissingResult));
        if (multiple) pin(row,RuleSocket::Transition,dest,Boolean,!(loose&MissingResult));
        ImGui::PushStyleColor(ImGuiCol_FrameBg,0u);
        at(source,7,42,118);
        if (const auto* choice=RulePicker(m_Draft,"##parameter",param ? param->Label().c_str() : "Missing input",ImGuiComboFlags_NoArrowButton))
        { replace=row; add=choice; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s · click to replace",test.Parameter.c_str());
        if (boolean)
        {
            at(cmp,24,15,70);
            const bool truth=(test.Value!=0)!=(test.Comparison==GraphComparison::NotEqual);
            if (ImGui::Button("##boolean",{70*s,23*s}))
            { test.Value=test.Value==0 ? 1 : 0; changed=true; }
            const char* caption=truth ? "is true" : "is false";
            const auto center=pt(cmp,59,17);
            ink->AddText({center.x-ImGui::CalcTextSize(caption).x*.5f,center.y},text,caption);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to negate");
        }
        else if (trigger) ink->AddText(pt(cmp,42,17),text,"fires");
        else
        {
            at(cmp,34,15,52);
            if (ImGui::GetIO().KeyAlt)
            {
                if (RuleButton("##operator",{52*s,22*s}))
                {
                    switch (test.Comparison)
                    {
                        case GraphComparison::AtLeast: test.Comparison=GraphComparison::Less; break;
                        case GraphComparison::Less: test.Comparison=GraphComparison::AtLeast; break;
                        case GraphComparison::Equal: test.Comparison=GraphComparison::NotEqual; break;
                        case GraphComparison::NotEqual: test.Comparison=GraphComparison::Equal; break;
                    }
                    changed=true;
                }
            }
            else if (ImGui::BeginCombo("##operator","",ImGuiComboFlags_NoArrowButton))
            {
                for (int i=0; i<4; ++i)
                {
                    ImGui::PushID(i);
                    const auto op=GraphComparison(i);
                    if (ImGui::Selectable(RuleOperator(op),op==test.Comparison) && op!=test.Comparison)
                    { test.Comparison=op; changed=true; }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            if (test.Comparison==GraphComparison::AtLeast)
            {
                ink->AddLine(pt(cmp,54,21),pt(cmp,64,24),text,2*s);
                ink->AddLine(pt(cmp,64,24),pt(cmp,54,27),text,2*s);
                ink->AddLine(pt(cmp,54,31),pt(cmp,64,31),text,2*s);
            }
            else
            {
                const auto* op=RuleOperator(test.Comparison);
                const auto center=pt(cmp,59,17);
                ink->AddText(nullptr,18*s,{center.x-ImGui::CalcTextSize(op).x*.5f,center.y},text,op);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Choose comparison · Option/Alt-click to invert");
        }
        ImGui::PopStyleColor();
        if (!boolean && !trigger)
        {
            Pin(pt(cmp,12,60),Number,false,s);
            at(cmp,25,49,79);
            if (param && param->Type==GraphParameterType::Integer)
            {
                int32_t value=int32_t(test.Value);
                if (ImGui::DragScalar("##threshold",ImGuiDataType_S32,&value,1))
                { test.Value=value; changed=true; }
            }
            else changed |= RuleScalar("##threshold",test.Value,-std::numeric_limits<float>::max(),
                                     std::numeric_limits<float>::max(),test.Value==std::round(test.Value*100)/100 ? "%.2f" : "%.9g");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Double-click to enter an exact threshold · %.17g",test.Value);
        }
        if (param && !observed.Caption.empty() && !changed && !add)
        {
            // Selection short-circuits at the first rejection. Never re-run the
            // comparison against newer inputs or infer results during a fade.
            using Decision = SkeletalGraphPlayback::RuleObservation;
            const auto& decision=observed.Decision;
            const bool passed=decision.State==Decision::Chosen ||
                (decision.State==Decision::Rejected && size_t(row)<decision.Condition);
            const bool failed=decision.State==Decision::Rejected && size_t(row)==decision.Condition;
            const auto mark=pt(cmp,91,26);
            if (passed)
            {
                const auto mint=IM_COL32(118,216,171,255);
                ink->AddLine(pt(mark,-4,0),pt(mark,-1,3),mint,1.8f*s);
                ink->AddLine(pt(mark,-1,3),pt(mark,4,-4),mint,1.8f*s);
            }
            if (failed)
                for (int side : {-1,1})
                    ink->AddLine(pt(mark,-3,-3*side),pt(mark,3,3*side),IM_COL32(242,151,132,255),1.8f*s);
            const auto index=playback->Graph().ParameterIndices.at(param->ID);
            const auto latched=playback->InspectInput(index);
            char numeric[32];
            std::snprintf(numeric,sizeof(numeric),param->Type==GraphParameterType::Integer ? "%.0f" : "%.5g",latched.Value);
            const char* value=trigger ? (decision.State==Decision::Chosen ? "consumed" : latched.Value ? "armed" : "idle") :
                boolean ? (latched.Value ? "true" : "false") : numeric;
            const float width=ImGui::CalcTextSize(value).x;
            if (width<=84*s)
                ink->AddText(pt(source,143-width/s,5),IM_COL32(223,241,233,255),value);
            if (hovered && ImRect(source,pt(source,156,29)).Contains(mouse) && !RuleGesture())
            {
                using Source = SkeletalGraphPlayback::InputSource;
                const char* originName=latched.Source==Source::Default ? "default" :
                    latched.Source==Source::ActorTest ? "actor test" : preview ? "preview" : "gameplay";
                if (param->Type==GraphParameterType::Float) std::snprintf(numeric,sizeof(numeric),"%.9g",latched.Value);
                ImGui::SetTooltip("%s  %s  (%s)",param->ID.c_str(),value,originName);
            }
        }
        ImGui::PopID();
    }
    card(0,out,227,147,"Output",Output);
    pin(-1,RuleSocket::Transition,outputPin,Boolean,count && (multiple || !draft || m_LooseTests.empty()));
    const bool always=!count && !edge.ExitTime && (!draft || m_RuleAlways);
    ImGui::BeginDisabled(count>=128);
    at(out,26,42,135);
    ImGui::PushStyleColor(ImGuiCol_FrameBg,0u);
    if (const auto* choice=RulePicker(m_Draft,"##add",always ? "Always" : count ? "Transition" : "Add input",
                                      count ? ImGuiComboFlags_NoArrowButton : 0))
        add=choice;
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Choose or drop an input. Multiple tests must all pass.");
    ImGui::EndDisabled();
    if (draft && !count && !always && !edge.ExitTime)
    {
        ImGui::SetCursorScreenPos(pt(out,159,42));
        if (ImGui::Button("Always")) m_RuleAlways=true;
    }
    if (m_Draft.Poses)
    {
        Pin(pt(out,14,87),Boolean,false,s);
        const bool loops=m_Draft.States[edge.From].Loop && m_Draft.States[edge.To].Loop;
        ImGui::BeginDisabled(!loops && !edge.MatchPhase);
        ink->AddText(pt(out,32,78),text,"Match phase");
        ImGui::SetCursorScreenPos(pt(out,193,78));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,1.f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{5*s,0});
        changed |= ImGui::Checkbox("##match",&edge.MatchPhase);
        ImGui::PopStyleVar(2);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Start at the source gait phase. Requires two looping states.");
    }
    Pin(pt(out,14,120),Number,false,s);
    ink->AddText(pt(out,32,111),text,"Duration");
    at(out,125,109,86);
    changed |= RuleScalar("##fade",edge.Fade,0,10,
        edge.Fade==std::round(edge.Fade*100)/100 ? "%.2f s" : "%.5g s");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Crossfade duration in seconds. Double-click to type.");

    // A port corresponds to precisely one side of a typed condition. All
    // represents runtime conjunction and has no alternate interpretation.
    const auto rowParameter=[&](int i) { return RuleInput(m_Draft,edge.Conditions[i].Parameter); };
    const auto allowed=[&](RulePort a, RulePort b) {
        if (a.Kind==RuleSocket::Left || a.Kind==RuleSocket::Transition) std::swap(a,b);
        if (a.Kind==RuleSocket::Input && b.Kind==RuleSocket::Left)
        {
            const auto* source=rowParameter(a.Row);
            const auto* target=rowParameter(b.Row);
            return source && target && source->Type==target->Type;
        }
        return b.Kind==RuleSocket::Transition && (a.Kind==RuleSocket::Result ?
            (b.Row==a.Row || !multiple) : a.Kind==RuleSocket::Join && b.Row<0);
    };
    const RulePort* hot=nullptr;
    for (const auto& port : m_RulePorts)
    {
        const bool ready=m_RuleWire && allowed(*m_RuleWire,port);
        const auto area=ImRect(pt(port.Position,-10,-10),pt(port.Position,10,10));
        if (editable && hovered && area.Contains(mouse)) hot=&port;
        if (ready || hot==&port)
            ink->AddCircle(port.Position,9*s,ready ? Gold : text,16,1.6f*s);
    }
    int disconnect=-1;
    unsigned side=0;
    const bool mouseReady=hovered && !ImGui::IsAnyItemHovered();
    const bool keyboard=ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput;
    if (editable && !ImGui::IsAnyItemActive())
    {
        if (mouseReady && hot && !RuleGesture())
            ImGui::SetTooltip("Drag to connect · right-click for wiring options");
        if (mouseReady && ImGui::IsMouseClicked(0))
        {
            ImGui::FocusWindow(window);
            view.Selection=hit;
            if (hot) m_RuleWire=*hot;
            else if (hit>=0)
            {
                m_RuleMove=hit;
                m_RuleMoveStart=view.Offsets.at(hit);
            }
            if (RuleGesture()) ImGui::SetActiveID(ImGui::GetID("##drag"),window);
        }
        if ((hovered && ImGui::IsMouseClicked(1)) || (keyboard && !ImGui::GetCurrentContext()->NavId &&
                                               ImGui::IsKeyPressed(ImGuiKey_Space,false)))
        {
            m_RuleContext=hovered ? hitRow : -1;
            m_RuleOrigin.reset();
            m_TestFilter.Clear();
            ImGui::OpenPopup("Add predicate");
        }
        if (keyboard && view.Selection>=2 &&
            (ImGui::IsKeyPressed(ImGuiKey_Delete,false) || ImGui::IsKeyPressed(ImGuiKey_Backspace,false)))
            remove=view.Selection/2-1;
    }
    if (RuleGesture())
    {
        const auto drag=ImGui::GetID("##drag");
        ImGui::KeepAliveID(drag);
        if (!editable || ImGui::GetActiveID()!=drag || ImGui::IsKeyPressed(ImGuiKey_Escape,false))
            CancelRuleGesture();
        else if (m_RuleWire)
        {
            const auto start=*m_RuleWire;
            const bool right=start.Kind==RuleSocket::Input || start.Kind==RuleSocket::Result || start.Kind==RuleSocket::Join;
            wire(right?start.Position:mouse,right?mouse:start.Position,Gold);
            if (hot && !allowed(start,*hot) && (hot->Kind!=start.Kind || hot->Row!=start.Row))
                ImGui::SetTooltip("Connect an input to a matching comparison, or its result to the rule.");
            if (ImGui::IsMouseReleased(0) && hovered)
            {
                if (hot && allowed(start,*hot))
                {
                    auto a=start, b=*hot;
                    if (!right) std::swap(a,b);
                    if (a.Kind==RuleSocket::Join)
                    {
                        for (auto& pair:m_LooseTests) pair.second &= ~MissingResult;
                    }
                    else if (a.Kind==RuleSocket::Input)
                    {
                        const auto* source=rowParameter(a.Row);
                        auto& test=edge.Conditions[b.Row];
                        if (source->ID!=test.Parameter)
                        {
                            test.Parameter=source->ID;
                            changed=true;
                        }
                        m_LooseTests[b.Row]&=~MissingInput;
                    }
                    else m_LooseTests[a.Row]&=~MissingResult;
                    for (auto i=m_LooseTests.begin(); i!=m_LooseTests.end();)
                        if (!i->second) i=m_LooseTests.erase(i); else ++i;
                }
                else if (!hot && hit<0)
                {
                    m_RuleContext=start.Row;
                    m_RuleOrigin=start.Kind;
                    m_TestFilter.Clear();
                    ImGui::OpenPopup("Add predicate");
                }
            }
        }
        else if (ImGui::IsMouseDragging(0))
        {
            const auto delta=ImGui::GetMouseDragDelta(0);
            auto& offset=view.Offsets.at(m_RuleMove);
            offset={m_RuleMoveStart.x+delta.x/s,m_RuleMoveStart.y+delta.y/s};
        }
        if (!ImGui::IsMouseDown(0))
        {
            if (ImGui::GetActiveID()==drag) ImGui::ClearActiveID();
            m_RuleWire.reset();
            m_RuleMove=-1;
        }
    }
    if (editable && ImGui::BeginPopup("Add predicate"))
    {
        const int row=m_RuleContext;
        const auto* parameter=row>=0 && row<count ? rowParameter(row) : nullptr;
        GraphUI::Search(m_TestFilter,"Find an input or operation",14*ImGui::GetFontSize());
        const auto choice=[&](const char* name) {
            return m_TestFilter.PassFilter(name) && ImGui::MenuItem(name);
        };
        if (parameter)
        {
            auto& test=edge.Conditions[row];
            const auto connect=[&](unsigned mask) {
                if (auto i=m_LooseTests.find(row);i!=m_LooseTests.end())
                    if (!(i->second &= ~mask)) m_LooseTests.erase(i);
            };
            if (!m_RuleOrigin)
            {
                if (choice("Disconnect input")) { disconnect=row; side=MissingInput; }
                if (choice("Disconnect result")) { disconnect=row; side=MissingResult; }
                if (choice("Remove condition")) remove=row;
            }
            if (m_RuleOrigin==RuleSocket::Result)
            {
                if (choice(multiple ? "Connect to All" : "Connect to Transition")) connect(MissingResult);
            }
            if (!m_RuleOrigin || m_RuleOrigin==RuleSocket::Input)
            {
                ImGui::Separator();
                const bool boolean=parameter->Type==GraphParameterType::Boolean;
                const bool trigger=parameter->Type==GraphParameterType::Trigger;
                const char* names[]={"Equal","Not equal","Less","At least"};
                for (int i=0;i<(trigger ? 1 : boolean ? 2 : 4);++i)
                    if (choice(trigger ? "Fires" : boolean ? (i ? "Is false" : "Is true") : names[i]))
                    {
                        const auto op=boolean || trigger ? GraphComparison::Equal : GraphComparison(i);
                        const auto value=boolean ? double(i==0) : test.Value;
                        changed |= op!=test.Comparison || test.Value!=value;
                        test.Comparison=op;
                        test.Value=value;
                        connect(MissingInput);
                    }
            }
        }
        if (!m_RuleOrigin && choice("Frame rule"))
        {
            view={};
            ImGui::SetScrollX(window,0);
            ImGui::SetScrollY(window,0);
        }
        if (!m_RuleOrigin || m_RuleOrigin==RuleSocket::Left || m_RuleOrigin==RuleSocket::Transition)
        {
            ImGui::Separator();
            ImGui::TextDisabled(row>=0 ? "Replace input" : "Add condition");
            for (const auto& p : m_Draft.Parameters)
            {
                if (p.Type==GraphParameterType::Target || (row<0 && count>=128) ||
                    (m_RuleOrigin==RuleSocket::Left && parameter && p.Type!=parameter->Type)) continue;
                const auto label=p.ID+"   "+RuleType(p.Type);
                if (m_TestFilter.PassFilter(label.c_str()) && ImGui::Selectable(label.c_str()))
                { add=&p; replace=row; }
            }
        }
        if (m_RuleOrigin==RuleSocket::Join && choice("Connect to Transition"))
        {
            for (auto i=m_LooseTests.begin(); i!=m_LooseTests.end();)
                if (!(i->second &= ~MissingResult)) i=m_LooseTests.erase(i); else ++i;
        }
        ImGui::EndPopup();
    }
    ImGui::EndDisabled();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    if (editable && ImGui::BeginDragDropTargetCustom(window->InnerRect,ImGui::GetID("##rule-drop")))
    {
        if (const auto* payload=ImGui::AcceptDragDropPayload("HZ_GRAPH_INPUT",
                    ImGuiDragDropFlags_AcceptBeforeDelivery|ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
        {
            const auto* input=RuleInput(m_Draft,m_DragInput);
            if (!input || input->Type==GraphParameterType::Target)
                ImGui::SetTooltip("Choose a Float, Int, Bool or Trigger.");
            else if (hitRow<0 && count>=128) ImGui::SetTooltip("Maximum of 128 conditions per rule.");
            else if (payload->DataSize==sizeof(m_Identity) && !std::memcmp(payload->Data,&m_Identity,sizeof(m_Identity)))
            {
                ink->AddRect(window->InnerRect.Min,window->InnerRect.Max,Gold,3*s,0,2*s);
                looseAdd=hit<0 && ImGui::GetIO().KeyShift;
                const char* action=hitRow>=0 ? "Replace input" : hit>=0 ? "Add condition" :
                    looseAdd ? "Place unwired" : "Add condition · Shift to wire manually";
                ImGui::SetTooltip("%s · %s",input->ID.c_str(),action);
                if (payload->IsDelivery()) { add=input; replace=hitRow; }
            }
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy({std::min(room,minWidth)*s,contentHeight*s});
    ImGui::EndChild();
    ImGui::PopID();

    if (resume) { m_SelectedEdge.clear(); m_SelectedState=m_RuleSource; }
    if (cancel) { CancelRule(); return false; }
    if (create) return CommitRule();
    if (reverse) BeginTransition(edge.To,edge.From);
    if (erase) return DeleteTransition(unsigned(selected));
    if (add && replace>=0 && replace<count)
    {
        auto& test=edge.Conditions[replace];
        if (test.Parameter!=add->ID)
        {
            auto* old=RuleInput(m_Draft,test.Parameter);
            if (old && old->Type==add->Type) test.Parameter=add->ID;
            else test=InitialTest(*add);
            changed=true;
        }
        if (auto i=m_LooseTests.find(replace);i!=m_LooseTests.end())
            if (!(i->second &= ~MissingInput)) m_LooseTests.erase(i);
    }
    else if (add && count<128)
    {
        EditRuleConnections(edge);
        m_RuleDraft->Conditions.push_back(InitialTest(*add));
        if (looseAdd) m_LooseTests[count]=MissingInput|MissingResult;
        m_RuleAlways=false;
    }
    if (disconnect>=0)
    {
        EditRuleConnections(edge);
        m_LooseTests[disconnect]|=side;
    }
    if (remove>=0 && remove<count)
    {
        // Never turn a live rule into Always as a side effect of deleting a pin.
        if (count==1 && !edge.ExitTime) EditRuleConnections(edge);
        auto& rows=m_RuleDraft ? m_RuleDraft->Conditions : edge.Conditions;
        rows.erase(rows.begin()+remove);
        std::map<int,unsigned> remaining;
        for (const auto& [i,bits]:m_LooseTests)
            if (i!=remove) remaining[i>remove?i-1:i]=bits;
        m_LooseTests=std::move(remaining);
        view={};
        changed=!m_RuleDraft;
    }
    return !draft && changed;
}
