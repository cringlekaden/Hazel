#pragma once
#include "Hazel/Renderer/Scene/StillJob.h"

static void CameraShotChecks(const Ref<Project>& project)
{
    auto lensScene = CreateRef<Scene>();
    auto source = lensScene->CreateEntityWithUUID(1,"Lens");
    auto& cameraLens = source.AddComponent<CameraComponent>();
    auto& lens = cameraLens.Camera;
    lens.SetPerspective(.85f,.05f,200);
    PhysicalCamera optics;
    optics.LensProjection = true;
    lens.SetPhysicalCamera(optics);
    cameraLens.LensEffects.Style = FlareStyle::Soft;
    auto bookmark = lensScene->CreateEntityWithUUID(2,"Marker");
    bookmark.GetComponent<TransformComponent>().Translation = {1,0,0};
    for (auto size : {glm::uvec2(1920,1080),glm::uvec2(600,600),glm::uvec2(600,1000)}) {
        ViewSurface gate{size+glm::uvec2(20,40),{10,20},size};
        auto view = lensScene->EvaluateShot(2,gate);
        const double aspect = double(size.x)/size.y;
        const double f = 50.0*size.y/std::min(24.0,36.0/aspect);
        auto point = view.ViewProjection * glm::vec4(2,1,-5,1);
        Check(std::abs(point.x/point.w*size.x/2-f/5)<.01 &&
              std::abs(point.y/point.w*size.y/2-f/5)<.01,"Lens gate landmark");
        auto still = StillCamera::Capture(*lensScene,size,2);
        Check(still.Identity==2 && still.LensID==1 && still.View==view.View &&
              still.Projection==view.Projection,"Marker must borrow primary lens");
        for (auto clip : {view.NearClip,view.FarClip}) {
            auto q = view.Projection * glm::vec4(0,0,-clip,1);
            Check(std::abs(q.z/q.w - (clip==view.NearClip ? -1.f : 1.f))<.0001f,"Clip convention");
        }
        auto p = glm::inverse(glm::dmat4(view.ViewProjection))*glm::dvec4(point);
        Check(glm::distance(glm::dvec3(p)/p.w,glm::dvec3(2,1,-5))<.001,"Off-axis unprojection");
    }
    auto layout = ViewResolution::Fit({400,300},{1000,600});
    Check(!layout.OutputToScene({99,300}) && !layout.OutputToScene({900,300}) &&
          layout.OutputToScene({500,300})==glm::dvec2(200,150),"Output bars or backing scale");
    bool rejected=false;
    try { lensScene->EvaluateShot(1,{}); } catch (const std::invalid_argument&) { rejected=true; }
    Check(rejected && std::exp2(optics.Log2ExposureGain(1))==2,"Empty gate or exposure gain");
    auto reopened=CreateRef<Scene>();
    Check(SceneSerializer(reopened).DeserializeText(SceneSerializer(lensScene).SerializeText()) &&
          reopened->EvaluateShot(1,layout.Output).LensEffects.Style == FlareStyle::Soft,"Soft flare persistence");
    for (auto style : {FlareStyle::Classic, FlareStyle::Aperture}) {
        cameraLens.LensEffects.Style = style;
        auto copy = CreateRef<Scene>();
        Check(SceneSerializer(copy).DeserializeText(SceneSerializer(lensScene).SerializeText()) &&
              copy->EvaluateShot(1,layout.Output).LensEffects == cameraLens.LensEffects,
              "Disabled flare must preserve its selected style");
    }
    auto conflict = YAML::Load(SceneSerializer(lensScene).SerializeText());
    conflict["Entities"][0]["CameraComponent"]["LensEffects"]["SoftFlare"] = true;
    Check(!SceneSerializer(reopened).DeserializeText(YAML::Dump(conflict)), "Ambiguous flare style accepted");
    lens.SetViewportSize(400,300);
    cameraLens.FixedAspectRatio = true;
    lensScene->OnViewportResize(300,500);
    Check(lensScene->EvaluateShot(1,ViewSurface::Full({300,500})).Projection==lens.GetProjection() &&
          lens.GetAspectRatio()==400.f/300,"Fixed gate mutated on resize");

    auto portrait = StillCamera::Capture(*lensScene,{300,500});
    Check(std::abs(portrait.Projection[1][1]/portrait.Projection[0][0]-.6f)<.00001f &&
          lens.GetAspectRatio()==400.f/300,"Fixed camera still did not fit a private lens copy");
    for (int hz : {30, 60, 120}) {
        auto scene = CreateRef<Scene>();
        auto parent = scene->CreateEntityWithUUID(10, "Turntable");
        auto& body = parent.AddComponent<StaticCollider3DComponent>();
        body.Motion = BodyMotion3D::Dynamic;
        body.GravityFactor = 0;
        auto arm = scene->CreateEntityWithUUID(11, "Arm");
        arm.GetComponent<TransformComponent>().Translation = {0,1,0};
        scene->Reparent(arm, parent, TransformPolicy::KeepLocal);
        auto camera = scene->CreateEntityWithUUID(12, "Camera");
        camera.AddComponent<CameraComponent>().Camera.SetPerspective(glm::radians(60.f), .1f, 100.f);
        auto marker = scene->CreateEntityWithUUID(13, "Mark");
        marker.GetComponent<TransformComponent>().Translation = {.5f,0,-4};
        marker.AddComponent<CircleRendererComponent>();
        scene->Reparent(camera, arm, TransformPolicy::KeepLocal);
        scene->Reparent(marker, arm, TransformPolicy::KeepLocal);
        RuntimeSession session;
        session.Resize(400,300);
        session.Start(project,scene);
        auto live = session.GetScene();
        auto* world = live->GetPhysics3D();
        Check(world && world->CommandBody(10,BodyCommand3D::SetVelocity,{3,0,0}) &&
              world->CommandBody(10,BodyCommand3D::SetAngularVelocity,{0,-2,0}), "Turntable missing");
        float worst = 0;
        for (int i = 0; i < hz/5; ++i) {
            RunRuntimeTick(session, 1.f/float(hz));
            auto shot = StillCamera::Capture(*live,{400,300});
            auto clip = shot.Projection * shot.View * live->GetRenderWorldTransform(live->GetEntityByUUID(13))[3];
            worst = std::max(worst,std::abs(200.f * clip.x / clip.w - 150.f * .125f * std::sqrt(3.f)));
        }
        std::cout << "VIS-08 " << hz << " Hz, ticks " << world->Clock().Ticks << " max px " << worst << std::endl;
        Check(worst < .001f && world->Clock().Ticks==12,"Presented marker drift");
        auto gate = ViewSurface::Full({400,300});
        auto original = live->EvaluateShot(0,gate);
        live->SetPaused(true);
        RunRuntimeTick(session,1.f/60);
        Check(live->EvaluateShot(0,gate).View==original.View,"Pause moved shot");
        live->Step();
        RunRuntimeTick(session,1.f/60);
        Check(world->Clock().Ticks==13,"Step did not advance one tick");
        live->SetPaused(false);
        auto alt = live->CreateEntityWithUUID(14,"Cut");
        auto& target = alt.AddComponent<CameraComponent>();
        target.Primary=false;
        target.Camera.SetPerspective(glm::radians(60.f),.1f,100.f);
        alt.GetComponent<TransformComponent>().Translation = {4,0,0};
        auto start = live->EvaluateShot(0,gate);
        Check(!live->SwitchCamera(13) && !live->SwitchCamera(404) && !live->SwitchCamera(14,-1) &&
              live->SwitchCamera(14,.1f),"Switch validation");
        RunRuntimeTick(session,.05f);
        auto half = live->EvaluateShot(0,gate);
        Check(half.CutSerial==start.CutSerial && half.Identity==start.Identity &&
              std::abs(half.Position.x-(start.Position.x+4)*.5f)<.001f,"Blend discontinuity");
        Check(live->SwitchCamera(14) && live->EvaluateShot(0,gate).CutSerial!=half.CutSerial &&
              live->GetPrimaryCameraEntity().GetUUID()==UUID(12),"Cut mutated primary or lost serial");
        target.Camera.SetOrthographic(5,-1,10);
        Check(live->SwitchCamera(12,.2f) && live->EvaluateShot(0,gate).CutSerial==half.CutSerial+2,
              "Incompatible transition should cut");
        Check(live->SwitchCamera(14),"Target disappeared");
        live->DestroyEntity(alt);
        Check(live->GetActiveCameraEntity()==live->GetPrimaryCameraEntity(),"Deleted target survived");
        session.Stop();
    }
}
