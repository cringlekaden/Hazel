#include "Hazel/Renderer/Color.h"
#include "PropertyUI.h"
#include "EditorIcons.h"
#include "Authoring/EditorBrand.h"
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <misc/cpp/imgui_stdlib.h>
#include <imgui_internal.h>

namespace Hazel::PropertyUI
{
namespace { thread_local EditActivity *s_Activity = nullptr; }
ActivityScope::ActivityScope(EditActivity &activity):m_Previous(s_Activity){s_Activity=&activity;}
ActivityScope::~ActivityScope(){s_Activity=m_Previous;}
void ApplyEditorStyle()
{
    auto &style = ImGui::GetStyle();
    const float scale = ImGui::GetIO().FontGlobalScale;
    style.FramePadding = {std::round(8*scale), std::round(5*scale)};
    style.WindowPadding = {std::round(10*scale),std::round(10*scale)};
    style.ItemSpacing = {std::round(7*scale),std::round(6*scale)};
    style.CellPadding = {std::round(5*scale),std::round(3*scale)};
    style.FrameRounding = style.GrabRounding = style.TabRounding = 6*scale;
    style.ChildRounding = style.WindowRounding = style.PopupRounding = 9*scale;
    style.ScrollbarRounding = 8*scale;
    style.ScrollbarSize = 12*scale;
    style.DisabledAlpha = .47f;
    auto& c = style.Colors;
    c[ImGuiCol_WindowBg] = {.087f,.101f,.11f,1};
    c[ImGuiCol_PopupBg] = {.106f,.122f,.132f,1};
    c[ImGuiCol_Text] = {.91f,.94f,.93f,1};
    c[ImGuiCol_TextDisabled] = {.59f,.65f,.64f,1};
    c[ImGuiCol_Border] = {.25f,.30f,.30f,.57f};
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_MenuBarBg] = Surface;
    c[ImGuiCol_FrameBg] = {.145f,.17f,.18f,1};
    c[ImGuiCol_FrameBgHovered] = {.19f,.23f,.23f,1};
    c[ImGuiCol_Button] = {.18f,.21f,.22f,1};
    c[ImGuiCol_ButtonHovered] = c[ImGuiCol_HeaderHovered] = {.19f,.32f,.28f,1};
    c[ImGuiCol_FrameBgActive] = c[ImGuiCol_ButtonActive] = c[ImGuiCol_HeaderActive] = Selected;
    c[ImGuiCol_Header] = {.135f,.235f,.205f,1};
    c[ImGuiCol_Tab] = c[ImGuiCol_TabUnfocused] = Surface;
    c[ImGuiCol_TabActive] = c[ImGuiCol_TabUnfocusedActive] = {.17f,.205f,.21f,1};
    c[ImGuiCol_TabHovered] = c[ImGuiCol_SeparatorActive] = Selected;
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrabActive] = c[ImGuiCol_NavHighlight] = Emerald;
    c[ImGuiCol_SliderGrab] = {.48f,.78f,.67f,1};
    c[ImGuiCol_Separator] = c[ImGuiCol_Border];
    c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_ResizeGripHovered] = c[ImGuiCol_ResizeGripActive] = Emerald;
    c[ImGuiCol_ResizeGrip] = c[ImGuiCol_TextSelectedBg] = c[ImGuiCol_DockingPreview] = {.2f,.85f,.59f,.32f};
}
void Help(const char *text)
{
    if (text && *text && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}
bool PrimaryButton(const char *label)
{
    return EditorBrand::Action(label);
}
void Validation(const char *text)
{
    if (!text || !*text)
        return;
    ImGui::PushStyleColor(ImGuiCol_Text, {1.f, .64f, .36f, 1.f});
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}
void WrapButton(const char *label)
{
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + ImGui::CalcTextSize(label).x +
            ImGui::GetStyle().FramePadding.x * 2 <=
        right)
        ImGui::SameLine();
}
// ImGui keeps each table ID for the lifetime of its context, even without saved
// settings. Reuse layout slots up to the busiest frame in this window. Store the
// cursors on the window so detached windows and nested rows have distinct slots.
static ImGuiID NextRowLayout(bool stacked)
{
    auto *window = ImGui::GetCurrentWindow();
    auto &storage = window->StateStorage;
    const ImGuiID stamp = ImHashStr("##property-frame", 0, window->ID);
    const ImGuiID cursor = ImHashStr("##property-count", 0, window->ID);
    const int frame = ImGui::GetFrameCount();
    const int index = storage.GetInt(stamp, -1) == frame ? storage.GetInt(cursor) : 0;
    storage.SetInt(stamp, frame);
    storage.SetInt(cursor, index + 1);
    const ImGuiID layout = ImHashStr(stacked ? "##property-stack" : "##property-pair", 0, window->ID);
    return ImHashData(&index, sizeof(index), layout);
}
Row::Row(const char *key, const char *label, Options options) : m_Options(options), m_Label(label)
{
    // Hover help adds meaning; visible labels already identify the property.
    if (m_Options.Help && label && std::strcmp(m_Options.Help, label) == 0)
        m_Options.Help = nullptr;
    ImGui::PushID(key);
    const float width = ImGui::GetContentRegionAvail().x, font = ImGui::GetFontSize();
    const float labelWidth = std::min(std::clamp(width * (width < font*18 ? .29f : .35f), font * 4.5f, font * 12.f),
                                      std::max(font * 3.f, width * .45f));
    const bool stack=options.MinimumFieldWidth>0 &&
        (width < labelWidth+options.MinimumFieldWidth+4*ImGui::GetStyle().CellPadding.x ||
         ImGui::CalcTextSize(label).x > labelWidth);
    const ImGuiID row = ImGui::GetID("##property");
    m_Table = !options.FieldOnly && ImGui::BeginTableEx("##property", NextRowLayout(stack), stack ? 1 : 2,
                                ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings);
    if (m_Table)
    {
        if (!stack) ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed, labelWidth);
        // Explicit weight avoids content-derived 0/0 sizing on a newly appearing row.
        // Bind controls and popups to the original document, entity and field,
        // independently of layout order, visibility and column count.
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 1.f, row);
        ImGui::PushOverrideID(row);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextWrapped("%s", label);
        Help(m_Options.Help);
        if (!stack) ImGui::TableSetColumnIndex(1);
    }
    ImGui::BeginDisabled(options.DisabledReason && *options.DisabledReason);
    Width();
}
Row::~Row()
{
    ImGui::EndDisabled();
    Validation(m_Options.Validation);
    if (m_Options.DisabledReason && *m_Options.DisabledReason)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", m_Options.DisabledReason);
        ImGui::PopStyleColor();
    }
    if (m_Table)
    {
        ImGui::PopID();
        ImGui::EndTable();
    }
    ImGui::PopID();
}
EditResult Row::Result(bool changed, bool immediate) const
{
    const bool committed = ImGui::IsItemDeactivatedAfterEdit() || (changed && immediate);
    if(s_Activity && (changed || ImGui::IsItemDeactivated())) {
        if(changed){s_Activity->Item=ImGui::GetActiveID()?ImGui::GetActiveID():ImGui::GetItemID();s_Activity->Label=m_Label?m_Label:"";s_Activity->Changed=true;}
        else if(!s_Activity->Changed)s_Activity->Item=ImGui::GetItemID();
        s_Activity->Committed |= committed;
        s_Activity->Deactivated |= ImGui::IsItemDeactivated();
    }
    Help(m_Options.DisabledReason ? m_Options.DisabledReason : m_Options.Help);
    return {changed, committed, false};
}
void Row::Width(bool reset) const
{
    const float reserve = reset ? Icons::ButtonSize() + ImGui::GetStyle().ItemSpacing.x : 0;
    ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - reserve));
}
bool Row::Reset(bool available) const
{
    if (!available)
        return false;
    ImGui::SameLine();
    const bool clicked = Icons::Button("##reset",Icons::Reset,"Reset to default");
    if(clicked && s_Activity){s_Activity->Item=ImGui::GetItemID();s_Activity->Label=m_Label?m_Label:"";s_Activity->Changed=s_Activity->Committed=true;}

    return clicked;
}
template <typename T>
static EditResult ResetResult(Row &row, EditResult result, T &value, const T *defaults)
{
    if (row.Reset(defaults != nullptr))
    {
        value = *defaults;
        result = {true, true, true};
    }
    return result;
}
EditResult DragFloat(const char *key, const char *label, float &value, float speed, float minimum,
                     float maximum, const char *format, const float *reset, Options options)
{
    Row row(key, label, options);
    row.Width(reset);
    auto result = row.Result(ImGui::DragFloat("##value", &value, speed, minimum, maximum, format));
    return ResetResult(row, result, value, reset);
}
EditResult FloatRange(const char* key, const char* firstLabel, float& first, const char* secondLabel,
                      float& second, float speed, const float* defaults, Options options)
{
    const auto& style=ImGui::GetStyle();
    const float reset=defaults ? Icons::ButtonSize()+style.ItemSpacing.x : 0.f;
    options.MinimumFieldWidth=ImGui::CalcTextSize("-1.23456789e+38").x+style.FramePadding.x*2+reset;
    if (!options.Help) options.Help="Drag or Ctrl-click to type. Escape cancels the edit.";
    ImGui::PushID(key);
    const auto field=[&](const char* id, const char* name, float& value, const float* original) {
        Row row(id,name,options);
        row.Width(original!=nullptr);
        float next=value;
        const auto widget=ImGui::GetID("##value");
        const bool cancelled=ImGui::GetActiveID()==widget && ImGui::IsKeyPressed(ImGuiKey_Escape,false);
        if (cancelled) ImGui::ClearActiveID();
        const bool edited=ImGui::DragFloat("##value",&next,speed,0,0,"%.9g",ImGuiSliderFlags_NoRoundToFormat);
        const bool changed=edited && !cancelled && std::isfinite(next) && value!=next;
        if (changed) value=next;
        auto result=row.Result(changed);
        if (edited && !std::isfinite(next)) Validation("Enter a finite value.");
        result=ResetResult(row,result,value,original);
        if (original && ImGui::IsItemFocused()) ImGui::SetTooltip("Reset %s to default",name);
        return result;
    };
    const auto low=field("low",firstLabel,first,defaults);
    const auto high=field("high",secondLabel,second,defaults ? defaults+1 : nullptr);
    ImGui::PopID();
    return {low.Changed || high.Changed, low.Committed || high.Committed, low.ResetRequested || high.ResetRequested};
}
EditResult DragInt(const char *key, const char *label, int &value, float speed, int minimum, int maximum,
                   const int *reset, Options options)
{
    Row row(key, label, options);
    row.Width(reset);
    auto result = row.Result(ImGui::DragInt("##value", &value, speed, minimum, maximum));
    return ResetResult(row, result, value, reset);
}
EditResult SliderFloat(const char *key, const char *label, float &value, float minimum, float maximum,
                       const char *format, const float *reset, Options options, ImGuiSliderFlags flags)
{
    Row row(key, label, options);
    row.Width(reset);
    auto result = row.Result(ImGui::SliderFloat("##value", &value, minimum, maximum, format, flags));
    return ResetResult(row, result, value, reset);
}
EditResult SliderInt(const char *key, const char *label, int &value, int minimum, int maximum,
                     const int *reset, Options options)
{
    Row row(key, label, options);
    row.Width(reset);
    auto result = row.Result(ImGui::SliderInt("##value", &value, minimum, maximum));
    return ResetResult(row, result, value, reset);
}
EditResult Checkbox(const char *key, const char *label, bool &value, const bool *reset, Options options)
{
    Row row(key, label, options);
    auto result = row.Result(ImGui::Checkbox("##value", &value), true);
    return ResetResult(row, result, value, reset);
}
EditResult Combo(const char *key, const char *label, int &value, const char *items, Options options)
{
    Row row(key, label, options);
    return row.Result(ImGui::Combo("##value", &value, items), true);
}
EditResult Text(const char *key, const char *label, std::string &draft, Options options,
                ImGuiInputTextFlags flags)
{
    Row row(key, label, options);
    return row.Result(ImGui::InputText("##value", &draft, flags));
}
EditResult Multiline(const char *key, const char *label, std::string &draft, Options options)
{
    Row row(key, label, options);
    return row.Result(ImGui::InputTextMultiline(
        "##value", &draft, {ImGui::GetContentRegionAvail().x, ImGui::GetTextLineHeight() * 4}));
}
EditResult Scalar(const char *key, const char *label, ImGuiDataType type, void *value, Options options)
{
    Row row(key, label, options);
    return row.Result(ImGui::InputScalar("##value", type, value));
}
EditResult Double(const char *key, const char *label, double &value, double step, const char *format,
                  Options options)
{
    Row row(key, label, options);
    return row.Result(ImGui::InputDouble("##value", &value, step, step * 10, format));
}
EditResult Vector(const char *key, const char *label, float *value, int axes, float speed,
                  const float *defaults, const char *format, Options options, float minimum,
                  float maximum)
{
    Row row(key, label, options);
    EditResult result;
    const float width = ImGui::GetContentRegionAvail().x;
    const float button = ImGui::CalcTextSize(axes==4?"W":"X").x + 4.f;
    const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
    const float minimumNumber = ImGui::CalcTextSize("-0.00").x + 6.f;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {2.f, ImGui::GetStyle().FramePadding.y});
    const int perLine = std::clamp(int((width + spacing) / (button + minimumNumber + spacing)), 1, axes);
    const float group = (width - spacing * (perLine - 1)) / perLine;
    const char *names[] = {"X", "Y", "Z", "W"};
    const ImVec4 colors[] = {{.94f, .57f, .59f, 1}, {.59f, .83f, .65f, 1},
                            {.53f, .73f, .95f, 1}, {.82f, .67f, .91f, 1}};
    for (int axis = 0; axis < axes; ++axis)
    {
        ImGui::PushID(axis);
        if (axis % perLine)
            ImGui::SameLine(0, spacing);
        const auto color = colors[axis];
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
        auto *bold = ImGui::GetIO().Fonts->Fonts[0];
        ImGui::PushFont(bold);
        ImGui::BeginDisabled(!defaults);
        if (ImGui::Button(names[axis], {button, ImGui::GetFrameHeight()}))
        {
            if(s_Activity){s_Activity->Item=ImGui::GetItemID();s_Activity->Label=label;s_Activity->Changed=s_Activity->Committed=true;}
            const auto reset = ResetAxis(value, axes, axis, defaults);
            result.Changed |= reset.Changed;
            result.Committed |= reset.Committed;
            result.ResetRequested |= reset.ResetRequested;
        }
        char hint[128];
        if (defaults) std::snprintf(hint, sizeof(hint), "Reset %s to %.3f", names[axis], defaults[axis]);
        else std::snprintf(hint, sizeof(hint), "%s axis", names[axis]);
        Help(options.DisabledReason ? options.DisabledReason : hint);
        ImGui::EndDisabled();
        ImGui::PopFont();
        ImGui::PopStyleColor(2);
        ImGui::SameLine(0, 0); // Recognizable axis button attached immediately to its numeric field.
        ImGui::SetNextItemWidth(std::max(1.f, group - button));
        auto edit =
            row.Result(ImGui::DragFloat("##value", value + axis, speed, minimum, maximum, format));
        result.Changed |= edit.Changed;
        result.Committed |= edit.Committed;
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    return result;
}
EditResult ResetAxis(float *value, int axes, int axis, const float *defaults)
{
    if (!value || !defaults || axes < 1 || axes > 4 || axis < 0 || axis >= axes) return {};
    const bool changed = value[axis] != defaults[axis];
    value[axis] = defaults[axis];
    return {changed, true, true};
}
EditResult SliderVector2(const char *key, const char *label, float *value, float minimum, float maximum,
                         Options options)
{
    Row row(key, label, options);
    return row.Result(ImGui::SliderFloat2("##value", value, minimum, maximum));
}
EditResult Color(const char *key, const char *label, float *value, Options options, bool alpha)
{
    Row row(key, label, options);
    glm::vec4 linear{value[0],value[1],value[2],value[3]};
    auto display=Hazel::ColorSpace::ToSRGB(linear);
    const bool changed=ImGui::ColorEdit4("##value", &display.x,alpha?0:ImGuiColorEditFlags_NoAlpha);
    if(changed){linear=Hazel::ColorSpace::FromSRGB(display);for(int i=0;i<4;++i)value[i]=linear[i];}
    return row.Result(changed);
}
void ReadOnly(const char *key, const char *label, const char *value, Options options)
{
    Row row(key, label, options);
    ImGui::TextWrapped("%s", value);
    // Wrapped information already exposes the full value. Keep behavioral help.
    if (options.Help && (!value || std::strcmp(options.Help, value) != 0) &&
        (!label || std::strcmp(options.Help, label) != 0))
        Help(options.Help);
}
ReferenceAction Reference(const char *key, const char *label, const char *value, bool assigned,
                          Options options)
{
    Row row(key, label, options);
    ImGui::TextWrapped("%s", value);
    ReferenceAction action = ReferenceAction::None;
    if (ImGui::SmallButton("Choose..."))
        action = ReferenceAction::Browse;
    if (assigned)
    {
        if (ImGui::GetContentRegionAvail().x > ImGui::GetFontSize() * 12)
            ImGui::SameLine();
        if (ImGui::SmallButton("Clear"))
            action = ReferenceAction::Clear;
        if (ImGui::SmallButton("Open"))
            action = ReferenceAction::Open;
        ImGui::SameLine();
        if (ImGui::SmallButton("Reveal"))
            action = ReferenceAction::Reveal;
    }
    return action;
}
} // namespace Hazel::PropertyUI
