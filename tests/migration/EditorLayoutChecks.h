#pragma once
#include "Camera/InsetGeometry.h"
#include "Hazel/Renderer/Scene/EditorShot.h"
#include <glm/gtc/matrix_transform.hpp>
namespace Hazel
{
static void EditorLayoutChecks()
{
    using namespace GameUI;
    {
        auto checkShot = [](glm::vec2 clear, glm::vec2 image, glm::vec2 mouse) {
            const auto g = InsetGeometry::Fit({0,0},clear,16.f/9.f,{1,1});
            Check(g.Valid() && glm::distance(g.ImageMin,image) < .001f &&
                  g.BoxMin.y - g.StripMin.y == 36, "Inset gate or strip mismatch");
            auto point = g.Map(mouse,ViewResolution::Native(g.Pixels));
            Check(point && glm::distance(point->NDC,glm::dvec2(.5,0)) < .00001,
                  "Off-axis inset target missed");
            SceneCameraView shot;
            shot.Projection = glm::perspective(glm::radians(45.f),16.f/9.f,.1f,100.f);
            const auto clip = shot.Projection * glm::vec4(1.565f,0,-4.25f,1);
            FramebufferReadback ticket;
            ticket.Width = g.Pixels.x;
            ticket.Height = g.Pixels.y;
            const auto count = size_t(ticket.Width) * ticket.Height;
            ticket.Depth.resize(count,1.f);
            ticket.Entity.resize(count,-1);
            const size_t index = size_t(point->Row) * ticket.Width + point->Column;
            ticket.Depth.at(index) = .5f * (clip.z/clip.w + 1.f);
            ticket.Entity.at(index) = 42;
            auto focus = [&]{ return InsetFocusDistance(*point,shot,ticket,1,1); };
            Check(!focus(), "Pending inset readback accepted");
            ticket.Completed = true;
            auto distance = focus();
            Check(distance && std::abs(*distance-4.25f) < .0001f, "Expected axial focus at 4.25 m");
            Check(!InsetFocusDistance(*point,shot,ticket,1,3), "Reused camera accepted stale focus");
            ticket.Error = "Abandoned";
            Check(!focus(), "Failed inset readback accepted");
            ticket.Error.clear();
            shot.Orthographic = true;
            Check(!focus(), "Orthographic focus accepted");
            shot.Orthographic = false;
            shot.DepthOfField.TrackedSubject = 12;
            Check(!focus(), "Tracking focus accepted");
            shot.DepthOfField.TrackedSubject = 0;
            shot.LensEffects.Distortion = .1f;
            Check(!focus(), "Distorted focus accepted");
            shot.LensEffects.Distortion = 0;
            shot.Physical = PhysicalCamera{};
            shot.Physical->SensorWidthMM = 0;
            Check(!focus(), "Invalid lens accepted");
            shot.Physical.reset();
            ticket.Entity[index] = -1;
            Check(!focus(), "Sky ID accepted");
            ticket.Entity[index] = 42;
            ticket.Depth[index] = 1;
            Check(!focus(), "Empty depth accepted");
        };
        checkShot({672,486},{324,258},{576,352.5f});
        checkShot({960,540},{468,258},{828,393});
        checkShot({1088,704},{532,363},{940,516});
        auto g = InsetGeometry::Fit({0,0},{672,486},16.f/9.f,{2,2});
        const ViewResolution layout{{{345,202},{3,5},{336,189}},{{700,401},{14,10},{672,378}}};
        auto point = g.Map({576,352.5f},layout);
        Check(g.Pixels == glm::uvec2(320,180) && point && point->Column == 255 && point->Row == 102,
              "Inset backing scale, output crop or scene origin applied twice");
        Check(!g.Map({576,245},layout) && !g.Map({660,350},layout) &&
              !g.Map(g.ImageMin + g.ImageSize,layout), "Inset bar or upper edge accepted");
        auto portrait = InsetGeometry::Fit({-200,27},{961,543},9.f/16.f,{1,1},1.37f);
        Check(portrait.Valid() && portrait.Pixels == glm::uvec2(153,272) &&
              std::abs(portrait.ImageSize.x / portrait.ImageSize.y - 9.f/16.f) < .00001f &&
              portrait.Map(portrait.ImageMin,ViewResolution::Native(portrait.Pixels)),
              "Detached portrait gate changed with odd allocation");
        Check(!InsetGeometry::Fit({0,0},{110,80},1,{1,1}).Valid(), "Unreadable tiny inset admitted");
    }
    {
        EditorPresentation receipt;
        receipt.Observe(12);
        receipt.Observe(11);
        Check(receipt.Serial.load()==12,"Late display confirmation replaced newer image");
        const auto selected = InsetGeometry::Selected({0,0},{1060,597},16.f/9.f,{1,1});
        Check(selected.Valid() && selected.StripMin.x>530 && selected.StripMin.y>298.5 &&
              selected.Pixels==glm::uvec2(320,180),"Camera preview covers the center handles");
        const auto scaled = InsetGeometry::Selected({0,0},{1060,597},16.f/9.f,{2,2});
        Check(scaled.Pixels==selected.Pixels && scaled.ImageSize==selected.ImageSize,"DPI changed the gate");
        const auto mouse = scaled.ImageMin + scaled.ImageSize * glm::vec2(.75,.5);
        const auto point = scaled.Map(mouse, ViewResolution::Native(scaled.Pixels));
        Check(point && glm::distance(point->NDC,glm::dvec2(.5,0))<.00001,"Missed compact inset surface");
        InsetSchedule schedule;
        auto due = [&](int k,const char* change,bool valid=true) {
            return schedule.Due(1. + k/180.,1.f/180,change,valid);
        };
        Check(due(0,nullptr,false),"No first inset");
        schedule.ConsumeSeconds();
        Check(!due(1,nullptr) && due(2,"pose"),"Held inset or first edit");
        schedule.ConsumeSeconds();
        Check(!due(3,"pose") && !due(4,"pose") && due(5,"pose") &&
              std::abs(schedule.ConsumeSeconds()-1.f/60) < .000001f,"Lost coalesced pose or time");
        Check(due(6,"instance") && !due(7,"instance") && due(12,"instance"),
              "Coalesced scene changed rate");
        Check(due(13,"meter") && !due(14,"meter") && due(15,"meter",false) &&
              due(16,"camera cut"),"Missed forced update during meter hold");
        Check(!due(17,nullptr) && due(18,"pose") &&
              std::abs(schedule.ConsumeSeconds()-1.f/180) < .000001f,"Settled time leaked");
        int pressured = 0;
        for (int k = 0; k < 30; ++k) {
            if (schedule.Due(2. + k/30.,1.f/30,"pose",true)) {
                schedule.ConsumeSeconds();
                if (k >= 10) ++pressured;
            }
        }
        Check(pressured >= 9 && pressured <= 11,"No priority for a slow main viewport");
    }
    {
        RenderRevision a;
        a.SceneIdentity=1;
        a.LocalLights.emplace_back();
        a.Instances.push_back(CreateRef<RenderInstance>());
        auto b=a;
        b.Serial=2;
        b.SolarTime=1200;
        b.FocusSubjects[12]={1,0,0};
        b.Instances[0]=CreateRef<RenderInstance>();
        SceneCameraView original, next;
        next.Tick=1;
        auto changed=[&]{return EditorShotState::Change(a,original,b,next)!=nullptr;};
        Check(!changed(),"Serial, clock, unused subject or fresh allocation invalidated the shot");
        original.DepthOfField.Enabled=true;
        original.DepthOfField.TrackedSubject=12;
        next=original;
        Check(changed(),"Tracked subject was ignored");
        a.FocusSubjects=b.FocusSubjects;
        Check(!changed(),"Subject failed to settle");
        auto caster=CreateRef<RenderInstance>();
        caster->Draw.World[3][0]=10000.f;
        b.Instances[0]=caster;
        Check(changed(),"Offscreen caster was ignored");
        b=a;
        b.LocalLights.front().CastShadows=true;
        Check(changed(),"Shadow switch was ignored");
        b=a;
        ++b.AcceptedEpoch;
        Check(changed(),"Accepted asset revision ignored");
        b=a;
        b.SolarHaze+=1;
        Check(changed(),"Daylight change ignored");
        b=a;
        next.Projection[1][1]+=1;
        Check(changed(),"Lens edit was ignored");
        next=original;
        Check(!changed(),"Undo left a spurious dependency");
        HistoryFixture f;
        SceneHierarchyPanel panel(f.World);
        panel.SetSelectedEntity(f.Canvas);
        const auto generation=panel.SelectionGeneration();
        panel.SetSelectedEntity(f.Control);
        panel.SetSelectedEntity(f.Canvas);
        Check(panel.SelectionGeneration()!=generation,"A-B-A resurrected a selection");
        std::cout<<"PASS inset projection, stale picks and semantic dependency controls"<<std::endl;
    }
    {
        HistoryFixture f;
        auto &r = f.Control.GetComponent<UIRectComponent>();

        r.FixedSize = {160, 80};
        r.HeightMode = SizeMode::Content;
        auto &style = f.Control.AddComponent<UITextStyleComponent>();
        style.Size = 20;
        style.Wrap = true;
        f.World->RefreshUI();
        DocumentHistory h;
        h.Bind(f.World->GetIdentity());
        const auto initial = f.State();
        h.MarkSaved(initial);
        UIInspectorEditing edit;
        PropertyUI::EditActivity activity;
        activity.Item = 901;
        activity.Label = "Fixed width";
        activity.Changed = true;
        for (int i = 0; i < 12; ++i)
        {
            auto before = UIEditValues::Capture(f.Control), next = before;
            next.Rect->FixedSize.x += 1;
            Check(edit.Edit(*f.World, &h, f.Control.GetUUID(), "UI Rect", before, next, activity,
                            901),
                  edit.Error());
        }
        edit.Finish(*f.World, &h, false);
        Check(h.Operations() == 1 && r.FixedSize.x == 172,
              "Measured Inspector drag split history or wrote ignored SizeDelta");
        Check(h.Undo(*f.World) && f.State() == initial, "Measured Inspector Undo lost fields");
        auto constraintBefore = UIEditValues::Capture(f.Control), constraints = constraintBefore;
        constraints.Rect->WidthMode = SizeMode::Fill;
        constraints.Rect->MinimumSize.x = 20;
        constraints.Rect->HasMaximum.x = true;
        constraints.Rect->MaximumSize.x = 200;
        PropertyUI::EditActivity committed;
        committed.Changed = committed.Committed = true;
        Check(edit.Edit(*f.World, &h, f.Control.GetUUID(), "Sizing constraints", constraintBefore,
                        constraints, committed, 0), edit.Error());
        Check(r.WidthMode == SizeMode::Fill && r.HasMaximum.x && r.MaximumSize.x == 200 &&
                  f.World->GetUISnapshot().Find(f.Control.GetUUID())->Bounds.Size.x == 200 &&
                  h.Undo(*f.World) && f.State() == initial,
              "Inspector sizing mode/min/max failed to publish or Undo coherently");
        UIRectEditSession gesture;
        Check(!gesture.Begin(f.World, f.Control.GetUUID(), 8, &h) && !h.Active(),
              "Content height accepted ineffective viewport resizing");
        Check(gesture.Begin(f.World, f.Control.GetUUID(), 4, &h),
              "Measured Fixed resize failed to begin");
        for (int i = 1; i <= 12; ++i)
            Check(gesture.Update({float(i * 2), 0}), gesture.Error());
        gesture.Finish(false);
        Check(h.Operations() == 1 && r.FixedSize.x == 184 && !h.CanRedo(),
              "Measured complete gesture failed coalescing/redo branch invalidation");
        Check(h.Undo(*f.World) && f.State() == initial,
              "Measured gesture Undo did not restore authored state");
        Check(gesture.Begin(f.World, f.Control.GetUUID(), 0, &h) && gesture.Update({12, 8}),
              "Measured move setup failed");
        gesture.Finish(true);
        Check(f.State() == initial && !h.Active() && h.CanRedo(),
              "Measured Escape/cancel changed history or source");
        f.Control.AddComponent<UILayoutComponent>();
        auto child = f.World->CreateEntity("Fixed stack child");
        f.World->Reparent(child, f.Control, TransformPolicy::KeepLocal);
        auto &cr = child.AddComponent<UIRectComponent>();

        cr.FixedSize = {80, 30};
        cr.Offset = {9, 7};
        h.Clear();
        f.World->RefreshUI();
        Check(!gesture.Begin(f.World, child.GetUUID(), 0, &h) &&
                  !gesture.Begin(f.World, child.GetUUID(), 1, &h),
              "Stack-owned position accepted a move/leading-edge gesture");
        Check(gesture.Begin(f.World, child.GetUUID(), 4, &h) && gesture.Update({14, 0}),
              "Stack child Fixed trailing resize failed");
        gesture.Finish(false);
        Check(cr.FixedSize.x == 94 && cr.Offset == glm::vec2(9, 7) && h.Operations() == 1,
              "Stack resize wrote ignored position or split history");
        auto accepted = f.State();
        auto before = UIEditValues::Capture(f.Control), bad = before;
        bad.Rect->WidthMode = SizeMode::Content;
        cr.WidthMode = SizeMode::Fill;
        cr.Offset = {};
        f.World->RefreshUI();
        accepted = f.State();
        before = UIEditValues::Capture(f.Control);
        bad = before;
        bad.Rect->WidthMode = SizeMode::Content;
        PropertyUI::EditActivity immediate;
        immediate.Changed = immediate.Committed = true;
        Check(!edit.Edit(*f.World, &h, f.Control.GetUUID(), "UI Rect", before, bad, immediate, 0) &&
                  f.State() == accepted,
              "Invalid Inspector dependency changed last valid authored result");
        edit.Finish(*f.World, &h, true);
    }
    {
        HistoryFixture f;
        auto &parent = f.Control.GetComponent<UIRectComponent>();

        parent.WidthMode = SizeMode::Content;
        parent.FixedSize.y = 80;
        parent.Anchor.x = parent.Pivot.x = .5f;
        f.Control.GetComponent<TextComponent>().TextString = "";
        auto child = f.World->CreateEntity("Reflow edge child");
        f.World->Reparent(child, f.Control, TransformPolicy::KeepLocal);
        auto &r = child.AddComponent<UIRectComponent>();

        r.FixedSize = {80, 30};
        f.World->RefreshUI();
        DocumentHistory h;
        h.Bind(f.World->GetIdentity());
        auto before = f.State();
        UIRectEditSession gesture;
        Check(gesture.Begin(f.World, child.GetUUID(), 4, &h) && !gesture.Update({20, 0}) &&
                  f.State() == before,
              "Reflowing parent moved the opposite edge or retained an invalid sample");
        gesture.Finish(false);
        Check(!h.CanUndo() && !h.Active(), "Rejected computed-frame gesture entered history");
        f.Control.GetComponent<UIRectComponent>().Pivot.x = 0;
        f.World->RefreshUI();
        Check(gesture.Begin(f.World, child.GetUUID(), 4, &h) && gesture.Update({20, 0}) &&
                  gesture.Update({30, 0}),
              "Stable-origin Content parent prevented a meaningful Fixed resize");
        gesture.Finish(false);
        Check(r.FixedSize.x == 110 && h.Operations() == 1 && h.Undo(*f.World) &&
                  r.FixedSize.x == 80,
              "Content-parent gesture did not remain one reversible operation");
    }
    {
        HistoryFixture f;f.Control.AddComponent<UILayoutComponent>();f.World->RefreshUI();
        DocumentHistory h;h.Bind(f.World->GetIdentity());auto saved=f.State();h.MarkSaved(saved);
        UIInspectorEditing edit;PropertyUI::EditActivity activity;activity.Changed=activity.Committed=true;
        auto before=UIEditValues::Capture(f.Control),next=before;
        next.Flow->Kind=ContainerKind::Grid;next.Flow->Columns={{TrackMode::Fill,1,0,100,true},{TrackMode::Fixed,40}};next.Flow->Rows={{TrackMode::Fixed,80}};next.Flow->GridGap={4,6};
        Check(edit.Edit(*f.World,&h,f.Control.GetUUID(),"Grid tracks",before,next,activity,0),edit.Error());
        auto changed=f.State();Check(h.Operations()==1&&changed!=saved&&h.Undo(*f.World)&&f.State()==saved&&h.Redo(*f.World)&&f.State()==changed,"Grid track list/mode edit failed coherent history");
        before=UIEditValues::Capture(f.Control);next=before;next.Flow->Columns[0].Maximum=-1;
        Check(!edit.Edit(*f.World,&h,f.Control.GetUUID(),"Invalid track",before,next,activity,0)&&f.State()==changed,"Invalid track edit lost last valid state");edit.Finish(*f.World,&h,true);
        auto other=CreateRef<Scene>();auto otherState=SceneSerializer(other).CaptureAuthoredState();Check(!h.Undo(*other)&&SceneSerializer(other).CaptureAuthoredState()==otherState,"Grid edit applied to another document");
        auto serialized=SceneSerializer(f.World).SerializeText();auto loaded=CreateRef<Scene>();Check(SceneSerializer(loaded).DeserializeText(serialized)&&SceneSerializer(loaded).CaptureAuthoredState()==changed,"Grid Inspector save/reopen lost values");
    }
    {
        HistoryFixture f;f.Control.AddComponent<UILayoutComponent>();f.World->RefreshUI();DocumentHistory h;h.Bind(f.World->GetIdentity());
        const auto initial=f.State();auto before=UIEditValues::Capture(f.Control),next=before;next.Flow->Kind=ContainerKind::Wrap;next.Flow->Direction=Axis::Horizontal;next.Flow->LineGap=18;next.Flow->LineAlign=Align::Center;
        UIInspectorEditing edit;PropertyUI::EditActivity committed;committed.Changed=committed.Committed=true;
        Check(edit.Edit(*f.World,&h,f.Control.GetUUID(),"Wrap settings",before,next,committed,0),edit.Error());auto accepted=f.State();
        Check(h.Operations()==1&&h.Undo(*f.World)&&f.State()==initial&&h.Redo(*f.World)&&f.State()==accepted,"Wrap mode/line configuration failed shared history");
        before=UIEditValues::Capture(f.Control);next=before;next.Rect->WidthMode=SizeMode::Content;
        Check(!edit.Edit(*f.World,&h,f.Control.GetUUID(),"Indefinite wrap",before,next,committed,0)&&f.State()==accepted,"Indefinite wrap edit replaced valid geometry");edit.Finish(*f.World,&h,true);
    }
    {
        HistoryFixture f;f.World->RefreshUI();DocumentHistory h;h.Bind(f.World->GetIdentity());UIInspectorEditing inspector;PropertyUI::EditActivity activity;activity.Changed=activity.Committed=true;
        auto initial=f.State();auto before=UIEditValues::Capture(f.Control);auto next=before;next.Rect->Fit=ImageFit::Cover;next.Rect->ImageAlignment={1,0};
        Check(inspector.Edit(*f.World,&h,f.Control.GetUUID(),"Image fit",before,next,activity,0),inspector.Error());auto accepted=f.State();
        Check(h.Operations()==1&&h.Undo(*f.World)&&f.State()==initial&&h.Redo(*f.World)&&f.State()==accepted,"Image fit/alignment history failed");
        before=UIEditValues::Capture(f.Control);next=before;next.Rect->ImageAlignment={NAN,0};Check(!inspector.Edit(*f.World,&h,f.Control.GetUUID(),"Invalid image alignment",before,next,activity,0)&&f.State()==accepted,"Invalid image fit edit changed accepted state");inspector.Finish(*f.World,&h,true);
    }
    {
        HistoryFixture f;auto &grid=f.Control.AddComponent<UILayoutComponent>();grid.Kind=ContainerKind::Grid;grid.Columns={{TrackMode::Fill,1},{TrackMode::Fill,1}};grid.Rows={{TrackMode::Fixed,80}};
        auto child=f.World->CreateEntity("Grid gesture child");f.World->Reparent(child,f.Control,TransformPolicy::KeepLocal);child.AddComponent<UIRectComponent>().FixedSize={40,20};f.World->RefreshUI();
        DocumentHistory h;h.Bind(f.World->GetIdentity());UIRectEditSession gesture;
        Check(gesture.Begin(f.World,child.GetUUID(),4,&h)&&gesture.Update({10,0}),"Grid Fixed trailing resize failed");
        grid.Columns[0].Value=2;
        Check(!gesture.Update({12,0})&&!gesture.Active()&&!h.Active()&&child.GetComponent<UIRectComponent>().FixedSize.x==40&&grid.Columns[0].Value==2,"External cell constraint change retained gesture or overwrote native tracks");
    }
    std::cout << "PASS: canonical grid tracks/atomic history/save-reopen/isolation; "
                 "measured Inspector and complete Fixed/owned-axis gestures\n";
}
} // namespace Hazel
