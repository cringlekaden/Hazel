#include "Hazel/Renderer/Color.h"
#include "PropertyUI.h"
#include <algorithm>
#include <cstdio>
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
    style.FramePadding = {7, 4};
    style.ItemSpacing = {7, 6};
    style.CellPadding = {5, 3};
    style.FrameRounding = 3;
    style.GrabRounding = 3;
    style.PopupRounding = 4;
    auto &colors = style.Colors;
    colors[ImGuiCol_WindowBg] = {.083f, .093f, .108f, 1};
    colors[ImGuiCol_PopupBg] = {.105f, .12f, .14f, 1};
    colors[ImGuiCol_FrameBg] = {.14f, .16f, .18f, 1};
    colors[ImGuiCol_FrameBgHovered] = {.19f, .23f, .26f, 1};
    colors[ImGuiCol_FrameBgActive] = {.21f, .29f, .34f, 1};
    colors[ImGuiCol_Header] = {.14f, .23f, .29f, 1};
    colors[ImGuiCol_HeaderHovered] = {.18f, .30f, .39f, 1};
    colors[ImGuiCol_HeaderActive] = {.18f, .36f, .47f, 1};
    colors[ImGuiCol_TabActive] = {.15f, .24f, .30f, 1};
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
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.18f, .32f, .42f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(.23f, .41f, .52f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(.15f, .27f, .36f, 1));
    const bool pressed = ImGui::Button(label);
    ImGui::PopStyleColor(3);
    return pressed;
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
Row::Row(const char *key, const char *label, Options options) : m_Options(options), m_Label(label)
{
    // Hover help adds meaning; visible labels already identify the property.
    if (m_Options.Help && label && std::strcmp(m_Options.Help, label) == 0)
        m_Options.Help = nullptr;
    ImGui::PushID(key);
    const float width = ImGui::GetContentRegionAvail().x, font = ImGui::GetFontSize();
    m_Table = ImGui::BeginTable("##property", 2,
                                ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings);
    if (m_Table)
    {
        const float labelWidth = std::min(std::clamp(width * .29f, font * 4.5f, font * 12.f),
                                          std::max(font * 3.f, width * .45f));
        ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed, labelWidth);
        // Explicit weight avoids content-derived 0/0 sizing on a newly appearing row.
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextWrapped("%s", label);
        Help(m_Options.Help);
        ImGui::TableSetColumnIndex(1);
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
        ImGui::EndTable();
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
    const float reserve = reset ? ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x : 0;
    ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - reserve));
}
bool Row::Reset(bool available) const
{
    if (!available)
        return false;
    ImGui::SameLine();
    const bool clicked = ImGui::Button("R##reset", {ImGui::GetFrameHeight(), 0});
    if(clicked && s_Activity){s_Activity->Item=ImGui::GetItemID();s_Activity->Label=m_Label?m_Label:"";s_Activity->Changed=s_Activity->Committed=true;}
    Help("Reset to the owner-provided default");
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
    const float button = ImGui::CalcTextSize("W").x + 4.f;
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
        if (defaults) std::snprintf(hint, sizeof(hint), "Reset %s to the owner default: %.3f", names[axis], defaults[axis]);
        else std::snprintf(hint, sizeof(hint), "%s axis; no reset default supplied", names[axis]);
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
