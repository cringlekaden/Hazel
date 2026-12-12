#include "SkeletalGraphPanel.h"
#include <imgui_internal.h>
#include "Hazel/Scene/Entity.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace Hazel
{
bool SkeletalGraphPanel::DrawBlendSpace(SkeletalGraphState& state, SkeletalGraphPlayback* playback, bool editable, Scene* scene, const Entity* rig)
{
    const bool two = bool(state.Directional);
    const size_t count = two ? state.Directional->Points.size() : state.Blend->Points.size();
    const auto location = [&](size_t index) {
        if (two) return index == 0 ? glm::vec2(0) : state.Directional->Points[index-1].Position;
        return glm::vec2(index == 0 ? state.Blend->Position : state.Blend->Points[index-1].Position, 0);
    };
    ImGui::TextUnformatted(two ? "Directional blend space" : "Blend axis");
    const uint64_t actor = rig ? uint64_t(Entity(*rig).GetUUID()) : 0;
    if (!editable && playback && actor)
    {
        ImGui::SameLine();
        bool test = m_OverrideActor==actor;
        if (ImGui::Checkbox("Test position",&test)) m_OverrideActor = test ? actor : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag the point to write the connected float inputs on this actor.");
    }
    const auto origin = ImGui::GetCursorScreenPos();
    const ImVec2 size(std::max(96.f, ImGui::GetContentRegionAvail().x), two ? std::max(120.f, ImGui::GetContentRegionAvail().y - 64.f) : 108.f);
    const ImVec2 center(origin.x + size.x / 2, origin.y + size.y / 2);
    m_BlendCenter = {center.x, center.y};
    ImGui::InvisibleButton("##blend-plane", size);
    float extent = 1;
    for (size_t i = 0; i <= count; ++i)
    {
        const auto p = location(i);
        extent = std::max({extent, std::abs(p.x), std::abs(p.y)});
    }
    if (!ImGui::IsItemActive() || ImGui::IsItemActivated())
        m_BlendScale = ((two ? std::min(size.x, size.y) : size.x) / 2 - 30) / extent;
    const auto screen = [&](glm::vec2 p){ return ImVec2(center.x + p.x*m_BlendScale, center.y - p.y*m_BlendScale); };
    auto* draw = ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + size.x, origin.y + size.y);
    draw->PushClipRect(origin, end, true);
    draw->AddRectFilled(origin,end,IM_COL32(20,26,32,255),5);
    draw->AddLine({origin.x,center.y},{end.x,center.y},IM_COL32(94,112,126,255));
    if (two) draw->AddLine({center.x,origin.y},{center.x,end.y},IM_COL32(94,112,126,255));
    for (int i : {-2,-1,1,2})
    {
        const float value = i * extent * .5f;
        char label[32];
        std::snprintf(label,sizeof(label),"%.2g",value);
        const auto tick = screen({value,0});
        draw->AddLine({tick.x,center.y-3},{tick.x,center.y+3},IM_COL32(130,149,159,170));
        draw->AddText({tick.x-ImGui::CalcTextSize(label).x/2,end.y-ImGui::GetTextLineHeight()-3},IM_COL32(147,166,178,225),label);
        if (two)
        {
            const auto vertical = screen({0,value});
            draw->AddText({origin.x+6,vertical.y-6},IM_COL32(147,166,178,225),label);
            draw->AddLine({center.x-3,vertical.y},{center.x+3,vertical.y},IM_COL32(130,149,159,170));
        }
    }
    // The compiler sorts nonzero vectors by polar angle to form the radial fan.
    if (two && count >= 3 && count <= 16)
    {
        std::array<size_t,16> order{};
        for (size_t i = 0; i < count; ++i) order[i] = i+1;
        std::sort(order.begin(), order.begin()+count, [&](auto a, auto b) {
            const auto p = location(a), q = location(b);
            return std::atan2(double(p.y),double(p.x)) < std::atan2(double(q.y),double(q.x));
        });
        for (size_t i = 0; i < count; ++i)
        {
            const auto a = location(order[i]), b = location(order[(i+1)%count]);
            const bool valid = double(a.x)*b.y-double(a.y)*b.x > 1e-6*glm::length(glm::dvec2(a))*glm::length(glm::dvec2(b));
            if (valid) draw->AddTriangleFilled(center,screen(a),screen(b),IM_COL32(83,144,162,36));
            draw->AddLine(center,screen(a),IM_COL32(80,117,131,180));
            draw->AddLine(screen(a),screen(b),valid ? IM_COL32(113,165,179,255) : IM_COL32(237,104,88,255),2);
        }
    }
    const auto mouse = ImGui::GetIO().MousePos;
    const glm::vec2 input((mouse.x-center.x)/m_BlendScale,(center.y-mouse.y)/m_BlendScale);
    const auto& states = m_Draft.States;
    auto name = [&](size_t idx) -> const std::string& {
        if (idx == 0) return state.Name;
        const auto& ref = two ? state.Directional->Points[idx-1].ClipState : state.Blend->Points[idx-1].ClipState;
        auto it = std::find_if(states.begin(),states.end(),[&](const auto& s){return s.ID == ref;});
        return it == states.end() ? ref : it->Name;
    };
    std::string axisInputs[2];
    auto axisName = [&](const char* key,const std::string& legacy,std::string& binding) {
        if (m_Draft.Poses)
        {
            const auto& graph = !m_Scope.empty() ? m_Draft.Poses->States.at(m_Scope) :
                m_StateMachine && m_Draft.Poses->States.count(state.ID) ? m_Draft.Poses->States.at(state.ID) : m_Draft.Poses->Root;
            for (const auto& n : graph.Nodes)
            {
                if (!m_StateMachine && n.ID!=m_InspectNode) continue;
                if (n.Binding != state.ID || (n.Op != PoseOp::Directional && n.Op != PoseOp::Linear)) continue;
                for (const auto& w : graph.Wires)
                    if (w.Destination == n.ID && w.Port == key)
                        for (const auto& source : graph.Nodes)
                            if (source.ID == w.Source)
                            {
                                for (const auto& parameter : m_Draft.Parameters)
                                    if (source.Op == PoseOp::Input && source.Binding == parameter.ID)
                                    { binding = parameter.ID; return parameter.Label(); }
                                return std::string(PoseOpName(source.Op));
                            }
                return std::string(key);
            }
        }
        binding = legacy;
        return legacy.empty() ? std::string(key) : legacy;
    };
    const auto horizontal = axisName("X",two ? state.Directional->ParameterX : state.Blend->Parameter,axisInputs[0]);
    const auto vertical = two ? axisName("Y",state.Directional->ParameterY,axisInputs[1]) : std::string{};
    if (two) draw->AddText({center.x+6,origin.y+6},IM_COL32(165,185,194,255),vertical.c_str());
    draw->AddText({end.x-ImGui::CalcTextSize(horizontal.c_str()).x-8,center.y+4},IM_COL32(165,185,194,255),horizontal.c_str());
    int hover = -1;
    for (size_t i = 0; i <= count; ++i)
    {
        const auto at = screen(location(i));
        draw->AddCircleFilled(at,i ? 4.f : 6.f,i ? IM_COL32(164,195,222,255) : IM_COL32(238,196,117,255));
        const char* text = i ? name(i).c_str() : two ? "Neutral" : name(0).c_str();
        const auto width = ImGui::CalcTextSize(text).x;
        draw->AddText({std::clamp(at.x+8,origin.x+3,std::max(origin.x+3,end.x-width-3)),at.y+5},
                      IM_COL32(190,206,212,255),text);
        if (std::hypot(mouse.x-at.x,mouse.y-at.y) <= 9) hover = int(i);
    }
    if (ImGui::IsItemHovered() && hover >= 0)
    {
        const auto pos = location(size_t(hover));
        ImGui::SetTooltip("%s  (%.3g, %.3g)", name(size_t(hover)).c_str(),pos.x,pos.y);
    }
    if (editable && ImGui::IsItemActivated())
    {
        m_DragSample = two && hover == 0 ? -1 : hover;
        if (two && hover > 0) m_SelectedSample = state.Directional->Points[size_t(hover)-1].ID;
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0))
    {
        if (editable && m_DragSample >= 0)
        {
            auto i = size_t(m_DragSample);
            if (i <= count)
            {
                if (two && i) state.Directional->Points[i-1].Position = input;
                else if (!two && i) state.Blend->Points[i-1].Position = input.x;
                else if (!two) state.Blend->Position = input.x;
                m_BlendDragChanged = true;
            }
        }
        else if (!editable && scene && playback && actor && m_OverrideActor==actor)
        {
            for (unsigned axis=0;axis<(two ? 2u : 1u);++axis)
                if (!axisInputs[axis].empty() && scene->SetAnimationGraphFloat(Entity(*rig),axisInputs[axis],input[axis]))
                    playback->MarkActorTest(axisInputs[axis]);
        }
        else if (editable && m_Preview && playback == m_Preview.get())
        {
            m_Preview->SetFloat(axisInputs[0],input.x);
            if (two) m_Preview->SetFloat(axisInputs[1],input.y);
            if (!m_Playing)
            {
                m_Preview->Advance(PhysicsClock3D::Interval, m_Preview->ExtractsRootMotion(),false);
                m_PreviewSeconds += PhysicsClock3D::Interval;
            }
        }
    }
    draw->PopClipRect();
    const bool released = ImGui::IsItemDeactivated();
    if (released) m_DragSample = -1;
    const bool commit = released && std::exchange(m_BlendDragChanged,false);
    ImGui::TextDisabled("X  %s", horizontal.c_str());
    const auto scope = m_StateMachine ? state.ID : m_Scope;
    const auto motionNode = playback ? playback->InspectNode(scope,m_StateMachine ? "motion" : m_InspectNode) : std::nullopt;
    if (two)
    {
        ImGui::SameLine();
        ImGui::TextDisabled("Y  %s",vertical.c_str());
        if (playback)
        {
            const auto& states = playback->Graph().Definition.States;
            auto it = std::find_if(states.begin(),states.end(),[&](const auto& s){return s.ID == state.ID;});
            const bool compiled = it != states.end() && it->Directional &&
                it->Directional->ParameterX == state.Directional->ParameterX && it->Directional->ParameterY == state.Directional->ParameterY &&
                it->Directional->Points.size() == count &&
                std::all_of(state.Directional->Points.begin(), state.Directional->Points.end(), [&](const auto& sample) {
                    return std::any_of(it->Directional->Points.begin(),it->Directional->Points.end(),[&](const auto& other) {
                        return other.ID == sample.ID && other.Position == sample.Position && other.ClipState == sample.ClipState;
                    });
                });
            if (!compiled) ImGui::TextDisabled("Samples differ from the evaluated graph.");
            else if (auto value = motionNode ? playback->InspectDirectional(*motionNode) : std::nullopt)
            {
                draw->PushClipRect(origin,end,true);
                const auto& points = state.Directional->Points;
                auto sample = [&](std::string_view id) {
                    return std::find_if(points.begin(),points.end(),[&](const auto& point){return point.ID == id;});
                };
                const auto a = sample(value->SampleA), b = sample(value->SampleB);
                if (a != points.end() && b != points.end())
                    draw->AddTriangleFilled(center,screen(a->Position),screen(b->Position),IM_COL32(94,208,177,36));
                const auto weightDot = [&](ImVec2 at,double weight) {
                    if (weight <= 0) return;
                    draw->AddCircle(at,6.f+float(weight)*6,IM_COL32(99,220,177,210),0,2);
                    char label[16];
                    std::snprintf(label,sizeof(label),"%.0f%%",100*weight);
                    draw->AddText({at.x+6,at.y-ImGui::GetTextLineHeight()-3},IM_COL32(142,235,195,255),label);
                };
                weightDot(center,value->Neutral);
                if (a!=points.end()) weightDot(screen(a->Position),value->WeightA);
                if (b!=points.end()) weightDot(screen(b->Position),value->WeightB);
                draw->AddLine(screen(value->Clamped),screen(value->Input),IM_COL32(234,163,82,255),2);
                draw->AddCircle(screen(value->Clamped),7,IM_COL32(106,236,190,255),0,2);
                draw->PopClipRect();
                if (a != points.end() && b != points.end())
                    ImGui::TextWrapped("Phase %.2f   Neutral %.0f%%   %s %.0f%%   %s %.0f%%",value->Phase,value->Neutral*100,
                        name(size_t(a-points.begin())+1).c_str(),value->WeightA*100,
                        name(size_t(b-points.begin())+1).c_str(),value->WeightB*100);
            }
        }
    }
    else if (playback)
    {
        const auto& states = playback->Graph().Definition.States;
        const auto found = std::find_if(states.begin(),states.end(),[&](const auto& s){return s.ID == state.ID;});
        if (found != states.end() && found->Blend && motionNode && motionNode->Motion>=0)
        {
            const auto weights = playback->InspectLinear(unsigned(motionNode->Motion));
            const auto& axis = *found->Blend;
            const bool matched = state.Blend->Parameter == axis.Parameter && state.Blend->Position == axis.Position &&
                std::equal(state.Blend->Points.begin(),state.Blend->Points.end(),axis.Points.begin(),axis.Points.end(),
                    [](const auto& a, const auto& b){return a.ClipState == b.ClipState && a.Position == b.Position;});
            if (!matched) { ImGui::TextDisabled("Samples differ from the evaluated graph."); return commit; }
            double position = weights.Lower ? axis.Points[weights.Lower-1].Position : axis.Position;
            if (weights.Upper) position += (axis.Points[weights.Upper-1].Position-position)*weights.UpperWeight;
            draw->PushClipRect(origin,end,true);
            draw->AddCircle(screen({float(position),0}),7,IM_COL32(106,236,190,255),0,2);
            draw->PopClipRect();
            ImGui::Text("Phase %.3f",motionNode->Phase);
            const auto label = [&](size_t point) {return name(point).c_str();};
            ImGui::Text("%s  %.1f%%",label(weights.Lower),100. * (1. - weights.UpperWeight));
            if (weights.Upper) ImGui::Text("%s  %.1f%%",label(weights.Upper),100. * weights.UpperWeight);
        }
    }
    if (editable && ImGui::BeginDragDropTargetCustom(ImRect(origin,end),ImGui::GetID("##drop-blend-clip")))
    {
        const auto* drop = ImGui::AcceptDragDropPayload("HZ_GRAPH_CLIP");
        const bool accepts = drop && drop->DataSize == sizeof(m_Identity) && std::memcmp(drop->Data,&m_Identity,sizeof(m_Identity))==0;
        ImGui::EndDragDropTarget();
        if (accepts) return PlaceBlendSample(m_DragClip,m_DragClipName,m_DragClipSource,input,hover) || commit;
    }
    return commit;
}
}
