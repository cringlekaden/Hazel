#include "hzpch.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "SceneSerializer.h"
#include <algorithm>
namespace Hazel
{
namespace
{
struct State
{
    std::string Bytes;
    const std::type_info* Filter=nullptr;
    template <class T> void Value(T value)
    {
        static_assert(std::is_arithmetic_v<T>);
        Bytes.append(reinterpret_cast<const char *>(&value), sizeof(value));
    }
    void Value(UUID value)
    {
        Value(uint64_t(value));
    }
    void Value(const std::string &value)
    {
        Value(uint64_t(value.size()));
        Bytes.append(value);
    }
    void Value(const std::filesystem::path &value)
    {
        Value(value.generic_u8string());
    }
    template <glm::length_t L, class T, glm::qualifier Q> void Value(const glm::vec<L, T, Q> &v)
    {
        for (int i = 0; i < L; i++)
            Value(v[i]);
    }
    void Value(const CameraExposure& exposure)
    {
        Value(int(exposure.Mode)); Value(exposure.CompensationStops); Value(int(exposure.Metering));
        Value(exposure.LowPercentile); Value(exposure.HighPercentile);
        Value(exposure.SpotCenter); Value(exposure.SpotRadius);
        Value(exposure.IncludeSky); Value(exposure.Locked);
        Value(exposure.MinGainStops); Value(exposure.MaxGainStops);
        Value(exposure.BrighteningRate); Value(exposure.DarkeningRate);
    }
    void Source(const SpriteSource &source)
    {
        Value(uint32_t(source.index()));
        if (auto t = std::get_if<TextureSpriteSource>(&source))
        {
            Value(t->Texture);
            Value(t->TilingFactor);
        }
        if (auto r = std::get_if<SpriteReference>(&source))
        {
            Value(r->Sheet);
            Value(r->Region);
        }
    }
    template <class T, class F> void Component(Entity e, F write)
    {
        if(Filter && *Filter!=typeid(T))return;
        Value(e.HasComponent<T>());
        if (e.HasComponent<T>())
            write(e.GetComponent<T>());
    }
    void Field(const ScriptFieldInstance &f)
    {
        Value(uint32_t(f.Field.Type));
#define FIELD(kind, type)                                                                          \
    case ScriptFieldType::kind:                                                                    \
        Value(f.GetValue<type>());                                                                 \
        break
        switch (f.Field.Type)
        {
            FIELD(Float, float);
            FIELD(Double, double);
            FIELD(Bool, bool);
            FIELD(Char, uint16_t);
            FIELD(Byte, int8_t);
            FIELD(Short, int16_t);
            FIELD(Int, int32_t);
            FIELD(Long, int64_t);
            FIELD(UByte, uint8_t);
            FIELD(UShort, uint16_t);
            FIELD(UInt, uint32_t);
            FIELD(ULong, uint64_t);
            FIELD(Vector2, glm::vec2);
            FIELD(Vector3, glm::vec3);
            FIELD(Vector4, glm::vec4);
            FIELD(Entity, uint64_t);
        case ScriptFieldType::Prefab:
            Value(f.AssetReference);
            break;
        case ScriptFieldType::Sprite:
        case ScriptFieldType::SpriteAnimation:
            Value(f.AssetReference);
            Value(f.AssetID);
            break;
        case ScriptFieldType::None:
            break;
        }
#undef FIELD
    }
};
} // namespace
std::string SceneSerializer::CaptureAuthoredState(Entity only, const std::type_info* component) const
{
    State state;state.Filter=component;
    if (!only)
    {
        const auto& presentation = m_Scene->Presentation();
        state.Value(int(presentation.Reconstruction));
        state.Value(presentation.TemporalAA);
        state.Value(presentation.RenderScalePercent);
        state.Value(presentation.OpaqueSamples);
        const auto& ao = presentation.AmbientOcclusion;
        state.Value(ao.Enabled); state.Value(ao.Quality); state.Value(ao.Radius);
        state.Value(ao.Strength); state.Value(ao.Falloff);
        const auto& shadows = presentation.Shadows;
        state.Value(shadows.Enabled); state.Value(shadows.Resolution); state.Value(shadows.Distance);
        state.Value(shadows.SplitLambda); state.Value(shadows.NormalBias);
        state.Value(shadows.DepthBias); state.Value(shadows.Blend);
        const auto& reflections = presentation.ScreenReflections;
        state.Value(reflections.Enabled); state.Value(reflections.Quality); state.Value(reflections.Steps);
        state.Value(reflections.Distance); state.Value(reflections.Thickness);
        state.Value(presentation.Background);
        state.Value(m_Scene->Presentation().SceneReferred);
        state.Value(m_Scene->Presentation().Exposure);
        const auto& bloom = m_Scene->Presentation().Bloom;
        state.Value(bloom.Enabled); state.Value(bloom.Intensity); state.Value(bloom.Radius);
        const auto& d=presentation.Daylight;
        state.Value(d.Sun); state.Value(d.Linked); state.Value(d.Manual); state.Value(d.Run);
        state.Value(d.Time); state.Value(d.Rate); state.Value(d.Latitude); state.Value(d.Day);
        state.Value(d.North); state.Value(d.Haze); state.Value(d.Azimuth); state.Value(d.Elevation);
        const auto &environment=m_Scene->Presentation().Environment;
        state.Value(environment.Asset);state.Value(environment.Yaw);state.Value(environment.Gain);
        state.Value(environment.Lighting);state.Value(environment.Background);
    }
    state.Bytes.reserve((only ? 1 : m_Scene->GetAllEntitiesWith<IDComponent>().size()) * 160);
    if(!component)state.Value(m_Scene->GetName());
    std::vector<uint64_t> ids;
    if(only)ids.push_back(only.GetUUID());
    else for (auto h : m_Scene->GetAllEntitiesWith<IDComponent>())
        ids.push_back(Entity(h, m_Scene.get()).GetUUID());
    std::sort(ids.begin(), ids.end());
    if(!component)state.Value(uint64_t(ids.size()));
    for (auto id : ids)
    {
        auto e = m_Scene->GetEntityByUUID(id);
        if(component && *component==typeid(Relationship)) {
            const auto relation=m_Scene->GetRelationship(e);
            state.Value(relation.Parent);state.Value(relation.Order);continue;
        }
        if(!component){state.Value(id);auto r=m_Scene->GetRelationship(e);state.Value(r.Parent);state.Value(r.Order);}
        state.Component<TagComponent>(e, [&](auto &c) { state.Value(c.Tag); });
        state.Component<TransformComponent>(e, [&](auto &c) {
            state.Value(c.Translation);
            state.Value(c.Rotation);
            state.Value(c.Scale);
        });
        state.Component<JointAttachmentComponent>(e, [&](auto& c){state.Value(c.Joint);state.Value(c.Rig);});
        state.Component<CameraComponent>(e, [&](auto &c) {
            auto &a = c.Camera;
            state.Value(int(a.GetProjectionType()));
            state.Value(a.GetPerspectiveVerticalFOV());
            state.Value(a.GetPerspectiveNearClip());
            state.Value(a.GetPerspectiveFarClip());
            state.Value(a.GetOrthographicSize());
            state.Value(a.GetOrthographicNearClip());
            state.Value(a.GetOrthographicFarClip());
            const auto& lens = a.GetPhysicalCamera();
            state.Value(lens.has_value());
            if (lens) {
                state.Value(lens->LensProjection);
                state.Value(lens->FocalLengthMM);
                state.Value(lens->SensorWidthMM);
                state.Value(lens->SensorHeightMM);
                state.Value(lens->Aperture);
                state.Value(lens->ShutterSeconds);
                state.Value(lens->ISO);
                state.Value(lens->FocusDistance);
            }
            state.Value(c.ExposureOverride.has_value());
            if (c.ExposureOverride) state.Value(*c.ExposureOverride);
            state.Value(c.DepthOfField.Enabled);
            state.Value(unsigned(c.DepthOfField.Quality));
            state.Value(c.DepthOfField.ApertureBlades);
            state.Value(c.DepthOfField.ApertureRotation);
            state.Value(c.DepthOfField.FocusHalfLife);
            state.Value(c.DepthOfField.TrackedSubject);
            state.Value(c.MotionBlur.Enabled);
            state.Value(unsigned(c.MotionBlur.Shutter));
            state.Value(c.MotionBlur.ShutterAngleDegrees);
            state.Value(unsigned(c.MotionBlur.Quality));
            const auto& optics = c.LensEffects;
            state.Value(static_cast<unsigned char>(optics.Style)); state.Value(optics.FlareStrength); state.Value(optics.GhostCount); state.Value(optics.GhostSpacing);
            state.Value(optics.HaloStrength); state.Value(optics.HaloRadius); state.Value(optics.Starburst);
            state.Value(optics.AnamorphicStreak); state.Value(optics.DirtTexture);
            state.Value(optics.DirtStrength); state.Value(optics.DirtScale); state.Value(optics.Vignette);
            state.Value(optics.ChromaticPixels); state.Value(optics.Distortion); state.Value(optics.Grain);
            const auto& grade = c.ColorGrade;
            state.Value(grade.WhiteKelvin); state.Value(grade.TintUV); state.Value(grade.Saturation);
            state.Value(grade.Contrast); state.Value(grade.Shadows); state.Value(grade.Highlights);
            state.Value(grade.LUT); state.Value(grade.LUTStrength);
            state.Value(c.BloomOverride.has_value());
            if (c.BloomOverride) state.Value(*c.BloomOverride);
            state.Value(c.Primary);
            state.Value(c.FixedAspectRatio);
        });
        state.Component<ScriptComponent>(e, [&](auto &c) {
            state.Value(c.ClassName);
            const auto &fields = ScriptEngine::GetScriptFieldMap(e);
            std::vector<std::string> names;
            for (auto &[name, f] : fields)
                if (f.Field.Type != ScriptFieldType::None)
                    names.push_back(name);
            std::sort(names.begin(), names.end());
            state.Value(uint64_t(names.size()));
            for (auto &name : names)
            {
                state.Value(name);
                state.Field(fields.at(name));
            }
        });
        state.Component<SpriteRendererComponent>(e, [&](auto &c) {
            state.Value(c.Color);
            state.Source(c.Source);
        });
        state.Component<SpriteAnimationComponent>(e, [&](auto &c) {
            state.Value(c.DefaultClip.Sheet);
            state.Value(c.DefaultClip.Clip);
            state.Value(c.Graph);
            state.Value(c.Autoplay);
            state.Value(c.Speed);
        });
        state.Component<AudioSourceComponent>(e, [&](auto &c) {
            state.Value(c.Clip);
            state.Value(c.Gain);
            state.Value(c.Loop);
            state.Value(c.PlayOnStart);
        });
        state.Component<DirectionalLightComponent>(e, [&](auto &c) {
            state.Value(c.Color);
            state.Value(c.Intensity);
            state.Value(c.Enabled);
        });
        auto localLight = [&](auto &c) {
            state.Value(c.Color);state.Value(c.Intensity);state.Value(c.Enabled);state.Value(c.Range);
        };
        state.Component<PointLightComponent>(e, [&](auto &c) {
            localLight(c);state.Value(c.CastShadows);state.Value(c.ShadowResolution);
        });
        state.Component<SpotLightComponent>(e, [&](auto &c) {
            localLight(c);state.Value(c.InnerCone);state.Value(c.OuterCone);
            state.Value(c.CastShadows);state.Value(c.ShadowResolution);
        });
        state.Component<RectLightComponent>(e, [&](auto &c) {
            state.Value(c.Color);state.Value(c.Intensity);state.Value(c.Enabled);
            state.Value(c.Width);state.Value(c.Height);state.Value(c.NormalizePower);state.Value(c.CastShadows);
        });
        state.Component<ReflectionProbeComponent>(e, [&](auto &c) {
            state.Value(c.Environment);state.Value(c.InfluenceHalfSize);state.Value(c.ProjectionOffset);
            state.Value(c.ProjectionHalfSize);state.Value(c.BlendDistance);state.Value(c.Enabled);state.Value(c.BakeResolution);
        });
        state.Component<StaticCollider3DComponent>(e, [&](auto& c) {
            state.Value(unsigned(c.Motion)); state.Value(unsigned(c.Primitive)); state.Value(c.Radius); state.Value(c.HalfCylinder);
            state.Value(c.Mass); state.Value(c.Friction); state.Value(c.Restitution); state.Value(c.LinearDamping);
            state.Value(c.AngularDamping); state.Value(c.GravityFactor); state.Value(c.AllowSleep); state.Value(c.StartAwake);
            state.Value(c.HalfExtents);
            state.Value(c.Category); state.Value(c.Mask);
            state.Value(c.Translation.Offset); state.Value(c.Translation.TravelTicks);
            state.Value(unsigned(c.Layer));
            state.Value(c.ShowShape);
            state.Value(uint64_t(c.Hull.size()));
            for (auto point : c.Hull) state.Value(point);
        });
        state.Component<CharacterControllerComponent>(e, [&](auto& c) {
            state.Value(c.Mask); state.Value(c.Category);
            state.Value(c.FollowWithPrimaryCamera);
            state.Value(c.OrbitFollowCamera);
            state.Value(c.ShowDiagnostics);
        });
        state.Component<CapsuleProbe3DComponent>(e, [&](auto& c) { state.Value(c.ReviewControls); });
        state.Component<MeshRendererComponent>(e,[&](auto& c){state.Value(c.Mesh);state.Value(c.SkeletalGraph);state.Value(uint64_t(c.Materials.size()));for(auto& m:c.Materials){state.Value(m.first);state.Value(m.second);}});
        state.Component<CircleRendererComponent>(e, [&](auto &c) {
            state.Value(c.Color);
            state.Value(c.Thickness);
            state.Value(c.Fade);
        });
        state.Component<Rigidbody2DComponent>(e, [&](auto &c) {
            state.Value(int(c.Type));
            state.Value(c.FixedRotation);
            state.Value(c.GravityScale);
        });
        state.Component<BoxCollider2DComponent>(e, [&](auto &c) {
            state.Value(c.Offset);
            state.Value(c.Size);
            state.Value(c.Density);
            state.Value(c.Friction);
            state.Value(c.Restitution);
            state.Value(c.RestitutionThreshold);
        });
        state.Component<CircleCollider2DComponent>(e, [&](auto &c) {
            state.Value(c.Offset);
            state.Value(c.Radius);
            state.Value(c.Density);
            state.Value(c.Friction);
            state.Value(c.Restitution);
            state.Value(c.RestitutionThreshold);
        });
        state.Component<UICanvasComponent>(e, [&](auto &c) {
            state.Value(c.ReferenceSize);
            state.Value(c.SafeInsets);
            state.Value(c.SortOrder);
            state.Value(c.Visible);
            state.Value(c.Enabled);
            state.Value(c.Modal);
            state.Value(c.Screen.Managed);state.Value(c.Screen.InitiallyOpen);state.Value(unsigned(c.Screen.Cancel));
            state.Value(c.Screen.InitialFocus);state.Value(c.Screen.DefaultAction);state.Value(c.Screen.CancelTarget);state.Value(c.Screen.ReturnFocus);state.Value(c.Screen.EventOwner);
        });
        state.Component<UIRectComponent>(e, [&](auto &c) {
            {
                state.Value(int(c.WidthMode));state.Value(int(c.HeightMode));
                state.Value(c.FixedSize);state.Value(c.MaximumSize);
                state.Value(bool(c.HasMaximum.x));state.Value(bool(c.HasMaximum.y));
            }
            state.Value(c.Anchor);
            state.Value(c.Offset);
            state.Value(c.Pivot);
            state.Value(c.MinimumSize);
            state.Value(c.Margin);
            state.Value(c.Padding);
            state.Value(c.Visible);
            state.Value(c.Enabled);
            state.Value(c.ClipChildren);
            state.Value(c.Flex);state.Value(c.GridRow);state.Value(c.GridColumn);state.Value(c.RowSpan);state.Value(c.ColumnSpan);
            state.Value(int(c.Fit));state.Value(c.ImageAlignment);
        });
        state.Component<UILayoutComponent>(e, [&](auto &c) {
            state.Value(int(c.Direction));
            state.Value(int(c.Main));
            state.Value(int(c.Cross));
            state.Value(c.Gap);state.Value(int(c.Kind));state.Value(c.LineGap);state.Value(int(c.LineAlign));state.Value(c.GridGap);
            for(const auto *tracks:{&c.Columns,&c.Rows}){state.Value(uint64_t(tracks->size()));for(const auto&t:*tracks){state.Value(int(t.Mode));state.Value(t.Value);state.Value(t.Minimum);state.Value(t.Maximum);state.Value(t.HasMaximum);}}
        });
        state.Component<UITextStyleComponent>(e, [&](auto &c) {
            state.Value(c.Size);
            state.Value(int(c.Horizontal));
            state.Value(int(c.Vertical));
            state.Value(c.Wrap);state.Value(int(c.Overflow));state.Value(c.MaxLines);
        });
        state.Component<UINineSliceComponent>(e, [&](auto &c) {
            state.Value(c.Borders);
            state.Value(c.BorderScale);
        });
        state.Component<UIButtonComponent>(e, [&](auto &c) {
            state.Value(unsigned(c.Kind));state.Value(c.InitiallyChecked);state.Value(c.Indicator);state.Value(c.Group);state.Value(c.EventOwner);
            state.Value(c.Action);
            state.Value(c.TabOrder);
            state.Value(c.Interactable);
            for (auto color : c.Colors)
                state.Value(color);
            for (const auto &source : c.Images)
                state.Source(source);
        });
        state.Component<UIRadioGroupComponent>(e,[&](auto &c){state.Value(c.Required);state.Value(c.InitialSelection);state.Value(c.EventOwner);state.Value(c.Action);});
        state.Component<UIAppearanceComponent>(e,[&](auto &c){state.Value(c.Styled);state.Value(c.Selection.Asset);state.Value(c.Selection.Variant);state.Value(c.Overrides);state.Value(c.Focus);state.Value(c.Selected);state.Value(c.Editing);});
        state.Component<UITextEntryComponent>(e,[&](auto &c){state.Value(c.Placeholder);state.Value(c.MaxBytes);state.Value(c.MaxGraphemes);state.Value(c.MaxLines);state.Value(c.Multiline);state.Value(c.ReadOnly);state.Value(c.CaretColor);state.Value(c.SelectionColor);});
        state.Component<UITabsComponent>(e,[&](auto &c){state.Value(c.RememberFocus);});
        state.Component<UITabComponent>(e,[&](auto &c){state.Value(c.Page);state.Value(c.InitialFocus);});
        state.Component<UITooltipComponent>(e,[&](auto &c){state.Value(c.Body);state.Value(c.Delay);state.Value(c.Gap);});
        state.Component<UIDropdownComponent>(e,[&](auto &c){state.Value(c.Trigger);state.Value(c.Popup);state.Value(c.MinimumWidth);state.Value(c.MaximumHeight);state.Value(c.Gap);state.Value(c.Placeholder);});
        state.Component<UIScrollViewComponent>(e,[&](auto &c){state.Value(c.Content);state.Value(c.Horizontal);state.Value(c.Vertical);state.Value(c.HorizontalTrack);state.Value(c.HorizontalThumb);state.Value(c.VerticalTrack);state.Value(c.VerticalThumb);state.Value(c.PixelsPerUnit);state.Value(c.MinimumThumb);state.Value(c.RevealMargin);});
        state.Component<UISliderComponent>(e,[&](auto &c){state.Value(c.Minimum);state.Value(c.Maximum);state.Value(c.Step);state.Value(c.InitialValue);state.Value(c.Track);state.Value(c.Fill);state.Value(c.Thumb);state.Value(unsigned(c.Direction));});
        state.Component<UIProgressComponent>(e,[&](auto &c){state.Value(c.Minimum);state.Value(c.Maximum);state.Value(c.InitialValue);state.Value(c.Fill);state.Value(unsigned(c.Direction));});
        state.Component<TextComponent>(e, [&](auto &c) {
            state.Value(c.TextString);
            state.Value(c.Spans.size());for(const auto& span:c.Spans){state.Value(span.Begin);state.Value(span.End);state.Value(bool(span.Face));if(span.Face)state.Value(unsigned(*span.Face));state.Value(bool(span.Color));if(span.Color)state.Value(*span.Color);}
            state.Value(c.Font.Family);state.Value(int(c.Font.Style));
            state.Value(c.Color);
            state.Value(c.Kerning);
            state.Value(c.LineSpacing);
        });
    }
    return std::move(state.Bytes);
}
} // namespace Hazel
