#pragma once

#include "PathTrace.h"
#include "SceneRenderer.h"
#include "Hazel/UI/RuntimeUI.h"
#include <bitset>
#include <cmath>
#include <tuple>

namespace Hazel
{
// Owned by one Edit observer. Compare only dependencies of the submitted
// raster shot. A new seal, standalone tick or navigation view does not by
// itself imply a different image. Failure retires this state with the view.
class EditorShotState
{
    static const char* WorldChange(const RenderRevision& a, const SceneCameraView& old,
                                   const RenderRevision& b, const SceneCameraView& shot)
    {
        if (a.SceneIdentity != b.SceneIdentity || a.Assets != b.Assets ||
            old.PoseID != shot.PoseID || old.LensID != shot.LensID ||
            old.Identity != shot.Identity || old.CutSerial != shot.CutSerial)
            return "camera cut";
        if (!(old.Output == shot.Output) || old.Orthographic != shot.Orthographic ||
            old.Projection != shot.Projection || old.NearClip != shot.NearClip || old.FarClip != shot.FarClip)
            return "gate";
        if (old.View != shot.View || old.Position != shot.Position || old.ToCamera != shot.ToCamera)
            return "pose";
        if (a.AcceptedEpoch != b.AcceptedEpoch) return "assets";
        if (!a.Presentation.SameTemporalInputs(b.Presentation)) return "presentation";
        if (!SamePathScene(a,b) || a.SolarHaze != b.SolarHaze || a.SolarAxis != b.SolarAxis ||
            a.AirMean != b.AirMean || a.ReflectionProbes != b.ReflectionProbes)
            return "environment";
        if (!SameAnalyticLights(a,b) || a.RectLights.size() != b.RectLights.size())
            return "lights";
        for (size_t i = 0; i < a.LocalLights.size(); ++i) {
            const auto& x = a.LocalLights[i];
            const auto& y = b.LocalLights[i];
            if (x.CastShadows != y.CastShadows || x.ShadowResolution != y.ShadowResolution ||
                x.ShadowUp != y.ShadowUp) return "local shadows";
        }
        for (size_t i = 0; i < a.RectLights.size(); ++i) {
            const auto& x = a.RectLights[i];
            const auto& y = b.RectLights[i];
            if (!(x.Handle == y.Handle) || x.Identity != y.Identity || x.Position != y.Position ||
                x.X != y.X || x.Y != y.Y || x.Normal != y.Normal || x.Radiance != y.Radiance ||
                x.Area != y.Area || x.CastShadows != y.CastShadows) return "area lights";
        }
        // Include offscreen casters. The seal normally interns identical
        // records. A fresh pose object can still have the same final palette.
        if (a.Instances.size() != b.Instances.size()) return "population";
        for (size_t i = 0; i < a.Instances.size(); ++i) {
            if (a.Instances[i] == b.Instances[i]) continue;
            const auto& x = a.Instances[i]->Draw;
            const auto& y = b.Instances[i]->Draw;
            if (!(x.Instance == y.Instance) || x.Identity != y.Identity || x.Picking != y.Picking ||
                x.World != y.World || x.Geometry != y.Geometry || x.Appearance != y.Appearance ||
                x.Materials != y.Materials || x.RectPanel != y.RectPanel) return "instance";
            if (x.PoseDiscontinuity != y.PoseDiscontinuity || (x.Posed != y.Posed &&
                (!x.Posed || !y.Posed || x.Posed->Palette != y.Posed->Palette))) return "animation";
        }
        return nullptr;
    }

    static const char* PresentationChange(const RenderRevision& a, const SceneCameraView& old,
                                          const RenderRevision& b, const SceneCameraView& shot)
    {
        if (!(old.Physical == shot.Physical && old.Exposure == shot.Exposure &&
              old.ExposureOverride == shot.ExposureOverride && old.DepthOfField == shot.DepthOfField &&
              old.MotionBlur == shot.MotionBlur && old.LensEffects == shot.LensEffects &&
              old.ColorGrade == shot.ColorGrade && old.BloomOverride == shot.BloomOverride))
            return "lens";
        if (shot.DepthOfField.Enabled && shot.DepthOfField.TrackedSubject && !shot.Orthographic) {
            const auto id = shot.DepthOfField.TrackedSubject;
            const auto x = a.FocusSubjects.find(id), y = b.FocusSubjects.find(id);
            if ((x == a.FocusSubjects.end()) != (y == b.FocusSubjects.end()) ||
                (x != a.FocusSubjects.end() && x->second != y->second))
                return "subject";
        }
        return a.Presentation != b.Presentation ? "presentation" : nullptr;
    }

    static bool SameMeter(CameraExposure old, CameraExposure now)
    {
        // Applied to display only. Changing adaptation rates alters the
        // remaining decay, not what the histogram actually measures.
        old.CompensationStops = now.CompensationStops;
        old.BrighteningRate = now.BrighteningRate;
        old.DarkeningRate = now.DarkeningRate;
        return old == now;
    }

public:
    static const char* Change(const RenderRevision& a, const SceneCameraView& old,
                              const RenderRevision& b, const SceneCameraView& shot)
    {
        if (auto reason = WorldChange(a,old,b,shot)) return reason;
        return PresentationChange(a,old,b,shot);
    }

    const char* UpdateReason(Scene& scene, const Ref<const RenderRevision>& revision,
                             const SceneCameraView& shot, RuntimeUI& overlay)
    {
        if (!revision || scene.PublishedRenderScene() != revision || scene.IsRunning() || scene.IsSimulating())
            throw std::invalid_argument("Missing Edit shot revision");
        const auto size = shot.Output.Allocation;
        const auto layout = ViewResolution::Fit(SceneRenderExtent(size,revision->Presentation.RenderScalePercent),size);
        overlay.ResolveSurface({glm::vec2(scene.ViewportSize()),glm::vec2(layout.Output.Extent)},true);
        m_Next.Capture(scene,overlay);
        const char* changed = m_Revision ? WorldChange(*m_Revision,m_Shot,*revision,shot) : "first";
        m_WorldChanged = changed != nullptr;
        if (!changed && !(m_Next.WorldPaint == m_Last.WorldPaint)) changed = "world paint";
        m_MeterChanged = changed || !SameMeter(m_Shot.Exposure,shot.Exposure);
        if (changed) return changed;
        if (auto post = PresentationChange(*m_Revision,m_Shot,*revision,shot)) return post;
        if (!m_Next.SameUI(m_Last)) return "UI";
        if (revision->Presentation.SceneReferred && shot.LensEffects.Grain > 0) return "grain";
        if (m_Shutter) return "stationary shutter";
        if (m_Focus) return "focus";
        if (HistoryPending()) return "temporal";
        if (m_Exposure > Tolerance) return "meter";
        return nullptr;
    }

    // Call only after encoding this evaluation, never on coalesced frames.
    void Accept(Scene& scene, const Ref<const RenderRevision>& revision, const SceneCameraView& shot,
                const SceneRenderView& view, Timestep elapsed)
    {
        if (!revision || revision != scene.PublishedRenderScene())
            throw std::invalid_argument("Stale Edit shot");
        m_Shutter = m_WorldChanged && view.Shutter.Pass.Valid;
        m_Focus = Settling(view.Focus);
        const auto& temporal = view.Temporal;
        if (temporal.Phase && !temporal.Spatial) {
            // The native resolve retains at most .92 of its prior sample.
            // MetalFX does not expose a feedback coefficient. Let every
            // phase of its 32-position sampling pattern contribute instead.
            if (m_WorldChanged || temporal.ResetHistory) {
                m_History = temporal.MetalFX ? 0 : 1;
                if (temporal.MetalFX) m_MissingPhases.set();
                else m_MissingPhases.reset();
            }
            if (temporal.MetalFX) m_MissingPhases.reset((temporal.Phase - 1) % m_MissingPhases.size());
            else m_History *= .92;
        } else {
            m_History = 0;
            m_MissingPhases.reset();
        }

        // adaptExposure initializes directly at the measured target. Once
        // history exists, bound remaining stops from the actual clamp range
        // and slowest rate, with no synchronous meter readback or frame cap.
        const auto& meter = shot.Exposure;
        const bool continuous = m_HadMeter && m_Revision && m_Revision->SceneIdentity == revision->SceneIdentity &&
            m_Shot.Identity == shot.Identity && m_Shot.CutSerial == shot.CutSerial &&
            m_Shot.Projection == shot.Projection && m_Shot.Output == shot.Output;
        if (!view.Exposure.Submitted || meter.Locked) m_Exposure = 0;
        else if (HistoryPending() || (m_MeterChanged && continuous))
            m_Exposure = meter.MaxGainStops - meter.MinGainStops;
        else if (!continuous) m_Exposure = 0;
        else {
            const double seconds = std::max(0.f,elapsed.GetSeconds());
            m_Exposure *= std::exp(-seconds * std::min(meter.BrighteningRate,meter.DarkeningRate));
        }
        m_HadMeter = bool(view.Exposure.Submitted);
        m_Revision = revision;
        m_Shot = shot;
        std::swap(m_Last,m_Next);
    }

private:
    static constexpr double Tolerance = 1.0 / 1024;
    bool HistoryPending() const { return m_History > Tolerance || m_MissingPhases.any(); }

    static bool Settling(const FocusViewState& focus)
    {
        if (!focus.InverseDistance) return false;
        auto lens = focus.Camera.Physical.value_or(PhysicalCamera{});
        if (focus.TrackedGoal) lens.FocusDistance = float(1.0 / focus.TrackedGoal);
        // The renderer has applied hysteresis, inverse-distance slew and
        // half-life. Compare its actual capped blur with that at its goal.
        const auto target = CameraDefocus::FromPerspective(lens,focus.Camera.Projection,focus.Extent.y);
        const auto& actual = focus.Pass.Parameters.Lens;
        const float depth = float(target.FocusWindowDepth), slope = float(target.RadiusPixelsPerDepth);
        const float shift = std::abs(depth - actual.x) * std::max(slope,actual.y);
        const float scale = std::abs(slope - actual.y) / std::max(slope,actual.y);
        return shift + actual.z * scale > 1.f / 32;
    }

    // World 2D and game UI paint are drawn after ProjectView. Observe only
    // their resolved inputs, including raw Edit writes that bypass history.
    struct Content
    {
        using World = std::tuple<uint32_t,glm::mat4,glm::vec4>;
        std::vector<std::tuple<World,glm::vec2>> Circles;
        std::vector<std::tuple<World,bool,Ref<Texture2D>,std::array<glm::vec2,4>,
                               std::array<glm::vec2,4>,float,glm::vec2>> Sprites;
        std::vector<std::tuple<World,std::string,FontSelection,std::vector<Text::Span>,float,float>> Labels;
        bool operator==(const Content& b) const
        {
            return Circles == b.Circles && Sprites == b.Sprites && Labels == b.Labels;
        }
    };
    struct Paint
    {
        Content WorldPaint, UIPaint;
        uint64_t Layout = 0;
        std::vector<std::tuple<uint32_t,GameUI::ImageFit,glm::vec2,glm::vec4,float,
                               float,GameUI::Align,GameUI::Align,bool,Text::Overflow,uint32_t>> Styles;
        std::vector<std::tuple<uint32_t,std::array<glm::vec4,5>,std::array<SpriteSource,5>>> Buttons;

        bool SameUI(const Paint& b) const
        {
            return Layout == b.Layout && Styles == b.Styles && Buttons == b.Buttons && UIPaint == b.UIPaint;
        }
        void Capture(Scene& scene, const RuntimeUI& overlay)
        {
            Layout = overlay.Snapshot().Generation;
            for (auto* content : {&WorldPaint,&UIPaint}) {
                content->Circles.clear();
                content->Sprites.clear();
                content->Labels.clear();
            }
            auto paint = [&](Entity e) -> Content& {
                return e.HasComponent<UIRectComponent>() ? UIPaint : WorldPaint;
            };
            Styles.clear();
            Buttons.clear();
            auto world = [&](Entity e, glm::vec4 color) -> Content::World {
                return {uint32_t(e),e.HasComponent<UIRectComponent>() ? glm::mat4(1) :
                        scene.GetRenderWorldTransform(e),color};
            };
            for (auto h : scene.GetAllEntitiesWith<CircleRendererComponent>()) {
                Entity e(h,&scene);
                const auto& c = e.GetComponent<CircleRendererComponent>();
                paint(e).Circles.emplace_back(world(e,c.Color),glm::vec2(c.Thickness,c.Fade));
            }
            for (auto h : scene.GetAllEntitiesWith<SpriteRendererComponent>()) {
                Entity e(h,&scene);
                const auto* sprite = scene.RenderedSprite(e);
                const ResolvedSprite fallback;
                const auto& d = sprite ? *sprite : fallback;
                paint(e).Sprites.emplace_back(world(e,e.GetComponent<SpriteRendererComponent>().Color),sprite != nullptr,
                                     d.Texture,d.UV,d.Corners,d.TilingFactor,d.SourceSize);
            }
            for (auto h : scene.GetAllEntitiesWith<TextComponent>()) {
                Entity e(h,&scene);
                const auto& t = e.GetComponent<TextComponent>();
                paint(e).Labels.emplace_back(world(e,t.Color),t.TextString,t.Font,t.Spans,t.Kerning,t.LineSpacing);
            }
            for (auto h : scene.GetAllEntitiesWith<UIRectComponent>()) {
                Entity e(h,&scene);
                const auto& r = e.GetComponent<UIRectComponent>();
                const auto style = e.HasComponent<UITextStyleComponent>() ?
                    e.GetComponent<UITextStyleComponent>() : UITextStyleComponent{};
                const auto slice = e.HasComponent<UINineSliceComponent>() ?
                    e.GetComponent<UINineSliceComponent>() : UINineSliceComponent{};
                Styles.emplace_back(uint32_t(e),r.Fit,r.ImageAlignment,slice.Borders,
                    e.HasComponent<UINineSliceComponent>() ? slice.BorderScale : 0.f,
                    style.Size,style.Horizontal,style.Vertical,style.Wrap,style.Overflow,style.MaxLines);
                if (e.HasComponent<UIButtonComponent>()) {
                    const auto& b = e.GetComponent<UIButtonComponent>();
                    Buttons.emplace_back(uint32_t(e),b.Colors,b.Images);
                }
            }
        }
    };
    Ref<const RenderRevision> m_Revision;
    SceneCameraView m_Shot;
    Paint m_Last, m_Next;
    std::bitset<32> m_MissingPhases;
    bool m_WorldChanged = false, m_MeterChanged = false;
    bool m_Shutter = false, m_Focus = false, m_HadMeter = false;
    double m_History = 0, m_Exposure = 0;
};
}
