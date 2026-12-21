#include "SkeletalGraphPanel.h"
#include "GraphUI.h"
#include "Hazel/Assets/ProjectAssets.h"
#include <misc/cpp/imgui_stdlib.h>
#include <imgui_internal.h>
#include "Hazel/Scene/Entity.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cfloat>
#include <cstring>
#include "Hazel/Assets/ImportedAsset.h"

namespace Hazel
{
// Use the actual incoming wire. A disconnected node never inherits a legacy
// parameter, even if its motion is referenced by another blend elsewhere.
std::string SkeletalGraphPanel::BlendAxisLabel(const SkeletalGraphState& state,const char* key,
                                               const std::string& legacy,std::string& binding) const
{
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
                                if (source.Op == PoseOp::Input && source.Binding == parameter.ID && parameter.Type==GraphParameterType::Float)
                                { binding = parameter.ID; return parameter.Label(); }
                            return std::string(PoseOpName(source.Op));
                        }
            return std::string(key);
        }
        return std::string(key);
    }
    binding = legacy;
    return legacy.empty() ? std::string(key) : legacy;
}

bool SkeletalGraphPanel::DrawBlendSpace(SkeletalGraphState& state, SkeletalGraphPlayback* playback, bool editable, Scene* scene, const Entity* rig)
{
    const bool two = bool(state.Directional);
    std::string axisInputs[2];
    const auto horizontal = BlendAxisLabel(state,"X",two ? state.Directional->ParameterX : state.Blend->Parameter,axisInputs[0]);
    const auto vertical = two ? BlendAxisLabel(state,"Y",state.Directional->ParameterY,axisInputs[1]) : std::string{};
    if (!two) return DrawLinearAxis(state,playback,editable,scene,rig,horizontal,axisInputs[0]);
    const size_t count = state.Directional->Points.size();
    const auto location = [&](size_t index) {
        return index == 0 ? glm::vec2(0) : state.Directional->Points[index-1].Position;
    };
    const auto top = ImGui::GetCursorScreenPos();
    const auto area = ImGui::GetContentRegionAvail();
    GraphUI::Grid(top,{top.x+area.x,top.y+area.y},48*ImGui::GetFontSize()/18);
    ImGui::SetCursorScreenPos({top.x+ImGui::GetFontSize(),top.y+3.3f*ImGui::GetFontSize()});
    ImGui::TextDisabled("Drag a sample to move it. Drag on the grid to preview.");
    const uint64_t actor = !editable && playback && playback!=m_Preview.get() && scene && rig ?
        uint64_t(Entity(*rig).GetUUID()) : 0;
    if (actor)
    {
        ImGui::SameLine();
        bool test = m_OverrideActor==actor;
        if (ImGui::Checkbox("Test position",&test)) m_OverrideActor = test ? actor : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag the point to write the connected float inputs on this actor.");
    }
    const auto origin = ImGui::GetCursorScreenPos();
    const ImVec2 size(std::max(96.f, ImGui::GetContentRegionAvail().x), std::max(120.f, ImGui::GetContentRegionAvail().y - 64.f));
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
        m_BlendScale = (std::min(size.x, size.y) / 2 - 30) / extent;
    const auto screen = [&](glm::vec2 p){ return ImVec2(center.x + p.x*m_BlendScale, center.y - p.y*m_BlendScale); };
    auto* draw = ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + size.x, origin.y + size.y);
    draw->PushClipRect(origin, end, true);

    draw->AddLine({origin.x,center.y},{end.x,center.y},IM_COL32(94,112,126,255));
    draw->AddLine({center.x,origin.y},{center.x,end.y},IM_COL32(94,112,126,255));
    for (int i : {-2,-1,1,2})
    {
        const float value = i * extent * .5f;
        char label[32];
        std::snprintf(label,sizeof(label),"%.2g",value);
        const auto tick = screen({value,0});
        draw->AddLine({tick.x,center.y-3},{tick.x,center.y+3},IM_COL32(130,149,159,170));
        draw->AddText({tick.x-ImGui::CalcTextSize(label).x/2,end.y-ImGui::GetTextLineHeight()-3},IM_COL32(147,166,178,225),label);
        {
            const auto vertical = screen({0,value});
            draw->AddText({origin.x+6,vertical.y-6},IM_COL32(147,166,178,225),label);
            draw->AddLine({center.x-3,vertical.y},{center.x+3,vertical.y},IM_COL32(130,149,159,170));
        }
    }
    // The compiler sorts nonzero vectors by polar angle to form the radial fan.
    if (count >= 3 && count <= 16)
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
        const auto& ref = state.Directional->Points[idx-1].ClipState;
        auto it = std::find_if(states.begin(),states.end(),[&](const auto& s){return s.ID == ref;});
        return it == states.end() ? ref : it->Name;
    };
    draw->AddText({center.x+6,origin.y+6},IM_COL32(165,185,194,255),vertical.c_str());
    draw->AddText({end.x-ImGui::CalcTextSize(horizontal.c_str()).x-8,center.y+4},IM_COL32(165,185,194,255),horizontal.c_str());
    int hover = -1;
    float radius=std::max(10.f,ImGui::GetTextLineHeight()*.72f);
    for (size_t i = 0; i <= count; ++i)
    {
        const auto at = screen(location(i));
        const bool selected=i && m_SelectedSample==state.Directional->Points[i-1].ID;
        draw->AddCircleFilled(at,7.f,i ? IM_COL32(86,174,213,255) : IM_COL32(238,196,117,255));
        draw->AddCircle(at,7.f,selected ? GraphUI::Gold : IM_COL32(201,222,231,255),0,2);
        const char* text = i ? name(i).c_str() : "Neutral";
        const auto width = ImGui::CalcTextSize(text).x;
        draw->AddText({std::clamp(at.x+10,origin.x+3,std::max(origin.x+3,end.x-width-3)),at.y+5},
                      IM_COL32(190,206,212,255),text);
        const float distance=std::hypot(mouse.x-at.x,mouse.y-at.y);
        if (distance<=radius) { hover=int(i); radius=distance; }
    }
    if (ImGui::IsItemHovered() && hover >= 0)
    {
        const auto pos = location(size_t(hover));
        ImGui::SetTooltip("%s  (%.3g, %.3g)", name(size_t(hover)).c_str(),pos.x,pos.y);
    }
    if (editable && ImGui::IsItemActivated())
    {
        m_DragSample = hover == 0 ? -1 : hover;
        if (hover > 0) m_SelectedSample = state.Directional->Points[size_t(hover)-1].ID;
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0))
    {
        if (editable && m_DragSample >= 0)
        {
            auto i = size_t(m_DragSample);
            if (i <= count)
            {
                if (i && state.Directional->Points[i-1].Position!=input)
                {
                    state.Directional->Points[i-1].Position = input;
                    m_BlendDragChanged = true;
                }
            }
        }
        else if (!editable && scene && playback && actor && m_OverrideActor==actor && !m_WaitForRelease)
        {
            for (unsigned axis=0;axis<2u;++axis)
                if (!axisInputs[axis].empty() && scene->SetAnimationGraphFloat(Entity(*rig),axisInputs[axis],input[axis]))
                    playback->MarkActorTest(axisInputs[axis]);
        }
        else if (editable && CurrentPreview())
        {
            if (axisInputs[0].empty() && axisInputs[1].empty())
            {
                ImGui::SetTooltip("Connect Float inputs for X and Y to preview.");
            }
            else
            {
                bool moved=false;
                for (unsigned axis=0;axis<2u;++axis)
                {
                    const auto& id=axisInputs[axis];
                    if (id.empty() || !m_Preview->SetFloat(id,input[axis])) continue;
                    const auto index=m_Preview->Graph().ParameterIndices.at(id);
                    moved |= m_Preview->InspectInput(index).Value!=double(input[axis]);
                }
                if (moved && !m_Playing)
                {
                    m_Preview->Advance(PhysicsClock3D::Interval, m_Preview->ExtractsRootMotion(),false);
                    m_PreviewSeconds += PhysicsClock3D::Interval;
                    playback=m_Preview.get();
                }
            }
        }
    }
    draw->PopClipRect();
    const bool released = ImGui::IsItemDeactivated();
    if (released) m_DragSample = -1;
    const bool commit = released && std::exchange(m_BlendDragChanged,false);
    ImGui::TextDisabled("X  %s", horizontal.c_str());
    const auto scope = m_StateMachine ? state.ID : m_Scope;
    if (commit || m_BlendDragChanged || m_EditPending) playback=nullptr;
    const auto motionNode = playback ? playback->InspectNode(scope,m_StateMachine ? "motion" : m_InspectNode) : std::nullopt;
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
    if (editable && ImGui::BeginDragDropTargetCustom(ImRect(origin,end),ImGui::GetID("##drop-blend-clip")))
    {
        const auto* drop = ImGui::AcceptDragDropPayload("HZ_GRAPH_CLIP");
        const bool accepts = drop && drop->DataSize == sizeof(m_Identity) && std::memcmp(drop->Data,&m_Identity,sizeof(m_Identity))==0;
        ImGui::EndDragDropTarget();
        if (accepts) return PlaceBlendSample(m_DragClip,m_DragClipName,m_DragClipSource,input,hover) || commit;
    }
    return commit;
}

bool SkeletalGraphPanel::DrawBlendCreation(const Ref<const MeshAsset>& mesh,bool editable)
{
    constexpr auto title = "Create blend from clips###ReviewBlend";
    const bool available = editable && mesh && mesh->Geometry.Skeleton && m_Assets &&
        m_Draft.Poses && m_Draft.LocomotionRoles.empty();
    auto& r = m_BlendReview;
    const bool contextual=std::exchange(m_AskBlend,false);
    const auto pair = std::exchange(m_BlendPair, {});
    if (contextual && available)
    {
        r = {};
        r.Location=std::exchange(m_BlendLocation,{});
        r.Name = BlendAuthoring::Unique(m_Draft,"Movement");
        r.Document=m_Identity;
        r.Revision=m_ContentRevision;
        r.Epoch=m_Assets->Epoch();
        r.Rig=mesh;
        for (const auto& take : mesh->Geometry.Clips) if (take.Animation)
        {
            const auto name=take.Animation->Info().Name.c_str();
            if (r.Primary.empty() && ImStristr(name,nullptr,"walk",nullptr)) r.Primary=take.ID;
            if (ImStristr(name,nullptr,"run",nullptr) ||
                (r.Second.empty() && ImStristr(name,nullptr,"jog",nullptr))) r.Second=take.ID;
        }
        if (!pair.first.empty())
        {
            // Respect the selected takes. Normalize a reverse selection of the
            // proposed walking/running pair, and let the author swap either way.
            if (pair.first!=r.Second || pair.second!=r.Primary)
            {
                if (pair.first!=r.Primary || pair.second!=r.Second) { r.Low=0; r.High=1; }
                r.Primary=pair.first;
                r.Second=pair.second;
            }
        }
        if (r.Primary.empty() || r.Second.empty()) { r.Low=0; r.High=1; }
        m_BlendProblem.clear();
        ImGui::OpenPopup(title);
    }
    bool changed=false;
    ImGui::SetNextWindowSize({std::min(30*ImGui::GetFontSize(),ImGui::GetWindowViewport()->WorkSize.x*.95f),0});
    if (!ImGui::BeginPopupModal(title,nullptr,ImGuiWindowFlags_AlwaysAutoResize)) return false;
    if (!available || r.Document!=m_Identity || r.Revision!=m_ContentRevision || r.Rig.lock()!=mesh ||
        r.Epoch!=m_Assets->Epoch() || ImGui::IsKeyPressed(ImGuiKey_Escape,false))
        ImGui::CloseCurrentPopup();
    else
    {
        const auto& clips=mesh->Geometry.Clips;
        ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x*.70f);
        bool edited=ImGui::InputText("State name",&r.Name);
        const auto* p=BlendAuthoring::Parameter(m_Draft,r.Input);
        if (ImGui::BeginCombo("Input",p ? p->Label().c_str() : "Speed (new Float)"))
        {
            if (!BlendAuthoring::Parameter(m_Draft,"Speed") && ImGui::Selectable("Speed (new Float)",!p))
                { r.Input="Speed"; edited=true; }
            for (const auto& v : m_Draft.Parameters) if (v.Type==GraphParameterType::Float)
                if (ImGui::Selectable((v.Label()+"###"+v.ID).c_str(),v.ID==r.Input)) { r.Input=v.ID; edited=true; }
            ImGui::EndCombo();
        }
        auto select=[&](const char* label,std::string& id) {
            auto* take=BlendAuthoring::Find(clips,id);
            if (ImGui::BeginCombo(label,take ? take->Animation->Info().Name.c_str() : "Choose a clip"))
            {
                for (const auto& t : clips) if (t.Animation)
                {
                    if (ImGui::Selectable((t.Animation->Info().Name+"###"+t.ID).c_str(),t.ID==id))
                        { id=t.ID; edited=true; }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s  ·  %.2f s\n%s",t.Animation->Info().Name.c_str(),
                        double(t.Animation->Info().Duration),t.ID.c_str());
                }
                ImGui::EndCombo();
            }
        };
        ImGui::Separator();
        select("Primary",r.Primary);
        edited |= ImGui::InputDouble(r.Input=="Speed" ? "At speed" : "Position",&r.Low,0,0,"%.15g");
        select("Second",r.Second);
        edited |= ImGui::InputDouble(r.Input=="Speed" ? "To speed" : "End",&r.High,0,0,"%.15g");
        ImGui::PopItemWidth();
        if (ImGui::SmallButton("Swap clips")) { std::swap(r.Primary,r.Second); edited=true; }
        if (edited) m_BlendProblem.clear();
        ImGui::TextWrapped("The primary clip drives timing and markers. Both clips loop in place.");
        ImGui::TextWrapped("Adds one state and a supporting sample. Connect transitions on the map.");
        if (!BlendAuthoring::Parameter(m_Draft,r.Input))
            ImGui::TextWrapped("Creates Speed as a Float with default 0.");
        auto reason=BlendAuthoring::Problem(m_Draft,r,clips,*mesh->Geometry.Skeleton);
        if (!reason.empty() || !m_BlendProblem.empty())
            ImGui::TextWrapped("%s",reason.empty() ? m_BlendProblem.c_str() : reason.c_str());
        ImGui::BeginDisabled(!reason.empty());
        if (ImGui::Button("Create blend"))
        {
            try
            {
                m_SelectedState=BlendAuthoring::Apply(m_Draft,r,clips,*mesh->Geometry.Skeleton);
                m_SelectedEdge.clear();
                m_Tool=Tool::Selection;
                if (r.Location) m_StatePositions[m_SelectedState]=glm::floor(*r.Location);
                m_InspectorFocus=0;
                changed=true;
                ImGui::CloseCurrentPopup();
            }
            catch (const std::exception& e) { m_BlendProblem=e.what(); }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    return changed;
}

namespace
{
std::string SampleKey(const SkeletalGraphState& state, size_t index)
{
    return state.ID + "/" + std::to_string(index);
}

const SkeletalGraphState* SampleSource(const SkeletalGraph& graph, const SkeletalGraphState& state, size_t index)
{
    if (!index) return &state;
    const auto& ref = state.Blend->Points.at(index-1).ClipState;
    for (const auto& s : graph.States)
        if (s.ID==ref) return &s;
    return nullptr;
}

const char* TakeName(const SkeletalGraphState* source, const MeshAsset* mesh)
{
    if (!source) return "Missing sample";
    if (!mesh || !source->ClipMesh.empty()) return source->Name.c_str();
    const auto* clip=BlendAuthoring::Find(mesh->Geometry.Clips,source->Clip);
    return clip ? clip->Animation->Info().Name.c_str() : "Missing clip";
}

bool EditPosition(GraphBlend1D& blend, size_t index, const char* format="%.15g")
{
    double value=BlendAuthoring::Position(blend,index);
    if (!ImGui::InputDouble("##Position",&value,0,0,format) || value==BlendAuthoring::Position(blend,index))
        return false;
    if (BlendAuthoring::Move(blend,index,value)) return true;
    ImGui::SetTooltip("Use a finite position between adjacent samples.");
    return false;
}
}

bool SkeletalGraphPanel::DrawSampleChoices(const MeshAsset* mesh,int replace,std::optional<glm::vec2> position)
{
    const auto owner=StateIndex();
    if (owner>=m_Draft.States.size() || !m_Draft.States[owner].Blend) return false;
    const auto& state=m_Draft.States[owner];
    const auto& blend=*state.Blend;
    if (replace>int(blend.Points.size())) return false;
    if (replace<0 && blend.Points.size()>=16)
    {
        ImGui::TextDisabled("All 16 additional samples are in use.");
        return false;
    }
    if (ImGui::IsWindowAppearing()) m_SampleFilter.Clear();
    GraphUI::Search(m_SampleFilter,"Search clips",14*ImGui::GetFontSize());
    const auto* current=replace>=0 ? SampleSource(m_Draft,state,size_t(replace)) : nullptr;
    if (mesh)
        for (const auto& clip:mesh->Geometry.Clips)
        {
            if (!clip.Animation) continue;
            const auto& name=clip.Animation->Info().Name;
            if (!m_SampleFilter.PassFilter(name.c_str())) continue;
            const bool chosen=current && current->ClipMesh.empty() && current->Clip==clip.ID;
            if (ImGui::Selectable((name+"###"+clip.ID).c_str(),chosen))
                return !chosen && PlaceBlendSample(clip.ID,name,{},position,replace);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s",name.c_str(),clip.ID.c_str());
        }
    // Referencing an existing motion is distinct from importing its take.
    if (replace!=0 && ImGui::BeginMenu("Use existing motion"))
    {
        bool changed=false;
        for (const auto& source:m_Draft.States)
        {
            if (source.HasBlend() || !m_SampleFilter.PassFilter(source.Name.c_str())) continue;
            if (!ImGui::MenuItem((source.Name+"###"+source.ID).c_str(),nullptr,current==&source) || current==&source) continue;
            auto& b=*m_Draft.States[owner].Blend;
            if (replace>0) b.Points[replace-1].ClipState=source.ID;
            else
            {
                const double x=position ? position->x : BlendAuthoring::Position(b,b.Points.size())+1;
                auto it=std::lower_bound(b.Points.begin(),b.Points.end(),x,[](const auto& p,double value){return p.Position<value;});
                if (!std::isfinite(x) || x<=b.Position || (it!=b.Points.end() && it->Position==x))
                {
                    m_Error="Choose an unused position after the primary clip.";
                    break;
                }
                replace=int(it-b.Points.begin()+1);
                b.Points.insert(it,{x,source.ID});
            }
            m_SelectedSample=SampleKey(state,size_t(replace));
            changed=true;
            break;
        }
        ImGui::EndMenu();
        return changed;
    }
    return false;
}

bool SkeletalGraphPanel::DrawSampleDetails(const Ref<const MeshAsset>& mesh,bool editable)
{
    using BlendAuthoring::Position;
    const auto owner=StateIndex();
    if (owner>=m_Draft.States.size() || !m_Draft.States[owner].Blend) return false;
    auto& state=m_Draft.States[owner];
    auto& b=*state.Blend;
    size_t index=0;
    for (size_t i=1;i<=b.Points.size();++i)
        if (m_SelectedSample==SampleKey(state,i)) index=i;
    const float column=std::min(ImGui::GetContentRegionAvail().x*.38f,3.88f*ImGui::GetFontSize());
    auto row=[&](const char* label) {
        const float x=ImGui::GetCursorPosX();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s",label);
        ImGui::SameLine(x+column);
        ImGui::SetNextItemWidth(-1);
    };
    bool changed=false;
    ImGui::BeginDisabled(!editable);
    row("Clip");
    const auto* source=SampleSource(m_Draft,state,index);
    if (ImGui::BeginCombo("##take",TakeName(source,mesh.get()),ImGuiComboFlags_NoArrowButton))
    {
        changed=DrawSampleChoices(mesh.get(),int(index),std::nullopt);
        ImGui::EndCombo();
    }
    if (changed)
    {
        // Adding a supporting motion can reallocate the motion table.
        ImGui::EndDisabled();
        return true;
    }
    std::string binding;
    const auto axis=BlendAxisLabel(state,"X",b.Parameter,binding);
    row(!binding.empty() && ImGui::CalcTextSize(axis.c_str()).x+3<column ? axis.c_str() : "Position");
    ImGui::PushID(SampleKey(state,index).c_str());
    changed|=EditPosition(b,index);
    ImGui::PopID();
    ImGui::EndDisabled();
    row("Role");
    if (ImGui::BeginCombo("##sample",index ? "Sample" : "Primary",ImGuiComboFlags_NoArrowButton))
    {
        for (size_t i=0;i<=b.Points.size();++i)
        {
            const auto key=SampleKey(state,i);
            char prefix[48];
            std::snprintf(prefix,sizeof(prefix),"%.7g   ",Position(b,i));
            if (ImGui::Selectable((std::string(prefix)+TakeName(SampleSource(m_Draft,state,i),mesh.get())+"###"+key).c_str(),i==index))
                m_SelectedSample=key;
        }
        if (editable && b.Points.size()<16 && ImGui::BeginMenu("Add sample"))
        {
            changed|=DrawSampleChoices(mesh.get(),-1,std::nullopt);
            ImGui::EndMenu();
        }
        ImGui::EndCombo();
        if (changed) return true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Select a sample. The primary clip drives phase and markers.");
    if (editable && index && ImGui::SmallButton("Remove sample"))
    {
        b.Points.erase(b.Points.begin()+index-1);
        m_SelectedSample=SampleKey(state,index-1);
        changed=true;
    }
    return changed;
}

// Include zero for ordinary nonnegative speeds and give the outer samples
// space to move. Avoid compressing a narrow cluster far away from zero.
namespace
{
double Calibrate(const GraphBlend1D& blend,double& low,double& high)
{
    using BlendAuthoring::Position;
    low=blend.Position;
    high=Position(blend,blend.Points.size());
    const double span=std::max(high-low,std::max(.001,std::abs(high)*1e-6));
    if (low>0 && low<span) low=0;
    if (high<0 && -high<span) high=0;
    const double rough=std::max(high-low,blend.Points.empty() ? std::max(1.,span) : span)/8;
    const double base=std::pow(10.,std::floor(std::log10(rough)));
    const double step=base*(rough<=base ? 1 : rough<=2*base ? 2 : rough<=5*base ? 5 : 10);
    low=low==0 ? 0 : (std::ceil(low/step)-1)*step;
    high=high==0 && low<0 ? 0 : (std::floor(high/step)+1)*step;
    if (blend.Points.empty()) high=std::max(high,low+8*step);
    return step;
}
}

bool SkeletalGraphPanel::DrawLinearAxis(SkeletalGraphState& state,SkeletalGraphPlayback* playback,bool editable,
                                       Scene* scene,const Entity* rig,const std::string& title,const std::string& input)
{
    using BlendAuthoring::Position;
    auto& blend=*state.Blend;
    const size_t count=blend.Points.size()+1;
    auto label=[&](size_t i) { return TakeName(SampleSource(m_Draft,state,i),m_RootLabelMesh.get()); };
    // A stopped document can still scrub its private preview. It has no
    // observed pose until the first actual step and never stands in for Play.
    bool observed=playback!=nullptr;
    if (editable && !playback) playback=CurrentPreview();
    const bool preview=editable && playback && playback==m_Preview.get() && !m_ClipPreview;
    const uint64_t actor=!editable && playback && playback!=m_Preview.get() && scene && rig ?
        uint64_t(Entity(*rig).GetUUID()) : 0;
    const bool current=playback && (!editable || (!m_EditPending && m_ValidationDetail.empty() && !m_BlendDragChanged));
    const bool connected=current && !input.empty() && playback->Graph().ParameterIndices.count(input);
    bool test=actor && actor==m_OverrideActor;
    const auto origin=ImGui::GetCursorScreenPos(), size=ImGui::GetContentRegionAvail();
    if (size.x<80 || size.y<80) return false;
    const ImVec2 end(origin.x+size.x,origin.y+size.y);
    const float font=ImGui::GetFontSize();
    const float h=font*(14.f/18.f);
    const bool compact=size.y<29*h || size.x<48*h;
    const float footer=std::min((compact ? 3.4f : 5.f)*h,size.y*.2f);
    const float top=origin.y+std::min(size.y*.26f,h*(compact ? 5.4f : 9.2f));
    const float bottom=end.y-footer-std::min(h*5.3f,size.y*.1f);
    const float y=origin.y+size.y*.5f;
    const float left=origin.x+std::min(size.x*.095f,4.4f*h);
    const float right=end.x-std::min(size.x*.115f,6.2f*h);
    const float width=right-left;
    const auto muted=IM_COL32(165,170,175,255), light=IM_COL32(222,224,226,255);
    const auto playhead=IM_COL32(104,192,174,255), surface=IM_COL32(22,24,26,255);
    const auto blue=IM_COL32(108,181,190,255), green=IM_COL32(166,197,110,255);
    auto* draw=ImGui::GetWindowDrawList();
    GraphUI::Grid(origin,end,48*h/14);
    if (!compact && editable)
    {
        const auto tx=origin.x+1.4f*h;
        draw->AddText({tx,origin.y+3.3f*h},muted,"Drop a clip on the axis to add it, or on a point to replace it.");
        draw->AddText({tx,origin.y+4.7f*h},muted,"Drag a point to move it. Drag the playhead to preview.");
    }
    if (actor && connected)
    {
        ImGui::SetCursorScreenPos({origin.x+1.4f*h,origin.y+3.2f*h});
        if (ImGui::Checkbox("Test on actor",&test)) m_OverrideActor=test ? actor : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Set the live actor's input. Its controller or script may replace it.");
    }
    double low,high;
    const double tick=Calibrate(blend,low,high);
    if (m_DragSample<0 && !m_EditPending)
    {
        m_AxisLow=low;
        m_AxisHigh=high;
        m_AxisTick=tick;
    }
    const double span=m_AxisHigh-m_AxisLow;
    const double scale=width/span;
    if (!(m_AxisTick>0 && span>0 && std::isfinite(span) && std::isfinite(scale) && scale>0))
    {
        ImGui::SetCursorScreenPos({left,y});
        ImGui::TextWrapped("Check the sample positions in Details.");
        return false;
    }
    m_BlendScale=float(scale);
    m_BlendCenter={float(left-m_AxisLow*scale),y};
    auto sx=[&](double x) { return left+width*float(std::clamp((x-m_AxisLow)/span,0.,1.)); };
    auto centered=[&](float x,float cy,const char* text,ImU32 color) {
        draw->AddText({x-ImGui::CalcTextSize(text).x*.5f,cy-.5f*font},color,text);
    };
    if (top>origin.y+4.6f*h && !(compact && actor)) draw->AddText({left,top-h*1.3f},light,title.c_str());
    // Freeze the calibration while a pointer owns a sample. Reframe on release.
    const int divisions=std::max(1,int(std::min(24.,std::round(span/m_AxisTick))));
    const int stride=std::max(1,int(std::ceil(h*3.2f*divisions/width)));
    const float axisLabels=y+std::min(h*7.5f,(bottom-y)*.68f);
    float lastLabel=origin.x;
    for (int i=0;i<=divisions;++i)
    {
        const double value=m_AxisLow+span*(double(i)/divisions);
        const float x=sx(value);
        draw->AddLine({x,top},{x,bottom},IM_COL32(55,58,61,185));
        draw->AddLine({x,y-h*.38f},{x,y+h*.38f},muted);
        if (i<divisions && width/divisions>2*h)
        {
            const auto half=x+width/divisions*.5f;
            draw->AddLine({half,y-.3f*h},{half,y+.3f*h},muted);
        }
        if (i%stride || axisLabels<y+h*1.6f) continue;
        char text[48];
        std::snprintf(text,sizeof(text),"%.6g",std::abs(value)<m_AxisTick*1.e-9 ? 0. : value);
        float radius=ImGui::CalcTextSize(text).x*.5f;
        if (x-radius<lastLabel) continue;
        centered(x,axisLabels,text,muted);
        lastLabel=x+radius+h;
    }
    draw->AddLine({left,y},{right,y},IM_COL32(142,148,152,255),1.6f);

    // Coincident screen positions fan out to separate pick targets. Leaders
    // keep the actual coordinate visible and the sidebar lists every sample.
    struct Point { ImVec2 Center; ImRect Label; float PositionWidth=0; };
    std::array<Point,17> points{};
    if (count>points.size()) return false;
    const float separation=std::min(2*h,width/count);
    const float radius=std::min(.72f*h,separation*.4f);
    float previous=left-separation;
    for (size_t i=0;i<count;++i)
    {
        float x=std::max(sx(Position(blend,i)),previous+separation);
        points[i].Center={std::min(x,right-(count-i-1)*separation),y};
        previous=points[i].Center.x;
    }
    int hit=-1;
    const auto mouse=ImGui::GetIO().MousePos;
    bool changed=false;
    size_t selection=0;
    for (size_t i=0;i<count;++i)
    {
        if (m_SelectedSample==SampleKey(state,i)) selection=i;
        auto& p=points[i];
        const float x=p.Center.x;
        if (std::abs(x-sx(Position(blend,i)))>1.f) p.Center.y-=1.9f*h;
        const float gap=radius+h*.52f;
        const float next=i+1<count ? (points[i+1].Center.x+x)*.5f : end.x-4;
        const float natural=ImGui::CalcTextSize(label(i)).x+1.7f*h;
        const float labelWidth=std::min(natural,next-x-gap);
        if (labelWidth<natural && p.Center.y-top>4*h)
        {
            // In a narrow dock, use the full cell above the marker rather than
            // letting a long take name cover the neighbouring pick target.
            const float begin=i ? (points[i-1].Center.x+x)*.5f+3 : origin.x+3;
            const float room=std::min(natural,next-begin-3);
            if (room>2*h)
            {
                const float px=std::clamp(x-room*.5f,begin,std::max(begin,next-room-3));
                p.Label={{px,p.Center.y-2.85f*h},{px+room,p.Center.y-1.25f*h}};
            }
        }
        else if (labelWidth>2*h)
            p.Label={{x+gap,p.Center.y-.8f*h},{x+gap+labelWidth,p.Center.y+.8f*h}};
        const auto distance=std::hypot(mouse.x-x,mouse.y-p.Center.y);
        if (distance<std::min(.49f*separation,radius+3) || p.Label.Contains(mouse)) hit=int(i);
        float pad=std::min(i ? (x-points[i-1].Center.x)*.5f : x-origin.x,next-x);
        p.PositionWidth=std::min(h*6,pad)-3;
        if (p.PositionWidth<2.5f*h || axisLabels-y<4.2f*h) continue;
        char value[48];
        std::snprintf(value,sizeof(value),"%.6g",Position(blend,i));
        if (!editable)
        {
            if (ImGui::CalcTextSize(value).x<2*p.PositionWidth)
                centered(x,y+h*2.55f,value,light);
            continue;
        }
        const float inset=std::min(p.PositionWidth*.46f,ImGui::CalcTextSize(value).x*.5f+ImGui::GetStyle().FramePadding.x);
        ImGui::SetCursorScreenPos({x-inset,y+h*2.55f-ImGui::GetFrameHeight()*.5f});
        ImGui::PushID(SampleKey(state,i).c_str());
        const bool focused=ImGui::GetActiveID()==ImGui::GetID("##Position");
        ImGui::PushStyleColor(ImGuiCol_FrameBg,focused ? surface : IM_COL32(0,0,0,0));
        ImGui::SetNextItemWidth(p.PositionWidth+inset);
        changed|=EditPosition(blend,i,"%.6g");
        if (ImGui::IsItemActivated()) m_SelectedSample=SampleKey(state,i);
        ImGui::PopStyleColor();
        ImGui::PopID();
    }
    const ImRect plane({origin.x,top},{end.x,bottom});
    ImGui::SetCursorScreenPos(plane.Min);
    ImGui::InvisibleButton("##blend-plane",plane.GetSize());
    const bool hovered=ImGui::IsItemHovered();
    const bool down=ImGui::IsItemActive();
    const double cursor=m_AxisLow+(mouse.x-left)/scale;
    const double dropPosition=std::clamp(cursor,m_AxisLow,m_AxisHigh);
    if (hovered && editable)
    {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (hit>=0 && !ImGui::GetDragDropPayload())
            ImGui::SetTooltip("%s%s\n%s  %.15g",label(size_t(hit)),hit ? "" : " · primary",title.c_str(),Position(blend,size_t(hit)));
    }
    if (editable && ImGui::IsItemActivated())
    {
        m_DragSample=hit;
        if (hit>=0)
        {
            selection=size_t(hit);
            m_SelectedSample=SampleKey(state,selection);
            m_AxisStart=Position(blend,selection);
            m_AxisOffset=cursor;
        }
    }
    if (editable && down && ImGui::IsMouseDragging(0) && m_DragSample>=0 && size_t(m_DragSample)<count)
    {
        const auto index=size_t(m_DragSample);
        const double desired=m_AxisStart+(cursor-m_AxisOffset);
        if (!BlendAuthoring::Move(blend,index,desired) && desired!=Position(blend,index))
            ImGui::SetTooltip("Keep the samples in increasing order.");
        m_BlendDragChanged=Position(blend,index)!=m_AxisStart;
    }
    const bool release=ImGui::IsItemDeactivated();
    if (release) m_DragSample=-1;
    changed|=release && std::exchange(m_BlendDragChanged,false);
    if (down && m_DragSample<0 && connected && (preview || test) && !m_WaitForRelease)
    {
        double value=std::clamp(cursor,m_AxisLow,m_AxisHigh);
        if (!ImGui::GetIO().KeyShift)
        {
            double bestDistance=3.5;
            auto snap=[&](double x) {
                double d=std::abs((x-cursor)*scale);
                if (d<bestDistance) { bestDistance=d; value=x; }
            };
            for (size_t i=0;i<count;++i)
            {
                snap(Position(blend,i));
                if (i) snap(Position(blend,i-1)*.5+Position(blend,i)*.5);
            }
        }
        if (std::abs(value)<=FLT_MAX && preview)
        {
            if (playback->SetFloat(input,float(value)))
            {
                if (input=="Speed") m_PreviewSpeed=float(value);
                const auto index=playback->Graph().ParameterIndices.at(input);
                if (!m_Playing && playback->InspectInput(index).Value!=double(float(value)))
                {
                    playback->Advance(PhysicsClock3D::Interval,playback->ExtractsRootMotion(),false);
                    m_PreviewSeconds+=PhysicsClock3D::Interval;
                    observed=true;
                }
            }
        }
        else if (std::abs(value)<=FLT_MAX && test && scene->SetAnimationGraphFloat(Entity(*rig),input,float(value)))
            playback->MarkActorTest(input);
    }
    const auto& scope=m_StateMachine ? state.ID : m_Scope;
    const auto node=observed && current && !changed && !m_BlendDragChanged ?
        playback->InspectNode(scope,m_StateMachine ? "motion" : m_InspectNode) : std::nullopt;
    if (connected && !changed && !m_BlendDragChanged && (preview || node))
    {
        const double value=playback->InspectInput(playback->Graph().ParameterIndices.at(input)).Value;
        const float x=sx(value), tip=y-std::min(h*10.6f,(y-top)*.65f);
        draw->AddLine({x,tip},{x,y+std::min(h*11.1f,(bottom-y)*.75f)},playhead,1.4f);
        draw->AddTriangleFilled({x-.52f*h,tip},{x+.52f*h,tip},{x,tip+.78f*h},playhead);
        if (tip-top>h*2.4f)
        {
            char text[48];
            std::snprintf(text,sizeof(text),"%.6g",value);
            float half=std::max(h*2.4f,ImGui::CalcTextSize(text).x*.5f+.6f*h);
            draw->AddRectFilled({x-half,tip-h*2.3f},{x+half,tip-h*.7f},surface,3);
            centered(x,tip-h*1.5f,text,playhead);
            if (preview && hovered && !down && std::abs(mouse.x-x)<half && std::abs(mouse.y-tip)<2.4f*h)
                ImGui::SetTooltip("Temporary preview. Drag to snap to samples and midpoints. Hold Shift for free movement.");
        }
    }
    for (size_t i=0;i<count;++i)
    {
        auto at=points[i].Center;
        if (int(i)==m_DragSample) at.x=sx(Position(blend,i));
        if (at.y!=y) draw->AddLine({sx(Position(blend,i)),y},at,muted);
        draw->AddCircleFilled(at,radius,IM_COL32(86,173,214,255));
        draw->AddCircle(at,radius,selection==i || int(i)==hit ? GraphUI::Gold : IM_COL32(198,217,226,255),0,2.f);
        const auto box=points[i].Label;
        if (box.GetWidth()>0 && !(m_BlendDragChanged && int(i)==m_DragSample))
        {
            draw->AddRectFilled(box.Min,box.Max,surface,3);
            ImGui::RenderTextEllipsis(draw,{box.Min.x+h*.5f,box.GetCenter().y-.5f*font},box.Max,box.Max.x,box.Max.x,label(i),nullptr,nullptr);
        }
        if (i==selection && m_BlendDragChanged)
            ImGui::SetTooltip("%s   %.7g",label(i),Position(blend,i));
    }
    const float middle=end.y-footer*.5f;
    const ImRect bar({origin.x,end.y-footer},end);
    draw->AddRectFilled(bar.Min,bar.Max,IM_COL32(36,39,41,255));
    std::string status;
    // A native motion can expose its own input mix even while another state
    // supplies the pose. Use only the compiler's actual direct parameter slot.
    int motion=node ? node->Motion : -1;
    if (!node && preview && connected)
    {
        const auto slot=StateIndex();
        const auto& compiled=playback->Graph();
        if (slot<compiled.AxisParameters.size() && compiled.AxisParameters[slot][0]==int(compiled.ParameterIndices.at(input)))
            motion=int(slot);
    }
    if (count==1) status="Drop a second clip after the primary sample.";
    else if (editable && input.empty() && !node) status="Connect a Float input in the pose to preview.";
    else if (editable && !preview) status="Open graph Preview to test this blend.";
    else if (!editable && !playback) status="No current graph evaluation.";
    else if (!current || changed || m_BlendDragChanged) status="Preview updates when the edit is complete.";
    else if (motion<0) status="Inactive in the evaluated pose.";
    else
    {
        const auto& source=playback->Graph().Definition.States.at(size_t(motion));
        if (source.ID!=state.ID || source.Clip!=state.Clip || source.ClipMesh!=state.ClipMesh ||
            !source.Blend || source.Blend->Parameter!=blend.Parameter || source.Blend->Position!=blend.Position ||
            !std::equal(source.Blend->Points.begin(),source.Blend->Points.end(),blend.Points.begin(),blend.Points.end(),
                [](const auto& a,const auto& b){ return a.Position==b.Position && a.ClipState==b.ClipState; }))
            status="The evaluated samples differ.";
        else
        {
            const auto w=playback->InspectLinear(unsigned(motion));
            auto contribution=[&](size_t index,float weight) {
                char percent[24];
                std::snprintf(percent,sizeof(percent)," %.0f%%",100*weight);
                return std::string(label(index))+percent;
            };
            // At either endpoint the evaluator reports a single active clip.
            // Keep its side and colour stable as the cursor crosses the clamp.
            const size_t upper=w.Upper ? w.Upper : std::max<size_t>(1,w.Lower);
            const float mix=w.Upper ? w.UpperWeight : w.Lower ? 1.f : 0.f;
            // The outer arc is the contribution to this blend. Keep the gold
            // selection outline and the draggable hit areas independent.
            const auto ring=std::min(radius+.23f*h,separation*.46f);
            const auto arc=[&](size_t index,float weight) {
                if (!node || weight<.001f || ring-radius<.16f*h) return;
                draw->PathArcTo(points[index].Center,ring,-IM_PI*.5f,IM_PI*(weight*2-.5f));
                draw->PathStroke(index%2 ? green : blue,0,.14f*h);
            };
            arc(upper-1,1-mix);
            arc(upper,mix);
            const auto a=contribution(upper-1,1-mix);
            const auto b=contribution(upper,mix);
            auto text=[&](float x,float max,const char* value) {
                ImGui::RenderTextEllipsis(draw,{origin.x+x*size.x,middle-.5f*font},
                    {origin.x+max*size.x,middle+.5f*font},origin.x+max*size.x,origin.x+max*size.x,value,nullptr,nullptr);
            };
            if (compact)
            {
                text(.025f,.49f,a.c_str());
                text(.52f,.99f,b.c_str());
            }
            else
            {
                text(.023f,.11f,!node ? "Mix only" : actor ? "Play" : "Preview");
                text(.112f,.25f,a.c_str());
                text(.755f,.99f,b.c_str());
            }
            const float start=origin.x+size.x*(compact ? .025f : .258f);
            const float finish=end.x-size.x*(compact ? .025f : .28f);
            const float split=finish-(finish-start)*mix;
            const float center=compact ? middle+footer*.32f : middle;
            const float half=compact ? 2.f : h*.29f;
            if (mix<1) draw->AddRectFilled({start,center-half},{split,center+half},upper%2 ? blue : green,2);
            if (mix>0) draw->AddRectFilled({split,center-half},{finish,center+half},upper%2 ? green : blue,2);
            if (ImGui::IsWindowHovered() && bar.Contains(mouse))
            {
                if (node) ImGui::SetTooltip("Phase %.3f\n%s\n%s",node->Phase,a.c_str(),b.c_str());
                else ImGui::SetTooltip("Input mix only. This blend is not producing a pose.");
            }
        }
    }
    if (!status.empty()) draw->AddText({origin.x+h,middle-.5f*font},light,status.c_str());
    if (editable && ImGui::BeginDragDropTargetCustom(plane,ImGui::GetID("##drop-blend-clip")))
    {
        const auto* drop=ImGui::AcceptDragDropPayload("HZ_GRAPH_CLIP",ImGuiDragDropFlags_AcceptBeforeDelivery|ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
        const bool accepts=drop && drop->DataSize==sizeof(m_Identity) && std::memcmp(drop->Data,&m_Identity,sizeof(m_Identity))==0;
        const bool deliver=accepts && drop->IsDelivery();
        ImGui::EndDragDropTarget();
        if (accepts)
        {
            const auto at=hit<0 ? ImVec2(sx(cursor),y) : points[size_t(hit)].Center;
            draw->AddCircle(at,radius+4,GraphUI::Gold,0,2);
            if (hit>=0) ImGui::SetTooltip("Replace %s",label(size_t(hit)));
            else if (dropPosition<=blend.Position) ImGui::SetTooltip("Drop after the primary clip.");
            else ImGui::SetTooltip("Add at %.6g",dropPosition);
            if (deliver) return PlaceBlendSample(m_DragClip,m_DragClipName,m_DragClipSource,glm::vec2(float(dropPosition),0),hit) || changed;
        }
    }
    const bool shortcuts=editable && ImGui::IsWindowFocused() && !ImGui::IsAnyItemActive() &&
        !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup);
    if (shortcuts && selection>0 && (ImGui::IsKeyPressed(ImGuiKey_Delete,false) || ImGui::IsKeyPressed(ImGuiKey_Backspace,false)))
    {
        blend.Points.erase(blend.Points.begin()+selection-1);
        m_SelectedSample=SampleKey(state,selection-1);
        return true;
    }
    if (editable && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
    {
        m_SampleContext=hit;
        m_ContextAxis=dropPosition;
        m_ContextBlendRevision=m_ContentRevision;
        m_ContextBlendDocument=m_Identity;
        m_ContextBlendState=state.ID;
        if (hit>=0) m_SelectedSample=SampleKey(state,size_t(hit));
        ImGui::OpenPopup("##axis-menu");
    }
    if (ImGui::BeginPopup("##axis-menu"))
    {
        if (!editable || m_ContextBlendRevision!=m_ContentRevision || m_ContextBlendDocument!=m_Identity ||
            m_ContextBlendState!=state.ID || m_SampleContext>=int(count))
            ImGui::CloseCurrentPopup();
        else
        {
            if (m_SampleContext>=0)
            {
                ImGui::TextUnformatted(label(size_t(m_SampleContext)));
                ImGui::TextDisabled("%s",title.c_str());
                ImGui::SetNextItemWidth(10*font);
                changed|=EditPosition(blend,size_t(m_SampleContext));
                if (m_SampleContext>0 && ImGui::MenuItem("Remove sample"))
                {
                    blend.Points.erase(blend.Points.begin()+m_SampleContext-1);
                    m_SelectedSample=SampleKey(state,size_t(m_SampleContext-1));
                    changed=true;
                }
                if (ImGui::BeginMenu("Replace clip"))
                {
                    changed|=DrawSampleChoices(m_RootLabelMesh.get(),m_SampleContext,std::nullopt);
                    ImGui::EndMenu();
                }
            }
            else
            {
                ImGui::Text("Add sample at %.6g",m_ContextAxis);
                if (m_ContextAxis<=blend.Position) ImGui::TextDisabled("Choose a point after the primary clip.");
                else changed|=DrawSampleChoices(m_RootLabelMesh.get(),-1,glm::vec2(float(m_ContextAxis),0));
            }
        }
        ImGui::EndPopup();
    }
    return changed;
}
}
