#pragma once
#include "Hazel/Scene/CameraPresets.h"
#include "Hazel/Scene/Components.h"
#include "UI/PropertyUI.h"
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <sstream>

namespace Hazel::CameraProperties
{
struct Viewport
{
    glm::uvec2 Output{0};
    int Gate = 0;
    const char* Inactive = nullptr;
    bool CanAlign = false, CanPick = false, Fitted = false;
};
struct AssetStatus
{
    uint64_t Epoch = 0;
    std::filesystem::path Reference, Root;
    bool Available = false;
};
struct State
{
    uint64_t Document = 0, Target = 0, Lifetime = 0, Version = 0;
    std::string Search, ShutterText;
    float BoundShutter = 0;
    bool InvalidShutter = false, Finding = false;
    int Preset = 0;
    AssetStatus Dirt, LUT;

    bool Matches(const char* names) const
    {
        if (Search.empty()) return true;
        const auto lower = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : int(c); };
        const auto end = names + std::char_traits<char>::length(names);
        return std::search(names, end, Search.begin(), Search.end(),
            [&](char a, char b) { return lower(a) == lower(b); }) != end;
    }
    bool Details(const char* title, const char* names) const
    {
        const bool reveal = !Search.empty() && Matches(names);
        ImGui::PushID(reveal ? "reveal" : "details");
        if (reveal) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
        const bool open = ImGui::TreeNodeEx(title, ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen);
        ImGui::PopID();
        return open;
    }

    bool Section(const char* title, const std::string& value, const char* names) const
    {
        if (!Matches(names)) return false;
        const float width = ImGui::GetContentRegionAvail().x;
        const float font = ImGui::GetFontSize();
        const float valueWidth = ImGui::CalcTextSize(value.c_str()).x;
        const bool inlineValue = ImGui::CalcTextSize(title).x + valueWidth + 3 * font < width;
        ImGui::PushID(Search.empty() ? "camera" : "camera-search");
        if (!Search.empty()) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{ImGui::GetStyle().FramePadding.x, .32f * font});
        ImGui::PushStyleColor(ImGuiCol_Header, PropertyUI::Surface);
        const bool open = ImGui::CollapsingHeader(title);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        ImGui::PopID();
        if (inlineValue)
        {
            const auto edge = ImGui::GetItemRectMax();
            const float y = (edge.y + ImGui::GetItemRectMin().y - font) * .5f;
            ImGui::GetWindowDrawList()->AddText({edge.x - valueWidth - font * .65f, y},
                ImGui::GetColorU32(ImGuiCol_TextDisabled), value.c_str());
        }
        else ImGui::TextWrapped("%s", value.c_str());
        return open;
    }
};

inline PropertyUI::Options FieldWidth(float em)
{
    PropertyUI::Options options;
    options.MinimumFieldWidth = em * ImGui::GetFontSize();
    return options;
}
inline std::optional<float> ParseShutter(const std::string& input)
{
    std::istringstream stream(input);
    stream.imbue(std::locale::classic());
    double numerator = 0, denominator = 1;
    if (!(stream >> numerator) || !std::isfinite(numerator) || numerator <= 0) return {};
    stream >> std::ws;
    if (stream.peek() == '/')
    {
        stream.get();
        if (!(stream >> denominator) || !std::isfinite(denominator) || denominator <= 0) return {};
        stream >> std::ws;
    }
    if (stream.peek() == 's') { stream.get(); stream >> std::ws; }
    if (!stream.eof()) return {};
    const float seconds = float(numerator / denominator);
    if (!(seconds >= 1.f / 32000 && seconds <= 60)) return {};
    return seconds;
}
inline std::string Shutter(float seconds)
{
    if (seconds >= 1.f / 32000 && seconds <= 1)
    {
        const auto divisor = int(std::round(1.0 / seconds));
        if (float(1.0 / divisor) == seconds) return "1/" + std::to_string(divisor) + " s";
    }
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::setprecision(9) << seconds << " s";
    return stream.str();
}

inline double FocalLength(const PhysicalCamera& lens, double aspect, double radians)
{
    return lens.ActiveSensorHeightMM(aspect) / (2 * std::tan(radians * .5));
}
// Work on a copy. Keep framing only replaces the new driver. A stored
// custom value on the other side stays available for a later switch.
inline SceneCamera SwitchDriver(SceneCamera camera, double aspect, bool keepFraming)
{
    if (camera.GetProjectionType() != SceneCamera::ProjectionType::Perspective ||
        !(aspect > 0) || !std::isfinite(aspect))
        throw std::invalid_argument("Use a perspective camera and a visible output gate.");
    auto lens = camera.GetPhysicalCamera().value_or(PhysicalCamera{});
    if (keepFraming)
    {
        if (lens.LensProjection)
            camera.SetPerspectiveVerticalFOV(float(lens.VerticalFOV(aspect)));
        else
            lens.FocalLengthMM = float(FocalLength(lens, aspect, camera.GetPerspectiveVerticalFOV()));
    }
    lens.LensProjection = !lens.LensProjection;
    camera.SetPhysicalCamera(lens);
    return camera;
}
inline void Framing(SceneCamera& camera, double aspect)
{
    const auto current = camera.GetPhysicalCamera().value_or(PhysicalCamera{});
    const bool optical = current.LensProjection;
    using Type = SceneCamera::ProjectionType;
    const bool perspective = camera.GetProjectionType() == Type::Perspective;
    // Returning from Size restores the saved perspective driver. Only changing
    // between the two perspective drivers can replace a stored quantity.
    const char* selected = !perspective ? "Size" : optical ? "Lens" : "FOV";
    const auto& style = ImGui::GetStyle();
    const float width = ImGui::GetContentRegionAvail().x;
    const float choice = std::max(.30f * width, ImGui::CalcTextSize("Lens").x +
                                  ImGui::GetFrameHeight() + 2 * style.FramePadding.x);
    const bool fits = width >= choice + style.ItemSpacing.x + ImGui::CalcTextSize("0000.0000 mm").x +
                               2 * style.FramePadding.x;
    ImGui::SetNextItemWidth(fits ? choice : width);
    ImGui::SetNextWindowSizeConstraints({std::min(width, ImGui::GetFontSize() * 13), 0}, {FLT_MAX, FLT_MAX});
    bool switchDriver = false;
    if (ImGui::BeginCombo("##framing", selected))
    {
        if (perspective || !optical)
        {
            if (ImGui::Selectable("Perspective · FOV", perspective && !optical))
            {
                if (!perspective) camera.SetProjectionType(Type::Perspective);
                else switchDriver = optical;
            }
        }
        if (perspective || optical)
        {
            if (ImGui::Selectable("Perspective · Lens", perspective && optical))
            {
                if (!perspective) camera.SetProjectionType(Type::Perspective);
                else switchDriver = !optical;
            }
        }
        if (ImGui::Selectable("Orthographic · Size", !perspective) && perspective)
            camera.SetProjectionType(Type::Orthographic);
        ImGui::EndCombo();
    }
    PropertyUI::Help("Perspective uses vertical FOV or a physical lens. Orthographic uses vertical size.");
    if (fits) ImGui::SameLine();
    if (switchDriver) ImGui::OpenPopup("Switch framing");
    if (!ImGui::BeginPopupModal("Switch framing", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 20);
    ImGui::TextWrapped("Projection at %.5g:1. A different gate may change the crop.", aspect);
    const double degrees = glm::degrees(current.VerticalFOV(aspect));
    const double fov = glm::degrees(camera.GetPerspectiveVerticalFOV());
    if (optical)
        ImGui::TextWrapped("Keep framing replaces the stored %.6g° FOV with %.6g°.", fov, degrees);
    else
        ImGui::TextWrapped("Keep framing replaces %.6g mm with %.6g mm. The stored lens gives %.6g°.",
            current.FocalLengthMM, FocalLength(current, aspect, camera.GetPerspectiveVerticalFOV()), degrees);
    std::optional<SceneCamera> converted;
    try { converted = SwitchDriver(camera, aspect, true); }
    catch (const std::exception& e) { PropertyUI::Validation(e.what()); }
    ImGui::PopTextWrapPos();
    ImGui::BeginDisabled(!converted);
    if (ImGui::Button("Keep framing") && converted)
    {
        camera = *converted;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    if (ImGui::Button(optical ? "Use stored FOV" : "Use stored lens"))
    {
        camera = SwitchDriver(camera, aspect, false);
        ImGui::CloseCurrentPopup();
    }
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        ImGui::CloseCurrentPopup();
    ImGui::SetItemDefaultFocus();
    ImGui::EndPopup();
}
template<size_t N>
inline void Choice(const char* key, const char* label, float& value, const float (&values)[N],
                   const char* items)
{
    int choice = 0;
    for (size_t i = 0; i < N; ++i)
        if (value == values[i]) choice = int(i + 1);
    if (PropertyUI::Combo(key, label, choice, items, FieldWidth(8)) && choice > 0)
        value = values[choice - 1];
}
inline void Prime(PhysicalCamera& lens)
{
    constexpr float lengths[]{18,24,35,50,85,135};
    Choice("glass", "Prime", lens.FocalLengthMM, lengths,
           "Custom\00018 mm\00024 mm\00035 mm\00050 mm\00085 mm\000135 mm\000");
}
inline void Quantity(SceneCamera& camera, PhysicalCamera& lens)
{
    const bool ortho = camera.GetProjectionType() == SceneCamera::ProjectionType::Orthographic;
    const bool optical = !ortho && lens.LensProjection;
    const char* label = ortho ? "Size" : optical ? "Lens" : "Vertical FOV";
    PropertyUI::Options options;
    options.FieldOnly = true;
    options.Help = ortho ? "Vertical size" : optical ? "Focal length in millimetres" : "Vertical field of view in degrees";
    float value = ortho ? camera.GetOrthographicSize() :
        optical ? lens.FocalLengthMM : glm::degrees(camera.GetPerspectiveVerticalFOV());
    PropertyUI::Row row(label, label, options);
    if (row.Result(ImGui::DragFloat("##value", &value, optical ? .2f : .1f, optical ? 1 : 0, optical ? 2000 : 0,
        ortho ? "%.7g" : optical ? "%.7g mm" : "%.7g°", ImGuiSliderFlags_NoRoundToFormat)))
    {
        if (ortho) camera.SetOrthographicSize(value);
        else if (optical) lens.FocalLengthMM = value;
        else camera.SetPerspectiveVerticalFOV(glm::radians(value));
    }
}

inline void Sensor(PhysicalCamera& lens)
{
    constexpr float sizes[][2] = {{36,24},{23.5f,15.6f},{17.3f,13}};
    int sensor = 0;
    for (int i = 0; i < 3; ++i)
        if (lens.SensorWidthMM == sizes[i][0] && lens.SensorHeightMM == sizes[i][1])
            sensor = i + 1;
    if (PropertyUI::Combo("film", "Sensor", sensor, "Custom\0Full frame\0APS-C\0Four Thirds\0", FieldWidth(9)) && sensor)
    {
        lens.SensorWidthMM = sizes[sensor-1][0];
        lens.SensorHeightMM = sizes[sensor-1][1];
    }
    PropertyUI::DragFloat("sensor-width", "Width", lens.SensorWidthMM, .1f, 1, 200, "%.7g mm");
    PropertyUI::DragFloat("sensor-height", "Height", lens.SensorHeightMM, .1f, 1, 200, "%.7g mm");
}
inline std::string GateLabel(const Viewport& view, bool fixed, double aspect)
{
    constexpr const char* names[]{"Window", "Small", "Wide", "Classic", "Square", "Portrait", "Scope"};
    const char* name = fixed ? "Fixed" : view.Fitted ? "Preview" : (!view.Output.x || !view.Output.y) ? "Current" :
        names[std::clamp(view.Gate, 0, 6)];
    char text[64];
    std::snprintf(text, sizeof(text), "%s · %.2f:1", name, aspect);
    return text;
}
inline bool Gate(Viewport& view, bool fixed, double aspect, bool editable)
{
    auto options = FieldWidth(9);
    options.Help = view.Fitted && !fixed ? "Fitted preview. Restore the output gate in Rendering → Ray Tracing." :
        "Temporary editor gate. Studio fits its own output.";
    PropertyUI::Row row("output-gate", "Preview", options);
    const auto caption = GateLabel(view, fixed, aspect);
    if (fixed || !editable || view.Fitted)
    {
        ImGui::TextUnformatted(caption.c_str());
        return false;
    }
    constexpr const char* choices[]{"Window", "Small 1024 × 600", "Widescreen 16:9", "Classic 4:3",
                                     "Square 1:1", "Portrait 9:16", "Scope 2.39:1"};
    bool changed = false;
    if (ImGui::BeginCombo("##gate", caption.c_str()))
    {
        for (int i = 0; i < 7; ++i)
            if (ImGui::Selectable(choices[i], i == view.Gate)) { view.Gate = i; changed = true; }
        ImGui::EndCombo();
    }
    return changed;
}

inline bool Compensation(CameraExposure& policy)
{
    auto options = FieldWidth(9);
    options.Help = "Edit this shot in stops. Changing a scene value creates a camera override.";
    PropertyUI::Row row("compensation", "Exposure", options);
    const float step = std::max(ImGui::CalcTextSize("+1").x, ImGui::CalcTextSize("-1").x) +
                       ImGui::GetStyle().FramePadding.x * 2;
    ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - 2 * (step + ImGui::GetStyle().ItemSpacing.x)));
    auto& stops = policy.CompensationStops;
    bool changed = row.Result(ImGui::DragFloat("##value", &stops, .05f, -16, 16, "%+.4g EV",
                                              ImGuiSliderFlags_NoRoundToFormat));
    for (int direction : {-1, 1})
    {
        ImGui::SameLine();
        const float next = std::clamp(stops + direction, -16.f, 16.f);
        ImGui::BeginDisabled(next == stops);
        if (row.Result(ImGui::Button(direction < 0 ? "-1" : "+1", {step,0}), true))
        {
            changed = true;
            stops = next;
        }
        ImGui::EndDisabled();
    }
    return changed;
}

inline void PhotographicControls(State& state, PhysicalCamera& lens, const CameraExposure& policy)
{
    if (policy.Mode == ExposureMode::Automatic &&
        !state.Details("Aperture & shutter", "aperture f-stop f/ shutter duration")) return;
    const PhysicalCamera defaults;
    PropertyUI::DragFloat("aperture", "Aperture", lens.Aperture, .05f, .5f, 128, "f/%.6g", &defaults.Aperture, FieldWidth(9));
    constexpr float apertures[]{1.4f, 2.8f, 4, 5.6f, 8, 11, 16};
    Choice("aperture-preset", "F-stop", lens.Aperture, apertures,
           "Custom\0f/1.4\0f/2.8\0f/4\0f/5.6\0f/8\0f/11\0f/16\0");
    if (state.BoundShutter != lens.ShutterSeconds)
    {
        state.ShutterText = Shutter(lens.ShutterSeconds);
        state.BoundShutter = lens.ShutterSeconds;
        state.InvalidShutter = false;
    }
    {
        PropertyUI::Row row("shutter", "Shutter", FieldWidth(9));
        const bool enter = ImGui::InputText("##value", &state.ShutterText, ImGuiInputTextFlags_EnterReturnsTrue);
        bool changed = false;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::GetIO().AppFocusLost)
        {
            state.BoundShutter = 0;
            state.InvalidShutter = false;
        }
        else if (enter || ImGui::IsItemDeactivatedAfterEdit())
        {
            const auto parsed = ParseShutter(state.ShutterText);
            state.InvalidShutter = !parsed;
            if (parsed)
            {
                changed = lens.ShutterSeconds != *parsed;
                lens.ShutterSeconds = *parsed;
                state.BoundShutter = 0;
            }
        }
        row.Result(changed, true);
    }
    if (state.InvalidShutter) PropertyUI::Validation("Enter seconds or a fraction from 1/32000 to 60 s. Shutter unchanged.");
    constexpr float durations[]{1.f/24,1.f/48,1.f/60,1.f/64,1.f/125,1.f/250,1.f/1000};
    Choice("shutter-preset", "Duration", lens.ShutterSeconds, durations,
           "Custom\0001/24 s\0001/48 s\0001/60 s\0001/64 s\0001/125 s\0001/250 s\0001/1000 s\000");
    if (policy.Mode == ExposureMode::ManualPhysical)
    {
        PropertyUI::DragFloat("iso", "ISO", lens.ISO, 1, 1, 204800, "%.7g", &defaults.ISO, FieldWidth(9));
        ImGui::TextWrapped("EV100 %.2f · Gain %+.2f stops", lens.EV100(), lens.Log2ExposureGain(policy.CompensationStops));
    }
    else
        ImGui::TextWrapped("In Auto these affect blur only.");
}
inline std::string PresetSummary(const CameraComponent& c)
{
    const auto lens = c.Camera.GetPhysicalCamera().value_or(PhysicalCamera{});
    char text[256];
    std::snprintf(text, sizeof(text), "%s · f/%.6g · %s · ISO %.6g · Bloom %s · Focus blur %s · Motion %s",
        !c.ExposureOverride ? "Scene" : c.ExposureOverride->Mode == ExposureMode::Automatic ? "Auto" : "Manual",
        lens.Aperture, Shutter(lens.ShutterSeconds).c_str(), lens.ISO,
        !c.BloomOverride ? "inherited" : *c.BloomOverride ? "on" : "off",
        c.DepthOfField.Enabled ? "on" : "off", c.MotionBlur.Enabled ? "on" : "off");
    return text;
}
inline void PresetDialog(State& state, CameraComponent& component)
{
    if (!ImGui::BeginPopupModal("Apply camera preset", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::SetNextItemWidth(ImGui::GetFontSize()*16);
    ImGui::Combo("##preset", &state.Preset,
                 "Automatic / Balanced\0Cinematic\0Outdoor daylight\0Low light\0Manual photographic\0");
    auto candidate = component;
    ApplyCameraPreset(candidate, CameraPreset(state.Preset));
    ImGui::PushTextWrapPos(ImGui::GetFontSize()*18);
    ImGui::TextWrapped("Now · %s", PresetSummary(component).c_str());
    ImGui::TextWrapped("After · %s", PresetSummary(candidate).c_str());
    ImGui::TextWrapped("Replaces metering, compensation, blur quality and shutter mode. Undo restores all values.");
    ImGui::PopTextWrapPos();
    if (ImGui::Button("Apply preset")) { component = candidate; ImGui::CloseCurrentPopup(); }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    ImGui::SetItemDefaultFocus();
    ImGui::EndPopup();
}
}
