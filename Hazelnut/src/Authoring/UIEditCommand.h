#pragma once
#include "DocumentHistory.h"
#include "Hazel/Scene/Entity.h"
#include "Hazel/Scripting/ScriptField.h"
#include <optional>
namespace Hazel
{
struct UITextValue
{
    std::string Text;
    glm::vec4 Color{1};
    float Kerning = 0, LineSpacing = 0;
    FontSelection Font;
    std::vector<Text::Span> Spans;
};
struct UIImageValue
{
    glm::vec4 Color{1};
    SpriteSource Source;
};
// Only authored values. Native SpriteSource resources are stripped on capture
// and command construction; no font, GPU, registry or managed object is retained.
struct CameraEditValue {
    int Projection=1;float FOV=0,Near=0,Far=0,Size=0,OrthoNear=0,OrthoFar=0;
    bool Primary=true,FixedAspect=false;
    std::optional<PhysicalCamera> Physical;
    std::optional<CameraExposure> ExposureOverride;
    DepthOfFieldSettings DepthOfField;
    MotionBlurSettings MotionBlur;
    LensEffectsSettings LensEffects;
    ColorGradeSettings ColorGrade;
    std::optional<bool> BloomOverride;
};
// Class and overrides belong to one authored value. A class change may
// invalidate every field, including ones absent from the compiled assembly.
struct ScriptEditValue
{
    std::string ClassName;
    ScriptFieldMap Fields;
    bool operator==(const ScriptEditValue& other) const;
    bool ChangeClass(const std::string& name, bool confirmed);
    bool ClearStoredEntityReference(const std::string& name);
};
struct ColliderFilterEditValue
{
    uint32_t Category, Mask;
};
struct UIEditValues
{
    // Keep these captures independent. Editing a transform must never copy
    // or retain a script map, and script repair can coexist with broken assets.
    enum class Scope { Standard, Script, Controller, ColliderFilter };
    Scope Target = Scope::Standard;
    std::optional<ScriptEditValue> Script;
    std::optional<CharacterControllerComponent> Controller;
    std::optional<ColliderFilterEditValue> ColliderFilter;
    std::optional<TransformComponent> Transform;
    std::optional<CircleRendererComponent> Circle;
    std::optional<MeshBinding> Mesh;
    std::optional<DirectionalLight> Light;
    std::optional<PointLight> Point;
    std::optional<SpotLight> Spot;
    std::optional<RectLight> Panel;
    std::optional<ReflectionProbe> Probe;
    std::optional<CameraEditValue> Camera;
    std::optional<UICanvasComponent> Canvas;
    std::optional<UIRectComponent> Rect;
    std::optional<UILayoutComponent> Flow;
    std::optional<UITextStyleComponent> Style;
    std::optional<UINineSliceComponent> Slice;
    std::optional<UIButtonComponent> Button;
    std::optional<UIRadioGroupComponent> Group;
    std::optional<UIProgressComponent> Progress;
    std::optional<UISliderComponent> Slider;
    std::optional<UIScrollViewComponent> Scroll;
    std::optional<UIAppearanceComponent> Appearance;
    std::optional<UITextEntryComponent> Entry;
    std::optional<UITabsComponent> Tabs;
    std::optional<UITabComponent> Tab;
    std::optional<UITooltipComponent> Tooltip;
    std::optional<UIDropdownComponent> Dropdown;
    std::optional<UITextValue> Text;
    std::optional<UIImageValue> Image;
    static UIEditValues Capture(Entity entity, Scope scope = Scope::Standard);
    void StripResources();
    size_t Bytes() const;
    bool Same(const UIEditValues &other) const;
    template <class T> void Set(const T &value)
    {
        if constexpr (std::is_same_v<T,TransformComponent>)Transform=value;
        else if constexpr (std::is_same_v<T, PointLightComponent>)
            Point = static_cast<const PointLight &>(value);
        else if constexpr (std::is_same_v<T, SpotLightComponent>)
            Spot = static_cast<const SpotLight &>(value);
        else if constexpr (std::is_same_v<T, RectLightComponent>)
            Panel = static_cast<const RectLight &>(value);
        else if constexpr (std::is_same_v<T, ReflectionProbeComponent>)
            Probe = static_cast<const ReflectionProbe &>(value);
        else if constexpr (std::is_same_v<T, DirectionalLightComponent>)
            Light = static_cast<const DirectionalLight &>(value);
        else if constexpr (std::is_same_v<T,MeshRendererComponent>)Mesh=static_cast<const MeshBinding&>(value);
        else if constexpr (std::is_same_v<T,CircleRendererComponent>)Circle=value;
        else if constexpr (std::is_same_v<T,CameraComponent>) {
            const auto& c=value.Camera;Camera=CameraEditValue{int(c.GetProjectionType()),c.GetPerspectiveVerticalFOV(),c.GetPerspectiveNearClip(),c.GetPerspectiveFarClip(),c.GetOrthographicSize(),c.GetOrthographicNearClip(),c.GetOrthographicFarClip(),value.Primary,value.FixedAspectRatio,c.GetPhysicalCamera(),value.ExposureOverride,value.DepthOfField,value.MotionBlur,value.LensEffects,value.ColorGrade,value.BloomOverride};
        }
        else if constexpr (std::is_same_v<T, UICanvasComponent>)
            Canvas = value;
        else if constexpr (std::is_same_v<T, UIRectComponent>)
            Rect = value;
        else if constexpr (std::is_same_v<T, UILayoutComponent>)
            Flow = value;
        else if constexpr (std::is_same_v<T, UITextStyleComponent>)
            Style = value;
        else if constexpr (std::is_same_v<T, UINineSliceComponent>)
            Slice = value;
        else if constexpr (std::is_same_v<T, UIButtonComponent>)
            Button = value;
        else if constexpr (std::is_same_v<T, UIRadioGroupComponent>) Group=value;
        else if constexpr (std::is_same_v<T, UIProgressComponent>) Progress=value;
        else if constexpr (std::is_same_v<T, UISliderComponent>) Slider=value;
        else if constexpr (std::is_same_v<T, UIScrollViewComponent>) Scroll=value;
        else if constexpr (std::is_same_v<T, UIAppearanceComponent>) Appearance=value;
        else if constexpr (std::is_same_v<T, UITextEntryComponent>) Entry=value;
        else if constexpr (std::is_same_v<T, UITabsComponent>) Tabs=value;
        else if constexpr (std::is_same_v<T, UITabComponent>) Tab=value;
        else if constexpr (std::is_same_v<T, UITooltipComponent>) Tooltip=value;
        else if constexpr (std::is_same_v<T, UIDropdownComponent>) Dropdown=value;
        else if constexpr (std::is_same_v<T, TextComponent>)
            Text = UITextValue{value.TextString, value.Color, value.Kerning, value.LineSpacing, value.Font, value.Spans};
        else if constexpr (std::is_same_v<T, SpriteRendererComponent>)
            Image = UIImageValue{value.Color, value.Source};
        StripResources();
    }
};
class UIEditCommand final : public DocumentCommand
{
  public:
    UIEditCommand(Scene &scene, uint64_t entity, std::string name, UIEditValues before);
    bool Preview(Scene &scene, UIEditValues proposed, std::string &error);
    bool Preview(Scene &scene, const UIEditValues &sampleBefore, UIEditValues proposed,
                 std::string &error);
    const std::string &Name() const override
    {
        return m_Name;
    }
    size_t Bytes() const override;
    bool Changed() const override
    {
        return !m_Before.Same(m_After);
    }
    void Check(Scene &scene) const override;
    void Reconcile(const std::vector<HistoryRestore>& mappings) noexcept override;
    void Apply(Scene &scene, bool undo) override;
    void Cancel(Scene &scene) override;
    uint64_t EntityID() const
    {
        return m_Entity;
    }

  private:
    Entity Target(Scene &scene, bool cancelling = false) const;
    void Publish(Scene &scene, const UIEditValues &current, UIEditValues next,
                 bool cancelling = false) const;
    uint64_t m_Document, m_Entity;
    std::vector<std::pair<uint64_t, uint64_t>> m_Guards;
    std::array<uint64_t, 30> m_ComponentVersions{};
    std::string m_Name;
    UIEditValues m_Before, m_After;
};
} // namespace Hazel
