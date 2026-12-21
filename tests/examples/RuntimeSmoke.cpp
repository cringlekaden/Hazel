#include "Hazel.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Animation/SkeletalGraph.h"
#include "../macos/LoadedImages.h"
#ifdef HZ_PLATFORM_WINDOWS
#include "Platform/Windows/WindowsCommandLine.h"
#endif
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Events/KeyEvent.h"
#include "Hazel/Events/MouseEvent.h"
#include "Hazel/Scene/RuntimeSession.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "Hazel/Scene/Prefab.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "../migration/NativeFramebufferChecks.h"
#include <GLFW/glfw3.h>
#include <set>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include "WindowsCrashTrace.h"
using namespace Hazel;
static void Check(bool value,const char* message) {
    if(!value) { std::cerr<<"FAIL: "<<message<<std::endl;throw std::runtime_error(message); }
}
static Ref<Framebuffer> CaptureSource;
static void Capture(const std::filesystem::path& path,unsigned width,unsigned height) {
    const auto frame=FinishNativeTestFramebuffer(CaptureSource);
    Check(frame->Width==width && frame->Height==height,"Tutorial capture size mismatch");
    std::filesystem::create_directories(path.parent_path());
    FileSystem::WriteFileAtomically(path,[&](std::ostream& out) {
        out<<"P6\n"<<width<<' '<<height<<"\n255\n";
        for (unsigned row=height; row>0; --row)
            for (unsigned x=0; x<width; ++x) {
                const auto color=glm::clamp(glm::vec3(frame->Color[(row-1)*width+x]),0.f,1.f);
                for (int channel=0;channel<3;++channel) {
                    const auto c=color[channel];
                    const auto encoded=c<=.0031308f ? 12.92f*c : 1.055f*std::pow(c,1.f/2.4f)-.055f;
                    out.put(static_cast<char>(std::lround(encoded*255)));
                }
            }
    });
}

#include "UIIntegrationChecks.h"
int main(int argc,char** argv) {
#ifdef HZ_PLATFORM_WINDOWS
    // Match production launchers: CRT narrow argv cannot represent Unicode paths.
    auto encoded=WindowsCommandLineUTF8();std::vector<char*> arguments;
    for(auto& argument:encoded)arguments.push_back(argument.data());
    argc=static_cast<int>(arguments.size());arguments.push_back(nullptr);argv=arguments.data();
#endif
    const auto temporary=std::filesystem::temp_directory_path()/std::filesystem::u8path("hazel games space-é-"+std::to_string(std::random_device{}()));
    try {
        Check(argc==5,"Usage: ExampleGamesSmoke Platformer.hproj EndlessRunner.hproj captures Tutorial.hproj");Log::Init();
        ApplicationSpecification spec;spec.Name="Example regression";spec.EnableImGui=false;Application app(spec);
        glfwHideWindow(static_cast<GLFWwindow*>(app.GetWindow().GetNativeWindow()));
        auto framebuffer=MakeNativeTestFramebuffer(960,720);CaptureSource=framebuffer;
        struct CaptureCleanup{~CaptureCleanup(){CaptureSource.reset();}} captureCleanup;
        auto tick=[&](RuntimeSession& session,float dt=.016f) {
            framebuffer->Bind();framebuffer->Clear(session.GetScene()->Presentation().Background);
            session.SetRenderTarget(framebuffer);session.Update(dt);
            Check(session.GetScene()->RenderError().empty(),session.GetScene()->RenderError().c_str());
            framebuffer->Unbind();framebuffer->Cancel();
        };
        auto tickScene=[&](const Ref<Scene>& scene) {
            framebuffer->Bind();framebuffer->Clear(scene->Presentation().Background);
            scene->OnUpdateRuntime(.016f,nullptr,framebuffer);
            Check(scene->RenderError().empty(),scene->RenderError().c_str());
            framebuffer->Unbind();framebuffer->Cancel();
        };
        std::filesystem::create_directories(temporary);
        {
            const auto source=std::filesystem::u8path(argv[1]);const auto copied=temporary/"Platformer";
            std::filesystem::copy(source.parent_path(),copied,std::filesystem::copy_options::recursive);
            auto project=Project::Load(copied/source.filename());Check(bool(project),"Cannot open scoped-menu example");ScriptEngine::Init(Project::GetAssetFileSystemPath(project->GetConfig().ScriptModulePath));
            ValidateExampleDocuments(project);
            auto menu=project->LoadScene(project->GetConfig().StartScene);const auto authored=SceneSerializer(menu).CaptureAuthoredState();RuntimeSession session;session.Resize(960,720);session.ResizeFramebuffer(960,720);session.Start(project,menu);
            GameUI::DeviceSample sample;sample.Point={900,700};session.SetInput(sample.Point,true);session.RouteUIInput(sample,.016f,true);
            Check(session.GetScene()->GetUIDiagnostics().Scope==10&&session.GetScene()->GetUIDiagnostics().EventOwner==10,"Example menu did not declare its Canvas owner");
            // Keep the same Menu copy for the isolation check. Only the runtime
            // session can write, and only inside the disposable test directory.
            const auto saves = temporary/"progress";
            session.Storage().Configure(saves,project->GetConfig().SaveNamespace,true);
            auto named = [&](const char* tag) {
                auto entity = session.GetScene()->FindEntityByName(tag);
                Check(bool(entity),tag);
                return entity;
            };
            auto accept = [&](const char* tag) {
                sample.Keys.fill(false);
                session.SetInput(sample.Point,true);
                session.RouteUIInput(sample,.016f,true);
                tickScene(session.GetScene());
                Check(session.GetScene()->FocusUI(named(tag).GetUUID()),tag);
                sample.Keys[Key::Enter]=true;
                session.RouteUIInput(sample,.016f,true);
                tickScene(session.GetScene());
                sample.Keys.fill(false);
                tick(session);
                Check(session.GetScene()->GetUIError().empty(),"Platformer UI error");
            };
            Check(session.GetScene()->GetUIDiagnostics().Focus==named("play").GetUUID(),"Play lost initial focus");
            accept("levels");
            Check(!named("second").GetComponent<UIButtonComponent>().Interactable,"Level 2 was not locked");
            accept("Levels back");
            accept("settings");
            accept("volume");
            Check(session.GetAudioVolume()==1.f,"Volume change was not applied");
            accept("Settings back");
            accept("controls");
            accept("Controls back");

            auto old=session.GetScene();
            accept("play");
            Check(session.GetScene()!=old&&session.GetScene()->GetName()=="Level1"&&old->GetUISnapshot().Scope==0,"Scoped menu Play event did not transition/retire its scope");
            session.SetInput(sample.Point,true);
            auto press = [&](KeyCode key) {
                KeyPressedEvent down(key);
                session.SubmitUIEvent(down,sample.Point,true);
                tick(session);
                KeyReleasedEvent up(key);
                session.SubmitUIEvent(up,sample.Point,true);
            };
            auto position = [&](const char* tag) -> glm::vec3& {
                return named(tag).GetComponent<TransformComponent>().Translation;
            };
            for(int i=0;i<4;++i) tick(session);
            const float floor = position("Player").y;
            Check(std::abs(floor-.555f)<.03f,"Player prefab did not land on Box2D ground");
            press(Key::Space);
            const float lifted = position("Player").y;
            Check(lifted>floor+.1f,"Gameplay press did not jump");
            press(Key::Escape);
            tick(session);
            Check(session.GetScene()->IsUIScreenOpen(11) && position("Player").y==lifted,"Pause lost body position");
            accept("resume");
            Check(position("Player").y>lifted,"Resume lost jump velocity");

            // Bring authored triggers to the player instead of replaying an entire course.
            position("coin_gold")=position("Player");
            position("Checkpoint")={2.3f,.78f,0};
            tick(session);
            tick(session);
            Check(named("Count").GetComponent<TextComponent>().TextString=="1 / 30","Coin did not update HUD exactly once");
            position("spikes")=position("Player");
            tick(session);
            Check(session.GetScene()->IsUIScreenOpen(12),"Spike did not offer retry");
            position("spikes").x=50;
            accept("retry");
            Check(std::abs(position("Player").x-2.3f)<.01f,"Retry missed checkpoint");
            press(Key::R);
            tick(session);
            Check(std::abs(position("Player").x-2.f)<.01f && named("Count").GetComponent<TextComponent>().TextString=="0 / 30",
                  "Restart did not reset level");
            auto finish = [&] {
                // Leave the finish sign in place for camera clamping. Move the
                // live transform for this callback only, before Box2D synchronizes.
                position("Player")=position("Exit");
                tick(session);
                Check(session.GetScene()->IsUIScreenOpen(13),"Missing completion menu");
            };
            finish();
            accept("next");
            Check(session.GetScene()->GetName()=="Level2","Next Level did not advance");
            finish();
            accept("Complete home");
            Check(session.GetScene()->GetName()=="Menu","Home did not return to title");
            // Returning loads the scene directly, unlike the initial Play copy.
            // A title sharing the canvas tag used to absorb the script lookup.
            accept("settings");
            Check(session.GetScene()->IsUIScreenOpen(12),"Settings did not reopen after Home");
            accept("Settings back");
            accept("controls");
            Check(session.GetScene()->IsUIScreenOpen(13),"Controls did not reopen after Home");
            accept("Controls back");
            Check(session.GetScene()->IsUIScreenOpen(10),"Back did not restore the main menu");
            session.Stop();
            RuntimeStorage reopened;
            reopened.Configure(saves,project->GetConfig().SaveNamespace,true);
            Check(reopened.Read("level")=="2" && reopened.Read("volume")=="4","Unlock/settings lost on disk");
            reopened.Clear(); // Release the independent reader before reacquiring the save lease.
            session.Start(project,menu);
            session.Storage().Configure(saves,project->GetConfig().SaveNamespace,true);
            Check(session.RequestSceneLoad(project->GetConfig().StartScene),"Menu reload rejected");
            tick(session);
            accept("levels");
            accept("second");
            Check(session.GetScene()->GetName()=="Level2" && session.GetAudioVolume()==1.f,"Saved unlock or volume not restored");
            std::cout<<"PASS: Platformer jump, pause, pickup, retry, restart, both exits and persistent Level Select\n";
            session.Stop();Check(SceneSerializer(menu).CaptureAuthoredState()==authored,"Scoped menu changed authored content");
            std::cout<<"PASS: Platformer declared Canvas owner, synthetic production Accept, typed Play delivery, real scene transition and retired scope\n";
        }
        {
            auto project=Project::Load(std::filesystem::u8path(argv[2]));
            Check(bool(project),"Cannot open Endless Runner");
            ScriptEngine::Init(Project::GetAssetFileSystemPath(project->GetConfig().ScriptModulePath));
            Check(ScriptEngine::EntityClassExists("EndlessRunner.Runner") && !ScriptEngine::EntityClassExists("Platformer.Level"),
                  "Managed classes leaked across projects");
            ValidateExampleDocuments(project);
            auto scene=project->LoadScene(project->GetConfig().StartScene);
            const auto baseline=SceneSerializer(scene).CaptureAuthoredState();
            RuntimeSession session;session.Resize(960,720);session.ResizeFramebuffer(960,720);
            for(int i=0;i<2;++i) {
                session.Start(project,scene);
                session.SetRenderTarget(framebuffer);
                tick(session);
                if (i==0) {
                    auto live=session.GetScene();
                    // Startup above exercises the authored renderer. Keep the input
                    // sequence inexpensive during long gameplay replays.
                    live->Presentation().Shadows.Enabled=false;
                    live->Presentation().OpaqueSamples=1;
                    const auto saves=temporary/"running";
                    session.Storage().Configure(saves,project->GetConfig().SaveNamespace,true);
                    GameUI::DeviceSample sample;
                    sample.Point={700,600};
                    auto advance=[&](int frames) {
                        while(frames-- > 0) {
                            session.SetInput(sample.Point,true);
                            session.RouteUIInput(sample,.05f,true);
                            tick(session,.05f);
                            Check(live->GetUIError().empty(),"Runner UI error");
                        }
                    };
                    auto named=[&](const char* name) {
                        auto entity=live->FindEntityByName(name);
                        Check(bool(entity),name);
                        return entity;
                    };
                    auto accept=[&](const char* tag) {
                        advance(1);
                        Check(live->FocusUI(named(tag).GetUUID()),tag);
                        sample.Keys[Key::Enter]=true;
                        advance(1);
                        sample.Keys.fill(false);
                        advance(2);
                    };
                    auto press=[&](KeyCode key) {
                        KeyPressedEvent down(key);
                        session.SubmitUIEvent(down,sample.Point,true);
                        tick(session,.05f);
                        KeyReleasedEvent up(key);
                        session.SubmitUIEvent(up,sample.Point,true);
                    };
                    auto pos=[&](const char* name) { return named(name).GetComponent<TransformComponent>().Translation; };
                    auto actor=named("Player"), rig=named("Athlete");
                    auto mesh=live->GetAssets()->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted;
                    auto* graph=live->AnimationGraph(rig,mesh->Geometry);
                    Check(graph&&!graph->ExtractsRootMotion(),"Invalid runner animation graph");
                    auto avenue=named("Avenue");
                    const auto pool=live->GetSubtree(avenue);
                    accept("controls");accept("close");accept("settings");accept("volume");accept("view");accept("back");
                    Check(session.GetAudioVolume()==1.f,"Volume did not change");
                    accept("play");
                    Check(named("HUD").GetComponent<UICanvasComponent>().Visible&&!live->IsGameplayInputBlocked(),"Runner HUD blocked gameplay");
                    auto* pause=live->GetUISnapshot().Find(named("pause").GetUUID());
                    Check(pause && !live->FocusUI(pause->ID),"HUD Pause stole navigation");
                    sample.Point=pause->PixelBounds.Position+pause->PixelBounds.Size*.5f;
                    MouseButtonPressedEvent click(0);
                    MouseButtonReleasedEvent release(0);
                    session.SubmitUIEvent(click,sample.Point,true);
                    session.SubmitUIEvent(release,sample.Point,true);
                    advance(1);
                    Check(live->SimulationPaused(),"Pointer could not pause");
                    accept("resume");
                    press(Key::A);advance(6);
                    Check(pos("Player").x < -2.4f && graph->ParameterValue("Pace")>7,"Missed left lane or pace");
                    press(Key::Right);advance(6);
                    Check(std::abs(pos("Player").x)<.2f,"Missed right lane");
                    press(Key::R);advance(2);
                    Check(pos("Block 0").z < -100.f,"Rear block was not recycled");
                    advance(34);
                    press(Key::Space);advance(3);
                    auto feet=pos("Player");
                    Scene::CharacterMotion motion;
                    Check(feet.y>.5f && live->GetCharacterMotion(actor,motion) && motion.JumpTick &&
                          !graph->Inspect().Grounded,"Jolt takeoff or graph ground signal missing");
                    press(Key::Escape);advance(4);
                    Check(live->SimulationPaused() && pos("Player")==feet,"Paused runner continued to fall");
                    accept("resume");advance(19);
                    auto label=[&](const char* name) {return named(name).GetComponent<TextComponent>().TextString;};
                    Check(!live->SimulationPaused() && pos("Player").y<.1f && named("HUD").GetComponent<UICanvasComponent>().Visible,
                          "Jump did not clear first barrier");
                    Check(label("Coins")=="5","Invisible or duplicate coin in opening stretch");
                    press(Key::D);advance(25);
                    press(Key::Down);advance(4);
                    Check(graph->ParameterValue("Rolling")==1 && graph->FootInfluence()==0,"Roll did not release feet");
                    advance(14);
                    Check(named("HUD").GetComponent<UICanvasComponent>().Visible && graph->ParameterValue("Rolling")==0 &&
                          live->GetSubtree(avenue)==pool && pos("Block 1").z < -70,"Low sign or recycling failed");
                    const auto earned=std::to_string(std::stoi(label("Distance")));
                    Check(std::stoi(earned)>38,"Stopped before the second obstacle");
                    press(Key::R);advance(66);
                    Check(live->IsUIScreenOpen(14)&&graph->ParameterValue("Failed")==1,"No barrier failure");
                    accept("retry");
                    Check(named("HUD").GetComponent<UICanvasComponent>().Visible&&named("Coins").GetComponent<TextComponent>().TextString=="0",
                          "Retry did not reset the run");
                    press(Key::D);advance(65);
                    Check(live->IsUIScreenOpen(14),"No vehicle failure");
                    accept("menu");
                    Check(live->IsUIScreenOpen(10),"Main menu did not reopen");
                    Check(session.RequestSceneLoad(project->GetConfig().StartScene),"City reload rejected");
                    tick(session);
                    Check(session.GetScene() && session.GetScene()!=live,"City was not replaced");
                    live=session.GetScene();
                    accept("settings");
                    Check(live->IsUIScreenOpen(11),"Runner settings unavailable after City reload");
                    accept("back");
                    accept("controls");
                    Check(live->IsUIScreenOpen(12),"Runner controls unavailable after City reload");
                    accept("close");
                    Check(live->IsUIScreenOpen(10),"Runner controls did not return to menu");
                    session.Stop();
                    RuntimeStorage reopened;
                    reopened.Configure(saves,project->GetConfig().SaveNamespace,true);
                    Check(reopened.Read("best")==earned,"Shorter attempts replaced the best distance");
                    Check(reopened.Read("volume")=="4"&&reopened.Read("camera")=="far","Settings not retained");
                    std::cout<<"PASS: Runner controls, graph, paused jump, roll, coins, block reuse, collisions, restart, retry and disk saves\n";
                }
                session.Stop();
                Check(SceneSerializer(scene).CaptureAuthoredState()==baseline,"Play changed the authored street");
            }
        }
        TutorialIntegrationChecks(std::filesystem::u8path(argv[4]),std::filesystem::u8path(argv[3]),framebuffer);
        PrintLoadedNativeImages();
        ScriptEngine::Shutdown();std::filesystem::remove_all(temporary);
        std::cout<<"PASS: project class isolation, repeated Endless Runner startup and authored scene isolation\n";
    }catch(const std::exception& error) {
        std::cerr<<"FAIL: "<<error.what()<<'\n';std::error_code ignored;std::filesystem::remove_all(temporary,ignored);return 1;
    }
}
