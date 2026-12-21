#pragma once
#include <imgui.h>
#include <cmath>
#include <string>

namespace Hazel::GraphUI
{
inline constexpr ImU32 Number = IM_COL32(165,211,92,255), Boolean = IM_COL32(237,104,122,255),
    Pose = IM_COL32(230,212,75,255), Gold = IM_COL32(255,202,108,255),
    Input = IM_COL32(76,101,47,255), Output = IM_COL32(116,63,67,255),
    Background = IM_COL32(29,31,34,255), Panel = IM_COL32(36,38,41,255);

inline constexpr ImU32 Activity = IM_COL32(132,231,70,255), Flow = IM_COL32(97,227,185,255);

// The socket stays dark until a producer contributes. Use area for partial
// weights so even the beginning of a short fade is visible at normal zoom.
inline void ActivityDot(ImDrawList* draw, ImVec2 center, float radius, float weight)
{
    draw->AddCircleFilled(center,radius,IM_COL32(15,19,22,255));
    if (weight > 0)
        draw->AddCircleFilled(center,radius*.77f*std::sqrt(weight),Activity);
}

inline void DirectionArrow(ImDrawList* draw, ImVec2 origin, ImU32 color, float scale)
{
    const ImVec2 tip{origin.x+11*scale,origin.y};
    draw->AddLine(origin,tip,color,1.7f*scale);
    for (float dy : {-5.f,5.f})
        draw->AddLine({origin.x+6*scale,origin.y+dy*scale},tip,color,1.7f*scale);
}

inline void Grid(ImVec2 min, ImVec2 max, float step = 48.f, ImVec2 offset = {})
{
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(min,max,Background);
    const auto line = IM_COL32(255,255,255,7);
    if (!(step >= 1)) return;
    for (float x = min.x + std::fmod(offset.x,step); x < max.x; x += step)
        draw->AddLine({x,min.y},{x,max.y},line);
    for (float y = min.y + std::fmod(offset.y,step); y < max.y; y += step)
        draw->AddLine({min.x,y},{max.x,y},line);
}

inline void Pin(ImVec2 center, ImU32 color, bool connected, float scale = 1.f)
{
    auto* draw = ImGui::GetWindowDrawList();
    const float r = scale*5.5f;
    const ImVec2 a{center.x-r,center.y-r}, b{center.x+r,center.y}, c{center.x-r,center.y+r};
    if (connected) draw->AddTriangleFilled(a,b,c,color);
    else draw->AddTriangle(a,b,c,color,1.5f*scale);
}

inline void Card(ImVec2 min, ImVec2 max, const char* title, ImU32 tint, bool selected = false, float scale = 1.f)
{
    auto* draw = ImGui::GetWindowDrawList();
    const float r = 5*scale;
    draw->AddRectFilled({min.x+scale,min.y+3*scale},{max.x+scale,max.y+4*scale},IM_COL32(0,0,0,148),r);
    draw->AddRectFilled(min,max,Panel,r);
    if (title)
    {
        draw->AddRectFilled(min,{max.x,min.y+29*scale},tint,r,ImDrawFlags_RoundCornersTop);
        const ImVec2 pos{min.x+13*scale,min.y+5*scale};
        draw->PushClipRect(min,max,true);
        draw->AddText(ImGui::GetIO().Fonts->Fonts[0],18*scale,pos,IM_COL32_WHITE,title);
        draw->PopClipRect();
    }
    draw->AddRect(min,max,selected ? Gold : IM_COL32(105,110,113,130),r,0,selected ? 1.6f : 1.f);
}

// Let Enter pick the first enabled match only while typing. Once keyboard
// navigation moves onto an item, that item owns activation.
inline bool Search(ImGuiTextFilter& filter, const char* hint, float width)
{
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(width);
    if (ImGui::InputTextWithHint("##search",hint,filter.InputBuf,sizeof(filter.InputBuf))) filter.Build();
    return ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter,false);
}

inline bool Breadcrumb(const std::string& label, const char* id, bool slash, float scale, float budget)
{
    if (slash)
    {
        ImGui::SameLine(0,scale);
        ImGui::TextDisabled("/");
        ImGui::SameLine(0,scale);
    }
    ImGui::PushStyleColor(ImGuiCol_Button,0u);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{2*scale,2*scale});
    const bool compact=ImGui::CalcTextSize(label.c_str()).x+4*scale>budget;
    const bool clicked=ImGui::Button(((compact ? std::string("...") : label)+"###"+id).c_str());
    if (compact && ImGui::IsItemHovered()) ImGui::SetTooltip("%s",label.c_str());
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    return clicked;
}

// A popup can close during NewFrame, before its parent sees the same Escape.
inline bool OwnsCancel()
{
    return !ImGui::GetDragDropPayload() &&
        ImGui::GetStateStorage()->GetInt(ImGui::GetID("##nested-input"),-2)!=ImGui::GetFrameCount()-1;
}

inline void RememberNestedInput()
{
    if (ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) || ImGui::IsAnyItemActive() || ImGui::GetIO().WantTextInput)
        ImGui::GetStateStorage()->SetInt(ImGui::GetID("##nested-input"),ImGui::GetFrameCount());
}

enum class GraphAction { Back, Save, Frame, Pin, Play, Pause, Stop, More, Sidebar };

inline bool GraphButton(const char* id, GraphAction action, const char* hint, ImU32 color = IM_COL32(183,188,192,255))
{
    float s=ImGui::GetFontSize()/18.f;
    ImGui::PushStyleColor(ImGuiCol_Button,0u);
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign,{0.f,0.f});
    const auto text=ImGui::GetStyleColorVec4(ImGuiCol_Text);
    ImGui::PushStyleColor(ImGuiCol_Text,{text.x,text.y,text.z,0.f});
    const bool pressed=ImGui::Button(id,{28*s,28*s});
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal|ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s",hint);
    auto* d=ImGui::GetWindowDrawList();
    const auto center=ImGui::GetItemRectMin();
    const auto c=ImGui::GetColorU32(color);
    auto pt=[&](float x,float y){return ImVec2{center.x+s*(14+x),center.y+s*(14+y)};};
    auto line=[&](float x,float y,float u,float v){d->AddLine(pt(x,y),pt(u,v),c,1.8f*s);};
    switch (action)
    {
        case GraphAction::Back: line(-7,0,8,0); line(-7,0,0,7); line(-7,0,0,-7); break;
        case GraphAction::Save:
            d->AddRect(pt(-7,-7),pt(7,7),c,1,0,1.8f*s);
            d->AddRect(pt(-4,1),pt(4,7),c); d->AddRectFilled(pt(-4,-7),pt(2,-3),c); break;
        case GraphAction::Frame:
            for (int x:{-1,1}) for (int y:{-1,1}) { line(7*x,7*y,7*x,2*y); line(7*x,7*y,2*x,7*y); }
            break;
        case GraphAction::Pin: line(-8,8,-1,1); line(-4,-3,3,4); line(1,-7,7,-1); line(-3,-2,2,-6); line(2,3,6,-2); break;
        case GraphAction::Play: d->AddTriangleFilled(pt(-5,-8),pt(7,0),pt(-5,8),c); break;
        case GraphAction::Pause: d->AddRectFilled(pt(-6,-7),pt(-2,7),c); d->AddRectFilled(pt(2,-7),pt(6,7),c); break;
        case GraphAction::Stop: d->AddRectFilled(pt(-6,-6),pt(6,6),c,1); break;
        case GraphAction::More: for (int x:{-6,0,6}) d->AddCircleFilled(pt(x,0),1.6f*s,c); break;
        case GraphAction::Sidebar: d->AddRect(pt(-8,-7),pt(8,7),c); line(-3,-7,-3,7); break;
    }
    return pressed;
}
}
