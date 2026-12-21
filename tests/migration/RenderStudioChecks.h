#include "StudioPresetChecks.h"
glm::mat4 m_StudioCamera{1};
uint64_t m_PlayPanel=0;
// Included in EditorWorkflowSmoke. Exercise the real dock, widgets and device polls.
Ref<const RenderRevision> m_StudioPose;
glm::vec2 m_StudioPan{};
glm::dvec2 m_StudioPointer{};
std::chrono::steady_clock::time_point m_LensCancel;
bool m_LensResponse=false;
void StudioWorkflow() {
    namespace fs=std::filesystem;
    const bool throughput=FileSystem::GetEnvironmentPath("HAZEL_TEST_RENDER_STUDIO")=="throughput";
    auto& e=m_Editor;
    auto& studio=e.m_Studio;
    auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    auto& phase=m_ImportPhase;
    auto& image=studio.m_Result;
    auto& active=studio.m_Render;
    const auto out=FileSystem::GetEnvironmentPath("HAZEL_EDITOR_RECORD");
    Check(!out.empty() && EditorGraphicsValid(),"Studio requires a recording folder and healthy Metal device");
    Check(++m_Frame<60000,"Studio timeout at "+std::to_string(phase));
    if (m_Frame<8) return;
    // CPU ticks can outrun nonblocking drawable admission. Never stack
    // requests when the prior capture has not even acquired a serial.
    for (const auto& entry:m_BrowserCaptures)
        if (!entry.second->Serial) return;
    auto capture=[&](std::string name) {
        if (!m_BrowserCaptures.count(name))
            m_BrowserCaptures[name]=api.CaptureEditorFrameForTesting();
    };
    auto* panel=ImGui::FindWindowByName("Render Studio");
    auto button=[&](const char* name,bool child=false) {
        Check(panel && !panel->Hidden && !panel->SkipItems,"Studio dock is hidden");
        auto* w=child ? panel->DC.ChildWindows[0] : panel;
        Check(ActivateWorkflowItem(w,w->GetID(name)),name);
    };
    auto ready=[&] {
        if (studio.Busy()) return false;
        Check(image.Job && image.Job->HasImage() && !api.ViewportSuspended(),"Studio lost result or lease");
        return std::all_of(image.Regions.begin(),image.Regions.end(),[&](auto& r){
            return r.Texture && r.Stops==image.Stops;
        });
    };
    auto report=[&] {
        const auto& p=image.Job->Status();
        Check(p.Tiles==image.Regions.size() && p.PixelSamples==p.TotalSamples,"Missing completed region");
        uint64_t area=0,bytes=0;
        for (auto& r:image.Regions) {
            area+=r.Size.x*r.Size.y;
            if (r.Texture) bytes+=4*r.Texture->GetWidth()*r.Texture->GetHeight();
        }
        Check(12*area==p.HostBytes,"Studio assembly area");
        std::sort(m_PathTimes.begin(),m_PathTimes.end());
        Check(!m_PathTimes.empty(),"Missing studio timings");
        rusage usage{};
        getrusage(RUSAGE_SELF,&usage);
        std::cout<<"STUDIO "<<image.Camera<<" "<<image.Job->Settings().Extent.x<<" spp="<<image.Job->Settings().Samples
                 <<" tiles="<<p.Tiles<<" gpu="<<p.Transport<<" encode="<<p.CPUEncode
                 <<" prep="<<p.Preparation<<" render="<<p.Rendering<<" frames="<<m_PathTimes.size()
                 <<" frame_ms_p50="<<m_PathTimes[m_PathTimes.size()/2]<<" p95="<<m_PathTimes[m_PathTimes.size()*95/100]
                 <<" poll_max_ms="<<1000*p.MaxPoll<<" transport_poll_max_ms="<<1000*p.MaxRenderPoll
                 <<" rgb="<<p.HostBytes<<" preview="<<bytes<<" rss_peak="<<usage.ru_maxrss
                 <<" native_peak="<<api.Observe()->Snapshot().PeakNativeBytes<<std::endl;
        m_PathTimes.clear();
    };
    auto now=std::chrono::steady_clock::now();
    if (active.Job) {
        Check(api.ViewportSuspended(),"Viewport active during transport");
        const auto& p=active.Job->Status();
        if (p.Phase==StillPhase::Rendering) {
            m_PathTimes.push_back(std::chrono::duration<double,std::milli>(now-m_PathLast).count());
            if (phase==5 && p.Tiles>=p.TotalTiles/2) capture("03-progress");
        }
    }
    m_PathLast=now;
    Check(studio.m_DisplayError.empty(),studio.m_DisplayError);
    Check(studio.m_Error.empty(),studio.m_Error);
    if (m_ImportWait>0) {
        if (FileSystem::GetEnvironmentPath("HAZEL_TEST_RENDER_STUDIO")=="camera" && phase==2) {
            if (m_ImportWait==256) capture("eyes");
            if (m_ImportWait==226) capture("obstruction");
            if (m_ImportWait==138) capture("day");
            if (m_ImportWait==60) capture("gallery");
        }
        --m_ImportWait;
        return;
    }
    auto* window=static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow());
    const auto mode=FileSystem::GetEnvironmentPath("HAZEL_TEST_RENDER_STUDIO");
    const bool aligned=mode=="lens-aligned" || mode=="pinhole-aligned";
    if (aligned || mode=="lens" || mode=="pinhole") {
        // A saved linked-daylight scene, physical camera 1. Match the same Nutella shot.
        const bool thin=mode=="lens" || mode=="lens-aligned";
        auto& scene=*e.m_EditorScene;
        auto& camera=scene.GetEntityByUUID(1).GetComponent<CameraComponent>();
        Check(m_Frame<6000,"Lens workflow timeout at "+std::to_string(phase));
        switch (phase) {
        case 0:
            StudioPresetChecks();
            Check(!studio.m_Draft.ThinLens,"Legacy default changed");
            capture("01-scene");
            studio.Open();
            m_ImportWait=8;
            ++phase;
            break;
        case 1:
            studio.m_Resolution=studio.m_Quality=4;
            studio.m_Width=aligned ? "960" : "641"; studio.m_Height=aligned ? "576" : "361"; studio.m_Samples="64";
            studio.m_Draft.Depth=4; studio.m_Seed="811";
            studio.m_Draft.ThinLens=true;
            studio.m_Camera=0;
            studio.Start(e);
            Check(!studio.Busy() && !studio.m_Error.empty(),"Viewport silently accepted");
            studio.m_Error.clear();
            studio.m_Camera=1;
            studio.m_Draft.ThinLens=thin;
            m_ImportWait=6;
            ++phase;
            break;
        case 2:
            capture("02-settings");
            studio.Start(e);
            Check(active.Job && !active.Command().empty(),studio.m_Error+active.ReplayHint);
            Check((active.Command().find("--lens thin")!=std::string::npos)==thin,"Wrong CLI mode");
            std::cout<<"LENS_STUDIO "<<active.Command()<<std::endl;
            m_StudioPose=scene.PublishedRenderScene();
            ++phase;
            break;
        case 3: {
            Check(bool(active.Job),"Missing active job");
            if (!active.Job->Status().PixelSamples) break;
            auto lens=camera.Camera.GetPhysicalCamera().value();
            lens.FocusDistance=9;
            lens.Aperture=8;
            camera.Camera.SetPhysicalCamera(lens);
            scene.SetSolarTime(17.45);
            scene.SetDaylightHaze(2.5f);
            Check(scene.SealRenderScene()->Environment!=m_StudioPose->Environment,"No daylight generation change");
            Check(active.Job->Settings().Camera.Physical->FocusDistance!=lens.FocusDistance,"Capture followed edit");
            ++phase;
            break;
        }
        case 4:
            if (!ready()) break;
            report();
            {
                // Revert an exposure change while the next visible upload is deferred.
                auto& region=image.Regions.front();
                auto visible=region.Texture;
                image.Stops+=1;
                image.Upload(region,region.Reduction);
                Check(region.Previous==visible && region.Texture!=visible,"Missing exposure handoff");
                image.Stops=image.DisplayedStops;
                studio.m_DisplayError="Defer tile upload for one frame";
                ImGui::Begin("##exposure-revert",nullptr,ImGuiWindowFlags_NoSavedSettings);
                studio.Viewer(image,{640,360});
                ImGui::End();
                studio.m_DisplayError.clear();
                const bool retained=region.Texture==visible || region.Previous==visible;
                std::cout<<"STUDIO reverted exposure retained="<<retained<<std::endl;
                Check(retained,"Dropped visible tile on exposure reset");
            }
            capture("03-result");
            Check(image.Job->Settings().ThinLens==thin && image.Regions.size()==(aligned ? 12u : 9u),"Result mode or partial tiles");
            studio.m_Format=2; studio.m_Name="shot"; studio.m_Folder=out.generic_u8string();
            studio.Export();
            ++phase;
            break;
        case 5:
            if (studio.Busy()) break;
            Check(fs::exists(out/"shot/display.png") && fs::exists(out/"shot/linear.pfm"),"Export missing");
            studio.Export();
            Check(!studio.m_Error.empty(),"Collision accepted");
            studio.m_Error.clear();
            studio.m_Name="retry";
            studio.Export();
            ++phase;
            break;
        case 6:
            if (studio.Busy()) break;
            for (auto name:{"display.png","linear.pfm","render.txt"})
                Check(Read(out/"shot"/name)==Read(out/"retry"/name),"Retry changed output");
            capture("04-retry");
            m_StudioPose.reset();
            scene.ResetDaylight();
            camera.Camera.SetPhysicalCamera(image.Job->Settings().Camera.Physical);
            studio.m_Samples="256";
            studio.Start(e);
            ++phase;
            break;
        case 7:
            Check(bool(active.Job),"No active cancellation target");
            if (!active.Job->Status().PixelSamples) break;
            Check(!active.Job->Status().Tiles,"Cancellation missed first tile");
            button("Cancel render");
            m_LensCancel=now;
            ++phase;
            break;
        case 8: {
            const double elapsed=std::chrono::duration<double,std::milli>(now-m_LensCancel).count();
            if (!m_LensResponse && (studio.m_Cancelling || studio.m_Message=="Render cancelled")) {
                std::cout<<"LENS cancel_status_ms="<<elapsed<<std::endl;
                m_LensResponse=true;
            }
            if (studio.Busy()) break;
            Check(m_LensResponse && image.Job->HasImage() && !api.ViewportSuspended(),"Cancel lost image or lease");
            std::cout<<"LENS drain_ms="<<elapsed<<std::endl;
            capture("05-cancel");
            studio.Start(e);
            ++phase;
            break;
        }
        case 9:
            Check(bool(active.Job),"Close missed pending job");
            if (!active.Job->Status().PixelSamples) break;
            studio.Close();
            ++phase;
            break;
        case 10:
            if (studio.Busy()) break;
            Check(image.Job->HasImage() && !api.ViewportSuspended() && !studio.Visible,"Close lost result or lease");
            studio.Open();
            m_ImportWait=8;
            ++phase;
            break;
        case 11:
            if (!ready()) break;
            std::cout<<"PASS Studio lens, frozen edits, collision, retry, cancel, close, reopen"<<std::endl;
            m_Done=true;
            Application::Get().GetWindow().RequestClose();
            ++phase;
            break;
        }
        return;
    }
    if (FileSystem::GetEnvironmentPath("HAZEL_TEST_RENDER_STUDIO")=="daylight") {
        Check(m_Frame<8000,"Daylight workflow timeout at "+std::to_string(phase));
        auto& scene=*e.m_EditorScene;
        auto& author=*e.m_Authoring;
        auto& history=author.SceneHistory();
        auto dirty=[&] { return history.Dirty(SceneSerializer(e.m_EditorScene).CaptureAuthoredState()); };
        auto preview=[&] { e.InspectCamera(1,false); };
        auto advance=[&](int wait=8) { ++phase; m_ImportWait=wait; };
        switch (phase) {
        case 0: {
            Check(!dirty() && scene.Presentation().Daylight.Linked && scene.DaylightProblem().empty(),"Expected clean linked project");
            const auto before=scene.Presentation();
            auto preset=before;
            preset.Daylight.Time=float(SolarEventHour(preset.Daylight,SolarEvent::Evening).value());
            author.PublishPresentation(preset,false);
            Check(dirty() && history.Undo(scene) && scene.Presentation()==before && !dirty() &&
                  history.Redo(scene) && scene.Presentation()==preset && history.Undo(scene),"Seasonal event transaction");
            auto drag=before;
            for (int i=0;i<8;++i) {
                drag.Daylight.Time=11+.125f*i;
                author.PublishPresentation(drag,true);
            }
            drag.Daylight.Time=12;
            author.PublishPresentation(drag,false);
            Check(dirty() && scene.Presentation()==drag && history.Undo(scene) && scene.Presentation()==before &&
                !dirty() && history.Redo(scene) && scene.Presentation()==drag && history.Undo(scene),"Solar scrub history");
            drag=before;
            drag.Daylight.Linked=false;
            drag.Environment.Asset="Native/Environment_v1/Neutral.henv";
            drag.Environment.Gain=.72f;
            drag.Environment.Yaw=.45f;
            author.PublishPresentation(drag,false);
            auto independent=scene.SealRenderScene();
            Check(!independent->Environment->GeneratedSky && independent->EnvironmentInstance()==drag.Environment,
                  "Independent switch");
            auto relink=drag;
            relink.Daylight.Linked=true;
            author.PublishPresentation(relink,false);
            Check(scene.SealRenderScene()->Environment->GeneratedSky && scene.Presentation().Environment==drag.Environment,
                  "Link overwrote independent parameters");
            author.PublishPresentation(drag,false);
            auto unlinked=scene.SealRenderScene();
            Check(unlinked->EnvironmentInstance()==drag.Environment && unlinked->Light && independent->Light &&
                  unlinked->Light->Incident==independent->Light->Incident &&
                  unlinked->Light->ToLight==independent->Light->ToLight &&
                  history.Undo(scene) && history.Undo(scene),"Unlink did not restore lamp and environment");
            Check(history.Undo(scene) && scene.SealRenderScene()->Environment->GeneratedSky && !dirty(),"Linked switch");
            auto& panel=author.m_Environments;
            Check(panel.DaylightLinked() && panel.Apply(drag.Environment.Asset,true,false),"Apply HDRI");
            auto assigned=scene.SealRenderScene();
            auto source=scene.Presentation();
            Check(!panel.DaylightLinked() && assigned->Environment && !assigned->Environment->GeneratedSky &&
                  source.Environment.Background && !source.Environment.Lighting &&
                  source.Daylight.Sun==before.Daylight.Sun && source.Daylight.Time==before.Daylight.Time &&
                  history.Undo(scene) && scene.Presentation()==before && !dirty() &&
                  history.Redo(scene) && scene.Presentation()==source && history.Undo(scene) &&
                  scene.SealRenderScene()->Environment->GeneratedSky && !dirty(),"HDRI apply did not restore daylight in one undo");
            std::cout<<"PASS HDRI asset assignment, retained sun, background only, undo and redo"<<std::endl;
            auto change=before;
            change.Daylight.Haze=1.83f;
            author.PublishPresentation(change,false);
            Check(dirty() && e.SaveScene() && !dirty(),"Save daylight");
            auto path=e.m_EditorScenePath;
            for (int repeat=0;repeat<2;++repeat)
                Check(e.OpenScene(path) && e.m_EditorScene->Presentation()==change,"Reopen daylight");
            advance();
            break;
        }
        case 1: {
            auto change=scene.Presentation();
            change.Daylight.Haze=1.26f;
            author.PublishPresentation(change,false);
            Check(e.SaveScene() && !dirty(),"Restore fixture");
            preview();
            author.m_SceneCategory=1;
            author.m_ShowSceneSettings=true;
            author.m_ArrangeDaylight=true;
            advance();
            break;
        }
        case 2: {
            auto* settings=ImGui::FindWindowByName("Scene Settings");
            Check(settings && !settings->Hidden,"Missing environment controls");
            std::cout<<"DAYLIGHT_CONTROLS x="<<settings->Pos.x<<" width="<<settings->Size.x<<std::endl;
            advance();
            break;
        }
        case 3:
            capture("01-lighting");
            scene.SetDaylightPlaying(true);
            advance(20);
            break;
        case 4: {
            scene.SetDaylightPlaying(false);
            Check(!dirty() && scene.SolarTime()>scene.Presentation().Daylight.Time,"Transient camera preview clock");
            capture("02-preview");
            auto edited=scene.Presentation();
            edited.Daylight.Time=float(scene.SolarTime());
            author.PublishPresentation(edited,false);
            Check(dirty() && history.Undo(scene) && !dirty(),"Apply preview and undo");
            author.m_ShowSceneSettings=false;
            scene.ResetDaylight();
            e.ExitCamera();
            Check(e.OnScenePlay(true),e.m_ActionError);
            Check(e.m_ActiveScene!=e.m_EditorScene && e.m_ActiveScene->Presentation()==scene.Presentation(),"Play did not copy daylight");
            e.m_ActiveScene->SetSolarTime(12);
            advance();
            break;
        }
        case 5:
            Check(e.m_ActiveScene->PublishedDaylight().Hour==12 && !dirty(),"Live time reached Edit");
            capture("03-play");
            e.OnSceneStop();
            advance();
            break;
        case 6:
            Check(e.m_ActiveScene==e.m_EditorScene && scene.SolarTime()==scene.Presentation().Daylight.Time && !dirty(),"Stop altered start");
            preview();
            advance();
            break;
        case 7:
            capture("04-camera");
            studio.Open();
            advance();
            break;
        case 8:
            studio.m_Camera=1;
            studio.m_Resolution=studio.m_Quality=4;
            studio.m_Width="640";studio.m_Height="360";studio.m_Samples="32";
            studio.m_Draft.Depth=4;studio.m_Seed="811";
            studio.Start(e);
            Check(active.Job && !active.Command().empty(),"Missing authored still "+studio.m_Error);
            std::cout<<"DAYLIGHT_STUDIO "<<active.Command()<<std::endl;
            m_StudioPose=scene.PublishedRenderScene();
            Check(m_StudioPose && m_StudioPose->Environment && m_StudioPose->Environment->GeneratedSky,"No pinned daylight");
            scene.SetSolarTime(17.45);
            scene.SetDaylightHaze(2.5f);
            Check(scene.SealRenderScene()->Environment!=m_StudioPose->Environment,"Live replacement did not advance");
            advance();
            break;
        case 9:
            if (!ready()) break;
            Check(image.Regions.size()>1 && !dirty(),"Tile or snapshot failure");
            report();
            studio.m_Format=2;studio.m_Name="shot";studio.m_Folder=out.generic_u8string();
            studio.Export();
            advance();
            break;
        case 10:
            if (studio.Busy()) break;
            capture("05-studio");
            Check(fs::exists(out/"shot/display.png") && fs::exists(out/"shot/linear.pfm"),"Missing daylight export");
            scene.ResetDaylight();
            m_StudioPose.reset();
            advance();
            break;
        case 11:
            studio.Close();
            e.ExitCamera();
            advance();
            break;
        case 12: {
            auto& panel=e.m_SceneHierarchyPanel;
            Check(panel.SetSelectedEntity(scene.GetEntityByUUID(2)) && panel.DeleteSelected(),"Delete sun");
            Check(!scene.DaylightProblem().empty(),"Sun removal silently substituted another light");
            Check(author.CreateSun() && scene.DaylightProblem().empty(),"Create and link sun");
            const auto newSun=scene.Presentation().Daylight.Sun;
            Check(newSun!=2 && history.Undo(scene) && !scene.DaylightProblem().empty() &&
                history.Redo(scene) && scene.DaylightProblem().empty() && scene.Presentation().Daylight.Sun==newSun &&
                history.Undo(scene) && !scene.DaylightProblem().empty() &&
                history.Undo(scene) && scene.DaylightProblem().empty() && !dirty(),"Structural sun undo");
            std::cout<<"PASS Daylight drag, undo, redo, HDRI, save/reopen, preview, Play/Stop, pinned Studio tiles, delete and repair"<<std::endl;
            m_Done=true;
            Application::Get().GetWindow().RequestClose();
            ++phase;
            break;
        }
        }
        return;
    }
    if (FileSystem::GetEnvironmentPath("HAZEL_TEST_RENDER_STUDIO")=="still") {
        Check(m_Frame<2500,"Detached still timeout at "+std::to_string(phase));
        auto* main=ImGui::GetMainViewport();
        switch (phase) {
        case 0: {
            StudioPresetChecks();
            e.InspectCamera(1,true);
            e.m_NavigationCamera.Fly({1,1},{1,0,0},.1f,2);
            const auto pilot=studio.Capture(e).Camera;
            Check(e.m_BeforePilot && !pilot.Identity && pilot.LensID==1 && pilot.View==e.m_NavigationCamera.GetViewMatrix(),
                  "Transient pilot pose must retain only the borrowed lens");
            e.ExitCamera();
            capture("01-viewport");
            studio.Open();
            m_ImportWait=8;
            ++phase;
            break;
        }
        case 1: {
            Check(panel && panel->DockId,"Missing Studio dock");
            studio.m_Camera=1;
            studio.m_Resolution=studio.m_Quality=4;
            studio.m_Width="320";studio.m_Height="180";studio.m_Samples="512";
            studio.m_Draft.Depth=4;studio.m_Seed="811";
            studio.Start(e);
            Check(studio.Busy() && !active.Command().empty(),"Saved camera command missing");
            capture("02-settings");
            int x,y,width,height;
            glfwGetMonitorWorkarea(glfwGetPrimaryMonitor(),&x,&y,&width,&height);
            glfwSetWindowPos(window,x+4,y+32);
            glfwSetWindowSize(window,width/2-16,std::min(720,height-64));
            ImGui::DockContextProcessUndockWindow(ImGui::GetCurrentContext(),panel);
            ImGui::SetWindowSize(panel,{float(width/2-32),float(std::min(600,height-64))});
            ImGui::SetWindowPos(panel,{float(x+width/2+8),float(y+32)});
            ImGui::FocusWindow(panel);
            m_ImportWait=15;
            ++phase;
            break;
        }
        case 2:
            Check(panel->Viewport && panel->Viewport!=main && panel->Viewport->PlatformHandle &&
                  active.Job && api.ViewportSuspended(),"Detached Studio did not retain transport");
            capture("03-detached");
            m_BrowserCaptureViewports["03-detached"]=panel->Viewport->ID;
            ImGui::SetWindowSize(panel,{780,510});
            ImGui::SetWindowFocus("Viewport");
            m_ImportWait=12;
            ++phase;
            break;
        case 3:
            Check(panel->Viewport!=main && active.Job,"Lost detached still on focus change");
            capture("04-resized");
            m_BrowserCaptureViewports["04-resized"]=panel->Viewport->ID;
            ImGui::DockBuilderDockWindow("Render Studio",ImGui::FindWindowByName("Viewport")->DockId);
            ImGui::FocusWindow(panel);
            m_ImportWait=12;
            ++phase;
            break;
        case 4:
            Check(panel->DockId && panel->Viewport==main,"Studio failed to redock");
            if (active.Job) Check(active.Job->Status().Remaining<0,"Unrepresentative two-tile estimate");
            if (!ready()) break;
            capture("05-redocked");
            Check(image.Job->Settings().Camera.LensID==1 && image.Regions.size()==2,"Lost camera or assembled region");
            studio.m_Format=2;studio.m_Name="shot";studio.m_Folder=out.generic_u8string();
            studio.Export();
            ++phase;
            break;
        case 5:
            if (studio.Busy()) break;
            Check(fs::exists(out/"shot/display.png") && fs::exists(out/"shot/linear.pfm"),"Missing export");
            Check(e.OnScenePlay(true),e.m_ActionError);
            m_ImportWait=10;
            ++phase;
            break;
        case 6:
            capture("06-playing");
            studio.m_FollowActive=true;
            studio.Start(e);
            Check(active.Job && active.Command().empty(),"Live capture advertised for replay");
            ++phase;
            break;
        case 7:
            Check(bool(active.Job),"Timed out waiting to inspect the previous still");
            if (!active.Job->Status().PixelSamples) break;
            if (!studio.m_ViewPrevious) { button("Last result"); break; }
            if (!image.Regions.front().Texture) break;
            Check(image.Job->HasImage() && !image.Command().empty() && api.ViewportSuspended(),
                  "Previous result unavailable during replacement");
            e.OnSceneStop();
            studio.Close();
            ++phase;
            break;
        case 8:
            if (studio.Busy()) break;
            Check(!studio.m_ViewPrevious && !api.ViewportSuspended() && image.Job->HasImage() && !image.Command().empty(),
                  "Stopped live replacement lost the saved result");
            studio.Open();
            m_ImportWait=10;
            ++phase;
            break;
        case 9:
            if (!ready()) break;
            Check(panel->DockId && panel->Viewport==main,"Missing reopened dock");
            std::cout<<"PASS Studio native detach, focus, resize, redock, Play/Stop, pending close and reopen"<<std::endl;
            m_Done=true;
            Application::Get().GetWindow().RequestClose();
            ++phase;
            break;
        }
        return;
    }
    if (FileSystem::GetEnvironmentPath("HAZEL_TEST_RENDER_STUDIO")=="camera") {
        Check(m_Frame<2500,"Camera replay timeout at "+std::to_string(phase));
        auto& scene=*e.m_EditorScene;
        auto& history=e.m_Authoring->SceneHistory();
        switch (phase) {
        case 0: {
            auto selected = scene.GetEntityByUUID(1);
            auto before = UIEditValues::Capture(selected);
            auto edit = before;
            edit.Camera->LensEffects.Style = FlareStyle::Aperture;
            edit.Camera->LensEffects.FlareStrength = .38f;
            std::string error;
            Check(history.Begin(scene, CreateScope<UIEditCommand>(scene, selected.GetUUID(), "Flare", before)),
                  "Begin flare edit");
            Check(dynamic_cast<UIEditCommand*>(history.Transaction())->Preview(scene, edit, error) &&
                  history.Commit(scene), "Commit flare edit");
            Check(history.Undo(scene) && history.Redo(scene) &&
                  selected.GetComponent<CameraComponent>().LensEffects == edit.Camera->LensEffects &&
                  history.Undo(scene), "Flare inspector undo/redo");
            Check(e.m_SceneHierarchyPanel.AddRectLight(), "Create rectangle light");
            auto panel = e.m_SceneHierarchyPanel.GetSelectedEntity();
            const auto panelID = panel.GetUUID();
            auto original = UIEditValues::Capture(panel);
            auto resized = original;
            resized.Panel->Width = 3;
            resized.Panel->Height = 2;
            resized.Panel->SetPowerMode(true, 6);
            resized.Panel->CastShadows = false;
            Check(history.Begin(scene, CreateScope<UIEditCommand>(scene, panelID, "Rectangle light", original)),
                  "Begin rectangle edit");
            Check(dynamic_cast<UIEditCommand*>(history.Transaction())->Preview(scene, resized, error) &&
                  history.Commit(scene), "Commit rectangle edit");
            Check(history.Undo(scene) && UIEditValues::Capture(panel).Same(original) &&
                  history.Redo(scene) && UIEditValues::Capture(panel).Same(resized), "Rectangle undo/redo");
            auto invalid = resized;
            invalid.Panel->Width = 0;
            UIEditCommand bad(scene, panelID, "Invalid size", resized);
            Check(!bad.Preview(scene, invalid, error) && UIEditValues::Capture(panel).Same(resized),
                  "Invalid rectangle size published");
            Check(history.Undo(scene) && history.Undo(scene) && !scene.IsEntityValid(panelID),
                  "Undo rectangle creation");
            std::cout << "PASS rectangle create, resize, mode switch, invalid size and undo/redo\n";
            Check(e.WriteCamera(0),"Create camera");
            auto created=e.m_SceneHierarchyPanel.GetSelectedEntity();
            Check(created && created.HasComponent<CameraComponent>() && !created.GetComponent<CameraComponent>().Primary,"Create changed primary");
            Check(history.Undo(scene) && history.Redo(scene) && history.Undo(scene),"Camera create history");
            e.m_SceneHierarchyPanel.SetSelectedEntity(scene.GetEntityByUUID(1));
            m_StudioCamera=e.m_NavigationCamera.GetViewMatrix();
            e.InspectCamera(1,true);
            Check(bool(e.m_BeforePilot),"Pilot");
            e.m_NavigationCamera.Fly({1,1},{1,0,0},.1f,2);
            Check(e.WriteCamera(1),"Apply pilot");
            e.ExitCamera();
            Check(m_StudioCamera==e.m_NavigationCamera.GetViewMatrix() && history.Undo(scene),"Pilot restore");
            e.InspectCamera(3,false);
            e.m_UIPreview=2;
            e.m_PickingFocus=true;
            m_ImportWait=18;
            ++phase;
            break;
        }
        case 1: {
            auto fb=e.m_OutputComposition ? e.m_OutputComposition : e.m_Framebuffer;
            const auto& spec=fb->GetSpecification();
            auto z=fb->ReadFocusDepth(int(spec.Width/2),int(spec.Height/2));
            std::cout<<"CAMERA gate "<<spec.Width<<"x"<<spec.Height<<" center depth "<<z<<std::endl;
            if (!(z>0 && z<1)) break;
            Check(e.m_LastShot.PoseID==3 && scene.GetPrimaryCameraEntity().GetUUID()==UUID(1),"Preview modified primary");
            capture("gate");
            const auto& lens=scene.GetEntityByUUID(3).GetComponent<CameraComponent>().Camera;
            const auto previous=lens.GetPhysicalCamera()->FocusDistance;
            e.PickCameraFocus({-1,10});
            Check(lens.GetPhysicalCamera()->FocusDistance==previous,"Focus outside gate");
            e.PickCameraFocus(glm::vec2(fb->PresentationResolution().Output.Allocation)*.5f);
            const float picked=scene.GetEntityByUUID(3).GetComponent<CameraComponent>().Camera.GetPhysicalCamera()->FocusDistance;
            std::cout<<"CAMERA axial focus "<<picked<<std::endl;
            Check(picked!=previous && history.Undo(scene),"Focus history");
            e.ExitCamera();
            if (std::getenv("HAZEL_TEST_RECT_PLAY")) {
                Check(e.m_SceneHierarchyPanel.AddRectLight(), "Create panel before Play");
                m_PlayPanel = e.m_SceneHierarchyPanel.GetSelectedEntity().GetUUID();
                Check(scene.SealRenderScene()->RectLights.size()==1, "Edit panel missing");
            }
            Check(e.OnScenePlay(true),"Camera Play");
            m_ImportWait=275;
            ++phase;
            break;
        }
        case 2:
            Check(e.m_RuntimeSession.GetScene()!=nullptr,"Camera script stopped");
            if (m_PlayPanel) {
                auto live = e.m_ActiveScene->GetEntityByUUID(m_PlayPanel);
                Check(live && live.HasComponent<RectLightComponent>(), "Panel absent from Play");
                live.GetComponent<RectLightComponent>().Width = 4;
                auto frozen = e.m_ActiveScene->SealRenderScene();
                Check(frozen->RectLights.size()==1 && frozen->RectLights.front().Area==4,
                      "Play resize failed");
            }
            Check(e.m_ActiveScene->SwitchCamera(2),"Switch for live capture");
            studio.m_FollowActive=true;
            Check(studio.Capture(e).Camera.Identity==2,"Studio ignored runtime switch");
            studio.m_FollowActive=false;
            e.OnSceneStop();
            if (m_PlayPanel) {
                Check(scene.GetEntityByUUID(m_PlayPanel).GetComponent<RectLightComponent>().Width==2 &&
                      history.Undo(scene) && !scene.IsEntityValid(m_PlayPanel), "Play changed edit panel or undo");
                std::cout << "PASS rectangle Play, live resize, Stop, edit isolation and undo" << std::endl;
            }
            Check(!Input::IsPointerCaptured() && scene.GetPrimaryCameraEntity().GetUUID()==UUID(1),"Stop leaked pointer or selection");
            studio.Open();
            m_ImportWait=6;
            ++phase;
            break;
        case 3:
            studio.m_Camera=1;
            studio.m_Width="320";studio.m_Height="180";studio.m_Resolution=4;
            studio.m_Samples="4";studio.m_Seed="811";
            studio.Start(e);
            Check(studio.Busy(),"Still failed: "+studio.m_Error);
            scene.GetEntityByUUID(1).GetComponent<TransformComponent>().Translation.x+=5;
            ++phase;
            break;
        case 4:
            if (!ready()) break;
            scene.GetEntityByUUID(1).GetComponent<TransformComponent>().Translation.x-=5;
            Check(image.Job->Settings().Camera.Identity==1 && image.Job->Settings().Camera.LensID==1,"Frozen camera identity");
            studio.m_Format=2;studio.m_Name="shot";studio.m_Folder=out.generic_u8string();
            studio.Export();
            ++phase;
            break;
        case 5:
            if (studio.Busy()) break;
            Check(fs::exists(out/"shot/display.png") && fs::exists(out/"shot/linear.pfm"),"Shot export: "+studio.m_Error);
            studio.Export();
            Check(!studio.m_Error.empty(),"Overwrote existing shot");
            studio.m_Error.clear();
            std::cout<<"PASS: camera authoring, Play, frozen still and collision refusal"<<std::endl;
            m_Done=true;
            Application::Get().GetWindow().RequestClose();
            ++phase;
            break;
        }
        return;
    }
    const bool stride=FileSystem::GetEnvironmentPath("HAZEL_TEST_RENDER_STUDIO")=="stride";
    if (stride || FileSystem::GetEnvironmentPath("HAZEL_TEST_RENDER_STUDIO")=="kinetic") {
        auto pose=[](const Ref<const RenderRevision>& frame,uint64_t id) -> const RenderMesh& {
            for (auto& instance:frame->Instances) if (instance->Draw.Identity==id) return instance->Draw;
            throw std::runtime_error("Missing Stride actor");
        };
        auto advanced=[&] {
            auto now=e.m_ActiveScene->SealRenderScene();
            for (uint64_t id:{101,102}) {
                Check(e.m_ActiveScene->AnimationGraphError(id).empty(),"Stride graph rejected");
                if (!pose(now,id).Posed || pose(now,id).Posed==pose(m_StudioPose,id).Posed) return false;
            }
            return pose(now,101).Posed!=pose(now,102).Posed && pose(now,101).World!=pose(m_StudioPose,101).World &&
                   pose(now,104).World!=pose(m_StudioPose,104).World;
        };
        Check(m_Frame<3000,"Kinetic timeout at "+std::to_string(phase));
        auto& view=*e.m_PathView;
        Check(e.m_PathError.empty(),e.m_PathError);
        auto moving=[&] {
            return view.Completed && view.Completed->Settings.Denoised() && view.Completed->ResetHistory &&
                   view.Displayed()>=6;
        };
        auto position=[&] {
            return glm::vec3(e.m_ActiveScene->GetRenderWorldTransform(e.m_ActiveScene->GetEntityByUUID(38))[3]);
        };
        switch (phase) {
        case 0:
            e.m_NavigationCamera.SetNavigation(EditorNavigation::Orbit);
            e.m_NavigationCamera.RestoreOrbit({0,1,0},0,0,4.25f);
            e.m_PathEnabled=true;
            view.Options.Denoised=true;
            ++phase;
            break;
        case 1:
            if (view.Displayed()<3) break;
            capture("01-edit");
            m_PathBackground=glm::vec4(e.m_ActiveScene->GetEntityByUUID(stride ? 102 : 49).GetComponent<TransformComponent>().Translation,1);
            e.m_ActiveScene->GetEntityByUUID(stride ? 102 : 49).GetComponent<TransformComponent>().Translation.x+=.07f;
            ++phase;
            break;
        case 2:
            if (view.Displayed()<6) break;
            e.m_ActiveScene->GetEntityByUUID(stride ? 102 : 49).GetComponent<TransformComponent>().Translation=glm::vec3(m_PathBackground);
            Check(e.OnSceneSimulate(true),e.m_ActionError);
            if (stride) m_StudioPose=e.m_ActiveScene->SealRenderScene();
            ++phase;
            break;
        case 3:
            if (!moving() || (stride && !advanced())) break;
            m_StudioPose.reset();
            capture("02-simulate");
            e.OnSceneStop();
            Check(e.OnScenePlay(true),e.m_ActionError);
            ++phase;
            break;
        case 4:
            if (!moving()) break;
            capture("03-play");
            studio.Open();
            m_ImportWait=5;
            ++phase;
            break;
        case 5:
            studio.m_Camera=1;
            studio.m_Resolution=studio.m_Quality=4;
            studio.m_Width="320";studio.m_Height="180";studio.m_Samples="12";
            m_PathBackground=glm::vec4(position(),1);
            if (stride) m_StudioPose=e.m_ActiveScene->SealRenderScene();
            studio.Start(e);
            Check(active.Job && api.ViewportSuspended(),"Live still rejected");
            ++phase;
            break;
        case 6:
            if (!ready()) break;
            Check(position()!=glm::vec3(m_PathBackground),"Still stopped simulation");
            if (stride) Check(advanced(),"Frozen rig, attachment or root during still");
            m_StudioPose.reset();
            image.Stops=1.32f;
            studio.m_Name="captured";studio.m_Format=2;studio.m_Folder=out.generic_u8string();
            ++phase;
            break;
        case 7:
            if (!ready()) break;
            Check(!studio.m_UseView,"Unexpected default exposure");
            capture("04-captured");
            button("###export");
            ++phase;
            break;
        case 8:
            if (studio.Busy()) break;
            Check(fs::exists(out/"captured/display.png"),"Captured export");
            button("Display",true);
            ++phase;
            break;
        case 9:
            Check(studio.m_UseView,"Display selector");
            capture("05-display");
            studio.m_Name="display";
            button("###export");
            ++phase;
            break;
        case 10:
            if (studio.Busy()) break;
            Check(fs::exists(out/"display/display.png"),"Display export");
            studio.Close();
            e.m_ActiveScene->SetPaused(true);
            view.Options.Denoised=false;
            view.Reset();
            ++phase;
            break;
        case 11:
            if (view.Displayed()<6) break;
            Check(view.Completed && !view.Completed->Settings.Denoised(),"Paused Reference");
            capture("06-reference");
            e.m_PathEnabled=false;
            m_ImportWait=8;
            ++phase;
            break;
        case 12:
            Check(!e.m_PathActive && !view.Completed && !view.Pending,"Retained path on raster");
            capture("07-raster");
            if (stride) {
                m_StudioPose=e.m_ActiveScene->SealRenderScene();
                e.m_ActiveScene->SetPaused(false);
                view.Options.Denoised=true;
                e.m_PathEnabled=true;
            }
            m_ImportWait=8;
            ++phase;
            break;
        case 13:
            if (m_Done) break;
            if (stride && (!moving() || !advanced())) break;
            m_StudioPose.reset();
            e.OnSceneStop();
            std::cout<<"PASS "<<(stride ? "Stride" : "Kinetic")<<" Edit Simulate Play live still export pause Reference raster"<<std::endl;
            m_Done=true;
            Application::Get().GetWindow().RequestClose();
            break;
        }
        return;
    }
    switch (phase) {
    case 0: {
        StudioPresetChecks();
        auto& camera=e.m_NavigationCamera;
        auto pose=e.m_ActiveScene->GetWorldTransform(e.m_ActiveScene->GetEntityByUUID(3));
        camera.SetNavigation(EditorNavigation::Orbit);
        camera.RestoreWorldPose(glm::vec3(pose[3]),glm::quat_cast(pose));
        camera.SetFieldOfView(60);
        studio.Open();
        m_ImportWait=5;
        ++phase;
        break;
    }
    case 1: {
        Check(panel && panel->DockId && panel->DockId==ImGui::FindWindowByName("Viewport")->DockId,"Studio first dock");
        auto cameras=studio.Cameras(*e.m_EditorScene);
        Check(cameras.size()>=3 && cameras[1].ID==1,"Primary camera");
        studio.m_Camera=1;
        Check(studio.Capture(e).Camera.Identity==1,"Primary capture");
        studio.m_Camera=0;
        for (auto n:{"0","-1","16777217","4294967296"}) {
            studio.m_Samples=n;
            studio.Start(e);
            Check(!studio.Busy() && !studio.m_Error.empty(),"Accepted invalid samples");
        }
        studio.m_Samples="16";
        studio.m_Width=studio.m_Height="32768";
        studio.Start(e);
        Check(!studio.Busy() && studio.m_Error.find("headroom")!=std::string::npos,"Missing memory denial");
        studio.m_Resolution=4;
        studio.m_Width="641";studio.m_Height="361";
        studio.m_Error.clear();
        studio.m_Seed="811";
        ++phase;
        break;
    }
    case 2:
        capture("01-settings");
        button("Render still");
        ++phase;
        break;
    case 3:
        if (!ready()) break;
        report();
        Check(image.Job->Settings().Camera.Identity==0 && image.Job->Settings().Extent==glm::uvec2(641,361),"Custom viewport");
        Check(image.Command().empty() && !image.ReplayHint.empty(),"Transient viewport advertised for CLI replay");
        Check(image.Job->SceneIdentity()==e.m_ActiveScene->RenderEpoch() &&
              studio.m_AccelerationScene==image.Job->SceneIdentity(),"Current still lost its render epoch");
        capture("02-viewport");
        if (FileSystem::GetEnvironmentPath("HAZEL_TEST_RENDER_STUDIO")=="export") {
            button("1:1");
            phase=30;
            break;
        }
        Application::Get().GetWindow().SetFramebufferSize(1840,1024);
        m_ImportWait=8;
        studio.m_Camera=3;
        studio.m_Width="1920";studio.m_Height="1080";studio.m_Resolution=0;
        button("Render",true);
        m_ImportWait=10;
        ++phase;
        break;
    case 4:
        Check(panel->Size.x>800 && panel->DockId==ImGui::FindWindowByName("Viewport")->DockId,"Resize dock");
        capture("02b-Atrium");
        button("Render still");
        ++phase;
        break;
    case 5:
        if (active.Job && !m_StillFrames) {
            auto* owned=active.Job.get();
            studio.Start(e);
            Check(owned==active.Job.get(),"Duplicate still submission");
            m_PathBackground=e.m_ActiveScene->Presentation().Background;
            e.m_ActiveScene->Presentation().Background.r=.91f;
            e.m_NavigationCamera.Orbit({3,1});
            ++m_StillFrames;
        }
        if (!ready()) break;
        e.m_ActiveScene->Presentation().Background=m_PathBackground;
        report();
        Check(image.Job->Settings().Camera.Identity==3 && image.Job->Settings().Extent.x==1920,"Atrium");
        Check(image.Job->Settings().Camera.LensID==1 && image.Command().find("--camera 3 --size 1920x1080 --spp 16 --depth 8 --seed 811")!=std::string::npos,
              "Lost frozen marker or command: "+image.ReplayHint);
        capture("04-complete");
        studio.m_Format=2;studio.m_Name="hd";studio.m_Folder=out.generic_u8string();
        image.Stops+=2;
        ++phase;
        break;
    case 6:
        if (!ready()) break;
        capture("05-display");
        button("1:1");
        ++phase;
        break;
    case 7:
        Check(studio.m_Scale==1,"Pixel scale");
        studio.Zoom(2,{72,-30});
        m_ImportWait=20;
        ++phase;
        break;
    case 8:
        Check(studio.m_Pan.x==-72 && studio.m_Scale==2,"Pointer zoom");
        capture("06-pixels");
        button("Fit");
        ++phase;
        break;
    case 9:
        if (!ready()) break;
        Check(!studio.m_Zoom && studio.m_Pan==glm::vec2{},"Fit");
        if (!throughput && !studio.m_UseView) { button("Display",true); break; }
        button("###export");
        ++phase;
        break;
    case 10:
        if (studio.Busy()) break;
        Check(fs::exists(out/"hd/display.png") && fs::exists(out/"hd/linear.pfm"),"HD export");
        capture("07-saved");
        studio.Export();
        Check(!studio.m_Error.empty(),"Missing output collision");
        studio.m_Error.clear();
        studio.m_Name="cancelled";
        studio.Export();
        studio.Cancel();
        ++phase;
        break;
    case 11:
        if (studio.Busy()) break;
        Check(!fs::exists(out/"cancelled") && image.Job->HasImage(),"Export cancellation");
        button("##reset",true);
        ++phase;
        break;
    case 12:
        Check(image.Stops==image.Job->Settings().Camera.ExposureStops,"Reset");
        if (throughput) {
            phase=14;
            break;
        }
        studio.m_Width="3840";studio.m_Height="2160";studio.m_Resolution=2;
        studio.m_Samples="4";studio.m_Quality=4;
        studio.Start(e);
        e.m_NavigationCamera.Orbit({3,1});
        ++phase;
        break;
    case 13:
        if (!ready()) break;
        report();
        capture("08-uhd");
        studio.m_Name="uhd";
        studio.Export();
        ++phase;
        break;
    case 14:
        if (studio.Busy()) break;
        if (!throughput)
            Check(fs::exists(out/"uhd/display.png"),"UHD export");
        studio.Start(e);
        Check(active.Job && active.Job->Status().Phase==StillPhase::Preparing,"Preparation");
        studio.Close();
        ++phase;
        break;
    case 15:
        if (studio.Busy()) break;
        Check(!studio.Visible && !api.ViewportSuspended() && image.Job->HasImage(),"Preparation cancel");
        studio.Open();
        studio.Start(e);
        ++phase;
        break;
    case 16:
        if (active.Job && active.Job->Status().PixelSamples) {
            button("Cancel render");
            ++phase;
        }
        break;
    case 17:
        if (studio.Busy()) break;
        Check(!api.ViewportSuspended() && image.Job->HasImage() && studio.m_Message=="Render cancelled","Render cancel");
        ImGui::SetWindowFocus("Viewport");
        m_ImportWait=8;
        ++phase;
        break;
    case 18:
        Check(e.m_OutputComposition && e.m_ViewportMemoryError.empty(),"Raster resume");
        capture("09-resumed");
        studio.Open();
        m_ImportWait=5;
        ++phase;
        break;
    case 19:
        if (!ready()) break;
        Check(panel->DockId==ImGui::FindWindowByName("Viewport")->DockId,"Reopen dock");
        e.m_Authoring->FlushWorkspace();
        Check(EditorState(false,"probe").Session.Panels&32,"Studio session visibility");
        studio.m_Width="384";studio.m_Height="216";
        studio.Start(e);
        ++phase;
        break;
    case 20:
        if (active.Job && active.Job->Status().PixelSamples) {
            auto before=active.Job->SceneIdentity();
            Check(e.m_ActiveScene->RenderEpoch()==before,"Active shot already marked previous");
            Check(e.OpenProject(m_Directory/"EditorRetest/DayFilm_v1.hproj"),"Project replacement");
            Check(e.m_ActiveScene->RenderEpoch()!=before && active.Job->SceneIdentity()==before,"Lost render after switch");
            ++phase;
        }
        break;
    case 21:
        if (!ready()) break;
        Check(image.Job->Settings().Project.filename()=="DayStamps_v1.hproj" &&
              image.Job->SceneIdentity()!=e.m_ActiveScene->RenderEpoch() && !studio.m_AccelerationScene,
              "Previous shot lost its identity or retained the old acceleration cache");
        capture("10-previous");
        studio.Start(e);
        ++phase;
        break;
    case 30: {
        Check(studio.m_Scale==1,"Expected native pixels before wheel zoom");
        capture("03-native");
        glfwGetCursorPos(window,&m_StudioPointer.x,&m_StudioPointer.y);
        const auto center=panel->Rect().GetCenter()-ImGui::GetMainViewport()->Pos;
        glfwSetCursorPos(window,center.x-100,center.y);
        m_ImportWait=3;
        ++phase;
        break;
    }
    case 31: {
        auto* hovered=ImGui::GetCurrentContext()->HoveredWindow;
        std::cout<<"STUDIO pointer over "<<(hovered ? hovered->Name : "none")<<" at "
                 <<ImGui::GetIO().MousePos.x<<","<<ImGui::GetIO().MousePos.y<<std::endl;
        Check(hovered==panel,"Studio did not receive pointer focus");
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt,true);
        m_ImportWait=3;
        phase=36;
        break;
    }
    case 36: {
        bool inspected=false;
        for (const auto* tip:ImGui::GetCurrentContext()->Windows)
            if (tip->Active && !tip->Hidden && (tip->Flags&ImGuiWindowFlags_Tooltip))
                inspected=true;
        Check(ImGui::GetIO().KeyAlt && inspected,"No linear pixel tooltip at native scale");
        capture("03-inspect");
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt,false);
        m_ImportWait=4;
        phase=37;
        break;
    }
    case 37: {
        Check(!ImGui::GetIO().KeyAlt && ImGui::GetCurrentContext()->HoveredWindow==panel,
              "Canvas did not regain focus after pixel inspection");
        ImGui::GetIO().AddMouseWheelEvent(0,4);
        phase=32;
        break;
    }
    case 32:
        std::cout<<"STUDIO wheel="<<ImGui::GetIO().MouseWheel<<" zoom="<<studio.m_Scale<<std::endl;
        Check(studio.m_Scale>2,"Wheel failed to zoom over canvas");
        capture("04-wheel");
        m_StudioPan=studio.m_Pan;
        ImGui::GetIO().AddMouseButtonEvent(0,true);
        ++phase;
        break;
    case 33: {
        const auto p=ImGui::GetIO().MousePos-ImGui::GetMainViewport()->Pos;
        glfwSetCursorPos(window,p.x+24,p.y-16);
        m_ImportWait=2;
        ++phase;
        break;
    }
    case 34:
        capture("05-drag");
        glfwSetCursorPos(window,m_StudioPointer.x,m_StudioPointer.y);
        std::cout<<"STUDIO drag="<<studio.m_Pan.x-m_StudioPan.x<<","<<studio.m_Pan.y-m_StudioPan.y<<std::endl;
        Check(glm::length(studio.m_Pan-m_StudioPan-glm::vec2(24,-16))<.01f,"Drag failed to pan");
        ImGui::GetIO().AddMouseButtonEvent(0,false);
        m_ImportWait=4;
        ++phase;
        break;
    case 35:
        if (m_Done) break;
        studio.m_Format=2;
        studio.m_Name="during-close";
        studio.m_Folder=out.generic_u8string();
        studio.Export();
        Check(image.Job->Status().Phase==StillPhase::Exporting && !api.ViewportSuspended(),"Export blocked viewport");
        m_Done=true;
        std::cout<<"PASS Studio wheel and drag, requesting exit during export"<<std::endl;
        Application::Get().GetWindow().RequestClose();
        break;
    case 22:
        if (active.Job && active.Job->Status().PixelSamples && !m_Done) {
            m_Done=true;
            std::cout<<"PASS Studio lifecycle, requesting exit during active render"<<std::endl;
            Application::Get().GetWindow().RequestClose();
        }
        break;
    }
}
