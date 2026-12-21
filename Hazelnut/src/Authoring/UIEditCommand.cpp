#include "UIEditCommand.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Utils/UTF8.h"
#include <cmath>
#include <cstring>
#include <stdexcept>
namespace Hazel
{
bool ScriptEditValue::operator==(const ScriptEditValue& other) const
{
    if (ClassName != other.ClassName || Fields.size() != other.Fields.size())
        return false;
    for (const auto& [name, value] : Fields)
    {
        auto it = other.Fields.find(name);
        if (it == other.Fields.end()) return false;
        const auto& rhs = it->second;
        using Data = std::array<uint8_t, 16>;
        if (value.Field.Name != rhs.Field.Name || value.Field.Type != rhs.Field.Type ||
            value.AssetReference != rhs.AssetReference || value.AssetID != rhs.AssetID ||
            value.GetValue<Data>() != rhs.GetValue<Data>())
            return false;
    }
    return true;
}
bool ScriptEditValue::ClearStoredEntityReference(const std::string& name)
{
    auto found = Fields.find(name);
    if (found == Fields.end() || found->second.Field.Type != ScriptFieldType::Entity)
        return false;
    found->second.SetValue<uint64_t>(0);
    return true;
}
bool ScriptEditValue::ChangeClass(const std::string& name, bool confirmed)
{
    if (name == ClassName || (!Fields.empty() && !confirmed)) return false;
    ClassName = name;
    Fields.clear();
    return true;
}
namespace
{
const std::array<std::type_index, 30> UIHistoryComponents = {
    typeid(UICanvasComponent),     typeid(UIRectComponent),          typeid(UILayoutComponent),
    typeid(UITextStyleComponent),  typeid(UINineSliceComponent),     typeid(UIButtonComponent),
    typeid(TextComponent),         typeid(SpriteRendererComponent),  typeid(UIRadioGroupComponent),
    typeid(UIProgressComponent),   typeid(UISliderComponent),        typeid(UIScrollViewComponent),
    typeid(UIDropdownComponent),   typeid(UITabsComponent),          typeid(UITabComponent),
    typeid(UITooltipComponent),    typeid(UITextEntryComponent),     typeid(UIAppearanceComponent),
    typeid(TransformComponent),    typeid(CircleRendererComponent),  typeid(CameraComponent),
    typeid(MeshRendererComponent), typeid(DirectionalLightComponent),
    typeid(PointLightComponent), typeid(SpotLightComponent), typeid(ReflectionProbeComponent),
    typeid(RectLightComponent), typeid(ScriptComponent), typeid(CharacterControllerComponent),
    typeid(StaticCollider3DComponent)};
// Additional scopes do not invalidate unrelated history when their components
// are added or retired. The standard scope retains its existing guard set.
bool Guards(UIEditValues::Scope scope, size_t index)
{
    switch (scope)
    {
    case UIEditValues::Scope::Script: return index == 27;
    case UIEditValues::Scope::Controller: return index == 28;
    case UIEditValues::Scope::ColliderFilter: return index == 29;
    case UIEditValues::Scope::Standard: return index < 27;
    }
    return false;
}
void Strip(SpriteSource &source)
{
    if (auto t = std::get_if<TextureSpriteSource>(&source))
        t->Resource.reset();
}
template <class T> bool Equal(const T &a, const T &b)
{
    return a == b;
}
bool Equal(float a, float b)
{
    return std::memcmp(&a, &b, sizeof(float)) == 0;
}
template <glm::length_t L, class T, glm::qualifier Q>
bool Equal(const glm::vec<L, T, Q> &a, const glm::vec<L, T, Q> &b)
{
    for (glm::length_t i = 0; i < L; ++i)
        if (!Equal(a[i], b[i]))
            return false;
    return true;
}
bool Equal(const GameUI::Track &a, const GameUI::Track &b)
{ return a.Mode==b.Mode && Equal(a.Value,b.Value) && Equal(a.Minimum,b.Minimum) && Equal(a.Maximum,b.Maximum) && a.HasMaximum==b.HasMaximum; }
bool Equal(const std::vector<GameUI::Track> &a,const std::vector<GameUI::Track> &b)
{ if(a.size()!=b.size())return false;for(size_t i=0;i<a.size();++i)if(!Equal(a[i],b[i]))return false;return true; }
bool Equal(const SpriteSource &a, const SpriteSource &b)
{
    if (a.index() != b.index())
        return false;
    if (auto t = std::get_if<TextureSpriteSource>(&a))
    {
        auto &v = std::get<TextureSpriteSource>(b);
        return t->Texture == v.Texture && Equal(t->TilingFactor, v.TilingFactor);
    }
    if (auto r = std::get_if<SpriteReference>(&a))
        return *r == std::get<SpriteReference>(b);
    return true;
}

// One field enumeration supplies exact comparison, merge and byte accounting.
// Presence is not edited by this milestone; component retirement rejects commands.
template <class A, class B, class C, class F> void Fields(A &a, B &b, C &c, F f)
{
#define COMPONENT(member)                                                                          \
    if (bool(a.member) != bool(b.member) || bool(a.member) != bool(c.member))                      \
        throw std::runtime_error("UI component set changed; cancel/retry the edit");               \
    if (a.member)
#define FIELD(member, field) f(a.member->field, b.member->field, c.member->field)
    if (a.Target != b.Target || a.Target != c.Target)
        throw std::runtime_error("Inspector scope changed during the edit");
    COMPONENT(Script) { f(*a.Script, *b.Script, *c.Script); }
    COMPONENT(Controller)
    {
        FIELD(Controller, FollowWithPrimaryCamera);
        FIELD(Controller, OrbitFollowCamera);
        FIELD(Controller, ShowDiagnostics);
        FIELD(Controller, Mask);
        FIELD(Controller, Category);
    }
    COMPONENT(ColliderFilter) { FIELD(ColliderFilter, Mask); FIELD(ColliderFilter, Category); }
    COMPONENT(Transform) {FIELD(Transform,Translation);FIELD(Transform,Rotation);FIELD(Transform,Scale);}
    COMPONENT(Light)
    {
        FIELD(Light, Color);
        FIELD(Light, Intensity);
        FIELD(Light, Enabled);
    }
    COMPONENT(Point) {FIELD(Point,Color);FIELD(Point,Intensity);FIELD(Point,Enabled);FIELD(Point,Range);FIELD(Point,CastShadows);FIELD(Point,ShadowResolution);}
    COMPONENT(Spot) {FIELD(Spot,Color);FIELD(Spot,Intensity);FIELD(Spot,Enabled);FIELD(Spot,Range);FIELD(Spot,InnerCone);FIELD(Spot,OuterCone);FIELD(Spot,CastShadows);FIELD(Spot,ShadowResolution);}
    COMPONENT(Panel) {
        FIELD(Panel, Color); FIELD(Panel, Intensity); FIELD(Panel, Enabled);
        FIELD(Panel, Width); FIELD(Panel, Height); FIELD(Panel, NormalizePower); FIELD(Panel, CastShadows);
    }
    COMPONENT(Probe)
    {
        FIELD(Probe, Environment); FIELD(Probe, Enabled); FIELD(Probe, InfluenceHalfSize);
        FIELD(Probe, ProjectionOffset); FIELD(Probe, ProjectionHalfSize); FIELD(Probe, BlendDistance); FIELD(Probe, BakeResolution);
    }
    COMPONENT(Mesh) {FIELD(Mesh,Mesh);FIELD(Mesh,Materials);FIELD(Mesh,SkeletalGraph);}
    COMPONENT(Circle) {FIELD(Circle,Color);FIELD(Circle,Thickness);FIELD(Circle,Fade);}
    COMPONENT(Camera) {
        FIELD(Camera,Projection);FIELD(Camera,FOV);FIELD(Camera,Near);FIELD(Camera,Far);
        FIELD(Camera,Size);FIELD(Camera,OrthoNear);FIELD(Camera,OrthoFar);FIELD(Camera,Primary);
        FIELD(Camera,FixedAspect);FIELD(Camera,Physical);FIELD(Camera,ExposureOverride);
        FIELD(Camera,DepthOfField);FIELD(Camera,MotionBlur);
        FIELD(Camera,LensEffects);
        FIELD(Camera,ColorGrade);
        FIELD(Camera,BloomOverride);
    }
    COMPONENT(Canvas)
    {
        FIELD(Canvas, ReferenceSize);
        FIELD(Canvas, SafeInsets);
        FIELD(Canvas, SortOrder);
        FIELD(Canvas, Visible);
        FIELD(Canvas, Enabled);
        FIELD(Canvas, Modal);
        FIELD(Canvas, Screen.Managed);FIELD(Canvas, Screen.InitiallyOpen);FIELD(Canvas, Screen.Cancel);
        FIELD(Canvas, Screen.InitialFocus);FIELD(Canvas, Screen.DefaultAction);FIELD(Canvas, Screen.CancelTarget);FIELD(Canvas, Screen.ReturnFocus);FIELD(Canvas, Screen.EventOwner);
    }
    COMPONENT(Rect)
    {
        FIELD(Rect, WidthMode);
        FIELD(Rect, HeightMode);
        FIELD(Rect, FixedSize);
        FIELD(Rect, MaximumSize);
        FIELD(Rect, HasMaximum);
        FIELD(Rect, Anchor);
        FIELD(Rect, Offset);
        FIELD(Rect, Pivot);
        FIELD(Rect, MinimumSize);
        FIELD(Rect, Margin);
        FIELD(Rect, Padding);
        FIELD(Rect, Flex);
        FIELD(Rect, Visible);
        FIELD(Rect, Enabled);
        FIELD(Rect, ClipChildren);
        FIELD(Rect, GridRow);
        FIELD(Rect, GridColumn);
        FIELD(Rect, RowSpan);
        FIELD(Rect, ColumnSpan);
        FIELD(Rect, Fit);
        FIELD(Rect, ImageAlignment);
    }
    COMPONENT(Flow)
    {
        FIELD(Flow, Direction);
        FIELD(Flow, Main);
        FIELD(Flow, Cross);
        FIELD(Flow, Gap);
FIELD(Flow, Kind);
FIELD(Flow, LineGap);
FIELD(Flow, LineAlign);
FIELD(Flow, GridGap);
FIELD(Flow, Columns);
FIELD(Flow, Rows);

    }
    COMPONENT(Style)
    {
        FIELD(Style, Size);
        FIELD(Style, Horizontal);
        FIELD(Style, Vertical);
        FIELD(Style, Wrap);
        FIELD(Style, Overflow);
        FIELD(Style, MaxLines);
    }
    COMPONENT(Slice)
    {
        FIELD(Slice, Borders);
        FIELD(Slice, BorderScale);
    }
    COMPONENT(Button)
    {
        FIELD(Button, Kind);FIELD(Button, InitiallyChecked);FIELD(Button, Indicator);FIELD(Button, Group);FIELD(Button, EventOwner);
        FIELD(Button, Action);
        FIELD(Button, TabOrder);
        FIELD(Button, Interactable);
        for (int i = 0; i < 5; ++i)
        {
            f(a.Button->Colors[i], b.Button->Colors[i], c.Button->Colors[i]);
            f(a.Button->Images[i], b.Button->Images[i], c.Button->Images[i]);
        }
    }
    COMPONENT(Group){FIELD(Group, Required);FIELD(Group, InitialSelection);FIELD(Group, EventOwner);FIELD(Group, Action);}
    COMPONENT(Appearance){FIELD(Appearance, Styled);FIELD(Appearance, Selection);FIELD(Appearance, Overrides);FIELD(Appearance, Focus);FIELD(Appearance, Selected);FIELD(Appearance, Editing);}
    COMPONENT(Entry){FIELD(Entry, Placeholder);FIELD(Entry, MaxBytes);FIELD(Entry, MaxGraphemes);FIELD(Entry, MaxLines);FIELD(Entry, Multiline);FIELD(Entry, ReadOnly);FIELD(Entry, CaretColor);FIELD(Entry, SelectionColor);}
    COMPONENT(Tabs){FIELD(Tabs, RememberFocus);}
    COMPONENT(Tab){FIELD(Tab, Page);FIELD(Tab, InitialFocus);}
    COMPONENT(Tooltip){FIELD(Tooltip, Body);FIELD(Tooltip, Delay);FIELD(Tooltip, Gap);}
    COMPONENT(Dropdown){FIELD(Dropdown, Trigger);FIELD(Dropdown, Popup);FIELD(Dropdown, MinimumWidth);FIELD(Dropdown, MaximumHeight);FIELD(Dropdown, Gap);FIELD(Dropdown, Placeholder);}
    COMPONENT(Scroll){FIELD(Scroll, Content);FIELD(Scroll, Horizontal);FIELD(Scroll, Vertical);FIELD(Scroll, HorizontalTrack);FIELD(Scroll, HorizontalThumb);FIELD(Scroll, VerticalTrack);FIELD(Scroll, VerticalThumb);FIELD(Scroll, PixelsPerUnit);FIELD(Scroll, MinimumThumb);FIELD(Scroll, RevealMargin);}
    COMPONENT(Slider){FIELD(Slider, Minimum);FIELD(Slider, Maximum);FIELD(Slider, Step);FIELD(Slider, InitialValue);FIELD(Slider, Direction);FIELD(Slider, Track);FIELD(Slider, Fill);FIELD(Slider, Thumb);}
    COMPONENT(Progress){FIELD(Progress, Minimum);FIELD(Progress, Maximum);FIELD(Progress, InitialValue);FIELD(Progress, Fill);FIELD(Progress, Direction);}
    COMPONENT(Text)
    {
        FIELD(Text, Text);
        FIELD(Text, Spans);
        FIELD(Text, Font);
        FIELD(Text, Color);
        FIELD(Text, Kerning);
        FIELD(Text, LineSpacing);
    }
    COMPONENT(Image)
    {
        FIELD(Image, Color);
        FIELD(Image, Source);
    }
#undef COMPONENT
#undef FIELD
}
template <class T> size_t Storage(const T &)
{
    return 0;
}
size_t Storage(const std::vector<Text::Span> &v) { return v.capacity()*sizeof(Text::Span); }
size_t Storage(const std::vector<GameUI::Track> &v) { return v.capacity()*sizeof(GameUI::Track); }
size_t Storage(const std::string &v)
{
    return v.capacity() + 1;
}
size_t Storage(const ScriptEditValue &value)
{
    size_t n = Storage(value.ClassName) + value.Fields.bucket_count() * sizeof(void*);
    for (const auto& [name, field] : value.Fields)
        n += sizeof(ScriptFieldMap::value_type) + 4 * sizeof(void*) + Storage(name) +
             Storage(field.Field.Name) + Storage(field.AssetReference);
    return n;
}
size_t Storage(const std::filesystem::path &v)
{
    return (v.native().capacity() + 1) * sizeof(std::filesystem::path::value_type);
}
size_t Storage(const std::map<uint64_t,std::filesystem::path>& v){size_t n=v.size()*80;for(auto& entry:v)n+=Storage(entry.second);return n;}
size_t Storage(const UIStyleSelection &v){return Storage(v.Asset)+Storage(v.Variant);}
size_t Storage(const FontSelection &v) {return Storage(v.Family);}
size_t Storage(const SpriteSource &v)
{
    if (auto t = std::get_if<TextureSpriteSource>(&v))
        return Storage(t->Texture);
    if (auto r = std::get_if<SpriteReference>(&v))
        return Storage(r->Sheet);
    return 0;
}
template <class T> void Finite(const T &v)
{
    for (int i = 0; i < T::length(); ++i)
        if (!std::isfinite(v[i]))
            throw std::invalid_argument("UI color/border must be finite");
}
void Positive(float v, bool zero = true)
{
    if (!std::isfinite(v) || v < 0 || (!zero && v == 0))
        throw std::invalid_argument("UI dimension must be finite and positive");
}
bool Unassigned(const SpriteSource &source)
{
    if (auto t = std::get_if<TextureSpriteSource>(&source)) return t->Texture.empty();
    if (auto r = std::get_if<SpriteReference>(&source)) return r->Sheet.empty() && !r->Region;
    return source.index() == 0;
}
bool Generated(const SpriteSource &source)
{
    auto t = std::get_if<TextureSpriteSource>(&source);
    return t && t->Texture.empty() && bool(t->Resource);
}
void Source(Scene &scene, const SpriteSource &source)
{
    if (auto t = std::get_if<TextureSpriteSource>(&source)) Positive(t->TilingFactor);
    if (Unassigned(source))
        return;
    auto assets = scene.GetAssets();
    if (!assets)
        throw std::invalid_argument("Open a project before assigning an image");
    auto resolved = assets->Resolve(source);
    if (!resolved)
        throw std::invalid_argument("Image asset could not be resolved");
}
void Validate(Scene &scene, const UIEditValues &v, const UIEditValues &old)
{
    if (v.Light)
        v.Light->Validate();
    if(v.Point)v.Point->Validate();
    if(v.Spot)v.Spot->Validate();
    if(v.Panel)v.Panel->Validate();
    if(v.Probe)v.Probe->Validate();
    if(v.Mesh){v.Mesh->Validate();if(!v.Mesh->Mesh.empty()&&(!old.Mesh||!(*v.Mesh==*old.Mesh))){if(!scene.GetAssets())throw std::runtime_error("Open a project before assigning mesh assets");AuditMeshBinding(scene.GetAssets()->Root(),*v.Mesh);}}
    if(v.Transform){Finite(v.Transform->Translation);Finite(v.Transform->Rotation);Finite(v.Transform->Scale);}
    if(v.Circle){Finite(v.Circle->Color);Positive(v.Circle->Thickness);Positive(v.Circle->Fade);}
    if(v.Camera){const auto& c=*v.Camera;if(c.Projection<0||c.Projection>1||!std::isfinite(c.FOV)||c.FOV<=0||c.FOV>=3.14159265f||!std::isfinite(c.Near)||!std::isfinite(c.Far)||c.Near<=0||c.Far<=c.Near||!std::isfinite(c.Size)||c.Size<=0||!std::isfinite(c.OrthoNear)||!std::isfinite(c.OrthoFar)||c.OrthoFar<=c.OrthoNear)throw std::invalid_argument("Invalid camera projection/clipping");}
    if (v.Camera && v.Camera->Physical)
        v.Camera->Physical->Validate();
    if (v.Camera && v.Camera->ExposureOverride) v.Camera->ExposureOverride->Validate();
    if (v.Camera) {
        v.Camera->DepthOfField.Validate();
        v.Camera->MotionBlur.Validate();
        v.Camera->LensEffects.Validate();
        v.Camera->ColorGrade.Validate();
    }
    if(v.Appearance){v.Appearance->Selection.Validate();if(v.Appearance->Overrides&~UIStyleAll)throw std::invalid_argument("Invalid override mask");}
    if (v.Canvas){
        GameUI::FitCanvas({1280, 720}, *v.Canvas);
        if(unsigned(v.Canvas->Screen.Cancel)>2)throw std::invalid_argument("Invalid screen Cancel policy");
    }
    if (v.Rect)
    {
        GameUI::Validate(*v.Rect);
        Positive(v.Rect->Flex);
    }
    if(v.Rect){
        GameUI::FitImage({}, {1,1},v.Rect->Fit,v.Rect->ImageAlignment);
        if(v.Slice&&v.Rect->Fit!=GameUI::ImageFit::Stretch)throw std::invalid_argument("Nine-slice requires Stretch image fit");
    }
    if (v.Flow)
    {
        GameUI::Validate(*v.Flow);
    }
    if (v.Style)
    {
        auto &s = *v.Style;
        Positive(s.Size, false);
        if (s.Size > 512 || int(s.Horizontal) < 0 || int(s.Horizontal) > 2 || int(s.Vertical) < 0 ||
            int(s.Vertical) > 2 || unsigned(s.Overflow)>1 || s.MaxLines>4096)
            throw std::invalid_argument("Invalid text style size/alignment");

    }
    if (v.Slice)
    {
        Finite(v.Slice->Borders);
        for (int i = 0; i < 4; ++i)
            Positive(v.Slice->Borders[i]);
        Positive(v.Slice->BorderScale, false);
    }
    if (v.Button)
    {
        if (v.Button->Action.size() > 128 || v.Button->Action.find('\0') != std::string::npos)
            throw std::invalid_argument("Action identity allows 128 bytes and no NUL");
        for (int i = 0; i < 5; ++i)
        {
            Finite(v.Button->Colors[i]);
            if (!old.Button || !(v.Button->Images[i] == old.Button->Images[i]))
                Source(scene, v.Button->Images[i]);
        }
    }
    if(v.Scroll)GameUI::Validate(*v.Scroll);
    if(v.Dropdown)GameUI::Validate(*v.Dropdown);
    if(v.Slider){v.Slider->Validate();if(!std::isfinite(v.Slider->InitialValue)||unsigned(v.Slider->Direction)>3)throw std::invalid_argument("Invalid slider initial value/direction");}
    if (v.Text)
    {
        if (v.Text->Text.size() > 65536)
            throw std::invalid_argument("UI text exceeds 64 KiB");
        (void)Text::NormalizeSpans(v.Text->Text,v.Text->Spans);v.Text->Font.Validate();
        if(!v.Text->Font.Family.empty()) {
            auto assets=scene.GetAssets();if(!assets)throw std::runtime_error("Text family needs project assets");
            (void)Project::ResolveOwnedAsset(assets->Root(),v.Text->Font.Family);
        }
        Finite(v.Text->Color);
        if (!std::isfinite(v.Text->Kerning) || !std::isfinite(v.Text->LineSpacing))
            throw std::invalid_argument("Text spacing must be finite");
    }
    if (v.Image)
    {
        Finite(v.Image->Color);
        if (!old.Image || !(v.Image->Source == old.Image->Source))
            Source(scene, v.Image->Source);
    }
    if (v.Slice && v.Image)
    {
        bool changed = !old.Slice || v.Slice->Borders != old.Slice->Borders ||
                       v.Slice->BorderScale != old.Slice->BorderScale || !old.Image ||
                       !(v.Image->Source == old.Image->Source);
        if (v.Button && old.Button)
            for (int i = 0; i < 5; ++i)
                changed |= !(v.Button->Images[i] == old.Button->Images[i]);
        if (changed)
        {
            auto check = [&](const SpriteSource &source) {
                if (Unassigned(source))
                    return; // unassigned assets remain editable authored values
                auto assets = scene.GetAssets();
                if (!assets)
                    throw std::invalid_argument(
                        "Open a project before assigning a nine-slice image");
                auto sprite = assets->Resolve(source);
                if (!sprite || !sprite->Texture)
                    throw std::invalid_argument("Nine-slice requires an image");
                auto size = sprite->PixelSize();
                if (v.Slice->Borders.x + v.Slice->Borders.z > size.x ||
                    v.Slice->Borders.y + v.Slice->Borders.w > size.y)
                    throw std::invalid_argument("Nine-slice borders exceed the source region");
            };
            check(v.Image->Source);
            if (v.Button)
                for (auto &source : v.Button->Images)
                    if (source.index())
                        check(source);
        }
    }
}
// Swap only changed authored fields. Prepared assets, procedural resources,
// runtime state and unrelated native writes remain untouched.
void Write(Entity e, const UIEditValues &old, UIEditValues &next)
{
    auto change = [](auto &live, const auto &a, auto &b) {
        if (!Equal(a, b))
        {
            using std::swap;
            swap(live, b);
        }
    };
#define COMPONENT(member, type)                                                                    \
    if (old.member && next.member)                                                                 \
    {                                                                                              \
        auto &c = e.GetComponent<type>();
#define FIELD(member, field) change(c.field, old.member->field, next.member->field)
    COMPONENT(Script, ScriptComponent)
        if (!Equal(*old.Script, *next.Script))
        {
            auto& fields = ScriptEngine::GetScriptFieldMap(e);
            c.ClassName.swap(next.Script->ClassName);
            fields.swap(next.Script->Fields);
        }
    }
    COMPONENT(Controller, CharacterControllerComponent)
        FIELD(Controller, FollowWithPrimaryCamera);
        FIELD(Controller, OrbitFollowCamera);
        FIELD(Controller, ShowDiagnostics);
        FIELD(Controller, Mask);
        FIELD(Controller, Category);
    }
    COMPONENT(ColliderFilter, StaticCollider3DComponent)
        FIELD(ColliderFilter, Mask);
        FIELD(ColliderFilter, Category);
    }
    COMPONENT(Transform, TransformComponent) FIELD(Transform,Translation);FIELD(Transform,Rotation);FIELD(Transform,Scale);}
COMPONENT(Light, DirectionalLightComponent) FIELD(Light, Color);
FIELD(Light, Intensity);
FIELD(Light, Enabled);
}
    COMPONENT(Point,PointLightComponent) FIELD(Point,Color);FIELD(Point,Intensity);FIELD(Point,Enabled);FIELD(Point,Range);FIELD(Point,CastShadows);FIELD(Point,ShadowResolution);}
    COMPONENT(Spot,SpotLightComponent) FIELD(Spot,Color);FIELD(Spot,Intensity);FIELD(Spot,Enabled);FIELD(Spot,Range);FIELD(Spot,InnerCone);FIELD(Spot,OuterCone);FIELD(Spot,CastShadows);FIELD(Spot,ShadowResolution);}
    COMPONENT(Panel, RectLightComponent)
        FIELD(Panel, Color); FIELD(Panel, Intensity); FIELD(Panel, Enabled);
        FIELD(Panel, Width); FIELD(Panel, Height); FIELD(Panel, NormalizePower); FIELD(Panel, CastShadows);
    }
    COMPONENT(Probe, ReflectionProbeComponent)
        FIELD(Probe, Environment); FIELD(Probe, Enabled); FIELD(Probe, InfluenceHalfSize);
        FIELD(Probe, ProjectionOffset); FIELD(Probe, ProjectionHalfSize); FIELD(Probe, BlendDistance); FIELD(Probe, BakeResolution);
    }
    COMPONENT(Mesh,MeshRendererComponent) FIELD(Mesh,Mesh);FIELD(Mesh,Materials);FIELD(Mesh,SkeletalGraph);}
    COMPONENT(Circle, CircleRendererComponent) FIELD(Circle,Color);FIELD(Circle,Thickness);FIELD(Circle,Fade);}
    if(old.Camera && next.Camera) {
        auto& live=e.GetComponent<CameraComponent>();auto value=UIEditValues::Capture(e).Camera.value();
#define CAMERA(field) change(value.field,old.Camera->field,next.Camera->field)
        CAMERA(Projection);CAMERA(FOV);CAMERA(Near);CAMERA(Far);CAMERA(Size);CAMERA(OrthoNear);CAMERA(OrthoFar);CAMERA(Primary);CAMERA(FixedAspect);CAMERA(Physical);CAMERA(ExposureOverride);CAMERA(DepthOfField);
        CAMERA(MotionBlur);
        CAMERA(LensEffects);
        CAMERA(ColorGrade);
        CAMERA(BloomOverride);
#undef CAMERA
        live.Camera.SetPerspective(value.FOV,value.Near,value.Far);live.Camera.SetOrthographic(value.Size,value.OrthoNear,value.OrthoFar);live.Camera.SetProjectionType(SceneCamera::ProjectionType(value.Projection));live.Primary=value.Primary;live.FixedAspectRatio=value.FixedAspect;
        live.Camera.SetPhysicalCamera(value.Physical);
        live.ExposureOverride = value.ExposureOverride;
        live.DepthOfField = value.DepthOfField;
        live.MotionBlur = value.MotionBlur;
        live.LensEffects = value.LensEffects;
        live.ColorGrade = value.ColorGrade;
        live.BloomOverride = value.BloomOverride;
    }
    COMPONENT(Canvas, UICanvasComponent) FIELD(Canvas, ReferenceSize);
    FIELD(Canvas, SafeInsets);
    FIELD(Canvas, SortOrder);
    FIELD(Canvas, Visible);
    FIELD(Canvas, Enabled);
    FIELD(Canvas, Modal);
    FIELD(Canvas, Screen.Managed);FIELD(Canvas, Screen.InitiallyOpen);FIELD(Canvas, Screen.Cancel);
    FIELD(Canvas, Screen.InitialFocus);FIELD(Canvas, Screen.DefaultAction);FIELD(Canvas, Screen.CancelTarget);FIELD(Canvas, Screen.ReturnFocus);FIELD(Canvas, Screen.EventOwner);
}
COMPONENT(Rect, UIRectComponent) FIELD(Rect, WidthMode);
FIELD(Rect, HeightMode);
FIELD(Rect, FixedSize);
FIELD(Rect, MaximumSize);
FIELD(Rect, HasMaximum);
FIELD(Rect, Anchor);
FIELD(Rect, Offset);
FIELD(Rect, Pivot);
FIELD(Rect, MinimumSize);
FIELD(Rect, Margin);
FIELD(Rect, Padding);
FIELD(Rect, Flex);
FIELD(Rect, Visible);
FIELD(Rect, Enabled);
FIELD(Rect, ClipChildren);
FIELD(Rect, GridRow);
FIELD(Rect, GridColumn);
FIELD(Rect, RowSpan);
FIELD(Rect, ColumnSpan);
FIELD(Rect, Fit);
FIELD(Rect, ImageAlignment);

}
COMPONENT(Flow, UILayoutComponent) FIELD(Flow, Direction);
FIELD(Flow, Main);
FIELD(Flow, Cross);
FIELD(Flow, Gap);
FIELD(Flow, Kind);
FIELD(Flow, LineGap);
FIELD(Flow, LineAlign);
FIELD(Flow, GridGap);
FIELD(Flow, Columns);
FIELD(Flow, Rows);

}
COMPONENT(Style, UITextStyleComponent)
FIELD(Style, Size);
FIELD(Style, Horizontal);
FIELD(Style, Vertical);
FIELD(Style, Wrap);
        FIELD(Style, Overflow);
        FIELD(Style, MaxLines);
}
COMPONENT(Slice, UINineSliceComponent) FIELD(Slice, Borders);
FIELD(Slice, BorderScale);
}
COMPONENT(Button, UIButtonComponent) FIELD(Button, Kind);FIELD(Button, InitiallyChecked);FIELD(Button, Indicator);FIELD(Button, Group);FIELD(Button, EventOwner);FIELD(Button, Action);
FIELD(Button, TabOrder);
FIELD(Button, Interactable);
for (int i = 0; i < 5; ++i)
{
    change(c.Colors[i], old.Button->Colors[i], next.Button->Colors[i]);
    change(c.Images[i], old.Button->Images[i], next.Button->Images[i]);
}
}
COMPONENT(Group, UIRadioGroupComponent) FIELD(Group, Required);FIELD(Group, InitialSelection);FIELD(Group, EventOwner);FIELD(Group, Action);}
COMPONENT(Appearance, UIAppearanceComponent) FIELD(Appearance, Styled);FIELD(Appearance, Selection);FIELD(Appearance, Overrides);FIELD(Appearance, Focus);FIELD(Appearance, Selected);FIELD(Appearance, Editing);}
COMPONENT(Entry, UITextEntryComponent) FIELD(Entry, Placeholder);FIELD(Entry, MaxBytes);FIELD(Entry, MaxGraphemes);FIELD(Entry, MaxLines);FIELD(Entry, Multiline);FIELD(Entry, ReadOnly);FIELD(Entry, CaretColor);FIELD(Entry, SelectionColor);}
COMPONENT(Tabs, UITabsComponent) FIELD(Tabs, RememberFocus); }
COMPONENT(Tab, UITabComponent) FIELD(Tab, Page);FIELD(Tab, InitialFocus);}
COMPONENT(Tooltip, UITooltipComponent) FIELD(Tooltip, Body);FIELD(Tooltip, Delay);FIELD(Tooltip, Gap);}
COMPONENT(Dropdown, UIDropdownComponent) FIELD(Dropdown, Trigger);FIELD(Dropdown, Popup);FIELD(Dropdown, MinimumWidth);FIELD(Dropdown, MaximumHeight);FIELD(Dropdown, Gap);FIELD(Dropdown, Placeholder);}
COMPONENT(Scroll, UIScrollViewComponent) FIELD(Scroll, Content);FIELD(Scroll, Horizontal);FIELD(Scroll, Vertical);FIELD(Scroll, HorizontalTrack);FIELD(Scroll, HorizontalThumb);FIELD(Scroll, VerticalTrack);FIELD(Scroll, VerticalThumb);FIELD(Scroll, PixelsPerUnit);FIELD(Scroll, MinimumThumb);FIELD(Scroll, RevealMargin);}
COMPONENT(Slider, UISliderComponent) FIELD(Slider, Minimum);FIELD(Slider, Maximum);FIELD(Slider, Step);FIELD(Slider, InitialValue);FIELD(Slider, Direction);FIELD(Slider, Track);FIELD(Slider, Fill);FIELD(Slider, Thumb);}
COMPONENT(Progress, UIProgressComponent) FIELD(Progress, Minimum);FIELD(Progress, Maximum);FIELD(Progress, InitialValue);FIELD(Progress, Fill);FIELD(Progress, Direction);}
COMPONENT(Text, TextComponent) change(c.TextString, old.Text->Text, next.Text->Text);
FIELD(Text, Spans);
FIELD(Text, Font);
FIELD(Text, Color);
FIELD(Text, Kerning);
FIELD(Text, LineSpacing);
}
COMPONENT(Image, SpriteRendererComponent) FIELD(Image, Color);
FIELD(Image, Source);
}
#undef COMPONENT
#undef FIELD
}
UIEditValues Merge(const UIEditValues &start, const UIEditValues &end, const UIEditValues &current,
                   bool undo, bool cancel = false)
{
    auto next = current;
    Fields(start, end, next, [&](const auto &a, const auto &b, auto &value) {
        if (Equal(a, b))
            return;
        const auto &expected = undo ? b : a;
        if (!Equal(value, expected))
        {
            if (cancel)
                return;
            throw std::runtime_error("Authored field changed outside history; revert that change "
                                     "or clear this document's history");
        }
        value = undo ? a : b;
    });
    return next;
}
} // namespace
UIEditValues UIEditValues::Capture(Entity e, Scope scope)
{
    UIEditValues v;
    v.Target = scope;
    switch (scope)
    {
    case Scope::Script:
        if (e.HasComponent<ScriptComponent>())
            v.Script = ScriptEditValue{e.GetComponent<ScriptComponent>().ClassName,
                                       ScriptEngine::GetScriptFieldMap(e)};
        return v;
    case Scope::Controller:
        if (e.HasComponent<CharacterControllerComponent>())
            v.Controller = e.GetComponent<CharacterControllerComponent>();
        return v;
    case Scope::ColliderFilter:
        if (e.HasComponent<StaticCollider3DComponent>())
        {
            const auto& c = e.GetComponent<StaticCollider3DComponent>();
            v.ColliderFilter = ColliderFilterEditValue{c.Category, c.Mask};
        }
        return v;
    case Scope::Standard: break;
    }
#define CAPTURE(type, member)                                                                      \
    if (e.HasComponent<type>())                                                                    \
    v.Set(e.GetComponent<type>())
    CAPTURE(TransformComponent, Transform);
    CAPTURE(CircleRendererComponent,Circle);
    CAPTURE(MeshRendererComponent,Mesh);
    CAPTURE(DirectionalLightComponent, Light);
    CAPTURE(PointLightComponent, Point);
    CAPTURE(SpotLightComponent, Spot);
    CAPTURE(RectLightComponent, Panel);
    CAPTURE(ReflectionProbeComponent, Probe);
    CAPTURE(CameraComponent,Camera);
    CAPTURE(UICanvasComponent, Canvas);
    CAPTURE(UIRectComponent, Rect);
    CAPTURE(UILayoutComponent, Flow);
    CAPTURE(UITextStyleComponent, Style);
    CAPTURE(UINineSliceComponent, Slice);
    CAPTURE(UIButtonComponent, Button);
    CAPTURE(UIRadioGroupComponent, Group);
    CAPTURE(UIProgressComponent, Progress);
    CAPTURE(UISliderComponent, Slider);
    CAPTURE(UIScrollViewComponent, Scroll);
    CAPTURE(UIAppearanceComponent, Appearance);
    CAPTURE(UITextEntryComponent, Entry);
    CAPTURE(UITabsComponent, Tabs);
    CAPTURE(UITabComponent, Tab);
    CAPTURE(UITooltipComponent, Tooltip);
    CAPTURE(UIDropdownComponent, Dropdown);
    CAPTURE(TextComponent, Text);
    CAPTURE(SpriteRendererComponent, Image);
#undef CAPTURE
    return v;
}
void UIEditValues::StripResources()
{
    if (Image)
        Strip(Image->Source);
    if (Button)
        for (auto &source : Button->Images)
            Strip(source);
}
size_t UIEditValues::Bytes() const
{
    size_t n = sizeof(*this);
    Fields(*this, *this, *this,
           [&](const auto &v, const auto &, const auto &) { n += Storage(v); });
    return n;
}
bool UIEditValues::Same(const UIEditValues &other) const
{
    bool same = true;
    try
    {
        Fields(*this, other, other,
               [&](const auto &a, const auto &b, const auto &) { same &= Equal(a, b); });
    }
    catch (const std::exception &)
    {
        return false;
    }
    return same;
}
UIEditCommand::UIEditCommand(Scene &scene, uint64_t entity, std::string name, UIEditValues before)
    : m_Document(scene.GetIdentity()), m_Entity(entity), m_Name(std::move(name)),
      m_Before(std::move(before)), m_After(m_Before)
{
    m_Before.StripResources();
    m_After.StripResources();
    auto e = scene.GetEntityByUUID(entity);
    for (size_t i = 0; i < UIHistoryComponents.size(); ++i)
        if (Guards(m_Before.Target, i))
            m_ComponentVersions[i] = scene.GetAuthoringComponentVersion(entity, UIHistoryComponents[i]);
    while (e)
    {
        if (m_Guards.size() >= Scene::MaxDepth)
            throw std::runtime_error("UI authoring ancestry exceeds depth limit");
        m_Guards.emplace_back(e.GetUUID(), m_Guards.empty()
                                               ? scene.GetAuthoringLifetime(e.GetUUID())
                                               : scene.GetAuthoringStructureVersion(e.GetUUID()));
        e = scene.GetEntityByUUID(scene.GetRelationship(e).Parent);
    }
    if (m_Guards.empty())
        throw std::runtime_error("Select a live UI entity");
}
Entity UIEditCommand::Target(Scene &scene, bool cancelling) const
{
    if (scene.GetIdentity() != m_Document)
        throw std::runtime_error("UI edit belongs to another document");
    if (scene.IsRunning() || scene.IsSimulating())
        throw std::runtime_error("Stop Play / Simulate before editing");
    auto e = scene.GetEntityByUUID(m_Entity), ancestor = e;
    if (!e || scene.GetAuthoringLifetime(m_Entity) != m_Guards.front().second)
        throw std::runtime_error("UI entity lifetime ended; select a live entity");
    if (cancelling)
        return e;
    const auto& types=UIHistoryComponents;
    for (size_t i = 0; i < types.size(); ++i)
        if (Guards(m_Before.Target, i) && scene.GetAuthoringComponentVersion(m_Entity, types[i]) != m_ComponentVersions[i])
            throw std::runtime_error(
                "UI component was removed/replaced; clear obsolete history and retry");
    for (auto [id, version] : m_Guards)
    {
        if (!ancestor || uint64_t(ancestor.GetUUID()) != id || !version ||
            (id == m_Entity ? scene.GetAuthoringLifetime(id)
                            : scene.GetAuthoringStructureVersion(id)) != version)
            throw std::runtime_error("UI entity/component or ancestor was retired/reparented; "
                                     "clear obsolete history and retry");
        ancestor = scene.GetEntityByUUID(scene.GetRelationship(ancestor).Parent);
    }
    if (ancestor)
        throw std::runtime_error("UI ancestor chain changed; retry the edit");
    return e;
}
void UIEditCommand::Reconcile(const std::vector<HistoryRestore>& mappings) noexcept {
    const auto& types=UIHistoryComponents;
    for(const auto& r:mappings){
        if(!m_Guards.empty()&&m_Entity==r.Before.Entity&&m_Guards.front().second==r.Before.Lifetime){
            m_Guards.front().second=r.After.Lifetime;
            for(size_t i=0;i<types.size();++i){auto a=r.Before.Components.find(types[i]),b=r.After.Components.find(types[i]);if(a!=r.Before.Components.end()&&b!=r.After.Components.end()&&m_ComponentVersions[i]==a->second)m_ComponentVersions[i]=b->second;}
        }
        for(size_t i=1;i<m_Guards.size();++i)if(m_Guards[i].first==r.Before.Entity&&m_Guards[i].second==r.Before.Structure)m_Guards[i].second=r.After.Structure;
    }
}
void UIEditCommand::Check(Scene &scene) const
{
    auto current = UIEditValues::Capture(Target(scene), m_Before.Target);
    // Commit/previews may coexist with unrelated native field changes.
    (void)Merge(m_Before, m_After, current, true);
}
size_t UIEditCommand::Bytes() const
{
    return sizeof(*this) + m_Name.capacity() + 1 + m_Guards.capacity() * sizeof(m_Guards[0]) +
           m_Before.Bytes() + m_After.Bytes();
}
void UIEditCommand::Publish(Scene &scene, const UIEditValues &current, UIEditValues next,
                            bool cancelling) const
{
    auto e = Target(scene, cancelling);
    if (current.Target != UIEditValues::Scope::Standard)
    {
        // Script data and 3D filtering do not change hierarchy, layout or
        // resources. Only the checked fields are swapped, after allocation.
        Write(e, current, next);
        return;
    }
    auto preserveGenerated = [](const SpriteSource &live, const SpriteSource &a, const SpriteSource &b) {
        if (!Equal(a, b) && Generated(live))
            throw std::invalid_argument("Generated native images cannot enter history; assign a file asset natively first");
    };
    if (current.Image && next.Image)
        preserveGenerated(e.GetComponent<SpriteRendererComponent>().Source, current.Image->Source, next.Image->Source);
    if (current.Button && next.Button)
        for (int i = 0; i < 5; ++i)
            preserveGenerated(e.GetComponent<UIButtonComponent>().Images[i], current.Button->Images[i], next.Button->Images[i]);
    Validate(scene, next, current);
    if (next.Probe && current.Probe && next.Probe->Enabled &&
        (!current.Probe->Enabled || current.Probe->Environment != next.Probe->Environment))
    {
        unsigned count = 1;
        for (auto handle : scene.GetAllEntitiesWith<ReflectionProbeComponent>())
            if (Entity(handle, &scene) != e && Entity(handle, &scene).GetComponent<ReflectionProbeComponent>().Enabled)
                ++count;
        if (count > MaxReflectionProbes)
            throw std::runtime_error("Only two enabled reflection probes are supported");
        const auto assets = scene.GetAssets();
        if (!assets || !scene.Presentation().SceneReferred)
            throw std::runtime_error("Enabled reflection probes require scene-referred presentation and project assets");
        const auto environment = assets->Environment(next.Probe->Environment);
        if (!environment.Accepted)
            throw std::runtime_error(environment.Error);
        ValidateReflectionProbeEnvironment(*environment.Accepted);
    }
    auto restore = next;     // all allocations precede mutation
    Write(e, current, next); // next now contains the old values for changed fields
    try
    {
        if(next.Text && !e.GetComponent<TextComponent>().Spans.empty()) {
            const auto& text=e.GetComponent<TextComponent>();
            scene.SetDisplayText(e.GetUUID(),text.TextString,text.Spans);
        }
        if(current.Transform && next.Transform && (current.Transform->Translation!=restore.Transform->Translation || current.Transform->Rotation!=restore.Transform->Rotation || current.Transform->Scale!=restore.Transform->Scale))scene.ValidateHierarchy();
        if(current.Camera && next.Camera)scene.ValidateHierarchy();
        scene.ValidateUILayoutDependencies();scene.ValidateUIControls(e.GetUUID());
        scene.RefreshUI();
    }
    catch (...)
    {
        Write(e, restore, next);
        try
        {
            scene.RefreshUI();
        }
        catch (...)
        {
        }
        throw;
    }
}
bool UIEditCommand::Preview(Scene &scene, UIEditValues proposed, std::string &error)
{
    return Preview(scene, m_After, std::move(proposed), error);
}
bool UIEditCommand::Preview(Scene &scene, const UIEditValues &sampleBefore, UIEditValues proposed,
                            std::string &error)
{
    try
    {
        proposed.StripResources();
        if(proposed.Text)proposed.Text->Spans=Text::NormalizeSpans(proposed.Text->Text,proposed.Text->Spans);
        Check(scene);
        auto current = UIEditValues::Capture(Target(scene), m_Before.Target);
        // Preserve fields changed elsewhere since the last sample, unless this
        // sample explicitly edits that same field (then reject rather than overwrite).
        auto next = Merge(sampleBefore, proposed, current, false);
        auto baseline = m_Before, retained = m_After;
        // A field joins the transaction when first edited, not merely when
        // captured. Preserve a native value introduced before we own that field.
        Fields(baseline, retained, current, [](auto &a, auto &b, const auto &value) {
            if (Equal(a, b))
                a = b = value;
        });
        Fields(sampleBefore, proposed, retained, [](const auto &a, const auto &b, auto &v) {
            if (!Equal(a, b))
                v = b;
        });
        if (sizeof(*this) + m_Name.capacity() + 1 + m_Guards.capacity() * sizeof(m_Guards[0]) +
                baseline.Bytes() + retained.Bytes() >
            m_MemoryLimit)
            throw std::runtime_error(
                "Edit exceeds history memory limit; shorten the value or cancel");
        Publish(scene, current, std::move(next));
        m_Before = std::move(baseline);
        m_After = std::move(retained);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
void UIEditCommand::Apply(Scene &scene, bool undo)
{
    auto current = UIEditValues::Capture(Target(scene), m_Before.Target);
    Publish(scene, current, Merge(m_Before, m_After, current, undo));
}
void UIEditCommand::Cancel(Scene &scene)
{
    auto current = UIEditValues::Capture(Target(scene, true), m_Before.Target), before = m_Before, after = m_After,
         subset = current;
    // Restore only unchanged-lifetime components. Native retirement/replacement
    // takes precedence; unrelated fields and newly authored components survive.
#define KEEP(member, type, index)                                                                  \
    if (!current.member ||                                                                         \
        scene.GetAuthoringComponentVersion(m_Entity, typeid(type)) != m_ComponentVersions[index])  \
    {                                                                                              \
        before.member.reset();                                                                     \
        after.member.reset();                                                                      \
        subset.member.reset();                                                                     \
    }
    KEEP(Script, ScriptComponent, 27);
    KEEP(Controller, CharacterControllerComponent, 28);
    KEEP(ColliderFilter, StaticCollider3DComponent, 29);
    KEEP(Transform,TransformComponent,18);
    KEEP(Circle,CircleRendererComponent,19);
    KEEP(Camera,CameraComponent,20);
    KEEP(Mesh,MeshRendererComponent,21);
    KEEP(Light, DirectionalLightComponent, 22);
    KEEP(Point, PointLightComponent, 23);
    KEEP(Spot, SpotLightComponent, 24);
    KEEP(Probe, ReflectionProbeComponent, 25);
    KEEP(Panel, RectLightComponent, 26);
    KEEP(Canvas, UICanvasComponent, 0);
    KEEP(Rect, UIRectComponent, 1);
    KEEP(Flow, UILayoutComponent, 2);
    KEEP(Style, UITextStyleComponent, 3);
    KEEP(Slice, UINineSliceComponent, 4);
    KEEP(Button, UIButtonComponent, 5);
    KEEP(Text, TextComponent, 6);
    KEEP(Image, SpriteRendererComponent, 7);
    KEEP(Group, UIRadioGroupComponent, 8);
    KEEP(Progress, UIProgressComponent, 9);
    KEEP(Slider, UISliderComponent, 10);
    KEEP(Scroll, UIScrollViewComponent, 11);
    KEEP(Dropdown, UIDropdownComponent, 12);
    KEEP(Tabs, UITabsComponent, 13);
    KEEP(Tab, UITabComponent, 14);
    KEEP(Tooltip, UITooltipComponent, 15);
    KEEP(Entry, UITextEntryComponent, 16);
    KEEP(Appearance, UIAppearanceComponent, 17);
#undef KEEP
    auto restored = Merge(before, after, subset, true, true), next = current;
#define RESTORE(member)                                                                            \
    if (restored.member)                                                                           \
    next.member = std::move(restored.member)
    RESTORE(Script);
    RESTORE(Controller);
    RESTORE(ColliderFilter);
    RESTORE(Transform);
    RESTORE(Circle);
    RESTORE(Camera);
    RESTORE(Mesh);
    RESTORE(Light);
    RESTORE(Point);
    RESTORE(Spot);
    RESTORE(Probe);
    RESTORE(Panel);
    RESTORE(Canvas);
    RESTORE(Rect);
    RESTORE(Flow);
    RESTORE(Style);
    RESTORE(Slice);
    RESTORE(Button);
    RESTORE(Text);
    RESTORE(Image);
    RESTORE(Group);
    RESTORE(Progress);
    RESTORE(Slider);
    RESTORE(Scroll);
    RESTORE(Tabs);
    RESTORE(Tab);
    RESTORE(Tooltip);
    RESTORE(Entry);
    RESTORE(Appearance);
    RESTORE(Dropdown);
#undef RESTORE
    Publish(scene, current, std::move(next), true);
}
} // namespace Hazel
