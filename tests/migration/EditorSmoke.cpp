#define IMGUI_DEFINE_MATH_OPERATORS
#include "UI/MaterialPreview.h"
#include "UI/PreviewPass.h"
#ifdef HZ_PLATFORM_WINDOWS
#include "Platform/Windows/WindowsCommandLine.h"
#endif
// Real pinned EditorLayer/panels in Application; files and layout are isolated.
#include "EditorLayer.h"
#include "Hazel/Renderer/Scene/StillJob.h"
#include "Hazel/Events/ApplicationEvent.h"
#include "Hazel/Events/MouseEvent.h"
#include "UI/PropertyUI.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Assets/AssetData.h"
#include "Hazel/Core/BuildIdentity.h"
#include "Authoring/EditorPreferences.h"
#include "Hazel/Core/WindowCaption.h"
#include "Authoring/RendererLaunch.h"
#include "Authoring/AuthoringPanel.h"
#include "Authoring/UIRectEditing.h"
#include "Hazel/UI/UIStyleApplication.h"
#include "Hazel/Utils/Toolchain.h"
#include "Hazel/Utils/Process.h"
#include "Hazel/Scene/Prefab.h"
#include "Hazel/Physics/BodyAdmission.h"
#include "Hazel/Project/ScriptSource.h"
#include "Hazel/Project/ProjectCreation.h"
#include "ContentBrowserPayload.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Core/Input.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Project/ProjectSerializer.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_node_editor.h>
#include <imgui_node_editor_internal.h>
#include "Hazel/Debug/Instrumentor.h"
#include <ImGuizmo.h>
#include "Hazel/Renderer/Renderer.h"
#include "Hazel/Renderer/Drawing/MeshGeometry.h"
#ifdef HZ_PLATFORM_MACOS
#include "Platform/macOS/Metal/MetalRendererAPI.h"
#endif
#include <GLFW/glfw3.h>
// Test only. The shared character course drives the pinned GLFW input.c
// key state and callbacks on every desktop backend.
extern "C" void _glfwInputKey(GLFWwindow*, int key, int scancode, int action, int mods);

#ifdef HZ_PLATFORM_WINDOWS
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif
#include <filesystem>
#include <limits>
#include <yaml-cpp/yaml.h>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <thread>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <random>
#include <stdexcept>
#include <string_view>
#if defined(HZ_PLATFORM_LINUX) || defined(HZ_PLATFORM_MACOS)
#include <fcntl.h>
#include <unistd.h>
#ifdef HZ_PLATFORM_MACOS
#include <sys/resource.h>
#endif
#endif
#ifdef HZ_PLATFORM_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
namespace Hazel {
static void Check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
static void Check(bool condition, const std::string& message) { if (!condition) throw std::runtime_error(message); }
static std::string Read(const std::filesystem::path& file) {
    std::ifstream input(file,std::ios::binary); return {std::istreambuf_iterator<char>(input),{}};
}
}
#include "UI/TextEmphasisUI.h"
#include "CameraNavigationChecks.h"
#include "EditorStateChecks.h"
#include "EditorDocumentChecks.h"
#include "EditorHistoryChecks.h"
#include "EditorOwnershipChecks.h"
#include "EditorStructuralChecks.h"
#include "EditorLayoutChecks.h"
#include "EditorConsoleChecks.h"
#include "ImportFixture.h"
namespace Hazel {
// Count ImGui allocator calls over a steady native frame window. Third-party
// STL and renderer allocations are outside this counter.
static size_t GraphImGuiAllocations = 0;
static void CountGraphImGuiAllocations()
{
    static ImGuiMemAllocFunc alloc;
    static ImGuiMemFreeFunc release;
    static void* userdata;
    ImGui::GetAllocatorFunctions(&alloc,&release,&userdata);
    ImGui::SetAllocatorFunctions([](size_t size,void*) {
        ++GraphImGuiAllocations;
        return alloc(size,userdata);
    },[](void* data,void*) { release(data,userdata); });
}
static bool MetalEditorTest() { return Renderer::GetAPI()==RendererAPI::API::Metal; }
static bool EditorGraphicsValid() {
#ifdef HZ_PLATFORM_MACOS
    if(MetalEditorTest())return static_cast<MetalRendererAPI&>(RenderCommand::Backend()).Observe()->Snapshot().Errors==0;
#endif
    return false;
}
static Ref<Framebuffer> EditorTestTarget(FramebufferSpecification spec) {
    if(MetalEditorTest()) { spec.Attachments.Attachments[0].TextureFormat=FramebufferTextureFormat::RGBA16F; return Framebuffer::CreateEditor(spec); }
    return Framebuffer::Create(spec);
}
static void CompleteEditorTarget(const Ref<Framebuffer>& target) {
    if(!MetalEditorTest())return;
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    Ref<const FramebufferReadback> result;
    while(!result || !result->Completed) {
        target->Poll();if(!result)result=target->Submit();
        Check(std::chrono::steady_clock::now()<deadline,"Editor native readback timed out");
        std::this_thread::yield();
    }
    Check(result->Error.empty(),result->Error);
}
class EditorWorkflowSmoke : public Layer {
public:
#include "EditorBudgetChecks.h"
    EditorWorkflowSmoke(EditorLayer& editor, std::filesystem::path directory, bool& done,
                        bool closeFixture = false, bool relaunch = false)
        : m_Editor(editor), m_Directory(std::move(directory)), m_Done(done),
          m_CloseFixture(closeFixture), m_CloseRelaunch(relaunch) {}
#ifdef HZ_PLATFORM_MACOS
    static int CheckScaledInteraction(const std::filesystem::path& project, const std::filesystem::path& resources,
        const std::filesystem::path& output) {
        Log::Init();
        ConsoleSession console;
        std::string name="F2.2 editor interaction", path=project.string();
        char* argv[]={name.data(),path.data()};
        ApplicationSpecification spec;
        spec.Name=name; spec.Resources.Root=resources; spec.GraphicsAPI=RendererAPI::API::Metal; spec.CommandLineArgs={2,argv};
        Application app(spec);
        auto& gpu=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
        gpu.EnableEditorReadbackForTesting();
        auto layer=CreateScope<EditorLayer>(console.Model);
        auto& editor=*layer;
        app.PushLayer(std::move(layer));
        std::shared_ptr<MetalEditorCapture> capture;
        unsigned phase=0, frames=0;
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(45);
        glm::vec2 pivot{};
        app.SetBackgroundTick([&] {
            Check(std::chrono::steady_clock::now()<deadline,"Scaled editor interaction timeout at phase "+std::to_string(phase));
            if (++frames<12 || !editor.m_OutputComposition) return;
            auto entity=editor.m_EditorScene->GetEntityByUUID(11);
            Check(entity && entity.HasComponent<MeshRendererComponent>(),"Use the Direct_v1 sphere fixture");
            auto* window=static_cast<GLFWwindow*>(app.GetWindow().GetNativeWindow());
            if (phase==0) {
                const auto geometry = editor.m_Framebuffer->PresentationResolution();
                const auto imageSize = editor.m_ViewportImageSize;
                const auto pixelScale = editor.m_ViewportPixelScale;
                editor.m_ViewportImageSize = glm::vec2(geometry.Output.Allocation) * 0.5f;
                editor.m_ViewportPixelScale = {2, 2};
                const auto logicalCenter = editor.m_ViewportImageSize * 0.5f
                    + editor.m_ViewportImageOrigin - editor.m_ViewportBounds[0];
                const auto physical = editor.ViewportFramebufferPoint(logicalCenter);
                const auto scenePoint = geometry.OutputToScene(physical);
                Check(editor.ViewportFramebufferExtent() == geometry.Output.Allocation && scenePoint
                    && glm::length(*scenePoint - glm::dvec2(geometry.Scene.Extent) * 0.5) < 1.0,
                    "2x logical editor point failed to map through physical output to internal scene");
                editor.m_ViewportImageSize = imageSize;
                editor.m_ViewportPixelScale = pixelScale;
                editor.m_NavigationCamera.SetNavigation(EditorNavigation::Planar);
                editor.m_NavigationCamera.RestorePlanar({},10);
                editor.m_ShowGrid=false; editor.m_GizmoType=-1;
            } else if (phase==1) {
                const auto clip=editor.m_NavigationCamera.GetViewProjection()*editor.m_EditorScene->GetWorldTransform(entity)*glm::vec4(0,0,0,1);
                pivot=editor.m_ViewportBounds[0]+editor.m_ViewportSize*(glm::vec2(clip.x,-clip.y)/clip.w*.5f+.5f);
                int wx,wy; glfwGetWindowPos(window,&wx,&wy);
                glfwSetCursorPos(window,pivot.x-wx,pivot.y-wy);
            } else if (phase==2) {
                Check(editor.m_HoveredEntity==entity,"Projected sphere did not resolve to its authored entity ID");
                ImGui::GetIO().AddMouseButtonEvent(0,true);
            } else if (phase==3) {
                ImGui::GetIO().AddMouseButtonEvent(0,false);
                Check(editor.m_SceneHierarchyPanel.GetSelectedEntity()==entity,"Viewport click failed to select projected sphere");
                editor.m_GizmoType=ImGuizmo::TRANSLATE;
            } else if (phase==4) {
                capture=gpu.CaptureEditorFrameForTesting();
            } else {
                if (!capture->Completed) return;
                const auto main = std::find_if(capture->Images.begin(),capture->Images.end(),
                    [](const auto& sample) { return sample.Viewport == ImGui::GetMainViewport()->ID; });
                Check(main != capture->Images.end(), "Main editor viewport missing from selection capture");
                const auto& image = *main;
                std::ofstream file(output,std::ios::binary);
                file<<"P6\n"<<image.Width<<" "<<image.Height<<"\n255\n";
                unsigned outline=0;
                for(size_t pixel=0;pixel<image.BGRA.size();pixel+=4) {
                    const auto* c=image.BGRA.data()+pixel;
                    const char rgb[]={char(c[2]),char(c[1]),char(c[0])};
                    file.write(rgb,3);
                    if(c[2]==255 && std::abs(int(c[1])-188)<=1 && c[0]==0) ++outline;
                }
                Check(file.good() && outline>8,"Selected mesh has no encoded orange outline");
                std::cout<<"PASS projected entity=11 click selection, outline pixels="<<outline
                         <<" translate pivot screen="<<pivot.x<<","<<pivot.y<<" output="<<image.Width<<"x"<<image.Height<<"\n";
                app.Close();
            }
            ++phase;frames=0;
        });
        app.Run(); Check(phase==6,"Editor interaction closed early");return 0;
    }
    static void SelectPavilionArrivalCamera(EditorLayer& editor) {
        auto scene = editor.m_EditorScene;
        Check(bool(scene), "Pavilion EditorLayer has no authored scene");
        for (auto handle : scene->GetAllEntitiesWith<CameraComponent>()) {
            Entity entity{handle, scene.get()};
            const auto& camera = entity.GetComponent<CameraComponent>();
            if (!camera.Primary) continue;
            Check(entity.GetName() == "01 Arrival" && camera.DepthOfField.Enabled && camera.MotionBlur.Enabled,
                  "Pavilion arrival camera lost its authored optical controls");
            editor.m_SceneHierarchyPanel.PropertiesVisible = true;
            Check(editor.m_SceneHierarchyPanel.SetSelectedEntity(entity), "Could not select the arrival camera");
            return;
        }
        throw std::runtime_error("Pavilion has no primary camera");
    }
    static std::string RecordPavilionCameraWidgets(EditorLayer& editor) {
        auto& panel = editor.m_SceneHierarchyPanel;
        auto entity = panel.GetSelectedEntity();
        Check(entity && entity.GetName() == "01 Arrival", "Pavilion Inspector lost its selected camera");
        ImGui::SetNextWindowPos({-1000, -1000});
        ImGui::SetNextWindowSize({400, 700});
        ImGui::Begin("##Pavilion optical controls", nullptr,
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs);
        ImGui::LogToBuffer(12);
        panel.DrawAssetProperties(entity);
        std::string widgets = ImGui::GetCurrentContext()->LogBuffer.c_str();
        ImGui::LogFinish();
        ImGui::End();
        return widgets;
    }
#endif
    void SaveNativeCapture() {
#ifdef HZ_PLATFORM_MACOS
        if (!MetalEditorTest())
            return;
        auto save = [](const auto &capture, const std::filesystem::path &path,unsigned viewport=0) {
            Check(capture && capture->Completed, "Actual native editor drawable capture did not complete");
            auto image=std::find_if(capture->Images.begin(),capture->Images.end(),[&](const auto& value){return value.Viewport==(viewport ? viewport : ImGui::GetMainViewport()->ID);});
            Check(image!=capture->Images.end(),"Main editor drawable was not captured");
            if (std::getenv("HAZEL_TEST_RENDER_STUDIO"))
                std::cout<<"STUDIO capture "<<path.filename()<<" serial="<<capture->Serial<<" alpha="<<unsigned(image->BGRA.at(3))<<std::endl;
            std::ofstream out(path,std::ios::binary);out<<"P6\n"<<image->Width<<' '<<image->Height<<"\n255\n";
            for(size_t pixel=0;pixel<image->BGRA.size();pixel+=4){const char rgb[]={char(image->BGRA[pixel+2]),char(image->BGRA[pixel+1]),char(image->BGRA[pixel])};out.write(rgb,3);}Check(bool(out),"Native editor capture write failed");
        };
        if (const auto path = FileSystem::GetEnvironmentPath("HAZEL_EDITOR_CAPTURE"); !path.empty())
            save(m_NativeCapture, path);
        if (auto directory = FileSystem::GetEnvironmentPath("HAZEL_EDITOR_RECORD"); !directory.empty())
        {
            if(m_CloseRelaunch) directory /= "relaunch";
            std::filesystem::create_directories(directory);
            for (const auto& [name,capture] : m_BrowserCaptures)
                save(capture,directory/(name+".ppm"),m_BrowserCaptureViewports[name]);
            if (std::getenv("HAZEL_TEST_POSE_WORKSPACE"))
            {
                FlushPoseFrame(directory);
                Check(m_PoseFrameCount>1,"Missing native workflow frames");
                return;
            }
            size_t index = 0;
            for (const auto &capture : m_CloseCaptures)
                if (capture->Completed)
                    save(capture, directory/("frame-" + std::to_string(index++) + ".ppm"));
            Check(index > 1 || m_BrowserCaptures.size() >= ((std::getenv("HAZEL_TEST_SPRITE_AUTHORING") || std::getenv("HAZEL_TEST_BROWSER_PRESENTATION") || std::getenv("HAZEL_TEST_BUILD_BLOCKED")) ? 1u : 5u), "Editor recording has fewer than two completed main-window frames");
        }
#endif
    }
#ifdef HZ_PLATFORM_MACOS
#include "RenderStudioChecks.h"
#endif
    #include "EditorScriptFaultChecks.h"
    void OnUpdate(Timestep) override {
        if (auto mode=std::getenv("HAZEL_TEST_SCRIPT_FAULT")) {
            if (!m_Frame && !ScriptEngine::IsInitialized()) Check(m_Editor.ReloadScripts(),"Load fault fixture");
            return ScriptFaultChecks(mode);
        }
#ifdef HZ_PLATFORM_MACOS
        if (m_CloseFixture && std::getenv("HAZEL_TEST_RENDER_STUDIO")) return;
        if (m_CloseFixture && std::getenv("HAZEL_TEST_PATH_VIEW")) {
            auto& e=m_Editor;
            Check(++m_Frame<1500,"Path editor timeout");
            Check(EditorGraphicsValid(),"Path viewport GPU error");
            if (m_Frame<5) return;
            if (m_Frame==5) {
                e.m_NavigationCamera.SetNavigation(EditorNavigation::Orbit);
                e.m_NavigationCamera.SetFieldOfView(45);
                e.m_NavigationCamera.RestoreOrbit({0,1,0},0,0,3.55f);
                e.m_PathEnabled=true;
                if (std::getenv("HAZEL_TEST_PATH_FX")) {
                    e.m_PathView->Options.Denoised=true;
                    m_ImportPhase=20;
                }
                e.m_PathTarget=32;
                e.m_PathResolution=256;
                return;
            }
            Check(e.m_PathError.empty(),e.m_PathError);
            if (m_ImportPhase==5) {
                Check(!e.m_PathActive && !e.m_PathView->Selected && !e.m_PathView->Pending && !e.m_PathView->Completed,
                      "Path mode retained on raster switch");
                std::cout<<"PASS path editor frames="<<m_Frame<<" elapsed_ms="<<
                    std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-m_ImportStarted).count()<<std::endl;
                m_Done=true;
                Application::Get().GetWindow().RequestClose();
                return;
            }
            auto image=e.m_PathView->Completed;
            Check(e.m_PathView->Displayed()<=(image ? image->Samples : 0u) &&
                  e.m_PathView->Submitted()==(image ? image->Samples : 0u)+unsigned(bool(e.m_PathView->Pending)),
                  "Stale path progress");
            if (m_ImportPhase==20 && image && e.m_PathView->Displayed()>=2) {
                Check(image->Settings.Denoised(),"Missing denoised view");
                e.m_NavigationCamera.Orbit({2,0});
                m_ImportPhase=21;
                return;
            }
            if (m_ImportPhase==21) {
                Check(image && image->Samples>=2,"Orbit reset MetalFX");
                if (++m_PathMoves<24) e.m_NavigationCamera.Orbit({2,0});
                else {
                    Check(image->Samples>3 && e.m_PathView->Pending,"No fresh frames during orbit");
                    std::cout<<"PASS MetalFX editor orbit "<<image->Samples<<std::endl;
                    e.m_PathView->Options.Scale=1;
                    m_ImportPhase=22;
                }
                return;
            }
            if (m_ImportPhase==22 && image) {
                Check(image->Samples==1,"Scale change retained MetalFX history");
                WindowResizeEvent minimize(0,0);
                e.OnEvent(minimize);
                Check(!e.m_PathView->Pending && !e.m_PathView->Completed,"Minimized MetalFX view retained");
                WindowResizeEvent restore(1280,720);
                e.OnEvent(restore);
                m_ImportPhase=23;
                return;
            }
            if (m_ImportPhase==23 && image) {
                Check(image->Samples==1 && e.m_PathView->Pending,"MetalFX restore failed");
                e.m_PathView->Options.Denoised=false;
                m_ImportPhase=0;
                m_PathMoves=0;
                return;
            }
            if (m_ImportPhase==8) {
                Check(!image,"Camera preview leaked into accumulation");
                if (e.m_PathView->Selected) ++m_PathPreviews;
                if (++m_PathMoves<24) e.m_NavigationCamera.Orbit({2,0});
                else {
                    Check(m_PathPreviews>0,"No path output while navigating");
                    std::cout<<"PASS path navigation displayed="<<m_PathPreviews<<"/24"<<std::endl;
                    m_ImportPhase=3;
                }
                return;
            }
            if (!image) return;
            if (!m_ImportPhase && image->Samples>=3) {
                m_ImportStarted=m_PathLast=std::chrono::steady_clock::now();
                e.m_NavigationCamera.ExposurePreviewStops=.5f;
                m_ImportPhase=1;
            } else if (m_ImportPhase==1) {
                Check(image->Samples>=3,"Display preview reset path history");
                auto now=std::chrono::steady_clock::now();
                m_PathTimes.push_back(std::chrono::duration<double,std::milli>(now-m_PathLast).count());
                m_PathLast=now;
                if (image->Samples>=32) {
                    std::sort(m_PathTimes.begin(),m_PathTimes.end());
                    std::cout<<"PATH editor intervals="<<m_PathTimes.size()<<" p50_ms="<<m_PathTimes[m_PathTimes.size()/2]
                             <<" p95_ms="<<m_PathTimes[m_PathTimes.size()*95/100]<<" maximum_ms="<<m_PathTimes.back()<<std::endl;
                    e.m_PathPaused=true;
                    m_ImportPhase=2;
                }
            } else if (m_ImportPhase==2 && e.m_PathView->Displayed()==32 && (!std::getenv("HAZEL_EDITOR_CAPTURE") ||
                       (m_NativeCapture && m_NativeCapture->Completed))) {
                Check(image->Samples==32 && !e.m_PathView->Pending,"Pause or target failed");
                e.m_PathTarget=34;
                e.m_PathPaused=false;
                if (std::getenv("HAZEL_TEST_EDITOR_STILL")) {
                    StillSettings cfg;
                    cfg.Extent={321,181};
                    cfg.Samples=5;
                    cfg.Camera=StillCamera::Capture(*e.m_ActiveScene,cfg.Extent);
                    m_Still=CreateScope<StillJob>(RenderCommand::Backend(),e.m_ActiveScene->SealRenderScene(),cfg);
                }
                m_ImportPhase=9;
            } else if (m_ImportPhase==9 && m_Still) {
                auto& api=RenderCommand::Backend();
                const auto& status=m_Still->Status();
                if (status.Phase!=StillPhase::Exporting)
                    Check(api.ViewportSuspended() && image->Samples==32 && !e.m_PathView->Pending,
                          "Still failed to suspend viewport scheduling");
                Check(!e.m_PathPaused && e.m_PathTarget==34 && e.m_PathResolution==256,"Still changed viewport settings");
                ++m_StillFrames;
                m_Still->Poll();
                Check(status.Phase!=StillPhase::Failed,status.Error);
                if (status.Phase==StillPhase::Completed) {
                    Check(!api.ViewportSuspended(),"Viewport held after rendering");
                    m_Still->Export(FileSystem::GetEnvironmentPath("HAZEL_TEST_EDITOR_STILL"),StillFormat::Both);
                }
                if (!status.Busy()) {
                    Check(status.Phase==StillPhase::Published && m_StillFrames>=20,"Still failed during authoring");
                    std::cout<<"PASS editor still frames="<<m_StillFrames<<" max_poll_s="<<status.MaxPoll<<std::endl;
                    m_Still.reset();
                }
            } else if (m_ImportPhase==9 && image->Samples==34) {
                Check(!e.m_PathView->Pending,"Resume missed target");
                m_PathBackground=e.m_ActiveScene->Presentation().Background;
                e.m_ActiveScene->Presentation().Background.r=.25f;
                m_ImportPhase=10;
            } else if (m_ImportPhase==10) {
                Check(image->Samples==1 && e.m_PathView->Displayed()<=1,"Scene edit reused history");
                e.m_NavigationCamera.Orbit({12,0});
                m_ImportPhase=8;
            } else if (m_ImportPhase==3) {
                Check(image->Samples==1,"Navigation mixed path samples");
                e.m_PathResolution=192;
                m_ImportPhase=4;
            } else if (m_ImportPhase==4) {
                Check(image->Samples==1 && std::max(image->Settings.Extent.x,image->Settings.Extent.y)==192,
                      "Resize reused old accumulation");
                e.m_ActiveScene->Presentation().Background=m_PathBackground;
                WindowResizeEvent minimize(0,0);
                e.OnEvent(minimize);
                Check(!e.m_PathActive && !e.m_PathView->Pending && !e.m_PathView->Completed,
                      "Zero-sized view retained path state");
                WindowResizeEvent restore(1280,720);
                e.OnEvent(restore);
                m_ImportPhase=6;
            } else if (m_ImportPhase==6) {
                Check(image->Samples==1,"Restored path view inherited samples");
                e.m_PathView->Reset();
                m_ImportPhase=7;
            } else if (m_ImportPhase==7) {
                Check(image->Samples==1 && e.m_PathView->Pending,"Manual reset or continuous progress failed");
                e.m_PathEnabled=false;
                m_ImportPhase=5;
            }
            return;
        }
#endif
        if (m_InstalledSetup || std::getenv("HAZEL_TEST_SPRITE_GRAPH") || std::getenv("HAZEL_TEST_BROWSER_PRESENTATION") ||
            std::getenv("HAZEL_TEST_BROWSER_JOURNEY")) return;
        if (m_CloseFixture && (std::getenv("HAZEL_TEST_GALLERY") || std::getenv("HAZEL_TEST_ASSET_BROWSER") || std::getenv("HAZEL_TEST_SPRITE_AUTHORING"))) return;
        if (m_CloseFixture && !m_ImportPhase)
        {
            auto &a = *m_Editor.m_Authoring;
            if (m_CloseRelaunch)
            {
                auto selected = m_Editor.m_SceneHierarchyPanel.GetSelectedEntity();
                Check(selected && selected.GetName() == "Saved LiveBasis edit",
                      "Relaunch did not restore the Gallery entity");
                Check(a.m_Materials.HasDocument() && std::abs(a.m_Materials.m_Document->Draft().Roughness - .38f) < .00001f,
                      "Relaunch did not restore the saved LiveBasis material");
                Check(a.m_ActiveDocument == EditorDocument::Material, "Relaunch lost material focus");
                m_Done = true;
                Application::Get().GetWindow().RequestClose();
                return;
            }
            auto &hierarchy = m_Editor.m_SceneHierarchyPanel;
            for (auto handle : m_Editor.m_EditorScene->GetAllEntitiesWith<MeshRendererComponent>())
            {
                Entity entity(handle, m_Editor.m_EditorScene.get());
                if (entity.GetName() == "Saved LiveBasis edit")
                    Check(hierarchy.SetSelectedEntity(entity), "Fixture entity could not be selected");
            }
            Check(hierarchy.GetSelectedEntity() && hierarchy.GetSelectedEntity().GetName() == "Saved LiveBasis edit",
                  "Close fixture selection is missing");
            EnvironmentDefinition environment;
            environment.Name = "Close fixture";
            environment.Image = "Environment/Fixture.hdr";
            m_CloseEnvironment = "CloseFixture.henv";
            Check(a.m_Environments.Create(m_CloseEnvironment, environment), "Could not create close fixture environment");
            m_ImportStarted = std::chrono::steady_clock::now();
            m_ImportPhase = 221;
            return;
        }
        if (!m_SwitchProject.empty()) {
            auto& editor = m_Editor;
            const bool lifecycle=std::getenv("HAZEL_TEST_EDITOR_GAME_LIFECYCLE")!=nullptr;
            const auto copy=m_Directory/"GameCopy";
            const auto project=lifecycle ? copy/m_SwitchProject.filename() : m_SwitchProject;
            if (++m_Frame == 3) {
                if(lifecycle)
                    std::filesystem::copy(m_SwitchProject.parent_path(),copy,std::filesystem::copy_options::recursive);
                Check(editor.m_ActiveScene && editor.m_ActiveScene->RenderError().empty(),
                      "The initial project did not render");
                Check(editor.OpenProject(project), "Could not switch to the requested project");
                if (lifecycle && std::getenv("HAZEL_TEST_PREVIEW_PUBLICATION"))
                    CheckPreviewPublication();
            }
            if (m_Frame == 8) {
                Check(std::filesystem::equivalent(editor.m_ProjectPath, project) && editor.m_ActiveScene &&
                          editor.m_ViewportSize.x > 0 && editor.m_ViewportSize.y > 0,
                      "The new project's viewport did not open");
                Check(editor.m_ActiveScene->RenderError().empty(), editor.m_ActiveScene->RenderError());
                Check(EditorGraphicsValid(), "The new project produced a GPU error");
                if(lifecycle) {
                    Check(editor.SaveScene(),editor.m_ActionError);
                    m_GameBaseline=SceneSerializer(editor.m_EditorScene).CaptureAuthoredState();
                    // A repairable configuration can pass document loading and
                    // still fail strict Play validation with invalid_argument.
                    auto scene=editor.m_EditorScene;
                    for (auto handle : scene->GetAllEntitiesWith<UIButtonComponent>()) {
                        auto& control=Entity(handle,scene.get()).GetComponent<UIButtonComponent>();
                        if (control.Kind!=GameUI::ControlKind::Button) continue;
                        control.Kind=GameUI::ControlKind::Slider;
                        const auto draft=SceneSerializer(scene).CaptureAuthoredState();
                        Check(!editor.OnScenePlay(true) && editor.m_SceneState==EditorLayer::SceneState::Edit &&
                              editor.m_ActiveScene==scene && !editor.m_RuntimeSession.GetScene() &&
                              editor.m_ActionError.find("Slider")!=std::string::npos &&
                              SceneSerializer(scene).CaptureAuthoredState()==draft,
                              "Invalid UI did not preserve the authored scene and report a Play error");
                        control.Kind=GameUI::ControlKind::Button;
                        break;
                    }
                    Check(editor.OnScenePlay(true),editor.m_ActionError);
                    return;
                }
            }
            if(lifecycle && m_Frame==16) {
                Check(editor.m_SceneState==EditorLayer::SceneState::Play && editor.m_ActiveScene->RenderError().empty()
                      && EditorGraphicsValid(),"Game did not render in Play");
                editor.OnSceneStop();
                Check(SceneSerializer(editor.m_EditorScene).CaptureAuthoredState()==m_GameBaseline,"Play changed game authoring");
                Check(editor.OpenProject(m_Directory/"AuthoringProject/Authoring.hproj"),editor.m_ActionError);
                Check(editor.OpenProject(project),editor.m_ActionError);
            }
            if(m_Frame==(lifecycle ? 22 : 8)) {
                if(lifecycle) {
                    Check(editor.m_ActiveScene->RenderError().empty() && EditorGraphicsValid() &&
                          SceneSerializer(editor.m_EditorScene).CaptureAuthoredState()==m_GameBaseline,"Game reopen changed the saved scene");
                    // The hierarchy has shown an authored scene, Play and a reopened
                    // project. ImGui keeps inactive windows until context teardown.
                    if (std::getenv("HAZEL_TEST_PREVIEW_PUBLICATION")) {
                        auto* panel = ImGui::FindWindowByName("Scene Hierarchy");
                        int lists = 0;
                        for (auto* child : ImGui::GetCurrentContext()->Windows)
                            if (panel && child->ParentWindow == panel && child->ChildId &&
                                !(child->Flags & ImGuiWindowFlags_Popup)) ++lists;
                        Check(lists == 2, "Expected one authoring and one runtime hierarchy list, got " + std::to_string(lists));
                    }
                    std::cout<<"PASS: saved, played, stopped and reopened "<<project.filename()<<" in a private copy\n";
                }
                std::cout << "PASS: switched projects in the native editor and rendered the new scene\n";
                m_Done = true;
                Application::Get().Close();
            }
            return;
        }
        if(m_CaptureTicks) {
            ++m_CaptureTicks;
#ifdef HZ_PLATFORM_MACOS
            Check(m_CaptureTicks<300,"Native authored PBR capture did not complete");
            if(m_CaptureTicks>12 && m_NativeCapture && m_NativeCapture->Completed) {
                Check(SceneSerializer(m_Editor.m_EditorScene).SerializeText()==m_CaptureAuthored,"Native editor capture changed authored PBR inputs");
                m_Done=true;Application::Get().Close();
            }
#endif
            return;
        }
        if (!m_ImportPhase && std::getenv("HAZEL_TEST_IMPORT_RECOVERY"))
        {
            if (++m_Frame < 4) return;
            m_ImportPhase = 1;
        }
        if(m_ImportPhase){ImportWorkflowUpdate();return;}
        VerifyEditorPicks();
        auto& e = m_Editor;
        if (!m_Frame && !ScriptEngine::IsInitialized())
            Check(e.ReloadScripts(),"Explicitly load the managed regression fixture");
        if (m_Frame == 0)
            e.m_ShowStats = true; // The legacy Console docking fixture uses Stats as its reference tab.
        if (std::getenv("HAZEL_TEST_RETAINED_SCRIPTS")) {
            if (++m_Frame == 3) {
                auto probe = ScriptEngine::GetEntityClass("Migration.Probe");
                Check(bool(probe), "Missing editor retention probe");
                probe->InvokeStatic("Retain");
                ScriptEngine::ReloadAssembly();
                const char* warning = ScriptEngine::ReloadWarning();
                Check(warning && std::string(warning).find("Save your work and restart Hazelnut") != std::string::npos,
                      "Retained context lacked editor recovery instructions");
            }
            if (m_Frame == 5) {
                auto current = Project::GetActive();
                auto scene = e.m_EditorScene;
                auto other = CreateRef<Project>();
                other->GetConfig() = current->GetConfig();
                other->GetConfig().ScriptModulePath = "Scripts/Uncompiled.dll";
                const auto path = e.m_ProjectPath.parent_path()/"Uncompiled.hproj";
                Check(ProjectSerializer(other).Serialize(path), "Failed to prepare script-free project");
                Check(!e.OpenProject(path) && e.m_ActionError.find("restart Hazelnut") != std::string::npos &&
                      Project::GetActive() == current && e.m_EditorScene == scene && ScriptEngine::IsInitialized(),
                      "Retention guard retired the accepted editor project");
                scene->CreateEntity("Saved after retained generation");
                Check(e.SaveScene() && e.SaveProject() &&
                      Read(e.m_EditorScenePath).find("Saved after retained generation") != std::string::npos,
                      "Retention prevented the editor from saving work");
                std::cout << "PASS: retained generation warning, refused switch and saved scene and project before close\n";
                m_Done = true;
                Application::Get().Close();
            }
            return;
        }
        switch (++m_Frame) {
        case 3: {
            Check(e.m_ContentBrowserPanel && ScriptEngine::IsInitialized(), "Editor project/assembly startup failed");
            {
                const auto logical=e.m_ViewportSize,image=e.m_ViewportImageSize,scale=e.m_ViewportPixelScale;
                const auto oldOutput=e.m_ViewportOutput->GetSpecification();
                const auto target=e.m_Framebuffer->GetSpecification();
                e.m_ViewportSize=e.m_ViewportImageSize={128,64};e.m_ViewportPixelScale={2,2};
                e.m_ViewportOutput->Resize(256,128);
                Check(e.ViewportFramebufferExtent()==glm::uvec2(256,128),"Retina target extent used logical units");
                e.m_Framebuffer->Resize(256,128);if(MetalEditorTest()){e.m_Framebuffer->Bind();e.m_Framebuffer->ClearEditor({0,0,0,1});}e.m_Framebuffer->ClearAttachment(1,901);
                if(MetalEditorTest()){e.m_Framebuffer->Unbind();CompleteEditorTarget(e.m_Framebuffer);}
                const auto pixel=e.ViewportFramebufferPoint({32,16});
                Check(pixel==glm::vec2(64,32)&&e.m_Framebuffer->ReadPixel(1,int(pixel.x),int(pixel.y))==901,"Retina editor picking did not map logical input to integer target pixels");
                e.m_Framebuffer->Resize(target.Width,target.Height);e.m_ViewportOutput->Resize(oldOutput.Width,oldOutput.Height);
                e.m_ViewportSize=logical;e.m_ViewportImageSize=image;e.m_ViewportPixelScale=scale;
                std::cout<<"PASS: 2x editor target dimensions and logical-to-pixel integer picking (physical display transitions remain manual)\n";
            }
            {
                Check(!e.m_RayPreview && !e.m_RenderView.CompatiblePreview &&
                      e.m_FittedExtent == glm::uvec2(0), "Viewport preview leaked into a fresh session");
                const auto panel = e.m_ViewportPanelSize, origin = e.m_ViewportPanelOrigin;
                const auto scale = e.m_ViewportPixelScale;
                const auto gate = e.m_UIPreview;
                const auto before = e.m_ActiveScene->Presentation();
                e.m_RenderView.CompatiblePreview = true;
                e.m_ViewportPanelSize = {721, 903};
                e.m_ViewportPanelOrigin = {-620, 124};
                e.m_ViewportPixelScale = {2, 2};
                e.m_UIPreview = 4; // Square gate on a portrait panel
                e.LayoutViewport();
                Check(e.ViewportFramebufferExtent()==glm::uvec2(1442) && e.m_ViewportBounds[0]==glm::vec2(-620,215),
                      "Docked native preview lost the gate or ignored display density");
                for (const auto target : {glm::uvec2(1279,719), glm::uvec2(1081,1921), glm::uvec2(2560,1440), glm::uvec2(3840,2160)}) {
                    e.m_FittedExtent = target;
                    e.LayoutViewport();
                    const auto size=e.m_ViewportSize;
                    Check(e.ViewportFramebufferExtent()==target &&
                          std::abs(size.x/size.y-float(target.x)/target.y)<.00001f &&
                          glm::length(e.m_ViewportBounds[0]+size*.5f-(e.m_ViewportPanelOrigin+e.m_ViewportPanelSize*.5f))<.001f,
                          "Explicit target was scaled, distorted or not centered");
                    Check(glm::length(e.ViewportFramebufferPoint(size*.5f)-glm::vec2(target)*.5f)<.001f &&
                          e.ViewportFramebufferPoint({0,0})==glm::vec2(0) &&
                          e.ViewportFramebufferPoint({-.5f,0}).x<0 && e.ViewportFramebufferPoint({0,-.5f}).y<0 &&
                          e.ViewportFramebufferPoint({size.x,0}).x<0 && e.ViewportFramebufferPoint({0,size.y}).y<0,
                          "Fitted preview pick mapping included a bar or missed the active image");
                }
                auto sample = before;
                sample.TemporalAA=true;sample.OpaqueSamples=4;
                sample.RenderScalePercent=57;sample.Reconstruction=ReconstructionMode::MetalFXTemporal;
                e.m_RenderView.ApplyPreviewSampling(sample);
                Check(!sample.TemporalAA && sample.OpaqueSamples==1 && sample.RenderScalePercent==100 &&
                      sample.Reconstruction==ReconstructionMode::Basic && e.m_UIPreview==4 &&
                      before==e.m_ActiveScene->Presentation(), "Preview sampling changed a retained setting");
                e.m_RenderView.CompatiblePreview=false;
                e.m_FittedExtent={};
                e.m_ViewportPanelSize=panel;e.m_ViewportPanelOrigin=origin;
                e.m_ViewportPixelScale=scale;e.m_UIPreview=gate;
                e.LayoutViewport();
                std::cout<<"PASS: transient sampling, docked native and fixed preview gates, odd dimensions and bar rejection\n";
            }
            EditorDocumentChecks();
            EditorHistoryChecks();
            EditorOwnershipChecks();
            StateLaneChecks();
            EditorRuleChecks();
            EditorBlendChecks();
            FootAuthoringChecks();
            EditorStructuralChecks();
            EditorLayoutChecks();
            HistoryWorkflowChecks();
            ContainerWorkflowChecks();
            FontFamilyWorkflowChecks();
            UIStyleWorkflowChecks();
            UIActionWorkflowChecks();
            UIScreenWorkflowChecks();
            ExampleIntegrationWorkflowChecks();
            CaptionChecks();
            WorkspaceChecks();
            NativeCreationChecks();
            RecoveryChecks();
            RenderingChecks();
            HierarchyAuthoringChecks();
            AuthoringChecks();
            SDKChecks();
            EditorConsoleChecks(m_Directory);
            Check(!ImGui::FindWindowByName("Console"),"Console opened unexpectedly and stole an error field's focus");
            auto* legacy=ImGui::FindWindowSettingsByID(ImHashStr("Output"));
            if(!legacy)legacy=ImGui::CreateNewWindowSettings("Output");
            legacy->DockId=ImGui::FindWindowByName("Stats")->DockId;legacy->DockOrder=2;
            e.m_Authoring->ShowConsole();
            auto* viewport = ImGui::FindWindowByName("Viewport");
            Check(viewport && viewport->DockId && e.m_ViewportSize.x > 0 && e.m_ViewportSize.y > 0, "Docked editor viewport missing");
            auto oldScene=e.m_ActiveScene;
            auto stale=oldScene->CreateEntity("Retired selection"); e.m_HoveredEntity=stale;
            e.NewScene(); Check(e.m_EditorScene == e.m_ActiveScene, "NewScene did not replace editor scene");
            Check(!e.m_HoveredEntity && !e.m_SceneHierarchyPanel.SetSelectedEntity(stale),"NewScene retained borrowed observations");
            oldScene.reset(); // The next selection arrives before another picking update, with a destroyed Scene pointer.
            Check(!e.m_SceneHierarchyPanel.SetSelectedEntity(stale),"Selection dereferenced a destroyed foreign scene");
            // This calibrated scripted workflow supplies its own camera/content.
            // New Scene now deliberately includes a working native starter.
            const auto starter=e.m_EditorScene->GetChildren();for(auto id:starter)e.m_EditorScene->DestroyEntity(e.m_EditorScene->GetEntityByUUID(id));
            auto camera = e.m_EditorScene->CreateEntityWithUUID(900, "Camera");
            camera.AddComponent<CameraComponent>().Camera.SetOrthographic(4, -1, 1);
            camera.AddComponent<ScriptComponent>().ClassName = "Regression.Camera";
            auto player = e.m_EditorScene->CreateEntityWithUUID(901, u8"Player %n é");
            player.AddComponent<SpriteRendererComponent>();
            player.AddComponent<Rigidbody2DComponent>().Type = Rigidbody2DComponent::BodyType::Dynamic;
            player.AddComponent<BoxCollider2DComponent>();
            player.AddComponent<ScriptComponent>().ClassName = "Regression.Player";
            auto texture = m_Directory / "AuthoringProject/Assets/Textures" / std::filesystem::u8path(u8"texture é 🚀.png");
            std::filesystem::copy_file(m_Directory / "assets/textures/Checkerboard.png", texture);
            const auto payload = texture.lexically_relative(m_Directory).generic_u8string();
            const auto decoded = ContentBrowserPath(payload.c_str(), static_cast<int>(payload.size() + 1));
            Check(decoded == texture.lexically_relative(m_Directory), "Portable content-browser payload lost Unicode path");
            Check(SceneHierarchyPanel::AssignSpriteTexture(player.GetComponent<SpriteRendererComponent>(),decoded),"Drag/drop assignment code failed");
            auto& authored=ScriptEngine::GetScriptFieldMap(player)["Speed"];
            authored.Field={ScriptFieldType::Float,"Speed"}; authored.SetValue<float>(4.5f);
            auto external=e.m_EditorScene->CreateEntityWithUUID(902,"External texture");
            auto& externalSprite=external.AddComponent<SpriteRendererComponent>();
            Check(SceneHierarchyPanel::AssignSpriteTexture(externalSprite,m_Directory/"assets/textures/Checkerboard.png"),"External assignment failed");
            e.m_SceneHierarchyPanel.SetSelectedEntity(player);
            e.OnDuplicateEntity();
            auto duplicate = e.m_SceneHierarchyPanel.GetSelectedEntity();
            Check(duplicate && duplicate.GetUUID() != player.GetUUID(), "Editor duplication failed");
            e.m_EditorScene->DestroyEntity(duplicate);
            Check(!e.m_SceneHierarchyPanel.GetSelectedEntity(),"Destroyed selection remained valid");
            e.m_HoveredEntity=duplicate;
            Check(!e.m_HoveredEntity,"Destroyed hovered entity remained valid");
            e.m_SceneHierarchyPanel.SetSelectedEntity(player);
            e.m_EditorScenePath = m_Directory / "AuthoringProject/Assets/Scenes" / std::filesystem::u8path(u8"workflow-é-🚀.hazel");
            Check(e.SaveScene(),"Editor scene save reported failure");
            Project::GetActive()->GetConfig().StartScene=Project::MakeAssetReference(Project::GetAssetDirectory(),e.m_EditorScenePath);
            Check(e.SaveProject(),"Editor project save reported failure");
            const auto saved=Read(e.m_EditorScenePath);
            Check(saved.find(std::string(u8"Textures/texture é 🚀.png"))!=std::string::npos &&
                  saved.find("AuthoringProject/Assets/Textures")==std::string::npos,"Project texture was not asset-root relative");
            Check(saved.find((m_Directory/"assets/textures/Checkerboard.png").generic_u8string())!=std::string::npos,
                  "External absolute reference was discarded");
            const auto python=Toolchain::DiscoverPython();
            auto& a=*e.m_Authoring;ToolRequest probe{python.Executable,{},e.m_ProjectPath,{},"Minimized completion"};
            probe.Generation=a.m_ProjectGeneration;
            Check(a.m_Tools.Start(std::move(probe)),"Minimized completion fixture did not start");
            // Start the polling deadline at the first idle/minimized tick, after
            // this frame's intentional cold preview/font work has completed.
            m_MinimizedStart={};
            WindowResizeEvent minimized(0,0);Application::Get().OnEvent(minimized);
            Application::Get().SubmitToMainThread([this]{CheckMinimizedCompletion();});
            break;
        }
        case 4: {
            auto* console=ImGui::FindWindowByName("Console");
            Check(console&&console->Active&&console->DockId==ImGui::FindWindowByName("Stats")->DockId,
                  "Console lost legacy Output docking settings");
            auto file = e.m_EditorScenePath; e.NewScene(); Check(e.OpenScene(file),"OpenScene reported failure");
            auto player = e.m_EditorScene->GetEntityByUUID(901);
            Check(player && player.GetComponent<SpriteRendererComponent>().Resolved.Data->Texture->IsLoaded(), "Editor save/reopen/texture failed");
            e.m_SceneHierarchyPanel.SetSelectedEntity(player);
            KeyPressedEvent event(Key::W); e.OnKeyPressed(event);
            Check(e.m_GizmoType == -1, "Unfocused native key event bypassed ImGui shortcut ownership");
            e.m_ShowPhysicsColliders = true;
            // Original upstream Windows separators remain readable on Linux too.
            e.m_HoveredEntity=player;
            Check(e.OpenScene(m_Directory/"AuthoringProject/Assets/Scenes/Example.hazel"),"Legacy Windows-separated texture reference failed");
            Check(!e.m_HoveredEntity && !e.m_SceneHierarchyPanel.SetSelectedEntity(player),"OpenScene retained retired observations");
            Check(e.OpenScene(file),"Authored scene reopen failed");
            const auto focused=ImGui::GetCurrentContext()->NavWindow;
            FailureChecks();
            Check(ImGui::GetCurrentContext()->NavWindow==focused,"Authoring failure stole keyboard focus");
            ImGui::SetWindowFocus("Viewport");
            // Deliver the fixture's paired release/press in one frame. Production
            // keeps ImGui's normal event trickling; there is no timing/click driver.
            m_Trickle=ImGui::GetIO().ConfigInputTrickleEventQueue;
            ImGui::GetIO().ConfigInputTrickleEventQueue=false;
            ImGui::GetIO().AddKeyEvent(ImGuiKey_W,true);
            break;
        }
        case 5: {
            KeyPressedEvent event(Key::E); e.OnKeyPressed(event);
            Check(e.m_GizmoType == ImGuizmo::TRANSLATE, "Native key event bypassed focused commands");
            ImGui::SetWindowFocus("Viewport");
            ImGui::GetIO().AddKeyEvent(ImGuiKey_W,false);
            ImGui::GetIO().AddKeyEvent(ImGuiKey_E,true);
            break;
        }
        case 6: {
            KeyPressedEvent event(Key::R); e.OnKeyPressed(event);
            if(e.m_GizmoType!=ImGuizmo::ROTATE)
                std::cerr<<"Shortcut evidence: gizmo="<<e.m_GizmoType<<" viewport="<<e.m_ViewportFocused
                         <<" text="<<ImGui::GetIO().WantTextInput<<" active="<<ImGui::IsAnyItemActive()
                         <<" E="<<ImGui::IsKeyPressed(ImGuiKey_E,false)<<" ctrl="<<ImGui::GetIO().KeyCtrl
                         <<" popup="<<ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId)
                         <<" gizmoUsing="<<ImGuizmo::IsUsing()<<"\n";
            Check(e.m_GizmoType == ImGuizmo::ROTATE, "Focused ImGui E did not select rotation");
            auto& io=ImGui::GetIO();
            e.m_GizmoType=ImGuizmo::SCALE;
            const bool textInput=io.WantTextInput;io.WantTextInput=true;
            e.m_Authoring->Shortcuts();
            Check(e.m_GizmoType==ImGuizmo::SCALE,"Text input allowed an editor shortcut");
            io.WantTextInput=textInput;
            ImGui::SetWindowFocus("Console");e.m_ViewportFocused=true;
            e.m_Authoring->Shortcuts();
            Check(e.m_GizmoType==ImGuizmo::SCALE,"Stale viewport observation bypassed current panel focus");
            ImGui::SetWindowFocus("Viewport");e.m_ViewportFocused=false;
            e.m_Authoring->Shortcuts();
            Check(e.m_GizmoType==ImGuizmo::ROTATE,"Current viewport focus was ignored");
            e.m_GizmoType=ImGuizmo::SCALE;e.m_ViewportFocused=true;
            io.ConfigInputTrickleEventQueue=m_Trickle;
            io.AddKeyEvent(ImGuiKey_E,false);
            auto authored=e.m_EditorScene->GetEntityByUUID(901); e.m_HoveredEntity=authored;
            Check(e.m_Authoring->InvokeRuntime(AuthoringPanel::RuntimeAction::Play),"Runtime toolbar Play failed"); Check(e.m_ActiveScene != e.m_EditorScene && e.m_ActiveScene->IsRunning(), "Editor play failed");
            Check(!e.m_HoveredEntity && !e.m_SceneHierarchyPanel.SetSelectedEntity(authored),"Play retained editor observations");
            Check(!e.m_Authoring->InvokeRuntime(AuthoringPanel::RuntimeAction::Step),"Unpaused toolbar Step was allowed");
            Check(e.m_Authoring->InvokeRuntime(AuthoringPanel::RuntimeAction::TogglePause),"Runtime toolbar Pause failed");
            break;
        }
        case 7:
            Check(ScriptEngine::GetEntityScriptInstance(901)->GetFieldValue<float>("Time") == 0, "Paused editor advanced scripts");
            Check(e.m_Authoring->InvokeRuntime(AuthoringPanel::RuntimeAction::Step),"Runtime toolbar Step failed"); break;
        case 8:
            Check(ScriptEngine::GetEntityScriptInstance(901)->GetFieldValue<float>("Time") > 0, "Editor single-step failed");
            {
                auto instance=ScriptEngine::GetEntityScriptInstance(901); instance->SetFieldValue<float>("Speed",88);
                Check(e.ReloadScripts(),"Editor valid reload failed");
                Check(ScriptEngine::GetEntityScriptInstance(901)->GetFieldValue<float>("Speed")==88,"Editor reload lost live fields");
                Check(ScriptEngine::GetScriptFieldMap(e.m_EditorScene->GetEntityByUUID(901)).at("Speed").GetValue<float>()==4.5f,"Reload mutated editor defaults");
                FailureChecks();
                e.m_HoveredEntity=e.m_ActiveScene->GetEntityByUUID(901);
                Check(e.SaveScene(),"Save while playing failed"); e.OnSceneStop();
                Check(!e.m_HoveredEntity,"Stop retained runtime hover");
                e.OnScenePlay();
                Check(ScriptEngine::GetEntityScriptInstance(901)->GetFieldValue<float>("Speed")==4.5f,"New Play inherited prior live fields");
                e.OnSceneStop();
            }
            Check(e.m_ActiveScene == e.m_EditorScene && !e.m_ActiveScene->IsRunning(), "Editor stop did not restore editor scene");
            e.m_HoveredEntity=e.m_EditorScene->GetEntityByUUID(901);
            {
                const auto saved=e.m_Authoring->m_SceneHistory.SavedAuthored();
                e.m_EditorScene->GetEntityByUUID(901).GetComponent<TagComponent>().Tag="Unsaved simulation edit";
                Check(e.m_Authoring->InvokeRuntime(AuthoringPanel::RuntimeAction::Simulate),"Runtime toolbar Simulate failed");
                Check(e.m_Authoring->m_SceneHistory.SavedAuthored()==saved && saved!=SceneSerializer(e.m_EditorScene).CaptureAuthoredState(),"Simulation incorrectly marked unsaved authoring as saved");
            }
            Check(!e.m_HoveredEntity,"Simulate retained editor hover"); break;
        case 9:
            Check(e.m_ActiveScene != e.m_EditorScene && e.m_ActiveScene->GetEntityByUUID(901).GetComponent<Rigidbody2DComponent>().RuntimeBody, "Editor simulation failed");
            Check(e.m_Authoring->InvokeRuntime(AuthoringPanel::RuntimeAction::Stop),"Runtime toolbar Stop failed"); e.OnScenePlay(); e.OnSceneStop();
            e.OnScenePlay();
            {
                auto retired=e.m_ActiveScene; auto instance=ScriptEngine::GetEntityScriptInstance(901);
                e.m_HoveredEntity=retired->GetEntityByUUID(901);
                Check(e.OpenProject(e.m_ProjectPath),"Editor project reopen reported failure");
                Check(!retired->IsRunning() && !instance->IsValid() && !e.m_HoveredEntity,
                      "Project replacement retained runtime/borrowed owners");
            }
            Check(e.m_ContentBrowserPanel && ScriptEngine::IsInitialized(), "Editor project reopen failed");
            {
                const auto relocated=m_Directory/std::filesystem::u8path(u8"Relocated Project é 🚀");
                std::filesystem::copy(m_Directory/"AuthoringProject",relocated,std::filesystem::copy_options::recursive);
                const auto original=m_Directory/"AuthoringProject";
                const auto parked=m_Directory/"Parked original";
                // Windows cannot rename the watched project's ancestor directory while its watcher is active.
                // Switch to the copy (joining the old watcher), then make the original unavailable and reopen.
                Check(e.OpenProject(relocated/"Authoring.hproj"),"Copied project initial open failed");
                std::filesystem::rename(original,parked); // Prevent silently resolving against the original project.
                Check(e.OpenProject(relocated/"Authoring.hproj"),"Relocated project open failed");
                auto texture=e.m_EditorScene->GetEntityByUUID(901).GetComponent<SpriteRendererComponent>().Resolved.Data->Texture;
                // The asset cache canonicalizes resource paths. Windows temporary
                // directories may arrive as 8.3 aliases; compare file identity.
                const auto expected=relocated/"Assets/Textures"/std::filesystem::u8path(u8"texture é 🚀.png");
                Check(texture && texture->IsLoaded() && std::filesystem::equivalent(std::filesystem::u8path(texture->GetPath()),expected),"Relocation used original asset root");
                Check(e.m_EditorScene->GetEntityByUUID(902).GetComponent<SpriteRendererComponent>().Resolved.Data->Texture->IsLoaded(),"Relocation discarded external reference");
                std::filesystem::rename(parked,original);
            }
            break;
        case 10:
            Check(EditorGraphicsValid(), "Editor/gizmo/panels native graphics error");
            e.m_Authoring->SelectAsset(Project::GetAssetDirectory()/std::filesystem::u8path(u8"Prefabs/é independent.hprefab"));
            break;
        case 11: {
            auto* inspector=ImGui::FindWindowByName("Prefab Inspector");
            Check(inspector && inspector->Active,"Prefab asset did not open its ImGui inspector");
            e.m_Authoring->Guard(OperationIntent::ClosePrefab,[&e]{e.m_Authoring->ClosePrefab();return true;});
            Check(!e.m_Authoring->m_PrefabScene,"Clean prefab Close retained document");
            break;
        }
        case 14: {

            Check(!ImGui::FindWindowByName("Prefab Inspector")->Active,"Clean prefab Close did not release its inspector safely");
            const auto root=Project::GetAssetDirectory();
            SpriteSheetDocument document(Project::GetActive()->GetAssets());
            document.Create(std::filesystem::u8path(u8"Textures/texture é 🚀.png"),"Textures/inspector.hsprites");
            auto& sheet=document.Draft();
            sheet.Regions.push_back({sheet.NewID(),"Preview",{0,0,sheet.Sampling.Width,sheet.Sampling.Height},{.5f,1}});
            sheet.Clips.push_back({sheet.NewID(true),"Hold",true,{{sheet.Regions[0].ID,.2}}});
            document.Changed();document.Save();
            e.m_Authoring->SelectAsset(root/"Textures/inspector.hsprites");
            break;
        }
        case 15: {
            auto* panel=ImGui::FindWindowByName("Sprite Sheet: inspector.hsprites###Sprite Sheet");
            Check(panel && panel->Active,"Sprite asset did not open its dockable authoring panel");
            if(std::getenv("HAZEL_EDITOR_CAPTURE")) {
                // Capture fixtures use viewport-relative coordinates: a hidden native
                // window can still have a nonzero desktop position. Keep its canvas
                // inside the deliberately smaller framebuffer, without changing layouts.
                const auto origin=ImGui::GetMainViewport()->Pos;
                ImGui::SetWindowPos(panel,{origin.x+10,origin.y+70});
                ImGui::SetWindowSize(panel,{std::getenv("HAZEL_CONSOLE_CAPTURE")?680.f:900.f,550});
                if(std::getenv("HAZEL_CONSOLE_CAPTURE")) {
                    // Optional production Console capture in isolated fixture layouts.
                    ImGui::DockBuilderDockWindow("Console",0);
                    auto* console=ImGui::FindWindowByName("Console");
                    ImGui::SetWindowPos(console,{origin.x+710,origin.y+50});
                    ImGui::SetWindowSize(console,{300,560});
                    ImGui::GetIO().FontGlobalScale=1.25f;
                }
            }
            auto sheet=Project::GetActive()->GetAssets()->Sheet("Textures/inspector.hsprites");
            e.m_SceneHierarchyPanel.SetSelectedEntity(e.m_EditorScene->GetEntityByUUID(901));
            UsabilityChecks();
            e.m_Authoring->m_Sprites.AssignSprite({"Textures/inspector.hsprites",sheet->Regions[0].ID},e.m_Authoring->AssignmentTarget());
            e.m_Authoring->m_Sprites.AssignClip({"Textures/inspector.hsprites",sheet->Clips[0].ID},e.m_Authoring->AssignmentTarget());
            break;
        }
        case 16:
            Check(e.m_EditorScene->GetEntityByUUID(901).HasComponent<SpriteAnimationComponent>() && e.m_EditorScene->RenderedSprite(e.m_EditorScene->GetEntityByUUID(901)),"Sheet assignment did not resolve scene animation");
            Check(EditorGraphicsValid(),"Sprite authoring panel native graphics error");
            e.m_Authoring->m_Sprites.m_Selected=e.m_Authoring->m_Sprites.m_Document->Draft().Regions.front().ID;
            e.m_Authoring->m_Sprites.m_SelectedClip=e.m_Authoring->m_Sprites.m_Document->Draft().Clips.front().ID;
            m_PreviewBeforeReload=e.m_Authoring->m_Sprites.m_Texture;
            Project::GetActive()->GetAssets()->Reload("Textures/inspector.hsprites");
            break;
        case 17: {
            // The visible authoring canvas must follow the same explicit cache
            // invalidation as scene resolution, even when sampling is unchanged.
            auto* sprite=e.m_EditorScene->RenderedSprite(e.m_EditorScene->GetEntityByUUID(901));
            Check(sprite && sprite->Texture,"Reloaded editor sprite missing");
            auto& panel=e.m_Authoring->m_Sprites;const auto& sheet=panel.m_Document->Draft();auto previewSpec=sheet.Sampling;previewSpec.Encoding=TextureEncoding::Linear;
            const auto preview=Project::GetActive()->GetAssets()->Texture(sheet.Texture,previewSpec);
            Check(panel.m_Texture==preview && panel.m_Texture!=m_PreviewBeforeReload && panel.m_Texture!=sprite->Texture && sprite->Texture->GetSpecification().Encoding==TextureEncoding::SRGB,"Editor preview reload/encoding identity did not follow its separate ImGui sampling contract");
            const auto texture=reinterpret_cast<ImTextureID>(preview->GetEditorTexture().Handle);
            // A supported detached sprite panel owns separate finalized draw data.
            // Its texture must be visible in that panel's viewport, not necessarily main.
            auto* previewWindow=ImGui::FindWindowByName("Sprite Sheet: inspector.hsprites###Sprite Sheet");
            Check(previewWindow && previewWindow->Active,"Reloaded sprite panel is not active");
            bool visible=false;auto* draw=previewWindow->Viewport->DrawData;
            for(int list=0;draw && list<draw->CmdListsCount;++list)
                for(const auto& command:draw->CmdLists[list]->CmdBuffer)
                    if(command.TextureId==texture)visible=true;
            if(!visible) {
                const auto* window=ImGui::FindWindowByName("Sprite Sheet: inspector.hsprites###Sprite Sheet");
                std::cerr<<"Sprite preview draw evidence: expected texture="<<texture<<" main="<<ImGui::GetMainViewport()->ID;
                if(window)std::cerr<<" panel viewport="<<window->Viewport->ID<<" pos="<<window->Pos.x<<','<<window->Pos.y<<" size="<<window->Size.x<<','<<window->Size.y<<" hidden="<<window->Hidden<<" collapsed="<<window->Collapsed;
                std::cerr<<'\n';
                for(const auto* viewport:ImGui::GetPlatformIO().Viewports) {
                    const auto* data=viewport->DrawData;bool found=false;
                    for(int list=0;data && list<data->CmdListsCount;++list)
                        for(const auto& command:data->CmdLists[list]->CmdBuffer)found|=command.TextureId==texture;
                    std::cerr<<"Viewport "<<viewport->ID<<" draw lists="<<(data?data->CmdListsCount:0)<<" expected texture present="<<found<<'\n';
                }
            }
            Check(visible,"Sprite preview retained a stale texture after asset reload");
            m_ImportPhase=1;break;
        }
        }
    }
private:
#ifdef HZ_PLATFORM_MACOS
    std::shared_ptr<MetalEditorCapture> m_NativeCapture;
    std::vector<std::shared_ptr<MetalEditorCapture>> m_CloseCaptures;
    std::map<std::string,std::shared_ptr<MetalEditorCapture>> m_BrowserCaptures;
    std::map<std::string,unsigned> m_BrowserCaptureViewports;
#endif
    unsigned m_CaptureTicks=0;
    std::string m_CaptureAuthored;
    bool BeginNativeCapture() {
#ifdef HZ_PLATFORM_MACOS
        if(MetalEditorTest() && std::getenv("HAZEL_EDITOR_CAPTURE")) {
            const char* reference=std::getenv("HAZEL_RENDERING_REFERENCE_PROJECT");Check(reference,"Native capture requires the existing committed reference snapshot");
            m_Editor.m_Console->Clear();
            Check(m_Editor.OpenProject(std::filesystem::u8path(reference).parent_path()/"RenderingReference-IBLQuality-Photo.hproj"),"Native authored PBR capture project transition failed");
            m_Editor.m_Authoring->m_Console.Visible=false;m_Editor.m_Authoring->m_ShowSceneSettings=false;
            auto meshes=m_Editor.m_EditorScene->GetAllEntitiesWith<MeshRendererComponent>();
            if(!meshes.empty())m_Editor.m_SceneHierarchyPanel.SetSelectedEntity({*meshes.begin(),m_Editor.m_EditorScene.get()});
            m_Editor.m_GizmoType=ImGuizmo::TRANSLATE;
            m_CaptureAuthored=SceneSerializer(m_Editor.m_EditorScene).SerializeText();m_CaptureTicks=1;
            return true;
        }
#endif
        return false;
    }
    Ref<Framebuffer> m_NativeFontPreview;
    struct EditorPick { Ref<Framebuffer> Target; int X,Y,ID; };
    std::vector<EditorPick> m_EditorPicks;
    void VerifyEditorPicks() {
        for(const auto& pick:m_EditorPicks) {
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
            while(pick.Target->ReadEditorEntity(pick.X,pick.Y)!=pick.ID) {
                if(std::chrono::steady_clock::now()>=deadline) {
                    std::cerr<<"Preview ID expected="<<pick.ID<<" actual="<<pick.Target->ReadEditorEntity(pick.X,pick.Y)<<" flipped="<<pick.Target->ReadEditorEntity(pick.X,int(pick.Target->GetSpecification().Height)-1-pick.Y)<<" xy="<<pick.X<<','<<pick.Y<<'\n';
                    throw std::runtime_error("Native completed preview IDs disagree with authored geometry");
                }
                std::this_thread::yield();
            }
        }
        m_EditorPicks.clear();
        if(m_NativeFontPreview){bool glyph=false;const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);while(!glyph&&std::chrono::steady_clock::now()<deadline)for(int y=0;y<96&&!glyph;y+=2)for(int x=0;x<160&&!glyph;x+=2)glyph=m_NativeFontPreview->ReadEditorEntity(x,y)==0;Check(glyph,"Native Metal family preview contains no actual glyph IDs");m_NativeFontPreview.reset();}
    }
    void RuntimePaint(const Ref<Scene>& scene,float ts) {
        if(!MetalEditorTest()){scene->OnUpdateRuntime(ts);return;}
        FramebufferSpecification spec;spec.Width=640;spec.Height=480;spec.Attachments={FramebufferTextureFormat::RGBA16F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::Depth};
        auto target=EditorTestTarget(spec);target->Bind();target->ClearEditor({0,0,0,1});scene->OnUpdateRuntime(ts,nullptr,target);target->Unbind();CompleteEditorTarget(target);
    }
    void EditorPaint(const Ref<Scene>& scene,NavigationCamera& camera) {
        if(!MetalEditorTest()){scene->OnUpdateEditor(0,camera);return;}
        FramebufferSpecification spec;spec.Width=640;spec.Height=480;spec.Attachments={FramebufferTextureFormat::RGBA16F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::Depth};
        auto target=EditorTestTarget(spec);target->Bind();target->ClearEditor({0,0,0,1});scene->OnUpdateEditor(0,camera,nullptr,target);target->Unbind();CompleteEditorTarget(target);
    }
    void CheckMinimizedCompletion() {
        if(m_MinimizedStart==std::chrono::steady_clock::time_point{})m_MinimizedStart=std::chrono::steady_clock::now();
        Check(m_Frame==3,"Editor rendering/scene updates continued while minimized");
        auto& a=*m_Editor.m_Authoring;
        if(a.m_Tools.Busy()) {
            Check(std::chrono::steady_clock::now()-m_MinimizedStart<std::chrono::seconds(5),
                  "Minimized window prevented tool completion polling");
            // A delayed real configure event may restore the hidden capture window.
            // Reassert this fixture's minimized state before Application considers
            // rendering/updating; keep the no-advance and completion assertions.
            WindowResizeEvent minimized(0,0);Application::Get().OnEvent(minimized);
            Application::Get().SubmitToMainThread([this]{CheckMinimizedCompletion();});return;
        }
        Check(a.m_Report.Success&&a.m_Report.Request.Label=="Minimized completion",
              "Minimized completion did not apply its main-thread report");
        WindowResizeEvent restored(Application::Get().GetWindow().GetWidth(),Application::Get().GetWindow().GetHeight());
        Application::Get().OnEvent(restored);
        std::cout<<"PASS: main-thread Console/tool polling continues while minimized without advancing scene/render frames\n";
    }
    bool FocusWorkflowWindow(ImGuiWindow* window) {
        if(ImGui::GetCurrentContext()->NavWindow==window)return true;
        ImGui::FocusWindow(window);
        return false; // Allow the detached viewport/focus transition before activation.
    }
    bool ActivateWorkflowItem(ImGuiWindow* window, ImGuiID id) {
        if(window->Hidden || window->SkipItems)return false;
        // Explicit keyboard-navigation focus keeps the requested real widget alive
        // through clipping and detached-window focus changes until its activation frame.
        ImGui::FocusWindow(window);
        auto& context=*ImGui::GetCurrentContext();
        context.NavInitRequest=false;context.NavInitResultId=0;
        ImGui::SetNavID(id,ImGuiNavLayer_Main,window->NavRootFocusScopeId,ImRect(0,0,0,0));
        m_ActivatedToolReport=m_Editor.m_Authoring->m_Report.Operation;
        ImGui::ActivateItem(id);m_ImportWait=2;
        return true;
    }
    bool ActivateWorkflowProperty(ImGuiWindow* window, ImGuiID tableID) {
        auto* table=WorkflowPropertyRow(window,tableID);
        Check(table && table->LastFrameActive==ImGui::GetFrameCount(),"Native property row was not laid out: phase="+std::to_string(m_ImportPhase)+" window="+window->Name);
        const auto scroll=ImGui::ScrollToRectEx(window,table->OuterRect,ImGuiScrollFlags_KeepVisibleEdgeY);
        if(std::abs(scroll.y)>1.0f)return false;
        return ActivateWorkflowItem(window,ImHashStr("##value",0,tableID));
    }
    bool DrawBackendSettingsCapture() {
        const auto mode=FileSystem::GetEnvironmentPath("HAZEL_BACKEND_CAPTURE").generic_u8string();
        if(mode.empty())return false;
        static bool sized=false;
        if(!sized){glfwSetWindowSize(static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow()),1280,1100);sized=true;return true;}
        m_Editor.m_ActionError.clear();ImGui::ClosePopupsOverWindow(nullptr,false);
        ImGui::GetIO().FontGlobalScale=1.0f;
        const auto origin=ImGui::GetMainViewport()->Pos;
        ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
        ImGui::SetNextWindowPos({origin.x+10,origin.y+40});ImGui::SetNextWindowSize({1260,1050});
        ImGui::Begin("Project Settings - Rendering",nullptr,ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoDocking);
        ImGui::GetStateStorage()->SetInt(ImGui::GetID("Runtime rendering"),1);
        m_Editor.m_Authoring->ProjectRendering();ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());ImGui::End();
        return true;
    }
    #include "EditorSpriteAuthoringChecks.h"
    #include "EditorSpriteGraphChecks.h"
    #include "EditorSkeletalGraphChecks.h"
    #include "EditorStateLaneChecks.h"
    #include "EditorRuleChecks.h"
    #include "EditorFootChecks.h"
    #include "EditorPoseGraphChecks.h"
    #include "EditorCapsuleCourseChecks.h"
    #include "EditorCharacterCourseChecks.h"
    #include "EditorReachMarkerChecks.h"
    #include "EditorBrowserPresentationChecks.h"
    #include "EditorBuildSettingsChecks.h"
#ifdef HZ_PLATFORM_MACOS
    #include "EditorBrandingChecks.h"
    #include "EditorRefinementChecks.h"
    #include "EditorRelocationChecks.h"
    #include "EditorSurveyorChecks.h"
#endif
    #include "EditorSetupWorkflowChecks.h"
#ifdef HZ_PLATFORM_MACOS
    #include "EditorReadinessChecks.h"
#endif
public:
    void UseInstalledSetup() { m_InstalledSetup = true; }
private:
    bool m_InstalledSetup = false;
public:
    void OnImGuiRender() override {
        if (std::getenv("HAZEL_TEST_SCRIPT_FAULT")) return;
#ifdef HZ_PLATFORM_MACOS
        if (m_CloseFixture && std::getenv("HAZEL_TEST_RENDER_STUDIO")) { StudioWorkflow(); return; }
        if (m_CloseFixture && std::getenv("HAZEL_TEST_PATH_VIEW")) {
            if (m_ImportPhase==2 && std::getenv("HAZEL_EDITOR_CAPTURE") && !m_NativeCapture)
                m_NativeCapture=static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting();
            return;
        }
#endif
        if (m_InstalledSetup) {
#ifdef HZ_PLATFORM_MACOS
            if (std::getenv("HAZEL_TEST_READINESS")) { ReadinessWorkflow(); return; }
            if (std::getenv("HAZEL_TEST_BUILD_SETTINGS")) { BuildSettingsWorkflow(); return; }
            if (std::getenv("HAZEL_TEST_REFINEMENT")) { RefinementWorkflow(); return; }
            if (std::getenv("HAZEL_TEST_BRANDING")) { BrandingWorkflow(); return; }
            if (std::getenv("HAZEL_TEST_ASSET_RELOCATION")) { RelocationWorkflow(); return; }
            if (std::getenv("HAZEL_TEST_SURVEYOR")) { SurveyorWorkflow(); return; }
#endif
            if (std::getenv("HAZEL_TEST_REACH_MARKERS")) ReachMarkerWorkflow();
            else if (std::getenv("HAZEL_TEST_CHARACTER_ROOT_PREVIEW")) CharacterRootPreviewWorkflow();
            else if (std::getenv("HAZEL_TEST_CHARACTER_COURSE")) CharacterCourseWorkflow();
            else if (std::getenv("HAZEL_TEST_CAPSULE_COURSE")) CapsuleCourseWorkflow();
            else if (std::getenv("HAZEL_TEST_POSE_WORKSPACE")) PoseGraphWorkflow();
            else if (std::getenv("HAZEL_TEST_ED01_BLEND")) BlendSpaceWorkflow();
            else if (std::getenv("HAZEL_TEST_SKELETAL_EDITOR")) SkeletalGraphWorkflow();
            else if (std::getenv("HAZEL_TEST_GRAPH_EXPORT")) InstalledGraphExport();
            else InstalledSetupWorkflow();
            return;
        }
        if (!m_SwitchProject.empty()) return;
        if (m_CloseFixture && std::getenv("HAZEL_TEST_BROWSER_JOURNEY")) { BrowserJourney(); return; }
        if (m_CloseFixture && std::getenv("HAZEL_TEST_BROWSER_PRESENTATION")) { BrowserPresentation(); return; }
        if (m_CloseFixture && std::getenv("HAZEL_TEST_SPRITE_GRAPH")) { SpriteGraphWorkflow(); return; }
        if (m_CloseFixture && std::getenv("HAZEL_TEST_SPRITE_AUTHORING")) { SpriteAuthoringWorkflow(); return; }
#ifdef HZ_PLATFORM_MACOS
        if (m_CloseFixture && !std::getenv("HAZEL_TEST_ASSET_BROWSER") && (!m_CloseRelaunch || std::getenv("HAZEL_TEST_GALLERY")) && MetalEditorTest() && std::getenv("HAZEL_EDITOR_RECORD") &&
            m_CloseCaptures.size() < (std::getenv("HAZEL_TEST_GALLERY") ? 100u : 36u) && (m_CloseCaptures.empty() || m_CloseCaptures.back()->Completed))
        {
            auto capture = static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting();
            if (!m_NativeCapture && m_CloseCycle == 1 && m_CloseInput == 1)
                m_NativeCapture = capture;
            m_CloseCaptures.push_back(std::move(capture));
        }
        if(m_CaptureTicks==10 && std::getenv("HAZEL_EDITOR_CAPTURE") && MetalEditorTest() && !m_NativeCapture)
            m_NativeCapture=static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEditorFrameForTesting();
#endif
        if (m_CloseFixture && std::getenv("HAZEL_TEST_ASSET_BROWSER")) { AssetBrowserWorkflow(); return; }
        if (m_CloseFixture && std::getenv("HAZEL_TEST_GALLERY")) { GalleryWorkflow(); return; }
        if(m_CaptureTicks) { DrawBackendSettingsCapture(); return; }
        if(m_ImportPhase){DrawImportWorkflow();return;}
        if(m_Frame==7) {
            auto& editor=m_Editor;auto* viewport=ImGui::FindWindowByName("Viewport");
            Check(viewport&&(viewport->Flags&ImGuiWindowFlags_NoNavInputs),"Play viewport let ImGui compete for UI navigation keys");
            auto authored=SceneSerializer(editor.m_EditorScene).CaptureAuthoredState();
            auto bindings=GameUI::SerializeBindings(editor.m_RuntimeSession.GetUIBindings());
            auto* focus=ImGui::GetCurrentContext()->NavWindow;bool shown=editor.m_ShowUIDebugger;editor.m_ShowUIDebugger=true;
            ImGui::Begin("Runtime UI Debugger");ImGui::GetStateStorage()->SetInt(ImGui::GetID("Effective bindings / Play override"),1);ImGui::End();
            editor.UI_Debugger();editor.m_ShowUIDebugger=shown;ImGui::FocusWindow(focus);
            Check(GameUI::SerializeBindings(editor.m_RuntimeSession.GetUIBindings())==bindings&&SceneSerializer(editor.m_EditorScene).CaptureAuthoredState()==authored,"Play binding diagnostics modified effective input or authoring state");
            std::cout<<"PASS: actual Play binding debugger / host gating and ImGui viewport navigation isolation\n";
        }
        if(m_Frame==3) {
            {
                auto document = CreateRef<Scene>();
                auto box = document->CreateEntity("Small dynamic box");
                auto& body = box.AddComponent<StaticCollider3DComponent>();
                body.Motion = BodyMotion3D::Dynamic;
                body.HalfExtents = {.02f, .5f, .5f};
                SceneHierarchyPanel inspector(document);
                Check(inspector.SetSelectedEntity(box), "Could not inspect dynamic box");
                inspector.RestoreSections({{"Transform", false}, {"Collider 3D", true}});
                const auto before = SceneSerializer(document).CaptureAuthoredState();
                ImGui::SetNextWindowSize({420, 520});
                ImGui::Begin("Collider inspection", nullptr, ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoInputs);
                inspector.DrawAssetProperties(box);
                ImGui::End();
                Check(inspector.Sections().at("Collider 3D") &&
                      SceneSerializer(document).CaptureAuthoredState() == before &&
                      !AssessBody(body, glm::mat4(1.f)).empty(),
                      "Inspecting a dynamic box silently repaired its authored dimensions");
                body.HalfExtents.x = .05f;
                Check(AssessBody(body, glm::mat4(1.f)).empty(), "Explicit box repair was rejected");
                std::cout << "PASS: Collider Properties preserved an undersized box until explicit repair\n";
            }
            DrawContainerFixture();
            DrawUIScreenFixture();
            m_StylePanelFixture.Render(false);
            DrawFontFamilyFixture();
            ImGui::Begin("UI bindings qualification",nullptr,ImGuiWindowFlags_NoSavedSettings);
            m_Editor.m_Authoring->m_UIBindings.Draw();ImGui::End();
            auto scene=m_Editor.m_ActiveScene;scene->RefreshUI();
            auto before=SceneSerializer(scene,Project::GetAssetDirectory()).CaptureAuthoredState();
            auto generation=scene->GetUISnapshot().Generation;bool shown=m_Editor.m_ShowUIDebugger;
            auto previousFocus=ImGui::GetCurrentContext()->NavWindow;
            m_Editor.m_ShowUIDebugger=true;
            ImGui::SetNextWindowCollapsed(false,ImGuiCond_Always);
            ImGui::Begin("Runtime UI Debugger");
            ImGui::GetStateStorage()->SetInt(ImGui::GetID("Rendering costs"),1);ImGui::GetStateStorage()->SetInt(ImGui::GetID("Font resources"),1);ImGui::End();
            m_Editor.UI_Debugger();m_Editor.m_ShowUIDebugger=shown;
            ImGui::FocusWindow(previousFocus);
            GameUI::Action action;
            Check(scene->GetUISnapshot().Generation==generation&&SceneSerializer(scene,Project::GetAssetDirectory()).CaptureAuthoredState()==before&&!scene->ConsumeUIAction(0,action),"Debugger changed authoring/generation or dispatched actions");
        }
        if(m_Frame==13)NativeFoundationSettingsUI();
        if(m_Frame!=13&&!(m_Frame==16&&std::getenv("HAZEL_EDITOR_CAPTURE")&&!std::getenv("HAZEL_CONSOLE_CAPTURE")))return;
        if(DrawBackendSettingsCapture())return;
        if(std::getenv("HAZEL_HIERARCHY_CAPTURE")) {
            m_Editor.m_ActionError.clear();ImGui::ClosePopupsOverWindow(nullptr,false);
            if(!m_HierarchyCapture) {
                m_HierarchyCapture=CreateRef<Scene>();auto root=m_HierarchyCapture->CreateEntity("Lantern rig");root.GetComponent<TransformComponent>().Translation={3,2,0};
                auto child=m_HierarchyCapture->CreateEntity("Lantern");child.GetComponent<TransformComponent>().Translation={1,0,0};child.AddComponent<SpriteRendererComponent>();
                auto leaf=m_HierarchyCapture->CreateEntity("Glow");m_HierarchyCapture->Reparent(child,root,TransformPolicy::KeepLocal);m_HierarchyCapture->Reparent(leaf,child,TransformPolicy::KeepLocal);
                m_HierarchyCapturePanel.SetContext(m_HierarchyCapture);m_HierarchyCapturePanel.SetSelectedEntity(child);
            }
            const auto scale=ImGui::GetIO().FontGlobalScale;ImGui::GetIO().FontGlobalScale=1.25f;const auto origin=ImGui::GetMainViewport()->Pos;
            ImGui::SetNextWindowPos({origin.x+5,origin.y+50});ImGui::SetNextWindowSize({300,580});
            ImGui::Begin("Hierarchy layout contract",nullptr,ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoFocusOnAppearing);
            m_HierarchyCapturePanel.DrawHierarchy();ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());ImGui::End();
            ImGui::SetNextWindowPos({origin.x+310,origin.y+50});ImGui::SetNextWindowSize({330,580});
            ImGui::Begin("Local property layout",nullptr,ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoFocusOnAppearing);
            m_HierarchyCapturePanel.DrawAssetProperties(m_HierarchyCapturePanel.GetSelectedEntity());ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());ImGui::End();
            ImGui::SetNextWindowPos({origin.x+645,origin.y+50});ImGui::SetNextWindowSize({400,300});
            ImGui::Begin("Detached preview layout",nullptr,ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoFocusOnAppearing);
            auto& a=*m_Editor.m_Authoring;const auto priorScene=a.m_PrefabScene;const auto priorFramebuffer=a.m_PrefabPreview;const auto priorCamera=a.m_PrefabCamera;const auto priorFit=a.m_PrefabFit;
            a.m_PrefabScene=m_HierarchyCapture;a.m_PrefabFit=true;a.m_PrefabPreview=m_HierarchyPreviewCapture;
            ImGui::GetStateStorage()->SetInt(ImGui::GetID("Subtree preview"),1);a.PrefabPreview();
            Check(a.m_PrefabPreview && a.m_PrefabPreview->GetEditorTexture().Owner && EditorGraphicsValid(),"Actual detached subtree preview failed");
            auto selected=m_HierarchyCapturePanel.GetSelectedEntity();auto projected=a.m_PrefabCamera.GetViewProjection()*m_HierarchyCapture->GetWorldTransform(selected)*glm::vec4(0,0,0,1);projected/=projected.w;
            const auto spec=a.m_PrefabPreview->GetSpecification();
            if(MetalEditorTest())m_EditorPicks.push_back({a.m_PrefabPreview,int((projected.x+1)*.5f*spec.Width),int((projected.y+1)*.5f*spec.Height),int(uint32_t(selected))});
            else {a.m_PrefabPreview->Bind();Check(a.m_PrefabPreview->ReadPixel(1,int((projected.x+1)*.5f*spec.Width),int((projected.y+1)*.5f*spec.Height))==int(uint32_t(selected)),"Detached preview did not pick nested visual at world position");a.m_PrefabPreview->Unbind();}
            m_HierarchyPreviewCapture=a.m_PrefabPreview; // Retain texture until ImGui consumes this frame.
            a.m_PrefabScene=priorScene;a.m_PrefabPreview=priorFramebuffer;a.m_PrefabCamera=priorCamera;a.m_PrefabFit=priorFit;
            ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());ImGui::End();
            ImGui::GetIO().FontGlobalScale=scale;return;
        }
        if(std::getenv("HAZEL_RENDERING_CAPTURE")) {
            // Earlier failure assertions are complete; isolate presentation evidence from their modal.
            m_Editor.m_ActionError.clear();ImGui::ClosePopupsOverWindow(nullptr,false);
            const auto scale=ImGui::GetIO().FontGlobalScale;ImGui::GetIO().FontGlobalScale=1.25f;
            const auto origin=ImGui::GetMainViewport()->Pos;
            ImGui::SetNextWindowPos({origin.x+5,origin.y+50});ImGui::SetNextWindowSize({410,580});
            ImGui::Begin("Rendering layout contract",nullptr,ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoFocusOnAppearing);
            ImGui::GetStateStorage()->SetInt(ImGui::GetID("Runtime rendering"),1);
            ImGui::PushID("runtime-rendering");ImGui::GetStateStorage()->SetInt(ImGui::GetID("Advanced batching"),1);ImGui::PopID();
            m_Editor.m_Authoring->ProjectRendering();ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());ImGui::End();
            ImGui::SetNextWindowPos({origin.x+420,origin.y+50});ImGui::SetNextWindowSize({300,580});
            ImGui::Begin("Narrow graphics layout",nullptr,ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoFocusOnAppearing);
            ImGui::GetStateStorage()->SetInt(ImGui::GetID("Advanced editor diagnostics"),1);
            m_Editor.m_Authoring->EditorRendering();ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());ImGui::End();
            ImGui::GetIO().FontGlobalScale=scale;
            return;
        }
        ImGui::SetNextWindowSize({420,180});
        ImGui::Begin("Property layout contract",nullptr,ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing);
        {
            PropertyUI::Row row("first-appearance","Left label");
            Check(ImGui::GetContentRegionAvail().x>100,"Fresh property control column collapsed");
            float value=0;ImGui::InputFloat("##value",&value);
        }
        ImGui::End();
        const auto oldScale=ImGui::GetIO().FontGlobalScale;
        for(int narrow=0;narrow<2;++narrow) {
            ImGui::GetIO().FontGlobalScale=narrow?1.25f:1.f;
            ImGui::SetNextWindowSize(narrow?ImVec2(300,300):ImVec2(660,230));
            if(m_Frame==16) {
                const auto origin=ImGui::GetMainViewport()->Pos;
                ImGui::SetNextWindowPos(narrow?ImVec2(origin.x+715,origin.y+310):ImVec2(origin.x+25,origin.y+350));
            }
            ImGui::Begin(narrow?"Scaled narrow vectors":"Horizontal vectors",nullptr,
                         ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoFocusOnAppearing);
            float values[4]{12.5f,-3.f,90.f,1.f}, defaults[4]{0,0,0,1};
            const auto before=ImGui::GetCursorScreenPos().y;
            PropertyUI::Vector("vector","Owner defaults",values,4,.1f,defaults);
            const auto height=ImGui::GetCursorScreenPos().y-before;
            Check(height>ImGui::GetFrameHeight()*(narrow?2.f:.8f),"Scaled narrow vector fallback did not preserve readable rows");
            Check(ImGui::GetCurrentWindow()->DC.CursorMaxPos.x<=ImGui::GetWindowPos().x+ImGui::GetWindowSize().x+1,
                  "Vector controls overflowed the narrow property window");
            PropertyUI::Vector("unknown","C# defaults",values,4,.1f);
            ImGui::End();
        }
        ImGui::GetIO().FontGlobalScale=oldScale;
    }
    void UsabilityChecks() {
        auto& e=m_Editor;auto& a=*e.m_Authoring;auto& panel=a.m_Sprites;
        const auto target=a.AssignmentTarget();const auto scene=e.m_EditorScene;
        const auto before=SceneSerializer(scene).SerializeText();
        const auto sheetPath=Project::GetAssetDirectory()/"Textures/inspector.hsprites";
        const auto bytes=Read(sheetPath);auto& draft=panel.m_Document->Draft();
        const auto region=draft.Regions.front().ID;const auto width=draft.Regions.front().Rect.Width;
        draft.Regions.front().Rect.Width=0;panel.m_Document->Changed();
        Check(!panel.Assign(false,region)&&panel.Dirty()&&Read(sheetPath)==bytes&&SceneSerializer(scene).SerializeText()==before,"Failed Save Sheet and Assign mutated scene/draft/file");
        draft.Regions.front().Rect.Width=width;draft.Regions.front().Name="Accepted saved region";
        Check(panel.Assign(false,region)&&!panel.Dirty()&&std::get<SpriteReference>(scene->GetEntityByUUID(901).GetComponent<SpriteRendererComponent>().Source).Region==region,"Save Sheet and Assign did not save before applying identity");
        const auto after=SceneSerializer(scene).SerializeText();
        panel.AssignSprite({"Textures/inspector.hsprites",region},{target.Scene+1,target.Entity});
        panel.AssignSprite({"Textures/inspector.hsprites",region},{target.Scene,0});
        Check(SceneSerializer(scene).SerializeText()==after,"Stale/invalid assignment target mutated scene");
        draft.Regions.front().Name="Retained dirty region";panel.m_Document->Changed();
        const auto oldDoc=panel.m_Document.get();
        FileSystem::WriteFileAtomically(Project::GetAssetDirectory()/"Textures/future.hsprites",[](auto& out){out<<"SpriteSheetVersion: 99\n";});
        a.Guard(OperationIntent::OpenSheet,[&]{return panel.Open(Project::GetAssetDirectory()/"Textures/future.hsprites");});
        Check(a.m_Documents.Pending(),"Dirty sheet replacement skipped guard");
        a.m_ResolvingDocumentAction=true;
        Check(!a.m_Documents.Resolve(GuardChoice::Discard,a.Documents(),[&](const auto& doc){return a.SaveDocument(doc);}),"Invalid sheet Open succeeded");
        a.m_ResolvingDocumentAction=false;
        Check(panel.m_Document.get()==oldDoc&&panel.Dirty()&&draft.Regions.front().Name=="Retained dirty region"&&e.m_EditorScene==scene,"Failed Open discarded previous sheet/session draft");
        a.m_Documents.Resolve(GuardChoice::Cancel,a.Documents(),[&](const auto& doc){return a.SaveDocument(doc);});panel.m_Recovery=false;
        auto jobs=a.m_Tools.Start({m_Directory/"missing-python",{},e.m_ProjectPath,{},"Availability fixture"});
        Check(jobs&&a.m_Tools.Busy(),"Tool availability fixture did not start");
        const auto count=scene->GetAllEntitiesWith<IDComponent>().size();
        a.InstantiatePrefab(Project::GetAssetDirectory()/std::filesystem::u8path(u8"Prefabs/é independent.hprefab"));
        panel.AssignClip({"Textures/inspector.hsprites",draft.Clips.front().ID},target);
        a.CreatePrefab(scene->GetEntityByUUID(901));
        Check(scene->GetAllEntitiesWith<IDComponent>().size()==count&&!scene->GetEntityByUUID(901).HasComponent<SpriteAnimationComponent>()&&!a.m_CreatePrefab,"Tool job allowed callback/drag/drop mutation");
        Check(!e.SaveScene()&&!panel.Save()&&panel.Dirty(),"Tool job allowed protected input saves");
        ToolReport report;bool joined=false;
        for(int attempt=0;attempt<200;++attempt){if(a.m_Tools.Poll(report)){joined=true;break;}std::this_thread::sleep_for(std::chrono::milliseconds(10));}
        Check(joined&&!a.m_Tools.Busy(),"Tool availability fixture failed to join");
        a.m_ActiveDocument=EditorDocument::Sheet;
        Check(a.SaveActive()&&!panel.Dirty()&&draft.Regions.front().Name=="Retained dirty region","Active sheet Save did not retain accepted draft");
        a.SelectAsset(Project::GetAssetDirectory()/std::filesystem::u8path(u8"Prefabs/é independent.hprefab"));
        auto prefab=Prefab::GetEntity(a.m_PrefabScene);prefab.GetComponent<TagComponent>().Tag="Saved active prefab";
        const auto sheetBefore=panel.m_Document->Draft();
        const auto sceneName=scene->GetEntityByUUID(901).GetName();
        prefab.GetComponent<TagComponent>().Tag="Unsaved prefab preservation sentinel";
        scene->GetEntityByUUID(901).GetComponent<TagComponent>().Tag="Unsaved scene preservation sentinel";
        panel.m_Document->Draft().Regions.front().Name="Unsaved sheet preservation sentinel";panel.m_Document->Changed();
        const auto sceneDraft=a.SceneText();const auto prefabDraft=SceneSerializer(a.m_PrefabScene).SerializeAuthoredSnapshot();
        const auto sheetDraft=panel.CopyDraftText();const auto prefabOwner=a.m_PrefabScene;const auto sheetOwner=panel.m_Document.get();
        const auto portable=Project::GetActive()->GetRendererRequests();
        Check(a.SaveRenderingRequests(portable) && e.m_EditorScene==scene && a.m_PrefabScene==prefabOwner && panel.m_Document.get()==sheetOwner &&
              a.SceneText()==sceneDraft && SceneSerializer(a.m_PrefabScene).SerializeAuthoredSnapshot()==prefabDraft && panel.CopyDraftText()==sheetDraft && panel.Dirty(),
              "Renderer-only save lost any of the three document drafts");
        const auto invalidProject=m_Directory/"all-drafts-future.hproj";
        FileSystem::WriteFileAtomically(invalidProject,[](auto& out){out<<"Project: {Version: 99}\n";});
        a.Guard(OperationIntent::OpenProject,[&]{return e.OpenProject(invalidProject);});
        Check(a.m_Documents.Pending() && a.m_Documents.Affected().size()==3,"Project replacement did not guard all three dirty documents");
        const auto pendingBytes=Read(e.m_ProjectPath);
        Check(!a.SaveRenderingRequests(portable) && Read(e.m_ProjectPath)==pendingBytes,"Renderer save bypassed pending document operation");
        a.m_ResolvingDocumentAction=true;
        Check(!a.m_Documents.Resolve(GuardChoice::Discard,a.Documents(),[&](const auto& doc){return a.SaveDocument(doc);}),"Unsupported project unexpectedly opened");
        a.m_ResolvingDocumentAction=false;
        Check(e.m_EditorScene==scene && a.m_PrefabScene==prefabOwner && panel.m_Document.get()==sheetOwner &&
              a.SceneText()==sceneDraft && SceneSerializer(a.m_PrefabScene).SerializeAuthoredSnapshot()==prefabDraft && panel.CopyDraftText()==sheetDraft && panel.Dirty(),
              "Failed project Open lost a scene/prefab/sheet draft");
        a.m_Documents.Resolve(GuardChoice::Cancel,a.Documents(),{});
        Check(a.SceneText()==sceneDraft && panel.CopyDraftText()==sheetDraft,"Cancelled failed project Open lost drafts");
        scene->GetEntityByUUID(901).GetComponent<TagComponent>().Tag=sceneName;
        prefab.GetComponent<TagComponent>().Tag="Saved active prefab";
        panel.m_Document->Draft()=sheetBefore;panel.m_Document->Changed();Check(panel.Save(),"Fixture sheet restoration failed");
        const auto savedScene=Read(e.m_EditorScenePath);
        a.m_ActiveDocument=EditorDocument::Prefab;
        Check(a.SaveActive()&&Read(e.m_EditorScenePath)==savedScene&&Prefab::GetEntity(Prefab::Load(Project::GetAssetDirectory(),std::filesystem::u8path(a.m_PrefabReference))).GetName()=="Saved active prefab","Active prefab Save wrote scene or omitted prefab");
        a.ClosePrefab();
        auto entity=scene->GetEntityByUUID(901);entity.GetComponent<TagComponent>().Tag="Saved active scene";a.m_ActiveDocument=EditorDocument::Scene;
        Check(a.SaveActive()&&a.SceneText()==a.m_SceneHistory.SavedAuthored(),"Active scene Save failed");
        const auto saved=a.m_SceneHistory.SavedAuthored();
        auto& box=entity.GetComponent<BoxCollider2DComponent>();const auto size=box.Size;box.Size.x=0;
        Check(!e.OnSceneSimulate(true)&&e.m_ActiveScene==scene&&e.m_SceneState==EditorLayer::SceneState::Edit&&a.m_SceneHistory.SavedAuthored()==saved,"Invalid Simulate started physics or lost editor draft");box.Size=size;
        RecoveryRetryChecks();
        RuntimeGuardChecks();
        std::cout<<"PASS: production Save-and-Assign failure/success, stale target rejection, failed Open draft preservation, busy callback/save guards, active sheet/prefab/scene Save and Simulate preflight\n";
    }
    void RuntimeGuardChecks() {
        auto& e=m_Editor;auto& a=*e.m_Authoring;auto& panel=a.m_Sprites;
        const auto draft=panel.m_Document->Draft();const auto scene=e.m_EditorScene;
        const auto authored=SceneSerializer(scene).SerializeText();
        panel.m_Document->Draft().Regions.front().Name="Unsaved runtime toolbar asset";panel.m_Document->Changed();
        for(auto action:{AuthoringPanel::RuntimeAction::Play,AuthoringPanel::RuntimeAction::Simulate}) {
            Check(!a.InvokeRuntime(action)&&a.m_Documents.Pending()&&e.m_SceneState==EditorLayer::SceneState::Edit,
                  "Runtime toolbar bypassed the dirty asset guard");
            Check(!a.RuntimeAvailability(action),"Pending runtime operation stayed available");
            a.m_Documents.Resolve(GuardChoice::Cancel,a.Documents(),[&](const auto& doc){return a.SaveDocument(doc);});
            Check(e.m_EditorScene==scene&&panel.Dirty()&&panel.m_Document->Draft().Regions.front().Name=="Unsaved runtime toolbar asset",
                  "Cancelling toolbar runtime changed authored documents");
        }
        a.InvokeRuntime(AuthoringPanel::RuntimeAction::Play);a.m_ResolvingDocumentAction=true;
        Check(a.m_Documents.Resolve(GuardChoice::UseSaved,a.Documents(),[&](const auto& doc){return a.SaveDocument(doc);}),
              "Guarded toolbar Play could not use saved assets");a.m_ResolvingDocumentAction=false;
        Check(e.m_SceneState==EditorLayer::SceneState::Play&&panel.Dirty(),"Toolbar Play discarded asset draft");
        Check(a.InvokeRuntime(AuthoringPanel::RuntimeAction::TogglePause)&&e.m_ActiveScene->IsPaused(),"Toolbar Pause failed");
        Check(a.InvokeRuntime(AuthoringPanel::RuntimeAction::TogglePause)&&!e.m_ActiveScene->IsPaused(),"Toolbar Resume failed");
        Check(a.InvokeRuntime(AuthoringPanel::RuntimeAction::Stop)&&e.m_EditorScene==scene&&SceneSerializer(scene).SerializeText()==authored,
              "Toolbar Stop changed the retained scene");
        panel.m_Document->Draft()=draft;
        Check(panel.Save(),"Runtime toolbar fixture could not restore saved sheet");
        std::cout<<"PASS: runtime toolbar actions share lifecycle, step availability and dirty-document guard/cancel/Use Saved semantics\n";
    }
    void SDKChecks() {
        const auto folder=m_Directory/std::filesystem::u8path(u8"SDK space é");
        const auto identity=BuildIdentity::Current();
        const std::string platform=identity.System;
        const auto configuration=identity.ToolConfiguration();
        const auto premakePath=identity.Premake({}).generic_u8string();const char* premake=premakePath.c_str();
        auto write=[](const auto& path,const std::string& text){std::filesystem::create_directories(path.parent_path());FileSystem::WriteFileAtomically(path,[&](auto& out){out<<text;});};
        for(const char* file:{"premake5.lua","scripts/hazel.py","scripts/internal/authoring.py","scripts/internal/packaging.py",
                              "scripts/internal/child_tools.py","Hazel/Resources/Templates/HazelScripts.csproj", "Hazel/Resources/Templates/Entity.cs",premake})write(folder/file,"fixture");
        const auto pins=folder/"scripts/internal/toolchain.json";
        const auto contract=std::string("{\"premake\":\"")+HAZEL_TOOLCHAIN_PREMAKE+"\",\"pyyaml\":\""+HAZEL_TOOLCHAIN_PYYAML+"\"}";
        auto targetMetadata=YAML::Load(contract);targetMetadata["targets"][identity.System]["architecture"]=identity.Architecture;targetMetadata["targets"][identity.System]["executable_suffix"]=identity.ExecutableSuffix;YAML::Emitter emitter;emitter<<targetMetadata;const std::string targetContract=emitter.c_str();write(pins,targetContract);
        write(folder/"Hazel/Resources/Templates/contract.json","{\"Version\":1,\"Generator\":1,\"ScriptCore\":1,\"Template\":1}");
        write(folder/"bin"/(identity.OutputName(configuration))/"PackageAudit/PackageAudit.dll","fixture");
        write(identity.NativeTool(folder,configuration,"HazelProject"),"fixture");
        const auto core=folder/"bin"/(identity.OutputName(configuration))/"Hazel-ScriptCore/Hazel-ScriptCore.dll";
        Check(HazelSDK::Validate(folder).State==SDKState::PreparationRequired,"Unprepared SDK was reported ready");write(core,"fixture");
        const auto exe=folder/"bin"/(identity.OutputName(configuration))/"Hazelnut/Hazelnut";
        write(exe,"fixture");
        const auto other=m_Directory/"Working directory unrelated to SDK";std::filesystem::create_directory(other);
        const auto original=std::filesystem::current_path();std::filesystem::current_path(other);
        SDKSelection discovered;
        try { discovered=HazelSDK::Discover({},exe); } catch(...) {std::filesystem::current_path(original);throw;}
        std::filesystem::current_path(original);
        Check(discovered&&discovered.Root==std::filesystem::weakly_canonical(folder)&&discovered.Source=="Development executable layout",
              "Deterministic development SDK discovery depended on cwd or lost Unicode");
        const auto outside=m_Directory/std::filesystem::u8path(u8"Packaged app space é/Hazelnut");write(outside,"fixture");
        Check(HazelSDK::Discover(folder,outside)&&HazelSDK::Discover(folder,outside).Source=="Explicit override","Explicit SDK override did not win");
        auto missing=HazelSDK::Discover(folder/"moved",exe);
        Check(missing.State==SDKState::Missing&&missing.Source=="Explicit override","Stale explicit SDK silently fell back");
        Check(HazelSDK::Discover("relative",exe).State==SDKState::Incompatible,"Relative SDK used cwd");
        write(pins,"{\"premake\":\"incompatible\",\"pyyaml\":\"0\"}");
        Check(HazelSDK::Discover(folder,exe).State==SDKState::Incompatible,"Incompatible SDK toolchain pins accepted");write(pins,targetContract);
        const auto metadata=outside.parent_path()/"build.json";
        write(metadata,"{\"platform\":\""+platform+"\",\"architecture\":\""+identity.Architecture+"\"}");
        Check(HazelSDK::Discover({},outside).State==SDKState::NotConfigured,"Runtime package pretended to contain SDK");
        write(metadata,"{\"hazel_sdk\":\"../SDK space é\"}");
        Check(HazelSDK::Discover({},outside)&&HazelSDK::Discover({},outside).Root==std::filesystem::weakly_canonical(folder),
              "Package metadata locator was not resolved relative to the application");
        write(metadata,"{\"hazel_sdk\":\"../Missing SDK\"}");
        Check(HazelSDK::Discover({},outside).State==SDKState::Missing,"Stale metadata locator silently fell back");
        write(metadata,"{ malformed");
        Check(HazelSDK::Discover({},outside).State==SDKState::Incompatible,"Malformed package SDK metadata accepted");
        std::filesystem::remove(metadata);
        Check(HazelSDK::Discover({},outside).State==SDKState::NotConfigured,"Automatic discovery searched unrelated ancestors");
        auto& a=*m_Editor.m_Authoring;const auto preferences=a.m_Preferences, draft=a.m_Draft;
        const auto saved=Read(EditorPreferences::Location());
        std::string diagnostic;
        a.m_Preferences=EditorPreferences::Load(diagnostic);
        Check(diagnostic.empty(),"Setup preference fixture could not load its saved baseline");
        const auto fixture=a.m_Preferences;
        a.m_Preferences.SDK=(folder/"moved").generic_u8string();
        a.m_Preferences.Save();
        a.m_Draft=a.m_Preferences;
        a.m_Draft.ScriptEditor=(folder/"unapplied-editor").generic_u8string();
        Check(a.UseAutomatic(ToolRecovery::AutomaticSDK),"Use Automatic could not clear stale SDK");
        auto recovered=EditorPreferences::Load(diagnostic);
        Check(recovered.SDK.empty() && recovered.Python==fixture.Python && recovered.ScriptEditor==fixture.ScriptEditor &&
              a.m_Draft.ScriptEditor!=recovered.ScriptEditor && diagnostic.empty(),
              "Use Automatic lost another preference or persisted an unrelated draft");
        a.m_Preferences.Python=(folder/"stale-interpreter").generic_u8string();
        a.m_Preferences.Save();
        Check(!Toolchain::DiscoverPython(std::filesystem::u8path(a.m_Preferences.Python)) &&
              !Toolchain::SelectPythonCandidates({}),"Missing interpreter was accepted");
        Check(a.UseAutomatic(ToolRecovery::AutomaticPython) && a.m_Preferences.Python.empty() &&
              a.m_Draft.ScriptEditor!=recovered.ScriptEditor,"Automatic Python overwrote a preference draft");
        FileSystem::WriteFileAtomically(EditorPreferences::Location(),[&](auto& out){out<<saved;});
        a.m_Preferences=preferences;a.m_Draft=draft;
        float values[4]{3,4,5,6}, defaults[4]{1,2,3,4};
        auto reset=PropertyUI::ResetAxis(values,4,2,defaults);
        Check(reset.Changed&&reset.Committed&&reset.ResetRequested&&values[2]==3&&values[0]==3&&values[3]==6,"Axis reset lost supplied default or edited another axis");
        reset=PropertyUI::ResetAxis(values,4,2,defaults);
        Check(!reset.Changed&&reset.Committed&&reset.ResetRequested,"Intentional reset at default lost commit semantics");
        reset=PropertyUI::ResetAxis(values,4,3,defaults);
        Check(reset.Changed&&reset.Committed&&reset.ResetRequested&&values[3]==4,"W axis reset ignored its supplied default");
        reset=PropertyUI::ResetAxis(values,4,0,nullptr);
        Check(!reset.Changed&&!reset.Committed&&!reset.ResetRequested&&values[0]==3,"Unknown C# default was invented");
        std::cout<<"PASS: native SDK explicit/automatic/cwd/Unicode/package/stale/pins diagnostics, automatic preference scope, owner-defined axis reset semantics\n";
    }
    void RecoveryRetryChecks() {
        auto& e=m_Editor;auto& a=*e.m_Authoring;auto& panel=a.m_Sprites;
        const auto scene=e.m_EditorScene;const auto sceneText=SceneSerializer(scene).SerializeText();
        const auto entitySelection=e.m_SceneHierarchyPanel.GetSelectedEntity().GetUUID();
        const auto pathA=Project::GetAssetDirectory()/panel.m_Document->Reference();
        const auto pathB=Project::GetAssetDirectory()/"Textures/retry-recovery.hsprites";
        const auto savedA=Read(pathA);
        panel.m_Document->Draft().Regions.front().Name="Unsaved recovery draft A";
        panel.m_Document->Changed();
        panel.m_Selected=panel.m_Document->Draft().Regions.front().ID;
        panel.m_SelectedClip=panel.m_Document->Draft().Clips.front().ID;
        const auto documentA=panel.m_Document.get();const auto identityA=panel.Identity();
        const auto selected=panel.m_Selected,selectedClip=panel.m_SelectedClip;
        const auto draftA=WriteSpriteSheetText(panel.m_Document->Draft());
        auto write=[&](const auto& path,const auto& text){FileSystem::WriteFileAtomically(path,[&](auto& out){out<<text;});};
        auto malformed=[&]{write(pathB,"SpriteSheetVersion: 99\n");};
        auto retained=[&]{
            Check(panel.m_Document.get()==documentA&&panel.Identity()==identityA&&panel.Dirty()&&
                  WriteSpriteSheetText(panel.m_Document->Draft())==draftA&&panel.m_Selected==selected&&panel.m_SelectedClip==selectedClip,
                  "Recovery retry lost sheet A, draft or selection");
            Check(e.m_EditorScene==scene&&SceneSerializer(scene).SerializeText()==sceneText&&
                  e.m_SceneHierarchyPanel.GetSelectedEntity().GetUUID()==entitySelection,
                  "Recovery retry changed scene/session selection");
            Check(panel.m_Recovery&&panel.m_RecoveryPath==pathB&&!panel.m_RecoveryError.empty(),
                  "Recovery retry lost usable recovery information");
        };
        auto resolve=[&](GuardChoice choice){
            a.m_ResolvingDocumentAction=true;
            const bool result=a.m_Documents.Resolve(choice,a.Documents(),[&](const auto& doc){return a.SaveDocument(doc);});
            a.m_ResolvingDocumentAction=false;return result;
        };
        auto guarded=[&]{
            Check(a.m_Documents.Pending()&&a.m_Documents.Intent()==OperationIntent::OpenSheet&&
                  a.m_Documents.Affected().size()==1&&a.m_Documents.Affected().front().Identity==identityA,
                  "Production recovery retry skipped the sheet document guard");
        };
        malformed();a.SelectAsset(pathB);guarded();
        Check(!resolve(GuardChoice::Discard),"Malformed recovery fixture unexpectedly opened");retained();
        resolve(GuardChoice::Cancel);write(pathB,savedA);
        panel.RequestRetryOpen();guarded();
        Check(!panel.RetryOpenAvailability()&&std::string(panel.RetryOpenAvailability().Reason)=="Resolve the pending document operation first",
              "Recovery retry did not explain pending-operation availability");
        resolve(GuardChoice::Cancel);retained();

        panel.RequestRetryOpen();guarded();
        const auto recoveryError=panel.m_RecoveryError;
        write(pathA,savedA+"\n# External edit: deterministic save conflict\n");
        const auto externalA=Read(pathA);
        Check(!resolve(GuardChoice::SaveAndContinue)&&a.m_Documents.Pending()&&
              a.m_Documents.Results().size()==1&&a.m_Documents.Results().front().Outcome==SaveOutcome::Failed,
              "Failed sheet save allowed recovery replacement");
        retained();Check(panel.m_RecoveryError==recoveryError&&!panel.m_Error.empty()&&Read(pathA)==externalA,
                         "Failed save lost open diagnostic or changed conflicting file");
        write(pathA,savedA);resolve(GuardChoice::Cancel);

        bool unrelatedExecuted=false;
        a.Guard(OperationIntent::SaveAll,[&]{unrelatedExecuted=true;return true;});
        panel.RequestRetryOpen();retained();
        Check(a.m_Documents.Pending()&&a.m_Documents.Intent()==OperationIntent::SaveAll&&!unrelatedExecuted,
              "Recovery retry bypassed or replaced an existing operation");
        resolve(GuardChoice::Cancel);
        const auto availability=panel.Availability;
        panel.Availability=[](EditorAction){return ActionAvailability{"Open a project first"};};
        panel.RequestRetryOpen();
        Check(!a.m_Documents.Pending()&&!panel.RetryOpenAvailability(),"Recovery retry ignored current action availability");
        retained();panel.Availability=availability;

        panel.RequestRetryOpen();guarded();malformed();
        Check(!resolve(GuardChoice::Discard),"Failed retry discarded before successful replacement");retained();
        resolve(GuardChoice::Cancel);write(pathB,savedA);
        panel.RequestRetryOpen();guarded();
        // A deferred retry must use the originally requested B, even if recovery state changes.
        panel.m_RecoveryPath=Project::GetAssetDirectory()/"Textures/subsequently-changed.hsprites";
        Check(resolve(GuardChoice::Discard)&&!a.m_Documents.Pending()&&panel.Identity()!=identityA&&
              panel.m_Document->Reference()=="Textures/retry-recovery.hsprites"&&!panel.Dirty()&&
              !panel.m_Recovery&&panel.m_RecoveryPath.empty()&&panel.m_RecoveryError.empty()&&panel.m_Error.empty(),
              "Successful guarded retry used a changed path or failed to clear recovery/update identity");
        Check(Read(pathA)==savedA&&SceneSerializer(scene).SerializeText()==sceneText,
              "Discard-on-success wrote sheet A or changed the scene");
        // Restore the normal smoke's clean sheet for its existing render/assignment assertions.
        a.SelectAsset(pathA);
        Check(panel.m_Document->Reference()=="Textures/inspector.hsprites"&&!panel.Dirty(),"Recovery regression did not restore clean smoke sheet");
        std::cout<<"PASS: production recovery retry guard, cancel, save failure, failed discard, pending/availability rejection, captured path and successful replacement\n";
    }
    void AuthoringChecks() {
        auto root=Project::GetAssetDirectory(); auto scene=CreateRef<Scene>();auto source=scene->CreateEntity("Prefab authored");
        source.GetComponent<TransformComponent>().Translation={6,4,.2f};
        source.GetComponent<TransformComponent>().Scale={.4f,.5f,1.0f};
        source.AddComponent<ScriptComponent>().ClassName="Migration.SceneProbe";
        source.AddComponent<Rigidbody2DComponent>().Type=Rigidbody2DComponent::BodyType::Dynamic;
        source.AddComponent<BoxCollider2DComponent>();
        auto& fields=ScriptEngine::GetScriptFieldMap(source);
        fields["Speed"].Field={ScriptFieldType::Float,"Speed"};fields["Speed"].SetValue<float>(6);
        fields["Target"].Field={ScriptFieldType::Entity,"Target"};fields["Target"].SetValue<uint64_t>(source.GetUUID());
        Prefab::Save(root,std::filesystem::u8path(u8"Prefabs/é independent.hprefab"),scene,source);
        auto target=CreateRef<Scene>();TransformComponent initial;initial.Translation={2,3,0};initial.Scale={2,2,1};
        auto first=Prefab::Instantiate(root,std::filesystem::u8path(u8"Prefabs/é independent.hprefab"),*target,initial);
        auto second=Prefab::Instantiate(root,std::filesystem::u8path(u8"Prefabs/é independent.hprefab"),*target,initial);
        Check(first.GetUUID()!=second.GetUUID() && first.GetUUID()!=source.GetUUID(),"Prefab reused identity");
        auto& a=ScriptEngine::GetScriptFieldMap(first);auto& b=ScriptEngine::GetScriptFieldMap(second);
        Check(a.at("Target").GetValue<uint64_t>()==first.GetUUID() && b.at("Target").GetValue<uint64_t>()==second.GetUUID(),"Prefab self reference not remapped");
        a.at("Speed").SetValue<float>(9);Check(b.at("Speed").GetValue<float>()==6,"Prefab fields shared ownership");
        Check(!first.GetComponent<Rigidbody2DComponent>().RuntimeBody && !first.GetComponent<BoxCollider2DComponent>().RuntimeFixture,"Prefab borrowed physics");
        auto preservedScale=Prefab::Instantiate(root,std::filesystem::u8path(u8"Prefabs/é independent.hprefab"),*target,initial,false);
        Check(preservedScale.GetComponent<TransformComponent>().Scale==source.GetComponent<TransformComponent>().Scale,"Position-only prefab placement lost authored scale");
        m_Editor.m_Authoring->m_InitialTransform=initial;
        m_Editor.m_Authoring->InstantiatePrefab(root/std::filesystem::u8path(u8"Prefabs/é independent.hprefab"));
        auto dropped=m_Editor.m_SceneHierarchyPanel.GetSelectedEntity();
        Check(dropped && dropped.GetComponent<TransformComponent>().Translation==source.GetComponent<TransformComponent>().Translation && dropped.GetComponent<TransformComponent>().Scale==source.GetComponent<TransformComponent>().Scale,"Viewport prefab drop reused another asset's inspector placement");
        const auto before=target->GetAllEntitiesWith<IDComponent>().size();
        FileSystem::WriteFileAtomically(root/"Prefabs/broken.hprefab",[](auto& out){out<<"PrefabVersion: 99\nEntities: []\n";});
        bool rejected=false;try{Prefab::Instantiate(root,"Prefabs/broken.hprefab",*target,initial);}catch(const std::exception&){rejected=true;}
        Check(rejected && target->GetAllEntitiesWith<IDComponent>().size()==before,"Malformed prefab mutated target scene");
        fields["Target"].SetValue<uint64_t>(123);rejected=false;
        try{Prefab::Save(root,"Prefabs/external.hprefab",scene,source);}catch(const std::exception&){rejected=true;}
        Check(rejected && !std::filesystem::exists(root/"Prefabs/external.hprefab"),"Prefab silently bound external entity");
        auto childScene=CreateRef<Scene>();auto child=childScene->CreateEntity("Dynamic child");child.AddComponent<ScriptComponent>().ClassName="Migration.LifecycleChild";auto& childBody=child.AddComponent<Rigidbody2DComponent>();childBody.GravityScale=0;childBody.Type=Rigidbody2DComponent::BodyType::Dynamic;child.AddComponent<BoxCollider2DComponent>();
        Prefab::Save(root,"Prefabs/child.hprefab",childScene,child);
        auto runtimeScene=CreateRef<Scene>();auto spawner=runtimeScene->CreateEntity("Spawner");spawner.AddComponent<ScriptComponent>().ClassName="Migration.LifecycleSpawner";
        auto& childField=ScriptEngine::GetScriptFieldMap(spawner)["Child"];childField.Field={ScriptFieldType::Prefab,"Child"};childField.AssetReference="Prefabs/child.hprefab";
        childField.AssetReference="Prefabs/missing.hprefab";rejected=false;
        try{Prefab::Save(root,"Prefabs/missing-reference.hprefab",runtimeScene,spawner);}catch(const std::exception&){rejected=true;}
        Check(rejected&&!std::filesystem::exists(root/"Prefabs/missing-reference.hprefab"),"Missing typed prefab reference was accepted");
        childField.AssetReference="Prefabs/child.hprefab";
        RuntimeSession runtime;runtime.Start(Project::GetActive(),runtimeScene);runtime.Update(.01f);
        auto current=runtime.GetScene();auto dynamic=current->FindEntityByName("Dynamic child");Check(bool(dynamic),"Managed instantiation failed");
        auto dynamicID=dynamic.GetUUID();auto instance=ScriptEngine::GetEntityScriptInstance(dynamicID);Check(instance&&instance->GetFieldValue<int>("Creates")==1&&instance->GetFieldValue<int>("Updates")==0&&instance->GetFieldValue<float>("InitialX")==7&&instance->GetFieldValue<float>("InitialVelocityX")==1&&instance->GetFieldValue<bool>("BodyReady"),"Dynamic startup/transform/immediate physics/first update contract failed");
        runtime.Update(.01f);auto parent=ScriptEngine::GetEntityScriptInstance(spawner.GetUUID());
        Check(parent->GetFieldValue<bool>("InvalidatedImmediately")&&!current->GetEntityByUUID(dynamicID)&&!instance->IsValid(),"Repeated managed destruction did not invalidate/cleanup");
        runtime.Update(.01f);Check(!current->GetEntityByUUID(spawner.GetUUID())&&!parent->IsValid(),"Self destruction retained managed handle");runtime.Stop();
        runtime.Start(Project::GetActive(),runtimeScene);auto pending=Prefab::Instantiate(root,"Prefabs/child.hprefab",*runtime.GetScene(),initial);auto pendingID=pending.GetUUID();auto retained=runtime.GetScene();runtime.Stop();
        Check(!retained->GetEntityByUUID(pendingID)&&!retained->IsRunning(),"Stop did not cancel pending instantiation");
        std::string diagnostic;auto settings=EditorPreferences::Load(diagnostic);settings.SDK=m_Directory.generic_u8string();settings.Python=(m_Directory/"Python é/python").generic_u8string();settings.UIScale=1.25f;settings.Remember(m_Editor.m_ProjectPath);settings.Save();
        auto loaded=EditorPreferences::Load(diagnostic);
        Check(diagnostic.empty() && loaded.SDK==settings.SDK && loaded.Python==settings.Python && loaded.UIScale==1.25f && loaded.RecentProjects==settings.RecentProjects,"Preferences persistence failed");
        auto location=EditorPreferences::Location();FileSystem::WriteFileAtomically(location,[](auto& out){out<<"Version: 99\n";});
        loaded=EditorPreferences::Load(diagnostic);Check(!diagnostic.empty() && loaded.SDK.empty() && loaded.UIScale==1 && Read(location)=="Version: 99\n","Malformed preferences not recovered/preserved");
        { AuthoringPanel recovery(m_Editor); recovery.RememberProject();Check(Read(location)=="Version: 99\n" && !recovery.m_PreferenceRecovery.empty(),"Automatic recent-project persistence overwrote recovered preferences"); }
        loaded.SDK=settings.SDK;loaded.Python=settings.Python;loaded.UIScale=settings.UIScale;loaded.RecentProjects=settings.RecentProjects;
        loaded.Save(true);settings=loaded;
        Check(ScriptSource::ValidIdentifier("Player_2")&&!ScriptSource::ValidIdentifier("class")&&!ScriptSource::ValidIdentifier("a/b")&&ScriptSource::ValidNamespace("Game.Play")&&!ScriptSource::ValidNamespace("Game..Play"),"Script identifier validation failed");
        auto created=ScriptSource::Create(root,"AuthoringProbe","Game.Play");Check(Read(created).find("Entity.Instantiate")!=std::string::npos,"Missing generated lifecycle sample");
        Check(ScriptSource::Find(root,"Game.Play.AuthoringProbe")==created,"Script source resolution ignored its namespace");
        rejected=false;try{ScriptSource::Create(root,"AuthoringProbe","Game.Play");}catch(const std::exception&){rejected=true;}Check(rejected,"Script creation overwrote source");
        auto invalid=Toolchain::DiscoverPython(m_Directory/"missing-python");Check(!invalid && invalid.Source.find("Configured")!=std::string::npos,"Invalid configured Python silently fell back");
        std::filesystem::create_directories(m_Directory/"scripts");
        FileSystem::WriteFileAtomically(m_Directory/"scripts/hazel.py",[](auto& out){out<<"# cwd is not a configured SDK\n";});
        auto missingTools=ProjectTools::Execute({m_Directory/"missing-python",{},{},{"authoring-preflight"},"Missing tools"});
        Check(!missingTools.Success && missingTools.Recovery == ToolRecovery::AutomaticSDK &&
              missingTools.SDK.State == SDKState::NotConfigured && missingTools.Python.Source.empty(),
              "Tool resolution inferred an SDK from cwd or probed Python before locating an SDK");
        const auto executable=FileSystem::GetExecutablePath();
        const auto probeFolder = m_Directory / std::filesystem::u8path("Python space é");
        std::filesystem::create_directory(probeFolder);
#ifdef HZ_PLATFORM_WINDOWS
        // The interpreter stand-ins are copies of EditorSmoke. The Windows
        // loader needs its .NET host import even when main only prints JSON.
        std::filesystem::copy_file(executable.parent_path() / "nethost.dll", probeFolder / "nethost.dll");
#endif
        for(const auto& name:{"unsupported-python","malformed-python","failed-python","hang-python"}) {
            auto probe=probeFolder/(std::string(name)+executable.extension().u8string());
            std::error_code linkError;
            std::filesystem::create_hard_link(executable,probe,linkError);
            if(linkError) std::filesystem::copy_file(executable,probe);
            auto selection=Toolchain::ProbePython(probe,"Controlled probe fixture");
            Check(!selection&&!selection.Error.empty(),"Broken/unsupported/timed out Python probe accepted");
            if (std::string_view(name) == "hang-python")
                Check(selection.Error.find("timed out") != std::string::npos, "Hanging interpreter did not reach the timeout");
            std::filesystem::remove(probe);
        }
        Check(!Toolchain::SelectPythonCandidates({}),"Missing Python was accepted");
        auto validProbe=probeFolder/(std::string("valid-python")+executable.extension().u8string());
        auto olderProbe=probeFolder/(std::string("older-python")+executable.extension().u8string());
        std::filesystem::copy_file(executable,validProbe);std::filesystem::copy_file(executable,olderProbe);
        auto ordered=Toolchain::SelectPythonCandidates({olderProbe,validProbe});
        Check(bool(ordered),("Python ordering probe failed: "+ordered.Error).c_str());
        Check(ordered.Version=="3.9.1",("Python ordering chose version "+ordered.Version+" instead of first compatible 3.9.1").c_str());
        // ProbePython returns the interpreter's own spelling. GetModuleFileName
        // and canonical() need not agree on Windows path spelling; /var aliases
        // /private/var on macOS. Assert actual file identity and ordering.
        Check(std::filesystem::equivalent(ordered.Executable,olderProbe),
              ("Python ordering chose a different executable: "+ordered.Executable.generic_u8string()+"; expected "+olderProbe.generic_u8string()).c_str());
        ordered=Toolchain::SelectPythonCandidates({m_Directory/"missing",validProbe,olderProbe});
        Check(bool(ordered),("Compatible Python candidate probe failed: "+ordered.Error).c_str());
        Check(ordered.Version=="3.14.1",("Python candidate chose version "+ordered.Version+" instead of first compatible 3.14.1").c_str());
        Check(std::filesystem::equivalent(ordered.Executable,validProbe),
              ("Python candidate chose a different executable: "+ordered.Executable.generic_u8string()+"; expected "+validProbe.generic_u8string()).c_str());
        std::filesystem::remove(validProbe);std::filesystem::remove(olderProbe);
        auto python=Toolchain::DiscoverPython();Check(bool(python)&&python.Executable.is_absolute()&&!python.Version.empty(),"Installed Python discovery failed");
        std::cout<<"AUTHORING PYTHON: "<<python.Executable.generic_u8string()<<"; "<<python.Source<<"; "<<python.Version<<"\n";
        Check(bool(Toolchain::DiscoverPython(python.Executable)),"Explicit valid Python failed");
#ifndef HZ_PLATFORM_WINDOWS
        auto savedPath=std::getenv("PATH")?std::getenv("PATH"):std::string{};setenv("PATH","/nonexistent-hazel-test",1);
        auto without=Toolchain::DiscoverPython();setenv("PATH",savedPath.c_str(),1);
        Check(bool(without)&&without.Executable==python.Executable,"Python discovery depends on PATH or is nondeterministic");
        auto alias=m_Directory/std::filesystem::u8path("Python space é");std::filesystem::create_directories(alias);std::filesystem::create_symlink(python.Executable,alias/"interpreter");
        Check(bool(Toolchain::DiscoverPython(alias/"interpreter")),"Unicode/spaces interpreter probe failed");
        std::filesystem::remove(alias/"interpreter");Check(!Toolchain::DiscoverPython(alias/"interpreter"),"Removed interpreter cache remained valid");
        auto timed=Process::Run("/bin/sleep",{"2"},{},std::chrono::milliseconds(50));Check(timed.TimedOut,"Process timeout did not reap child");
#if defined(HZ_PLATFORM_LINUX) || defined(HZ_PLATFORM_MACOS)
        auto descriptor=::open((m_Directory/"AuthoringProject/Authoring.hproj").c_str(),O_RDONLY);
        Check(descriptor>=0,"Cannot open descriptor fixture");
        auto inherited=fcntl(descriptor,F_DUPFD,100);::close(descriptor);
        Check(inherited>=100,"Cannot create inheritable descriptor fixture");
        auto closed=Process::Run(executable,{"--probe-closed-descriptor",std::to_string(inherited)},{},std::chrono::seconds(5));
        auto resultPath=m_Directory/"launch-descriptors.txt";
        bool launched=Process::Launch(executable,{"--probe-closed-descriptor",std::to_string(inherited),resultPath.generic_u8string()});
        for(int wait=0;launched && Read(resultPath)!="closed" && wait<200;wait++)std::this_thread::sleep_for(std::chrono::milliseconds(10));
        ::close(inherited);
        Check(closed.ExitCode==0 && launched && Read(resultPath)=="closed","Tool/external-editor child inherited engine descriptors");
#endif
#else
        auto savedPath=FileSystem::GetEnvironmentPath("PATH").wstring();_wputenv_s(L"PATH",L"C:/nonexistent-hazel-test");
        auto without=Toolchain::DiscoverPython();_wputenv_s(L"PATH",savedPath.c_str());
        Check(bool(without)&&without.Executable==python.Executable,"Windows Python discovery depends on PATH or is nondeterministic");
        std::filesystem::create_directory(m_Directory/"WindowsApps");std::filesystem::copy_file(executable,m_Directory/"WindowsApps/python.exe");
        auto storeAlias=Toolchain::ProbePython(m_Directory/"WindowsApps/python.exe","alias");Check(!storeAlias&&storeAlias.Error.find("aliases")!=std::string::npos,"Windows execution alias accepted");
#endif
        std::cout<<"PASS: prefab identity/independence/self/external references/malformed assets, script creation, preferences recovery/scopes, absolute Python discovery\n";
    }
    unsigned m_GalleryStep=0, m_GalleryFrames=0, m_GalleryPickerFrames=0, m_GalleryMaterialFrames=0, m_GallerySavedFrames=0;
    unsigned m_PerfFrame=0, m_ScrollSamples=0;
    bool m_PreviewReady=false;
    std::chrono::steady_clock::time_point m_PerfPrevious, m_PreviewStart;
    std::vector<double> m_PerfSamples;
    std::weak_ptr<const void> m_RetiredPreview;
    unsigned m_GridFrames=0;
    std::vector<glm::vec4> m_GridColors;
    std::vector<int> m_GridIDs;
    std::vector<float> m_GridDepth;
    #include "EditorGalleryGridChecks.h"
    #include "EditorGalleryPerformanceChecks.h"
    #include "EditorGalleryWorkflowChecks.h"
    #include "EditorAssetBrowserChecks.h"
#include "PreviewPublicationChecks.h"
    #include "EditorImportWorkflowChecks.h"
    #include "EditorEnvironmentWorkflowChecks.h"
    #include "EditorHistoryWorkflowChecks.h"
    #include "EditorContainerWorkflowChecks.h"
    #include "EditorFontFamilyWorkflowChecks.h"
    #include "EditorUIActionWorkflowChecks.h"
    #include "EditorUIStyleWorkflowChecks.h"
    #include "EditorUIScreenWorkflowChecks.h"
    #include "EditorExampleIntegrationChecks.h"
    void HierarchyAuthoringChecks() {
        auto& e=m_Editor;auto& a=*e.m_Authoring;auto& panel=e.m_SceneHierarchyPanel;
        const auto scene=e.m_EditorScene;const auto before=a.SceneText();const auto saved=a.m_SceneHistory.SavedAuthored();
        const auto oldSelection=panel.GetSelectedEntity();const uint64_t oldID=oldSelection?uint64_t(Entity(oldSelection).GetUUID()):0;
        // Exercise the actual native presets and shared preview, without YAML authoring.
        auto* viewport=ImGui::FindWindowByName("Viewport");Check(viewport,"UI input check lacks actual viewport");
        auto* previousFocus=ImGui::GetCurrentContext()->NavWindow;const bool wasHovered=e.m_ViewportHovered;
        ImGui::StartMouseMovingWindow(viewport);e.m_ViewportHovered=true;
        Check(ImGui::IsAnyItemActive(),"Baseline viewport press did not acquire ImGui MoveId");
        std::cout<<"REPRO: scene-image press owns viewport MoveId; old camera IsAnyItemActive gate stops held drag after first update\n";
        Check(!e.RuntimeUIWidgetBlocksInput(),"ImGui viewport MoveId canceled runtime mouse gesture");
        Check(!e.NavigationBlocked(),"ImGui viewport MoveId still blocks editor camera");
        CameraNavigationChecks();
        ImGui::SetActiveID(ImHashStr("Camera blocking widget",0,viewport->ID),viewport);
        Check(e.NavigationBlocked(),"Another widget active ID did not retain navigation ownership");
        ImGui::StartMouseMovingWindow(viewport);
        e.m_ViewportHovered=false;Check(e.RuntimeUIWidgetBlocksInput(),"Viewport title/background drag bypassed input guard");
        e.m_ViewportHovered=true;// OnUpdate is outside Begin/End; cold loading may compact this
        // inactive window's transient ID stack. Its retained window ID is the seed.
        ImGui::SetActiveID(ImHashStr("Other widget",0,viewport->ID),viewport);
        Check(e.RuntimeUIWidgetBlocksInput(),"Active editor widget leaked runtime input");
        ImGui::ClearActiveID();ImGui::GetCurrentContext()->MovingWindow=nullptr;ImGui::FocusWindow(previousFocus);e.m_ViewportHovered=wasHovered;
        panel.SetSelectedEntity({});Check(panel.AddUI(0),"Canvas preset failed");auto canvas=panel.GetSelectedEntity();
        Check(canvas.HasComponent<UICanvasComponent>(),"Canvas preset lacks component");
        Check(panel.AddUI(1),"Panel preset failed");auto uiPanel=panel.GetSelectedEntity();
        Check(uiPanel.HasComponent<UIRectComponent>()&&uiPanel.HasComponent<SpriteRendererComponent>()&&scene->GetRelationship(uiPanel).Parent==canvas.GetUUID(),"Panel preset hierarchy/appearance incorrect");
        Check(panel.AddUI(2),"Text preset failed");auto uiText=panel.GetSelectedEntity();Check(uiText.HasComponent<UITextStyleComponent>()&&uiText.HasComponent<TextComponent>(),"Text preset lacks style/text");
        panel.SetSelectedEntity(uiPanel);Check(panel.AddUI(3),"Button preset failed");auto uiButton=panel.GetSelectedEntity();Check(uiButton.HasComponent<UIButtonComponent>(),"Button preset lacks action component");
        scene->OnViewportResize(640,480);EditorPaint(scene,e.m_NavigationCamera);GameUI::Rect resolved;Check(scene->GetUIBounds(uiButton.GetUUID(),resolved)&&resolved.Size.x>0,"Editor UI preset preview lacks bounds");GameUI::Action action;Check(!scene->ConsumeUIAction(0,action),"Edit preview activated a game button");
        // D6 uses the same reversible controller called by viewport handles.
        // Preserve the established v1 stretch/minimum regression independently
        // of the now-measured creation presets checked above.


        auto& editRect=uiButton.GetComponent<UIRectComponent>();editRect.Anchor={.5f,.5f};editRect.HeightMode=GameUI::SizeMode::Fixed;
        editRect.FixedSize={200,120};editRect.Pivot={.75f,.5f};editRect.MinimumSize={150,100};scene->RefreshUI();
        auto editBefore=SceneSerializer(scene,Project::GetAssetDirectory()).CaptureAuthoredState();
        auto startBounds=scene->GetUISnapshot().Find(uiButton.GetUUID())->Bounds;
        UIRectEditSession gesture;Check(gesture.Begin(scene,uiButton.GetUUID(),4),"Viewport resize controller did not begin");
        Check(gesture.Update({20,0}),"Viewport right edge resize failed");auto endBounds=scene->GetUISnapshot().Find(uiButton.GetUUID())->Bounds;
        Check(std::abs(endBounds.Position.x-startBounds.Position.x)<.001f&&std::abs(endBounds.Size.x-startBounds.Size.x-20)<.001f&&editRect.FixedSize.x==220,"D6: Fixed/pivot resize moved opposite edge");
        auto lastValid=SceneSerializer(scene,Project::GetAssetDirectory()).CaptureAuthoredState();
        Check(!gesture.Update({NAN,0})&&SceneSerializer(scene,Project::GetAssetDirectory()).CaptureAuthoredState()==lastValid,"Invalid viewport edit changed last valid authored state");
        gesture.Finish(true);Check(SceneSerializer(scene,Project::GetAssetDirectory()).CaptureAuthoredState()==editBefore,"Escape/cancel did not restore rect");
        Check(gesture.Begin(scene,uiButton.GetUUID(),0)&&gesture.Update({12,8}),"Viewport move failed");
        auto movedBounds=scene->GetUISnapshot().Find(uiButton.GetUUID())->Bounds;
        Check(glm::length(movedBounds.Position-startBounds.Position-glm::vec2(12,8))<.001f&&movedBounds.Size==startBounds.Size,"Viewport move changed resolved size");gesture.Finish(true);
        auto& parentRect=uiPanel.GetComponent<UIRectComponent>();auto parentBefore=parentRect;
        Check(gesture.Begin(scene,uiButton.GetUUID(),4),"Second resize could not begin");parentRect.FixedSize.x+=10;
        Check(!gesture.Update({10,0})&&!gesture.Active()&&parentRect.FixedSize.x==parentBefore.FixedSize.x+10,"Parent change did not cancel transaction or was overwritten");parentRect=parentBefore;
        const bool eventHovered=e.m_ViewportHovered;e.m_ViewportHovered=false;
        Check(e.m_UIEdit.Begin(scene,uiButton.GetUUID(),4)&&e.m_UIEdit.Update({20,0}),"Editor event gesture did not begin");
        WindowLostFocusEvent lostUIFocus;e.OnEvent(lostUIFocus);
        Check(!e.m_UIEdit.Active()&&SceneSerializer(scene,Project::GetAssetDirectory()).CaptureAuthoredState()==editBefore,"Focus-loss event did not cancel authored geometry immediately");
        Check(e.m_UIEdit.Begin(scene,uiButton.GetUUID(),4)&&e.m_UIEdit.Update({20,0}),"Minimization gesture did not begin");
        WindowResizeEvent minimizedUI(0,0);e.OnEvent(minimizedUI);
        Check(!e.m_UIEdit.Active()&&SceneSerializer(scene,Project::GetAssetDirectory()).CaptureAuthoredState()==editBefore,"Minimization event did not cancel authored geometry");
        e.m_ViewportHovered=eventHovered;
        editRect.FixedSize={100,40};uiPanel.AddComponent<UILayoutComponent>();scene->RefreshUI();
        Check(scene->GetUISnapshot().Find(uiButton.GetUUID())->ContainerOwned&&!gesture.Begin(scene,uiButton.GetUUID(),0),"Container-owned viewport move wrote ignored geometry");uiPanel.RemoveComponent<UILayoutComponent>();
        // Reject failures after the edited rect itself validates, including descendant overflow.
        auto ordinaryButton=uiButton.GetComponent<UIRectComponent>();auto ordinaryText=uiText.GetComponent<UIRectComponent>();
        uiButton.GetComponent<UIRectComponent>()=UIRectComponent{};
        scene->Reparent(uiText,uiButton,TransformPolicy::KeepLocal);
        auto& overflowRect=uiText.GetComponent<UIRectComponent>();overflowRect.Anchor={1,0};
        overflowRect.Offset={(std::numeric_limits<float>::max)()*.75f,0};overflowRect.FixedSize={1,1};scene->RefreshUI();
        auto beforeOverflow=SceneSerializer(scene,Project::GetAssetDirectory()).CaptureAuthoredState();
        Check(gesture.Begin(scene,uiButton.GetUUID(),4)&&!gesture.Update({(std::numeric_limits<float>::max)()*.5f,0}),"Descendant overflow did not reject viewport edit");
        Check(scene->GetUISnapshot().Valid&&SceneSerializer(scene,Project::GetAssetDirectory()).CaptureAuthoredState()==beforeOverflow,"Post-write resolution failure did not restore last valid authored state");gesture.Finish(true);
        uiButton.GetComponent<UIRectComponent>()=ordinaryButton;uiText.GetComponent<UIRectComponent>()=ordinaryText;scene->Reparent(uiText,uiPanel,TransformPolicy::KeepLocal);
        panel.SetSelectedEntity(uiButton);scene->RefreshUI();
        const auto uiSnapshot=SceneSerializer(scene,Project::GetAssetDirectory()).CaptureAuthoredState();auto uiCopy=Scene::Copy(scene);Check(SceneSerializer(uiCopy,Project::GetAssetDirectory()).CaptureAuthoredState()==uiSnapshot,"Editor UI copy changed authored fields");
        const auto uiPrefab=std::filesystem::path("Prefabs/EditorUI.hprefab");Prefab::Save(Project::GetAssetDirectory(),uiPrefab,scene,canvas);auto reopenedUI=Prefab::Load(Project::GetAssetDirectory(),uiPrefab);Check(Prefab::GetEntity(reopenedUI).HasComponent<UICanvasComponent>(),"Editor UI prefab reopen lost canvas");
        scene->DestroyEntity(canvas);scene->OnViewportResize(uint32_t(e.m_ViewportSize.x),uint32_t(e.m_ViewportSize.y));panel.SetSelectedEntity(scene->GetEntityByUUID(oldID));Check(a.SceneText()==before,"UI authoring checks modified existing scene");std::filesystem::remove(Project::GetAssetDirectory()/uiPrefab);
        Check(panel.AddEntity("Hierarchy root"),"Controller Create Root failed");auto root=panel.GetSelectedEntity();
        auto transform=root.GetComponent<TransformComponent>();transform.Translation={3,2,0};scene->SetLocalTransform(root,transform);
        Check(panel.AddChild(root,"Hierarchy child"),"Controller Create Child failed");auto child=panel.GetSelectedEntity();
        transform=child.GetComponent<TransformComponent>();transform.Translation={1,0,0};scene->SetLocalTransform(child,transform);
        Check(panel.AddChild(child,"Hierarchy leaf"),"Controller nested child failed");auto leaf=panel.GetSelectedEntity();leaf.AddComponent<SpriteRendererComponent>();
        const auto snapshot=a.SceneText();
        Check(!panel.ReparentEntity(scene->GetIdentity(),root.GetUUID(),leaf.GetUUID(),TransformPolicy::KeepLocal) && a.SceneText()==snapshot,"Tree reparent cycle changed draft");
        Check(!panel.ReparentEntity(scene->GetIdentity()+1,child.GetUUID(),0,TransformPolicy::KeepWorld) && a.SceneText()==snapshot,"Tree stale/cross-scene payload mutated draft");
        panel.SetSelectedEntity(child);const auto world=scene->GetWorldTransform(child);
        Check(panel.ReparentEntity(scene->GetIdentity(),child.GetUUID(),0,TransformPolicy::KeepWorld) && scene->GetWorldTransform(child)==world && panel.GetSelectedEntity()==child,"Tree unparent moved entity/lost selection");
        Check(panel.ReparentEntity(scene->GetIdentity(),child.GetUUID(),root.GetUUID(),TransformPolicy::KeepWorld),"Tree reparent failed");
        panel.SetSelectedEntity(child);
        a.InvokeRuntime(AuthoringPanel::RuntimeAction::Play);
        if(a.m_Documents.Pending())
            Check(a.m_Documents.Resolve(GuardChoice::UseSaved,a.Documents(),[&](const auto& doc){return a.SaveDocument(doc);}),"Nested Play asset guard failed");
        Check(e.m_SceneState==EditorLayer::SceneState::Play && e.m_ActiveScene!=scene,"Nested authored scene did not enter independent Play copy");
        auto runtimeChild=e.m_ActiveScene->GetEntityByUUID(child.GetUUID());
        Check(e.m_ActiveScene->GetRelationship(runtimeChild).Parent==root.GetUUID() && e.m_ActiveScene->GetWorldTransform(runtimeChild)==world,"Play copy lost nested relationship/world pose");
        auto live=runtimeChild.GetComponent<TransformComponent>();live.Translation.x=9;e.m_ActiveScene->SetLocalTransform(runtimeChild,live);
        panel.SetSelectedEntity(runtimeChild);
        Check(a.InvokeRuntime(AuthoringPanel::RuntimeAction::Stop) && panel.GetSelectedEntity()==child && scene->GetWorldTransform(child)==world,"Stop lost nested authored selection/pose or retained live edits");
        panel.SetSelectedEntity(child);
        const auto dropBefore=a.SceneText();
        Check(panel.DropEntity(scene->GetIdentity(),child.GetUUID(),0) && panel.GetSelectedEntity()==child && scene->GetWorldTransform(child)==world,"Production Scene Root drop lost world pose/selection");
        Check(a.SceneText()!=dropBefore && a.m_SceneHistory.SavedAuthored()==saved,"Successful root drop did not change the draft independently of saved state");
        Check(panel.DropEntity(scene->GetIdentity(),child.GetUUID(),root.GetUUID()) && a.SceneText()==dropBefore,"Production row drop changed world pose or order");
        Check(!panel.DropEntity(scene->GetIdentity(),root.GetUUID(),leaf.GetUUID()) && a.SceneText()==dropBefore,"Production cycle drop mutated draft");
        auto physics=scene->CreateEntity("Drop physics");physics.AddComponent<Rigidbody2DComponent>();
        const auto physical=a.SceneText();
        Check(!panel.DropEntity(scene->GetIdentity(),physics.GetUUID(),root.GetUUID()) && a.SceneText()==physical && panel.GetSelectedEntity()==child,"Physics drop changed scene or selection");scene->DestroyEntity(physics);
        auto stretched=scene->CreateEntity("Stretch");auto skewed=scene->CreateEntity("Skewed");
        stretched.GetComponent<TransformComponent>().Scale={2,1,1};skewed.GetComponent<TransformComponent>().Rotation.z=.6f;
        scene->Reparent(skewed,stretched,TransformPolicy::KeepLocal);const auto skewDraft=a.SceneText();
        Check(!panel.DropEntity(scene->GetIdentity(),skewed.GetUUID(),0) && a.SceneText()==skewDraft && panel.GetSelectedEntity()==child,"Failed keep-world root drop changed draft or selection");scene->DestroyEntity(stretched);
        const auto dropFile=m_Directory/"hierarchy-drop.hazel";SceneSerializer(scene).Serialize(dropFile.u8string());
        auto reopened=CreateRef<Scene>();reopened->SetAssets(scene->GetAssets());
        Check(SceneSerializer(reopened).Deserialize(dropFile.u8string()) && reopened->GetRelationship(reopened->GetEntityByUUID(child.GetUUID())).Parent==root.GetUUID() && reopened->GetWorldTransform(reopened->GetEntityByUUID(child.GetUUID()))==world,"Production drop save/reopen lost hierarchy or world pose");
        panel.SetSelectedEntity(root);Check(panel.DuplicateSelected(),"Controller Duplicate Subtree failed");auto duplicate=panel.GetSelectedEntity();
        Check(scene->GetSubtree(duplicate).size()==3,"Tree duplication lost children");
        const auto roots=scene->GetAllEntitiesWith<IDComponent>().size();
        Check(!panel.ConfirmDelete(scene->GetIdentity(),duplicate.GetUUID(),1,DestroyPolicy::Subtree,TransformPolicy::KeepWorld) && scene->GetAllEntitiesWith<IDComponent>().size()==roots && panel.GetSelectedEntity()==duplicate,"Changed delete count lost content or selection");
        root.AddComponent<ScriptComponent>().ClassName="Unavailable.HierarchyAuthor";
        auto& external=ScriptEngine::GetScriptFieldMap(root)["External"];
        external.Field={ScriptFieldType::Entity,"External"};external.SetValue<uint64_t>(duplicate.GetUUID());
        auto stored = UIEditValues::Capture(root, UIEditValues::Scope::Script);
        UIEditCommand clearReference(*scene, root.GetUUID(), "Clear reference", stored);
        std::string clearError;
        Check(stored.Script->ClearStoredEntityReference("External") && clearReference.Preview(*scene, stored, clearError) &&
              ScriptEngine::GetScriptFieldMap(root).at("External").GetValue<uint64_t>() == 0 &&
              root.GetComponent<ScriptComponent>().ClassName == "Unavailable.HierarchyAuthor",
              "Uncompiled stored reference Clear failed or changed class");
        root.RemoveComponent<ScriptComponent>();ScriptEngine::GetScriptFieldMap(root).clear();
        const auto reference=std::filesystem::path("Prefabs/hierarchy-authoring.hprefab");
        Prefab::Save(Project::GetAssetDirectory(),reference,scene,root,true,WriteMode::CreateNew);
        auto asset=Prefab::Load(Project::GetAssetDirectory(),reference,true);SceneHierarchyPanel inspector(asset);
        inspector.PrefabDocument=true;inspector.EditOperation=EditorAction::EditAsset;inspector.Availability=[&](EditorAction op){return a.Availability(op);};
        auto assetRoot=Prefab::GetEntity(asset);inspector.SetSelectedEntity(assetRoot);
        Check(!inspector.DuplicateSelected() && !inspector.DeleteSelected(),"Prefab tree allowed a second root or destroyed asset root");
        auto assetChild=asset->GetEntityByUUID(asset->GetChildren(assetRoot.GetUUID()).front());inspector.SetSelectedEntity(assetChild);
        Check(inspector.AddChild(assetChild,"New asset child") && inspector.DuplicateSelected(),"Prefab child authoring failed");
        const auto updated=Prefab::Serialize(Project::GetAssetDirectory(),asset,assetRoot,true);
        Check(YAML::Load(updated)["Entities"].size()==5,"Prefab hierarchy edit/save lost subtree");
        a.Guard(OperationIntent::OpenScene,[]{return false;});
        Check(a.m_Documents.Pending() && !panel.ReparentEntity(scene->GetIdentity(),child.GetUUID(),0,TransformPolicy::KeepWorld),"Pending document operation allowed hierarchy mutation");
        a.m_Documents.Resolve(GuardChoice::Cancel,a.Documents(),[&](const auto& document){return a.SaveDocument(document);});
        const auto closeDraft=a.SceneText();const auto closeSelection=panel.GetSelectedEntity();
        Application::Get().GetWindow().RequestClose();
        Check(a.m_Documents.Pending() && a.m_Documents.Intent()==OperationIntent::CloseEditor,"Caption close bypassed document guard");
        a.m_Documents.Resolve(GuardChoice::Cancel,a.Documents(),{});
        Check(a.SceneText()==closeDraft && panel.GetSelectedEntity()==closeSelection,"Cancelled caption close changed draft or selection");
        Check(panel.ConfirmDelete(scene->GetIdentity(),duplicate.GetUUID(),3,DestroyPolicy::Subtree,TransformPolicy::KeepWorld),"Confirmed subtree deletion failed");
        Check(panel.ConfirmDelete(scene->GetIdentity(),root.GetUUID(),3,DestroyPolicy::Subtree,TransformPolicy::KeepWorld),"Original subtree cleanup failed");
        Check(a.SceneText()==before && a.m_SceneHistory.SavedAuthored()==saved,"Hierarchy cleanup altered unrelated content/saved state");
        panel.SetSelectedEntity(scene->GetEntityByUUID(oldID));e.m_ActionError.clear();
        std::cout<<"PASS: actual hierarchy controller create/reparent/identity/cycle/selection, subtree duplicate/count-confirmed delete, connected prefab edits, nested Play/Stop isolation/selection and pending-document mutation guards\n";
    }
    void CaptionChecks() {
        auto& window=Application::Get().GetWindow();const auto requested=window.GetCaptionState().Requested;const auto placement=window.GetPlacement();
        window.SetCustomCaption(true);
        Check(window.GetCaptionState().Requested && !window.GetCaptionState().Reason.empty(),"Caption request lost effective explanation");
#ifdef HZ_PLATFORM_WINDOWS
        if(window.GetCaptionState().Custom) {
            auto* handle=glfwGetWin32Window(static_cast<GLFWwindow*>(window.GetNativeWindow()));
            auto normalized=window.GetPlacement();
            Check(normalized.X==placement.X && normalized.Y==placement.Y && normalized.Width==placement.Width && normalized.Height==placement.Height,"Caption mode changed persisted native-equivalent geometry");
            window.RestorePlacement(normalized);const auto restored=window.GetPlacement();
            window.RestorePlacement(restored);const auto again=window.GetPlacement();
            Check(again.X==restored.X && again.Y==restored.Y && again.Width==restored.Width && again.Height==restored.Height,"Custom caption restore accumulated geometry drift");
            RECT client{};GetClientRect(handle,&client);
            CaptionLayout layout{{30,20,200,30},{240,20,30,30},{280,20,30,30},{320,20,30,30}};
            window.SetCaptionLayout(layout);
            auto hit=[&](LONG x,LONG y) {POINT point{x,y};ClientToScreen(handle,&point);return SendMessageW(handle,WM_NCHITTEST,0,MAKELPARAM(point.x,point.y));};
            Check(hit(80,35)==HTCAPTION && hit(285,35)==HTMAXBUTTON && hit(245,35)==HTCLIENT && hit(325,35)==HTCLIENT,"Native caption hit regions confused menus/controls/drag");
            Check(hit(client.right/2,0)==HTTOP && hit(0,client.bottom/2)==HTLEFT,"Native custom frame lost resize boundaries");
            SendMessageW(handle,WM_NCLBUTTONDOWN,HTMAXBUTTON,0);
            SendMessageW(handle,WM_KEYDOWN,VK_ESCAPE,0);
            Check(GetCapture()!=handle && !window.GetPlacement().Maximized,"Escape failed to cancel native maximize capture");
            window.UseNativeCaption("Regression fallback");
            Check(!window.GetCaptionState().Custom && window.GetCaptionState().Requested && hit(80,35)!=HTCAPTION && window.GetCaptionLayout().Hit(80,35)==CaptionHit::Client,"Native fallback lost request, procedure or layout reset");
        }
#else
        Check(!window.GetCaptionState().Custom,"Linux discarded native WM decoration fallback");
#endif
        window.SetCustomCaption(requested);
#ifndef HZ_PLATFORM_WINDOWS
        (void)placement;
#endif
        std::cout<<"PASS: production caption request/fallback";
#ifdef HZ_PLATFORM_WINDOWS
        std::cout<<", Windows native hit/resize/capture checks when composition is available";
#endif
        std::cout<<"; dirty close/cancel exercised with hierarchy checks\n";
    }
    void RenderingChecks() {
        auto& e=m_Editor;auto& a=*e.m_Authoring;auto& window=Application::Get().GetWindow();
        const auto project=Project::GetActive();const auto previous=project->GetRendererRequests();
        const auto scene=e.m_EditorScene;const auto path=e.m_EditorScenePath;
        const auto text=a.SceneText();const auto savedSnapshot=a.m_SceneHistory.SavedAuthored();
        const auto name=project->GetConfig().Name;const auto form=a.m_ProjectName;
        a.m_ProjectName="Unaccepted general settings draft";
        RuntimeRendererRequests request=previous;request.VSync=false;
        Check(a.SaveRenderingRequests(request) && project->GetConfig().Name==name && a.m_ProjectName=="Unaccepted general settings draft" &&
              e.m_EditorScene==scene && e.m_EditorScenePath==path && a.SceneText()==text && a.m_SceneHistory.SavedAuthored()==savedSnapshot,
              "Renderer-only save replaced content or unrelated configuration/form draft");
        const auto accepted=Read(e.m_ProjectPath);FileSystem::WriteFileAtomically(e.m_ProjectPath,[](auto& out){out<<"External descriptor edit";});
        Check(!a.SaveRenderingRequests(previous) && !project->GetRendererRequests().VSync &&
              Read(e.m_ProjectPath)=="External descriptor edit" && e.m_EditorScene==scene && a.SceneText()==text,
              "Conflicting renderer save changed accepted config, source or scene");
        FileSystem::WriteFileAtomically(e.m_ProjectPath,[&](auto& out){out<<accepted;});
        auto runtime=previous;runtime.VSync=false;
        Check(a.SaveRenderingRequests(runtime) && a.Availability(EditorAction::Play),"Supported current GPU policy remained pending");
        Check(e.OnScenePlay(true) && !window.IsVSync(),"Play did not use portable runtime interval");
        e.OnSceneStop();Check(window.IsVSync()==a.m_Preferences.VSync && e.m_EditorScene==scene && a.SceneText()==text,"Stop did not restore editor interval/authored content");
        Check(e.OnSceneSimulate(true) && !window.IsVSync(),"Simulate did not use runtime interval");e.OnSceneStop();
        Check(window.IsVSync()==a.m_Preferences.VSync,"Simulation Stop lost editor interval");
        auto legacy=runtime;
        legacy.Version=1;
        legacy.Backend=RendererBackend::OpenGL;
        legacy.ShaderLoading=ShaderLoadingRequest::GLSLCompatibility;
        auto legacyProject=CreateRef<Project>();
        legacyProject->GetConfig()=project->GetConfig();
        legacyProject->GetConfig().Rendering=legacy;
        const auto legacyBytes=ProjectSerializer(legacyProject).SerializeText();
        FileSystem::WriteFileAtomically(e.m_ProjectPath,[&](auto& out){out<<legacyBytes;});
        auto readOnly=Project::LoadCandidate(e.m_ProjectPath);
        Check(readOnly && readOnly->GetRendererRequests().Version==1 &&
              readOnly->GetRendererRequests().Backend==legacy.Backend &&
              readOnly->GetRendererRequests().ShaderLoading==legacy.ShaderLoading &&
              Read(e.m_ProjectPath)==legacyBytes,
              "Opening legacy renderer intent altered the descriptor");
        project->GetConfig().Rendering=readOnly->GetRendererRequests();
        e.m_ProjectFile.Open(e.m_ProjectPath);
        const auto active=Renderer::GetAPI();
        Check(!a.Availability(EditorAction::Play) && !e.OnScenePlay(true) &&
              !a.RenderingRestartReason().empty() && Read(e.m_ProjectPath)==legacyBytes,
              "Legacy policy allowed Play or rewrote a rejected descriptor");
        Check(a.SaveRenderingRequests(runtime),"Explicit native migration save failed");
        const auto migrated=Project::LoadCandidate(e.m_ProjectPath);
        Check(migrated && Renderer::GetAPI()==active &&
              migrated->GetRendererRequests().Version==2 &&
              migrated->GetRendererRequests().Backend==runtime.Backend &&
              migrated->GetRendererRequests().VSync==runtime.VSync &&
              Read(e.m_ProjectFile.Backup())==legacyBytes &&
              a.Availability(EditorAction::Play),
              "Explicit native migration failed backup, publication or Play readiness");
        Check(a.SaveRenderingRequests(previous),"Renderer fixture restoration failed");a.m_ProjectName=form;
        std::cout<<"PASS: production renderer-only save, unchanged content/general draft, conflict retention, legacy migration and backup, Play/Simulate interval and Stop restoration\n";
    }
    void NativeFoundationSettingsUI() {
        auto& e=m_Editor;auto& a=*e.m_Authoring;a.PrepareSave();
        auto original=e.m_EditorScene;auto active=e.m_ActiveScene;auto selected=e.m_SceneHierarchyPanel.GetSelectedEntity();const auto selection=selected?uint64_t(selected.GetUUID()):0;
        auto history=std::move(a.m_SceneHistory);auto file=e.m_SceneFile;auto report=e.m_SceneLoad;auto path=e.m_EditorScenePath;const auto document=a.m_ActiveDocument;
        auto scene=CreateRef<Scene>();scene->SetAssets(Project::GetActive()->GetAssets());
        Check(SceneSerializer(scene).DeserializeText(SceneDefaults::CreateDocument("Settings UI",{})),"Settings UI native factory");
        e.m_EditorScene=e.m_ActiveScene=scene;e.m_SceneHierarchyPanel.SetContext(scene);a.m_SceneHistory=DocumentHistory{};a.m_SceneHistory.Bind(scene->GetIdentity());a.m_SceneHistory.MarkSaved(SceneSerializer(scene).CaptureAuthoredState());a.m_ActiveDocument=EditorDocument::Scene;
        e.m_SceneFile={};e.m_SceneLoad={};e.m_EditorScenePath=m_Directory/"native-scene-settings.hazel";
        const auto before=scene->Presentation();
        auto next=before;
        next.Background={.21404114f,.03310477f,.07323896f,1};
        next.SceneReferred=true;
        next.TemporalAA=true;
        next.Exposure.CompensationStops=-1.25f;
        next.Bloom={true,.12f,.72f};
        a.PublishPresentation(next);
        Check(scene->Presentation()==next && a.m_SceneHistory.Operations()==1,"Scene Settings change did not author through history");
        Check(a.UndoRedo(false)&&scene->Presentation()==before&&a.UndoRedo(true)&&scene->Presentation()==next,"Scene settings Undo/Redo lost values");
        Check(e.SaveScene(),"Actual scene settings Save failed");auto reopened=CreateRef<Scene>();Check(SceneSerializer(reopened).Deserialize(e.m_EditorScenePath.generic_u8string())&&reopened->Presentation()==scene->Presentation(),"Scene settings Save/reopen lost authored values");
        for(int i=0;i<2;++i){Check(e.OnScenePlay(true)&&e.m_ActiveScene->Presentation()==scene->Presentation(),"Scene settings Play copy lost presentation");e.OnSceneStop();}
        const auto authored=SceneSerializer(scene).CaptureAuthoredState();auto& camera=e.m_NavigationCamera;
        camera.RestoreOrbit({2,3,0},.2f,.3f,12);camera.RestorePlanar({-2,1},7);camera.SetNavigation(EditorNavigation::Planar);const auto planar=camera.GetViewProjection();camera.SetNavigation(EditorNavigation::Orbit);camera.SetNavigation(EditorNavigation::Planar);
        Check(camera.PlanarFocus()==glm::vec2(-2,1)&&camera.PlanarSize()==7&&camera.GetFocalPoint()==glm::vec3(2,3,0)&&camera.GetViewProjection()==planar&&camera.GetForwardDirection()==glm::vec3(0,0,-1)&&camera.GetUpDirection()==glm::vec3(0,1,0)&&SceneSerializer(scene).CaptureAuthoredState()==authored,"Navigation switching changed poses or authored scene");
        {
            const auto state=e.m_SceneState;const bool focused=e.m_ViewportFocused,hovered=e.m_ViewportHovered;
            e.m_ViewportFocused=e.m_ViewportHovered=true;ImGui::ClearActiveID();
            for(auto mode:{EditorLayer::SceneState::Edit,EditorLayer::SceneState::Simulate}){
                e.m_SceneState=mode;float size=camera.PlanarSize();
                Check(!e.RouteNavigationScroll(1,false)&&camera.PlanarSize()==size,"Unfocused camera consumed scroll");
                Check(e.RouteNavigationScroll(1,true)&&camera.PlanarSize()<size,"Edit/Simulate scroll policy diverged");
                if(!Application::Get().GetWindow().IsFocused()){
                    size=camera.PlanarSize();MouseScrolledEvent scroll(0,1);e.OnEvent(scroll);Check(camera.PlanarSize()==size&&!scroll.Handled,"Hidden native window stole scroll");
                }
            }
            e.m_SceneState=EditorLayer::SceneState::Play;float size=camera.PlanarSize();
            Check(!e.RouteNavigationScroll(1,true)&&camera.PlanarSize()==size,"Play scroll reached private editor camera");e.m_SceneState=state;e.m_ViewportFocused=focused;e.m_ViewportHovered=hovered;
            std::cout<<"PASS: shared Edit/Simulate scroll policy, native unfocused-window rejection and Play camera isolation\n";
        }
        camera.FrameBounds({-2, -1, -1}, {2, 1, 1});
        Check(camera.PlanarFocus() == glm::vec2(0) && camera.PlanarSize() >= 2,
              "Planar bounds framing failed");
        camera.SetNavigation(EditorNavigation::Orbit);
        camera.FrameBounds({-2, -1, -1}, {2, 1, 1});
        Check(camera.GetFocalPoint() == glm::vec3(0) && camera.GetDistance() > 2 &&
                  SceneSerializer(scene).CaptureAuthoredState() == authored,
              "Orbit bounds framing changed authored state or missed extent");
        e.m_EditorScene=original;e.m_ActiveScene=active;e.m_SceneFile=std::move(file);e.m_SceneLoad=std::move(report);e.m_EditorScenePath=path;a.m_SceneHistory=std::move(history);a.m_ActiveDocument=document;e.m_SceneHierarchyPanel.SetContext(original);e.m_SceneHierarchyPanel.SetSelectedEntity(original->GetEntityByUUID(selection));
        a.m_ShowSceneSettings=false;e.m_ActionError.clear();
        std::cout<<"PASS: Scene Settings history, document Undo/Redo, Save/reopen, Play/Stop and independent planar/orbit poses\n";
    }
    void NativeCreationChecks() {
        auto& e=m_Editor;auto& a=*e.m_Authoring;const auto previousProject=e.m_ProjectPath;
        const auto destination=m_Directory/std::filesystem::u8path("native project é space");
        const auto preferences=a.m_Preferences;
        a.m_Preferences.Python=(m_Directory/"no-python").generic_u8string();a.m_Preferences.SDK=(m_Directory/"no-sdk").generic_u8string();
        Check(!HazelSDK::Discover(std::filesystem::u8path(a.m_Preferences.SDK)),"Missing SDK fixture reported ready");
        Check(a.CreateProject("Content first é","ContentFirst",destination),"Production native creation required Python/SDK or failed Open");
        Check(Project::GetActive()->GetConfig().ScriptModulePath=="Scripts/Binaries/ContentFirst.dll"&&!ScriptEngine::IsInitialized(),"Fresh project borrowed classes or pretended scripts compiled");
        const auto firstScene=e.m_EditorScene;const auto initial=SceneSerializer(firstScene).CaptureAuthoredState();const auto firstPath=e.m_EditorScenePath;
        const auto workspace=EditorState::Encode(a.m_Workspace);
        a.m_SceneDefaultsDraft=Project::GetActive()->GetConfig().SceneDefaults;a.m_SceneDefaultsDraft.Perspective=true;a.m_SceneDefaultsDraft.Navigation=EditorNavigation::Orbit;a.m_SceneDefaultsDraft.Presentation.Background={.2f,.1f,.05f,1};
        Check(a.SaveNewSceneDefaults() && e.m_EditorScene==firstScene && SceneSerializer(firstScene).CaptureAuthoredState()==initial && EditorState::Encode(a.m_Workspace)==workspace,"Default settings save replaced an existing scene/workspace");
        auto invalidDefaults=a.m_SceneDefaultsDraft;invalidDefaults.Presentation.Background.a=0;bool invalidRejected=false;
        try{e.NewScene(invalidDefaults);}catch(const std::exception&){invalidRejected=true;}
        Check(invalidRejected&&e.m_EditorScene==firstScene&&SceneSerializer(firstScene).CaptureAuthoredState()==initial,"Failed New Scene retired accepted content");
        e.NewScene();Check(e.m_EditorScene->Presentation()==a.m_SceneDefaultsDraft.Presentation && e.m_EditorScene->GetPrimaryCameraEntity().GetComponent<CameraComponent>().Camera.GetProjectionType()==SceneCamera::ProjectionType::Perspective,"Production File New Scene did not use project defaults");
        Check(e.OpenScene(firstPath)&&SceneSerializer(e.m_EditorScene).CaptureAuthoredState()==initial,"New defaults rewrote existing saved scene");
        auto entity=e.m_EditorScene->CreateEntity("Content authoring without tools");entity.AddComponent<SpriteRendererComponent>();
        Check(e.SaveScene()&&e.OnScenePlay(true),"Fresh content could not save/Play without tools");e.OnSceneStop();
        const auto retained=e.m_EditorScene;const auto file=e.m_EditorScenePath;
        Check(!a.CreateProject("Existing","ContentFirst",destination)&&e.m_EditorScene==retained&&e.m_EditorScenePath==file,"Failed generation replaced valid session");
        const auto assembly=Project::GetAssetFileSystemPath(Project::GetActive()->GetConfig().ScriptModulePath);
        std::filesystem::copy_file(m_Directory/"AuthoringProject/Assets/Scripts/Binaries/Regression.dll",assembly);
        DocumentLoadReport findings;
        findings.State=DocumentLoadState::EditableWithProblems;
        findings.Problems={{0,"Scripts","Missing game module",assembly},{0,"Scripts","Different module",assembly.parent_path()/"other.dll"}};
        a.ReportOpen(e.m_ProjectPath,findings);
        Check(e.ReloadScripts() && ScriptEngine::IsInitialized() && a.m_AdmittedOpen.Resolved==1 &&
              a.m_AdmittedOpen.Targets[0].Resolved && !a.m_AdmittedOpen.Targets[1].Resolved,
              "Later valid assembly failed to retire only its own missing module finding");
        entity=e.m_EditorScene->FindEntityByName("Content authoring without tools");entity.AddComponent<ScriptComponent>().ClassName="Migration.SceneProbe";
        Check(e.OnScenePlay(true),"Prepared project unnecessarily required source SDK for scripted Play");e.OnSceneStop();
        const auto acceptedClass=ScriptEngine::GetEntityClass("Migration.SceneProbe");const auto good=Read(assembly);
        const auto candidatePath=m_Directory/"staged-game.dll";
        std::filesystem::copy_file(assembly,candidatePath);
        auto& assignment=entity.GetComponent<ScriptComponent>().ClassName;
        assignment="Migration.Absent";
        // Supply a completed compiler result with a real staged assembly. The
        // editor must publish the outcome only once class validation has run.
        const auto oldReport=a.m_Report;
        const auto build=[&](uint64_t id) {
            ConsoleOperation op;
            op.ID=id;
            op.Generation=a.m_ProjectGeneration;
            op.Project=e.m_ProjectPath.generic_u8string();
            op.Label="Build Scripts";
            op.ClockStart=std::chrono::steady_clock::now();
            op.Start=std::chrono::system_clock::now();
            e.m_Console->Begin(op);
            a.m_SetupAttempt={id,a.m_ProblemSequence,e.m_EditorScene->GetIdentity()};
            auto& report=a.m_Report;
            report={};
            report.Success=true;
            report.Outcome=ToolOutcome::Succeeded;
            report.ExitCode=0;
            report.Operation=id;
            auto& request=report.Request;
            request.Project=e.m_ProjectPath;
            request.Generation=op.Generation;
            request.Label=op.Label;
            request.Setup=SetupOperation::BuildScripts;
            request.Completion=ToolCompletion::ReloadScripts;
            request.Arguments={"script-build"};
            request.Artifact=Project::ResolveOwnedAsset(Project::GetAssetDirectory(),
                                                        Project::GetActive()->GetConfig().ScriptModulePath);
            request.StagedModule=candidatePath;
            request.Cache=candidatePath.parent_path();
            a.ApplyToolResult();
        };
        build(70001);
        const auto failed=e.m_Console->LatestFailure();
        Check(failed && failed->ID==70001 && failed->ExitCode==0 && failed->ActivationFailed &&
              failed->Artifact.empty() && failed->Diagnostic.find(assignment)!=std::string::npos &&
              a.m_Problems.at(AuthoringPanel::Issue::Build).Operation==70001 && !a.m_Report.Success &&
              !std::filesystem::exists(candidatePath) &&
              Read(assembly)==good && acceptedClass==ScriptEngine::GetEntityClass("Migration.SceneProbe") &&
              e.m_EditorScene==retained,"Rejected class replaced the live module or draft");
        assignment="Migration.SceneProbe";
        FileSystem::WriteFileAtomically(assembly,[](auto& out){out<<"invalid assembly";});
        Check(!e.ReloadScripts()&&ScriptEngine::GetEntityClass("Migration.SceneProbe")==acceptedClass,"Failed staged reload retired valid assembly/session");
        FileSystem::WriteNewFile(candidatePath,good);
        build(70002);
        const auto repaired=e.m_Console->LatestFailure();
        Check(a.m_Report.Success && repaired && repaired->ID==70001 && repaired->ResolvedBy==70002 &&
              repaired->Outcome==ToolOutcome::Failed && e.m_Console->Operations().back().Outcome==ToolOutcome::Succeeded &&
              !a.m_Problems.count(AuthoringPanel::Issue::Build) && !a.m_Problems.count(AuthoringPanel::Issue::Reload) &&
              Read(assembly)==good && e.OnScenePlay(true),"Corrected build did not activate or lost the failure");
        a.m_Report=oldReport;
        std::cout<<"PASS: compiler exit 0, rejected activation, preserved module and live class, corrected activation and pinned resolution\n";
        e.OnSceneStop();
        a.m_NewStarter = 1;
        Check(a.CreateProject("Direct native content", "DirectContent",
                              m_Directory / "native direct content"),
              "Native direct creation required unavailable SDK/Python");
        auto direct = e.m_EditorScene;
        auto directState = SceneSerializer(direct).CaptureAuthoredState();
        Check(direct->Presentation().SceneReferred &&
                  direct->GetAllEntitiesWith<DirectionalLightComponent>().size() == 1 &&
                  direct->GetAllEntitiesWith<MeshRendererComponent>().size() == 1 &&
                  !ScriptEngine::IsInitialized(),
              "Native direct preset did not create working light/mesh/presentation content");
        e.NewScene();
        Check(e.m_EditorScene->Presentation().SceneReferred &&
                  e.m_EditorScene->GetAllEntitiesWith<MeshRendererComponent>().size() == 1,
              "Native File New Scene ignored direct project defaults");
        Check(e.OpenScene(Project::GetAssetDirectory() / "Scenes/Start.hazel"),
              "Native direct reopen failed");
        e.m_Framebuffer->Bind();
        e.m_EditorScene->OnUpdateEditor(0, e.m_NavigationCamera, &e.m_RenderView, e.m_Framebuffer);
        e.m_Framebuffer->Unbind();CompleteEditorTarget(e.m_Framebuffer);
        Check(e.m_EditorScene->RenderError().empty() && e.OnScenePlay(true),
              "Native direct viewport/Play failed");
        e.OnSceneStop();
        Check(SceneSerializer(e.m_EditorScene).CaptureAuthoredState() == directState,
              "Native direct Play/Stop changed authored inputs");
        auto probeScene = CreateRef<Scene>();
        probeScene->SetAssets(direct->GetAssets());
        probeScene->Presentation().SceneReferred = true;
        auto probeEntity = probeScene->CreateEntity("Reflection probe history");
        auto &probe = probeEntity.AddComponent<ReflectionProbeComponent>();
        DocumentHistory probeHistory;
        probeHistory.Bind(probeScene->GetIdentity());
        UIInspectorEditing probeEdit;
        auto before = UIEditValues::Capture(probeEntity), after = before;
        after.Probe->Environment = direct->Presentation().Environment.Asset;
        after.Probe->ProjectionOffset = {1, 0, 0};
        after.Probe->ProjectionHalfSize = {5, 4, 4};
        after.Probe->Enabled = true;
        PropertyUI::EditActivity committed;
        committed.Changed = committed.Committed = true;
        Check(probeEdit.Edit(*probeScene, &probeHistory, probeEntity.GetUUID(), "Reflection Probe",
                             before, after, committed, 0) && probe.Enabled &&
              probe.ProjectionOffset.x == 1 && probeHistory.Undo(*probeScene) && !probe.Enabled &&
              probe.ProjectionOffset.x == 0 && probe.Environment.empty() &&
              probeHistory.Redo(*probeScene) && probe.Enabled && probe.Environment == direct->Presentation().Environment.Asset,
              "Reflection probe inspector Undo/Redo lost authored fields");
        std::cout << "PASS: Reflection probe inspector transaction and exact Undo/Redo\n";
        if (std::getenv("HAZEL_TEST_PROBE_BAKE"))
        {
            auto bakeScene = e.m_EditorScene;
            auto bakedEntity = bakeScene->CreateEntity("Static bake history");
            bakedEntity.GetComponent<TransformComponent>().Translation = {0, 1, 2};
            auto &value = bakedEntity.AddComponent<ReflectionProbeComponent>();
            value.BakeResolution = 128;
            auto bake = [&] {
                a.StartProbeBake(bakedEntity);
                Check(bool(a.m_ProbeBake), "Editor did not start probe capture");
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
                while (a.m_ProbeBake)
                {
                    a.AdvanceProbeBake();
                    a.PollTools();
                    Check(std::chrono::steady_clock::now() < deadline, "Editor probe bake timed out");
                    std::this_thread::sleep_for(std::chrono::milliseconds(3));
                }
                Check(a.m_Report.Success && !value.Environment.empty(), "Editor did not accept probe bake: " + a.m_Report.Output);
            };
            bake();
            const auto first = value.Environment;
            Check(a.m_SceneHistory.Undo(*bakeScene) && value.Environment.empty() &&
                  a.m_SceneHistory.Redo(*bakeScene) && value.Environment == first,
                  "First probe assignment did not round-trip through history");
            bake();
            const auto second = value.Environment;
            Check(second != first && a.m_SceneHistory.Undo(*bakeScene) && value.Environment == first &&
                  a.m_SceneHistory.Redo(*bakeScene) && value.Environment == second,
                  "Rebake replaced the immutable asset or broke history");
            a.StartProbeBake(bakedEntity);
            Check(bool(a.m_ProbeBake), "Could not start cancellation fixture");
            a.CancelProbeBake();
            Check(!a.m_ProbeBake && value.Environment == second, "Cancelled editor capture changed accepted assignment");
            const auto bytes = SceneSerializer(bakeScene).SerializeText();
            auto reloaded = CreateRef<Scene>();
            auto assetRoot = bakeScene->GetAssets();
            SceneSerializer reader(reloaded, assetRoot->Root(), false, assetRoot);
            Check(reader.DeserializeText(bytes, false) &&
                  reloaded->GetEntityByUUID(bakedEntity.GetUUID()).GetComponent<ReflectionProbeComponent>().Environment == second,
                  "Baked assignment did not survive scene reload");
            std::cout << "PASS: Editor capture, preparation, rebake, cancellation, reload and Undo/Redo\n";
        }
        SlotOwnershipChecks();
        SharedEditingChecks();
        RepairOwnershipChecks();
        a.m_NewStarter = 0;
        a.m_Preferences=preferences;Check(e.OpenProject(previousProject),"Native creation fixture restore failed");e.m_ActionError.clear();
        std::cout<<"PASS: production native create/Open without Python/SDK, content save/script-free Play, failed creation retention, later staged reload and prepared scripted Play/failed reload preservation\n";
    }
    void WorkspaceChecks() {
        auto& e=m_Editor;auto& a=*e.m_Authoring;
        const auto project=e.m_ProjectPath;
        auto remembered=Scene::Copy(e.m_EditorScene);remembered->SetName("Remembered workspace scene");
        remembered->CreateEntityWithUUID(112233,"Remembered selection");
        const auto path=Project::GetAssetDirectory()/"Scenes/workspace-restart.hazel";
        const auto text=SceneSerializer(remembered).SerializeText();FileSystem::WriteNewFile(path,text);
        a.m_Workspace.Scene="Scenes/workspace-restart.hazel";a.m_Workspace.Entity=112233;
        a.m_Workspace.Focus={2,1,0};a.m_Workspace.Distance=13;a.m_Workspace.Sections["Transform"]=false;
        a.m_State->SaveWorkspace(project,a.m_Workspace);a.m_State->Session.LastProject=project.generic_u8string();a.m_State->SaveSession();
        a.Startup({"EditorSmoke"});
        Check(e.m_EditorScenePath==path && e.m_EditorScene->GetName()=="Remembered workspace scene" &&
              e.m_SceneHierarchyPanel.GetSelectedEntity().GetUUID()==112233 && e.m_NavigationCamera.GetDistance()==13,
              "Production startup did not restore accepted scene/camera/selection");
        // F5 without a project must restore the last successful selection, not the launch example.
        const auto selected=project.parent_path()/std::filesystem::u8path("selected project é.hproj");
        FileSystem::WriteNewFile(selected,ProjectSerializer(Project::GetActive()).SerializeText());
        Check(e.OpenProject(selected) && e.SaveProject(),"Selected project open/save failed");
        a.FlushWorkspace(); // Same persistence used by orderly editor shutdown.
        auto* gui=Application::Get().GetImGuiLayer();
        a.m_State=std::make_unique<EditorState>(gui->OwnsWorkspace(),gui->InstanceToken());
        const auto prelaunch=EditorRendererLaunch::Read({"EditorSmoke"});
        a.Startup({"EditorSmoke"});
        Check(prelaunch.Project==selected && e.m_ProjectPath==selected &&
              a.m_State->Session.LastProject==selected.generic_u8string(),
              "Fresh prelaunch/startup did not restore the project selected and saved after launch");
        a.Startup({"EditorSmoke","--project",project.generic_u8string()});
        Check(e.m_ProjectPath==project && e.m_EditorScenePath==path,
              "Intentional explicit project lost precedence over the remembered selection");
        const auto retained=e.m_EditorScene;const auto draft=a.SceneText();
        a.Startup({"EditorSmoke","--project",(m_Directory/"missing-explicit.hproj").generic_u8string()});
        Check(e.m_EditorScene==retained && a.SceneText()==draft,"Bad explicit launch fell back/replaced valid session");
        a.m_Workspace.Scene="Scenes/missing-remembered.hazel";a.m_State->SaveWorkspace(project,a.m_Workspace);
        a.Startup({"EditorSmoke"});
        Check(e.m_EditorScenePath==Project::GetAssetFileSystemPath(Project::GetActive()->GetConfig().StartScene) && !a.m_MissingScene.empty(),
              "Missing remembered scene did not retain validated startup/Locate route");
        const auto fallback=e.m_EditorScene;
        a.Startup({"EditorSmoke","--no-restore"});
        Check(e.m_EditorScene==fallback,"No-restore replaced an existing valid document");
        a.m_Workspace={};a.m_MissingScene.clear();a.m_State->SaveWorkspace(project,a.m_Workspace,true);
        Check(e.OpenProject(project),"Workspace fixture could not restore original project");
        e.m_ActionError.clear();
        std::cout<<"PASS: production startup restores workspace, explicit failure retains session, missing remembered scene falls back safely, no-restore and reset preserve content\n";
    }
    void SlotOwnershipChecks() {
        auto& e=m_Editor;
        auto& a=*e.m_Authoring;
        const auto project=e.m_ProjectPath;
        e.NewScene(SceneDefaults::DirectDefaults());
        auto scene=e.m_EditorScene;
        auto assets=scene->GetAssets();
        const auto root=assets->Root();
        auto cube=scene->GetEntityByUUID(2);
        const auto mesh=cube.GetComponent<MeshRendererComponent>().Mesh;
        const auto resolved=assets->Mesh(mesh);
        Check(resolved.Accepted && !resolved.Accepted->Definition.Slots.empty(),"Missing starter slot");
        const auto slot=resolved.Accepted->Definition.Slots.front();
        auto peer=scene->CreateEntity("Second material user");
        peer.AddComponent<MeshRendererComponent>().Mesh=mesh;
        const auto peerID=peer.GetUUID();
        const auto original=Read(root/slot.Material);
        const auto saved=ReadMaterialText(original);
        const std::filesystem::path target="Materials/Slot copy.hmat";
        const std::filesystem::path retained="Materials/Retained.hmat";
        const auto before=a.SceneText();
        auto& panel=e.m_SceneHierarchyPanel;
        Check(panel.SetSelectedEntity(cube) && a.m_Materials.Open(slot.Material),"Cannot open shared starter material");
        auto draft=saved;
        draft.Metallic=.8125f;
        a.m_Materials.m_Document->Edit(draft);
        a.m_Materials.BeginCreate("Materials",true);
        auto duplicate=draft;
        duplicate.Name+=" copy";
        Check(a.m_Materials.m_Create && a.m_Materials.m_CreateValues==duplicate &&
              panel.HasMaterialDraft(slot.Material),"Duplicate ignored draft or slot hid draft state");
        a.m_Materials.m_Create=false;
        panel.BeginSlotCopy(slot.ID,slot.Material,false);
        panel.m_SlotCopy.Destination=target.generic_u8string();
        panel.CancelSlotCopy();
        Check(!std::filesystem::exists(root/target) && before==a.SceneText(),"Cancel changed file or assignment");
        panel.BeginSlotCopy(slot.ID,slot.Material,false);
        panel.m_SlotCopy.Destination=target.generic_u8string();
        assets->Reload(slot.Material);
        Check(!panel.ApplySlotCopy() && !std::filesystem::exists(root/target),"Old copy action survived refresh");

        // Force a rejection after create and preview. The file must survive
        // and the live entity must return to inheritance without a transaction.
        DocumentHistory blocked(0);
        blocked.Bind(scene->GetIdentity());
        SceneHierarchyPanel limited(scene);
        limited.BindHistory(&blocked);
        limited.SetSelectedEntity(cube);
        limited.BeginSlotCopy(slot.ID,slot.Material,false);
        limited.m_SlotCopy.Destination=retained.generic_u8string();
        auto expected=saved;
        expected.Name+=" copy";
        Check(!limited.ApplySlotCopy() && limited.m_SlotCopy.Retained==retained &&
              ReadMaterial(root/retained)==expected && before==a.SceneText() &&
              !blocked.Active() && !blocked.Operations(),"Rejected assignment lost its file or changed the scene");

        panel.BeginSlotCopy(slot.ID,slot.Material,false);
        panel.m_SlotCopy.Destination=slot.Material.generic_u8string();
        Check(!panel.ApplySlotCopy() && Read(root/slot.Material)==original && before==a.SceneText(),
              "Copy overwrote source or changed the slot");
        panel.m_SlotCopy.Destination=target.generic_u8string();
        Check(panel.ApplySlotCopy(),panel.m_SlotCopy.Error);
        auto assigned=[&](const Ref<Scene>& document) {
            return document->GetEntityByUUID(2).GetComponent<MeshRendererComponent>().Materials.at(slot.ID)==target &&
                   document->GetEntityByUUID(peerID).GetComponent<MeshRendererComponent>().Materials.empty();
        };
        Check(assigned(scene) && ReadMaterial(root/target)==expected && a.m_Materials.Dirty() &&
              a.m_Materials.m_Document->Draft()==draft && Read(root/slot.Material)==original,
              "Copy moved peer, used unsaved changes or lost shared draft");
        a.m_ActiveDocument=EditorDocument::Scene;
        Check(a.m_SceneHistory.Operations()==1 && a.UndoRedo(false) && a.SceneText()==before &&
              ReadMaterial(root/target)==expected && a.UndoRedo(true) && assigned(scene),
              "Undo did not restore inheritance or redo did not restore copy");
        a.m_Materials.Close(); // discard only the isolated fixture draft
        const auto path=root/"Slot ownership.hazel";
        Check(e.SerializeScene(scene,path) && e.OpenScene(path) && assigned(e.m_EditorScene),
              "Slot assignment changed on scene reopen");
        Check(e.OnScenePlay(true),e.m_ActionError);
        Check(assigned(e.m_ActiveScene),"Play changed the local assignment");
        e.OnSceneStop();

        // Give the copied file one shared source texture before copying a
        // local override from the detached prefab inspector.
        const std::filesystem::path image="Materials/Shared.tga";
        unsigned char pixels[18+16]{};
        pixels[2]=2;pixels[12]=pixels[14]=2;pixels[16]=32;pixels[17]=0x20;
        FileSystem::WriteNewFile(root/image,std::string(reinterpret_cast<const char*>(pixels),sizeof(pixels)));
        MaterialDocument textured(assets);
        textured.Open(target);
        expected.Textures[size_t(MaterialTexture::BaseColor)].Image=image;
        textured.Edit(expected);
        textured.Save();
        const std::filesystem::path prefab="Slot user.hprefab", local="Materials/Prefab copy.hmat";
        Prefab::Save(root,prefab,e.m_EditorScene,e.m_EditorScene->GetEntityByUUID(2),false,WriteMode::CreateNew);
        a.SelectAsset(root/prefab);
        Check(a.m_PrefabScene && a.m_ActiveDocument==EditorDocument::Prefab,"Prefab inspector did not open");
        auto& inspector=a.m_PrefabInspector;
        inspector.BeginSlotCopy(slot.ID,target,true);
        inspector.m_SlotCopy.Destination=local.generic_u8string();
        Check(inspector.ApplySlotCopy(),inspector.m_SlotCopy.Error);
        auto slotPath=[&](const Ref<Scene>& doc) {
            return Prefab::GetEntity(doc).GetComponent<MeshRendererComponent>().Materials.at(slot.ID);
        };
        Check(a.UndoRedo(false) && slotPath(a.m_PrefabScene)==target && a.UndoRedo(true) &&
              slotPath(a.m_PrefabScene)==local && assigned(e.m_EditorScene) && a.SaveActive(),
              "Prefab copy crossed owners or did not save");
        auto reopened=Prefab::Load(root,prefab);
        auto dependencies=AuditMeshBinding(root,Prefab::GetEntity(reopened).GetComponent<MeshRendererComponent>());
        expected.Name+=" copy";
        Check(slotPath(reopened)==local && ReadMaterial(root/local)==expected &&
              std::find(dependencies.begin(),dependencies.end(),local)!=dependencies.end() &&
              std::find(dependencies.begin(),dependencies.end(),image)!=dependencies.end(),
              "Reopened prefab lost copied file or shared image dependency");
        Check(e.OpenProject(project),"Could not restore the project after slot workflow");
        std::cout<<"PASS: saved slot copy, shared draft, cancel, refresh, no overwrite, retained rejection, scene/prefab history, reopen, Play and shared dependencies\n";
    }
    void SharedEditingChecks() {
        auto& editor=m_Editor;
        auto& owner=*editor.m_Authoring;
        const auto project=editor.m_ProjectPath;
        editor.NewScene();
        auto scene=editor.m_EditorScene;
        auto& panel=editor.m_SceneHierarchyPanel;
        Check(panel.AddUI(11),"Cannot create a UI slider for range history");
        auto slider=panel.GetSelectedEntity();
        auto& history=owner.m_SceneHistory;
        const auto count=history.Operations();
        const auto initial=owner.SceneText();
        UIInspectorEditing gesture;
        PropertyUI::EditActivity activity;
        activity.Item=431;activity.Changed=true;activity.Label="Maximum";
        auto move=[&](float maximum) {
            const auto before=UIEditValues::Capture(slider);
            auto next=before;
            next.Slider->Maximum=maximum;
            return gesture.Edit(*scene,&history,slider.GetUUID(),"UI Slider",before,next,activity,activity.Item);
        };
        Check(move(1.125f) && move(1.25f) && history.Operations()==count,"Range preview entered history");
        gesture.Poll(*scene,&history,slider.GetUUID(),true,true,true,activity.Item);
        Check(owner.SceneText()==initial && history.Operations()==count,"Escape changed range history");
        constexpr float exact=1.015625f;
        Check(move(1.25f) && move(exact),"Range edit rejected");
        gesture.Poll(*scene,&history,slider.GetUUID(),true,true,false,0);
        owner.m_ActiveDocument=EditorDocument::Scene;
        Check(history.Operations()==count+1 && owner.CurrentHistory().CanUndo &&
              owner.UndoRedo(false) && owner.SceneText()==initial && owner.UndoRedo(true) &&
              slider.GetComponent<UISliderComponent>().Maximum==exact,"Range did not undo or retain precision");
        const auto authored=owner.SceneText();
        Check(!move(-1),"Invalid slider range published");
        gesture.Finish(*scene,&history,true);
        Check(authored==owner.SceneText(),"Rejected range damaged the accepted draft");

        auto& graph=owner.m_SkeletalGraph;
        const auto assets=Project::GetActive()->GetAssets();
        const auto path=assets->Root()/"HistoryRoute.hskgraph";
        SkeletalGraph fixture;
        fixture.ID="history";
        fixture.States.clear();
        fixture.Poses.emplace().Root=EmptyPoseSubgraph();
        fixture.Parameters.push_back({"Speed",GraphParameterType::Float,1});
        const auto bytes=WriteSkeletalGraph(fixture);
        FileSystem::WriteNewFile(path,bytes);
        graph.Open(assets,path);
        owner.m_ActiveDocument=EditorDocument::SkeletalGraph;
        const auto document=graph.Identity();
        Check(!owner.CurrentHistory().CanUndo && !graph.Dirty(),"Graph borrowed the scene history");
        graph.m_Draft.Parameters.front().Default=.125;
        graph.m_EditPending=graph.m_Dirty=true;
        graph.CancelGesture();
        Check(!graph.Dirty() && graph.m_Draft.Parameters.front().Default==1 &&
              !graph.CanUndo(),"Cancelling an input edit changed the graph");
        graph.m_Draft.Parameters.front().Default=.015625;
        graph.m_Draft.Validate();
        graph.m_EditPending=graph.m_Dirty=true;
        graph.FinishEdit();
        auto route=owner.CurrentHistory();
        Check(!route.Reason && route.Identity==document && route.Undo=="Undo graph edit" &&
              route.CanUndo && !route.CanRedo && owner.UndoRedo(false) && !graph.Dirty() &&
              graph.m_Draft.Parameters.front().Default==1,"Graph undo did not follow the active document");
        graph.m_StatePositions["output"]={50,30};
        graph.m_Moving=graph.m_LayoutDirty=true;
        owner.CancelEdits();
        Check(!graph.Dirty() && graph.m_StatePositions.empty() && graph.CanRedo(),
              "Cancelling a node drag lost the previous layout or redo");
        owner.m_ActiveDocument=EditorDocument::UIStyle;
        Check(owner.CurrentHistory().Reason && !owner.CurrentHistory().CanUndo,"UI Style offered scene history");
        owner.m_ActiveDocument=EditorDocument::Scene;
        Check(owner.CurrentHistory().Identity==scene->GetIdentity() && !owner.CurrentHistory().CanRedo,
              "Scene borrowed graph history");
        owner.m_ActiveDocument=EditorDocument::SkeletalGraph;
        Check(owner.CurrentHistory().CanRedo && owner.UndoRedo(true) &&
              graph.m_Draft.Parameters.front().Default==.015625 && owner.SceneText()==authored &&
              Read(path)==bytes,"Graph redo touched the scene or saved the draft");
        graph.Open(assets,path);
        Check(graph.Identity()!=document && !graph.Dirty() && !graph.CanUndo() && !graph.CanRedo(),
              "Graph replacement reused revision history");
        graph.Close();
        Check(editor.OpenProject(project),"Could not restore the project after shared editing");
        std::cout<<"PASS: range precision, cancellation and invalid input, graph history route, cancel with redo, document isolation\n";
    }
    void RepairOwnershipChecks() {
        auto& e=m_Editor;
        auto& a=*e.m_Authoring;
        // Cross the actual external panel transitions, including paths where the
        // render-time "reset" local is false. Compare retained sequence IDs and copy.
        ConsoleModel::Limits limits;
        limits.RetainedEntries=3;
        auto model=std::make_shared<ConsoleModel>(limits);
        ConsolePanel panel(model);
        auto append=[&](uint64_t operation) {
            model->Append(ConsoleSource::Tool,spdlog::level::info,"row",operation);
            model->Pump();
        };
        auto checkRows=[&] {
            panel.RefreshRows(false);
            std::vector<uint64_t> ids;
            for (const auto* row:model->Filtered(panel.Filter())) ids.push_back(row->Sequence);
            const auto copy=model->Copy(panel.Filter());
            Check(ids==panel.m_Visible && std::count(copy.begin(),copy.end(),'\n')==static_cast<int>(ids.size()) &&
                  copy==model->Copy(panel.Filter(),panel.m_Visible),"Console visible IDs disagree with Copy visible");
        };
        append(1);append(2);append(1);checkRows();
        panel.ShowOperation(2);checkRows();
        append(2);append(1);checkRows();
        panel.ShowMessages();checkRows();
        panel.ShowOperation(1);checkRows();
        model->Clear();checkRows();
        append(2);checkRows();
        panel.ShowMessages();checkRows();
        model->Clear();
        append(5);append(5);append(5);checkRows();
        Check(panel.m_Rows.size()==1 && panel.m_Rows.front().Last-panel.m_Rows.front().First==2 &&
              panel.m_Counts[spdlog::level::info]==1,"Consecutive repeats did not form one group");
        panel.m_Selected={panel.m_Visible[0],panel.m_Visible[1]};
        panel.m_Detail=panel.m_Selected.back();
        const auto selection=panel.m_Selected;
        panel.BrowseOccurrence(selection.front());
        Check(panel.m_Selected==selection && panel.m_Detail==selection.front() &&
              model->Copy(panel.Filter(),panel.m_Selected)==model->Copy(panel.Filter(),selection),
              "Browsing a selected duplicate dropped another selected occurrence");
        panel.m_Detail=panel.m_Rows.front().First;
        panel.m_Selected={panel.m_Detail};
        append(5);checkRows();
        Check(!panel.m_Detail && panel.m_Selected.empty() && panel.m_Rows.size()==1 &&
              panel.m_Rows.front().First==panel.m_Visible.front(),"Partial eviction retained an old occurrence");
        model->NextContext();
        append(5);checkRows();
        Check(panel.m_Rows.size()==2,"Identical messages from different documents collapsed");
        model->Append(ConsoleSource::Managed,spdlog::level::warn,"row",5);
        append(5);
        panel.Restore(1u<<spdlog::level::info,0x7f,"ROW",true);
        checkRows();
        Check(panel.m_Rows.size()==2 && panel.m_Counts[spdlog::level::warn]==1,
              "Hidden warning incorrectly joined two groups");
        model->Clear();
        model->Append(ConsoleSource::Tool,spdlog::level::info,"row",5);
        model->Append(ConsoleSource::Tool,spdlog::level::info,"row",6);
        model->Append(ConsoleSource::App,spdlog::level::info,"row",6);
        model->Pump();
        checkRows();
        Check(panel.m_Rows.size()==3,"Operation or source identity lost");
        model->Clear();
        for (int i=0;i<3;++i) model->Append(ConsoleSource::App,spdlog::level::info,"row",6);
        model->Pump();
        panel.m_Group=false;
        panel.m_RowsChanged=true;
        checkRows();
        Check(panel.m_Rows.size()==3,"Ungroup failed to restore each occurrence");
        model->Clear();
        panel.Restore(0x3f,0x7f,"",true);
        panel.m_Group=true;
        model->Receive({spdlog::level::info,{},"HAZEL","LoadingTime","timing"});
        model->Receive({spdlog::level::info,{},"APP","Managed","timing"});
        model->Pump();
        checkRows();
        Check(panel.m_Rows.size()==1 && panel.Find(panel.m_Rows.front().First)->Source==ConsoleSource::Managed,
              "Diagnostic classification hid script Info");
        panel.m_Filter.Diagnostics=true;
        panel.m_RowsChanged=true;
        checkRows();
        Check(panel.m_Rows.size()==2,"Developer detail lost a load timing");
        std::cout<<"PASS: Console runs, context, hidden boundaries, counts, partial eviction and copy parity\n";

        const auto project=e.m_ProjectPath;
        e.NewScene(SceneDefaults::DirectDefaults());
        const auto path=m_Directory/"repair-targets.hazel";
        auto cube=e.m_EditorScene->GetEntityByUUID(2);
        const auto original=cube.GetComponent<MeshRendererComponent>().Mesh;
        cube.GetComponent<MeshRendererComponent>().Mesh="Gone.hmesh";
        e.m_EditorScene->CreateEntityWithUUID(64,"B").AddComponent<MeshRendererComponent>().Mesh="Other.hmesh";
        FileSystem::WriteNewFile(path,SceneSerializer(e.m_EditorScene).SerializeText());
        Check(e.OpenScene(path) && a.HasOpenProblems(),"A + B were not admitted with problems");
        const auto finding=[&](uint64_t id) {
            const auto& rows=a.m_AdmittedOpen.Report.Problems;
            const auto it=std::find_if(rows.begin(),rows.end(),[&](const auto& p) {
                return p.Entity==id && p.Property=="Mesh asset";
            });
            return size_t(it-rows.begin());
        };
        const auto first=a.m_AdmittedOpen.Operation;
        const auto item=finding(2);
        Check(a.LocateOpen(first,item) && e.m_SceneHierarchyPanel.GetSelectedEntity().GetUUID()==2,
              "Missing mesh has no safe route");
        auto camera=e.m_EditorScene->GetEntityByUUID(1);
        camera.GetComponent<TagComponent>().Tag="Other edit";
        e.m_SceneHierarchyPanel.SetSelectedEntity(camera);
        const auto before=a.SceneText();
        Check(!e.OpenScene(m_Directory/"rejected-absent.hazel") && a.CurrentOpen(a.m_RejectedOpen.Operation) &&
              !a.LocateOpen(a.m_RejectedOpen.Operation,item) && a.SceneText()==before &&
              e.m_SceneHierarchyPanel.GetSelectedEntity()==camera && a.LocateOpen(first,item),
              "Rejected candidate took over the admitted targets, draft or selection");
        e.m_EditorScene->GetEntityByUUID(64).GetComponent<MeshRendererComponent>().Mesh=original;
        Check(e.SaveScene() && a.HasOpenProblems() && a.CurrentTarget(first,item),
              "A save alone resolved an unresolved reference");
        Check(e.OpenScene(path) && !a.LocateOpen(first,item) &&
              finding(64)==a.m_AdmittedOpen.Report.Problems.size(),"Same path reused an operation or kept repaired B");
        const auto second=a.m_AdmittedOpen.Operation;
        const auto remaining=finding(2);
        Check(a.LocateOpen(second,remaining),"Repair of B retired A");
        camera=e.m_EditorScene->GetEntityByUUID(1);
        e.m_SceneHierarchyPanel.SetSelectedEntity(camera);
        e.m_EditorScene->DestroyEntity(e.m_EditorScene->GetEntityByUUID(2));
        e.m_EditorScene->CreateEntityWithUUID(2,"Reused").AddComponent<MeshRendererComponent>().Mesh="Gone.hmesh";
        Check(!a.LocateOpen(second,remaining) && e.m_SceneHierarchyPanel.GetSelectedEntity()==camera,
              "Recreated entity inherited a repair action");
        Check(e.OpenScene(path),"Failed to repeat missing mesh Open");
        const auto third=a.m_AdmittedOpen.Operation;
        e.NewScene(SceneDefaults::DirectDefaults());
        camera=e.m_EditorScene->GetEntityByUUID(1);
        e.m_SceneHierarchyPanel.SetSelectedEntity(camera);
        Check(e.m_EditorScene->GetEntityByUUID(2).GetComponent<MeshRendererComponent>().Mesh==original &&
              !a.HasOpenProblems() && !a.LocateOpen(third,remaining) && !a.CurrentOpen(third) &&
              e.m_SceneHierarchyPanel.GetSelectedEntity()==camera,
              "Healthy replacement with the same UUID inherited a repair action");

        // Feed completed reports at the owner boundary, after process/manifest
        // verification. Real native follow-up is covered by the import workflow.
        const auto previous=a.m_Report;
        const auto result=[&](const char* path, uint64_t id, uint64_t op, ToolOutcome outcome, bool issue=true) {
            if (issue) a.m_Reimport={op,a.m_ProjectGeneration,id,1,path};
            auto& report=a.m_Report;
            report={};
            report.Operation=op;
            report.Request.Project=e.m_ProjectPath;
            report.Request.Generation=a.m_ProjectGeneration;
            report.Request.Completion=ToolCompletion::RefreshImportedAssets;
            report.Request.Arguments={"reimport-glb",project.generic_u8string(),path};
            report.Outcome=outcome;
            report.Success=outcome==ToolOutcome::Succeeded;
            a.UpdateToolProblems();
        };
        const auto kind=AuthoringPanel::Issue::Import;
        result("A.himport",11,21,ToolOutcome::Failed);
        const auto failedA=a.m_Problems.at({kind,"A.himport"});
        result("B.himport",12,22,ToolOutcome::Failed);
        result("A.himport",11,23,ToolOutcome::Cancelled);
        result("B.himport",12,24,ToolOutcome::Succeeded);
        result("A.himport",11,21,ToolOutcome::Succeeded,false);
        Check(a.Current(failedA) && !a.m_Problems.count({kind,"B.himport"}),
              "Late result, cancellation or unrelated import retired A");
        using Issue=AuthoringPanel::Issue;
        const auto setup=[&](uint64_t id, SetupOperation tool, ToolOutcome outcome, bool start=true) {
            if (start) a.m_SetupAttempt={id,a.m_ProblemSequence,e.m_EditorScene->GetIdentity()};
            auto& report=a.m_Report;
            report={};
            report.Operation=id;
            report.Request.Project=e.m_ProjectPath;
            report.Request.Generation=a.m_ProjectGeneration;
            report.Request.Setup=tool;
            if (tool==SetupOperation::BuildScripts) report.Request.Completion=ToolCompletion::ReloadScripts;
            report.Outcome=outcome;
            report.Success=outcome==ToolOutcome::Succeeded;
            a.UpdateToolProblems();
        };
        const auto scripts=SetupOperation::BuildScripts;
        setup(31,scripts,ToolOutcome::Failed);
        const auto failure=a.m_Problems.at(Issue::Build);
        setup(32,SetupOperation::Export,ToolOutcome::Failed);
        const auto packaging=a.m_Problems.at(Issue::ExportPackage);
        setup(33,scripts,ToolOutcome::Cancelled);
        setup(33,scripts,ToolOutcome::Succeeded,false);
        a.m_SetupAttempt={35,a.m_ProblemSequence,e.m_EditorScene->GetIdentity()};
        setup(34,scripts,ToolOutcome::Succeeded,false);
        Check(a.Current(failure) && a.Current(packaging) && a.Current(failedA),"Stale report retired a live issue");
        a.Report(Issue::Reload,"Newer reload failed","Unrelated edit");
        setup(35,scripts,ToolOutcome::Succeeded,false);
        Check(!a.Current(failure) && a.Current(packaging) && a.Current(failedA) && a.m_Problems.count(Issue::Reload),
              "Build retired an unrelated or newer problem");
        setup(36,SetupOperation::Export,ToolOutcome::Succeeded);
        Check(!a.Current(packaging) && a.Current(failedA),"Export retired an import");
        const auto root=Project::GetAssetDirectory();
        using Location=AuthoringPanel::CompilerLocation;
        const auto location=Location::Parse("  Source/Example.cs(2,3): error CS0001: invalid expression");
        std::string source;
        Check(location.Line==2 && location.Column==3 &&
              location.Read(root,source)==std::filesystem::canonical(root/"Scripts/Source/Example.cs"),
              "Missing project-local compiler location");
        const auto& buildIdentity=BuildIdentity::Current();
        const auto cache=m_Directory/"projects"/AssetHash(e.m_ProjectPath.u8string()).substr(0,16)/
            buildIdentity.OutputName(buildIdentity.ToolConfiguration())/"compile-bigk0bri"/"Scripts";
        const auto diagnostic=(cache/"Source/Example.cs").generic_u8string()+"(2,7): error CS1001: Identifier expected";
        const auto staged=Location::Parse(diagnostic,e.m_ProjectPath.generic_u8string());
        Check(staged.File=="Source/Example.cs" && staged.Column==7 &&
              staged.Read(root,source)==std::filesystem::canonical(root/"Scripts/Source/Example.cs"),
              "Compiler snapshot did not navigate back to the project source");
        bool refused=false;
        try { Location::Parse(diagnostic,(root/"Different.hproj").generic_u8string()).Read(root,source); }
        catch (const std::exception&) { refused=true; }
        Check(refused,"Compiler snapshot from another project was remapped");
        for (const auto& invalid:{"../../Example.cs(1,1): error CS0001","Source/Example.cs(999999,1): error CS0001",
                                  "Source/Example.cs(0,1): error CS0001","Source/Example.cs(1,0): error CS0001"}) {
            bool rejected=false;
            try { Location::Parse(invalid).Read(root,source); }
            catch (const std::exception&) { rejected=true; }
            Check(rejected,"Invalid script location was admitted");
        }
        a.m_Report=previous;
        Check(e.OpenProject(project) && !a.Current(failedA) && !a.CurrentOpen(third),"Project reused stale repair actions");
        std::cout<<"PASS: Console operation filters/Clear/eviction, Gone.hmesh at 2, rejected and reopened scenes, repair B only, stale imports and lifetime reuse\n";
    }
    void RecoveryChecks() {
        auto& e=m_Editor;auto& a=*e.m_Authoring;
        const auto project=e.m_ProjectPath;
        auto previous=e.m_EditorScene;
        auto entity=previous->CreateEntity("Unsaved recovery sentinel");
        entity.AddComponent<UIRectComponent>();
        auto values=UIEditValues::Capture(entity),changed=values;changed.Rect->Offset.x=7;
        UIInspectorEditing edit;PropertyUI::EditActivity immediate;immediate.Changed=immediate.Committed=true;
        Check(edit.Edit(*previous,&a.m_SceneHistory,entity.GetUUID(),"Recovery sentinel",values,changed,immediate,0),"Recovery history setup failed");
        const auto historyCount=a.m_SceneHistory.Operations();
        e.m_SceneHierarchyPanel.SetSelectedEntity(entity);
        const auto draft=a.SceneText();const auto selection=entity.GetUUID();
        const auto future=m_Directory/"future-scene.hazel";
        const std::string unknown="SceneVersion: 99\nScene: Future\nEntities: []\n";
        FileSystem::WriteFileAtomically(future,[&](auto& out){out<<unknown;});
        a.Guard(OperationIntent::OpenScene,[&]{return e.OpenScene(future);});
        Check(a.m_Documents.Pending(),"Unknown scene replacement skipped dirty guard");
        a.m_ResolvingDocumentAction=true;
        Check(!a.m_Documents.Resolve(GuardChoice::Discard,a.Documents(),[&](const auto& doc){return a.SaveDocument(doc);}),"Unknown scene replaced the session");
        a.m_ResolvingDocumentAction=false;
        Check(e.m_EditorScene==previous && a.SceneText()==draft && Read(future)==unknown && e.m_SceneHierarchyPanel.GetSelectedEntity().GetUUID()==selection,"Rejected schema lost draft/source/selection");
        Check(a.m_SceneHistory.Identity()==previous->GetIdentity()&&a.m_SceneHistory.Operations()==historyCount,"Failed recovery replacement lost history");
        a.m_Documents.Resolve(GuardChoice::Cancel,a.Documents(),{});
        const auto missing=m_Directory/"recoverable-scene.hazel";
        const std::string source=u8"SceneVersion: 3\nPresentation: {Mode: DisplayReferred, Background: [0, 0, 0, 1]}\nScene: Recovery é\nEntities:\n  - Entity: 42\n    Relationship: {Parent: 0, Order: 0}\n    TagComponent: {Tag: Unresolved}\n    SpriteRendererComponent:\n      Color: [1, 1, 1, 1]\n      TexturePath: Textures/no file é.png\n      TilingFactor: 1\n";
        FileSystem::WriteFileAtomically(missing,[&](auto& out){out<<source;});
        a.Guard(OperationIntent::OpenScene,[&]{return e.OpenScene(missing);});
        Check(a.m_Documents.Pending(),"Recovery Open skipped dirty guard");
        a.m_Documents.Resolve(GuardChoice::Cancel,a.Documents(),{});
        Check(e.m_EditorScene==previous && a.SceneText()==draft,"Cancelled recovery Open changed draft");
        a.Guard(OperationIntent::OpenScene,[&]{return e.OpenScene(missing);});
        a.m_ResolvingDocumentAction=true;
        Check(a.m_Documents.Resolve(GuardChoice::Discard,a.Documents(),[&](const auto& doc){return a.SaveDocument(doc);}),"Normal guarded Open rejected missing texture");
        a.m_ResolvingDocumentAction=false;
        auto recovery=e.m_EditorScene;auto unresolved=recovery->GetEntityByUUID(42);
        Check(a.m_SceneHistory.Identity()==recovery->GetIdentity()&&a.m_SceneHistory.Identity()!=previous->GetIdentity()&&!a.m_SceneHistory.Operations()&&!a.m_SceneHistory.Active(),"Recovery replacement retained another document's history");
        Check(e.m_SceneLoad.State==DocumentLoadState::EditableWithProblems && e.m_SceneLoad.Migration && a.SceneText()==a.m_SceneHistory.SavedAuthored(),"Recovery state was not explicit or missing asset marked dirty");
        unresolved.GetComponent<TagComponent>().Tag="Edited unresolved";
        Check(e.SaveScene(),"Recovery scene save failed");
        Check(!e.m_SceneLoad.Migration && e.m_SceneLoad.State==DocumentLoadState::EditableWithProblems,"Saving migration hid unresolved resources or retained obsolete encoding status");
        Check(Read(e.m_SceneFile.Backup())==source && Read(missing).find(u8"Textures/no file é.png")!=std::string::npos && Read(missing).find(u8"Recovery é")!=std::string::npos,"Recovery save lost original bytes/reference/scene name");
        const auto external=Read(missing)+"\n# external edit\n";
        FileSystem::WriteFileAtomically(missing,[&](auto& out){out<<external;});
        unresolved.GetComponent<TagComponent>().Tag="Draft survives conflict";
        const auto conflictDraft=a.SceneText();
        Check(!e.SaveScene() && Read(missing)==external && e.m_EditorScene==recovery && a.SceneText()==conflictDraft,"Conflicting recovery save overwrote disk/draft");
        Check(!e.OnScenePlay(true) && e.m_EditorScene==recovery,"Unresolved resource entered runtime");
        Check(e.OpenProject(project),"Original project did not reopen after recovery");
        const auto root=Project::GetAssetDirectory();
        const std::filesystem::path repairedSheet="recovery-cache.hsprites";
        unsigned char pixels[18+16]{};pixels[2]=2;pixels[12]=pixels[14]=2;pixels[16]=32;pixels[17]=0x20;
        {std::ofstream image(root/"recovery-cache.tga",std::ios::binary);image.write(reinterpret_cast<const char*>(pixels),sizeof(pixels));}
        auto missingSheetScene=CreateRef<Scene>();
        missingSheetScene->CreateEntity("Repaired sheet").AddComponent<SpriteRendererComponent>().Source=SpriteReference{repairedSheet,1};
        const auto sheetScene=root/"recovery-cache.hazel";
        const auto sceneText=SceneSerializer(missingSheetScene).SerializeText();
        FileSystem::WriteNewFile(sheetScene,sceneText);
        a.Guard(OperationIntent::OpenScene,[&]{return e.OpenScene(sheetScene);});
        Check(e.m_SceneLoad.State==DocumentLoadState::EditableWithProblems,"Missing sheet was not recognized");
        try{Project::GetActive()->GetAssets()->Sheet(repairedSheet);}catch(const std::exception&){} // Cached failure in retained workspace.
        SpriteSheetDefinition repaired;repaired.Texture="recovery-cache.tga";repaired.Sampling.Width=repaired.Sampling.Height=2;
        repaired.Regions.push_back({1,"Repaired",{0,0,2,2},{.5f,.5f}});
        SaveSpriteSheet(root,repairedSheet,repaired,WriteMode::CreateNew);
        a.Guard(OperationIntent::OpenScene,[&]{return e.OpenScene(sheetScene);});
        Check(e.m_SceneLoad.State==DocumentLoadState::Ready && Project::GetActive()->GetAssets()->Sheet(repairedSheet)->Region(1).Name=="Repaired",
              "Scene recovery Retry reused a stale missing-sheet cache or abandoned shared asset ownership");
        Check(e.OpenProject(project),"Project restore after sheet recovery failed");
        auto candidate=CreateRef<Project>();candidate->GetConfig()=Project::GetActive()->GetConfig();
        candidate->GetConfig().ScriptModulePath="Scripts/not compiled.dll";
        auto scriptedCandidate=CreateRef<Scene>();
        scriptedCandidate->CreateEntity("Assigned script").AddComponent<ScriptComponent>().ClassName="Migration.SceneProbe";
        const auto scriptedFile=root/"content-only-scripted.hazel";
        const auto scriptedText=SceneSerializer(scriptedCandidate).SerializeText();
        FileSystem::WriteNewFile(scriptedFile,scriptedText);
        candidate->GetConfig().StartScene="content-only-scripted.hazel";
        const auto noScripts=project.parent_path()/"content-only.hproj";
        Check(ProjectSerializer(candidate).Serialize(noScripts),"Content-only fixture creation failed");
        Check(e.OpenProject(noScripts) && !ScriptEngine::IsInitialized() && !ScriptEngine::EntityClassExists("Migration.SceneProbe"),"Uncompiled Open borrowed the previous project's script classes");
        Check(!e.OnScenePlay(true),"Scripted Play accepted unavailable assembly");
        using Issue = AuthoringPanel::Issue;
        const auto scriptProblem=a.m_Problems.at(Issue::Play);
        Check(scriptProblem.Section=="Script" && scriptProblem.Title=="Play could not start" &&
              a.Locate(scriptProblem) && e.m_SceneHierarchyPanel.GetSelectedEntity().GetUUID()==scriptProblem.EntityID,
              "Unavailable script has no safe Properties route");
        Check(!e.OnScenePlay(true) && a.m_Problems.size()==1,"Repeated preflight was not deduplicated");
        Check(e.OnSceneSimulate(true),"Uncompiled content could not simulate");e.OnSceneStop();
        std::vector<std::pair<Entity,std::string>> bindings;
        for(auto handle:e.m_EditorScene->GetAllEntitiesWith<ScriptComponent>()) {
            Entity item(handle,e.m_EditorScene.get());bindings.emplace_back(item,item.GetComponent<ScriptComponent>().ClassName);
            item.GetComponent<ScriptComponent>().ClassName.clear();
        }
        Check(e.OnScenePlay(true),"Unassigned script components unnecessarily required a project domain");e.OnSceneStop();
        Check(!a.m_Problems.count(Issue::Play),"Script-free retry retained a stale problem");
        auto ball=e.m_EditorScene->CreateEntity("Small dynamic ball");
        auto& body=ball.AddComponent<StaticCollider3DComponent>();
        body.Motion=BodyMotion3D::Dynamic;
        body.Primitive=Primitive3D::Sphere;
        body.Radius=.02f;
        Check(!e.OnScenePlay(true) && !e.OnSceneSimulate(true),"Unready body started");
        const auto bodyProblem=a.m_Problems.at(Issue::Play);
        Check(bodyProblem.Section=="Collider 3D" && a.Locate(bodyProblem) &&
              e.m_SceneHierarchyPanel.GetSelectedEntity()==ball,"Wrong collider navigation");
        body.Radius=.05f;
        Check(e.OnScenePlay(true) && a.m_Problems.count(Issue::Simulation) && !a.m_Problems.count(Issue::Play),
              "Repair erased unrelated state or left Play blocked");
        e.OnSceneStop();
        Check(e.OnSceneSimulate(true) && !a.m_Problems.count(Issue::Simulation),"Simulation retry failed");
        e.OnSceneStop();
        const auto oldID=ball.GetUUID();
        e.m_EditorScene->DestroyEntity(ball);
        e.m_EditorScene->CreateEntityWithUUID(oldID,"Replacement");
        Check(!a.Locate(bodyProblem),"Stale problem navigated to a new entity with the same UUID");
        for(auto& [item,name]:bindings)item.GetComponent<ScriptComponent>().ClassName=name;
        Check(e.OpenProject(project) && !ScriptEngine::IsInitialized() && e.ReloadScripts(),"CoreCLR root could not accept later valid assembly");
        Check(!a.Locate(scriptProblem),"Script problem survived a project switch");
        candidate->GetConfig()=Project::GetActive()->GetConfig();candidate->GetConfig().StartScene="Scenes/not found.hazel";
        const auto noScene=project.parent_path()/"workspace-only.hproj";
        Check(ProjectSerializer(candidate).Serialize(noScene),"Workspace fixture creation failed");
        previous=e.m_EditorScene;
        Check(!e.OpenProject(noScene) && e.m_OpenLoad.State==DocumentLoadState::NeedsDecision && e.m_EditorScene==previous,"Missing startup guessed a replacement");
        EditorLayer::ProjectOpenOptions options;options.WithoutScene=true;
        Check(e.OpenProject(noScene,options) && e.m_EditorScenePath.empty() && Project::GetActive()->GetConfig().StartScene=="Scenes/not found.hazel","Explicit empty workspace rewrote startup reference");
        Check(e.OpenProject(project),"Original project restore failed");
        for(const auto& invalid:{std::string("Scene: Duplicate\nEntities: []\nScene: Again\n"),std::string("Scene: Unknown\nEntities: []\nFuture: 1\n"),std::string("Scene: Unknown component\nEntities: [{Entity: 1, FutureComponent: {Data: 1}}]\n")}) {
            FileSystem::WriteFileAtomically(future,[&](auto& out){out<<invalid;});
            previous=e.m_EditorScene;
            Check(!e.OpenScene(future) && e.m_EditorScene==previous && Read(future)==invalid,"Unknown/duplicate schema was rewritten or interpreted");
        }
        e.m_ActionError.clear();a.m_ShowSaveConflict=false;
        std::cout<<"PASS: guarded automatic recovery/cancel/unknown schema, exact unresolved references and original backup, external save conflict, optional assembly/domain isolation, explicit empty workspace\n";
    }
    void FailureChecks() {
        auto& e=m_Editor;
        const auto project=Project::GetActive(); const auto scene=e.m_ActiveScene; const auto authored=e.m_EditorScene;
        const auto state=e.m_SceneState; const auto projectPath=e.m_ProjectPath; const auto scenePath=e.m_EditorScenePath;
        const auto speed=ScriptEngine::GetScriptFieldMap(authored->GetEntityByUUID(901)).at("Speed").GetValue<float>();
        const auto instance=ScriptEngine::GetEntityScriptInstance(901);
        auto preserved=[&]() {
            Check(Project::GetActive()==project && e.m_ActiveScene==scene && e.m_EditorScene==authored &&
                  e.m_SceneState==state && e.m_ProjectPath==projectPath && e.m_EditorScenePath==scenePath,
                  "Failed action replaced valid editor session");
            Check(ScriptEngine::GetScriptFieldMap(authored->GetEntityByUUID(901)).at("Speed").GetValue<float>()==speed,
                  "Failed action changed authored fields");
            Check(!e.m_ActionError.empty(),"Failed action did not report actionable error");
            if(instance) Check(instance->IsValid() && ScriptEngine::GetEntityScriptInstance(901)==instance,
                               "Failed action destroyed live managed domain");
        };
        const auto badProject=projectPath.parent_path()/"bad.hproj";
        const auto badScene=projectPath.parent_path()/"broken.hazel";
        std::ofstream(badProject)<<"Project: [unterminated";
        std::ofstream(badScene)<<"Scene: [unterminated";
        for(const auto& path:{badProject,projectPath.parent_path()/"missing.hproj"}) {
            Check(!e.OpenProject(path),"Invalid project reported success"); preserved();
        }
        for(const auto& path:{badScene,projectPath.parent_path()/"missing.hazel",badProject}) {
            Check(!e.OpenScene(path),"Invalid scene reported success"); preserved();
        }
        const auto missingTexture=projectPath.parent_path()/"missing-texture.hazel";
        std::ofstream(missingTexture)<<"SceneVersion: 3\nPresentation: {Mode: DisplayReferred, Background: [0, 0, 0, 1]}\nScene: Missing texture\nEntities:\n  - Entity: 901\n    Relationship: {Parent: 0, Order: 0}\n    SpriteRendererComponent:\n      Color: [1, 1, 1, 1]\n      TexturePath: Textures/missing.png\n      TilingFactor: 1\n";
        // Automatic editable recovery is exercised through the guarded Open path in RecoveryChecks.
        auto candidate=CreateRef<Project>(); candidate->GetConfig()=project->GetConfig();
        for(bool corrupt:{false,true}) {
            candidate->GetConfig().StartScene=corrupt ? std::filesystem::absolute(badScene) : std::filesystem::path("Scenes/missing.hazel");
            Check(ProjectSerializer(candidate).Serialize(badProject),"Failure project setup failed");
            Check(!e.OpenProject(badProject),"Invalid start scene reported success"); preserved();
        }
        candidate->GetConfig()=project->GetConfig(); candidate->GetConfig().AssetDirectory="missing-assets";
        Check(ProjectSerializer(candidate).Serialize(badProject),"Missing asset setup failed");
        Check(!e.OpenProject(badProject),"Missing assets reported success"); preserved();
        candidate->GetConfig()=project->GetConfig(); candidate->GetConfig().ScriptModulePath="Scripts/missing.dll";
        Check(ProjectSerializer(candidate).Serialize(badProject),"Missing assembly setup failed");
        // Missing assemblies now permit content editing; RecoveryChecks verifies domain retirement and later reload.
        candidate->GetConfig()=project->GetConfig();
        Check(ProjectSerializer(candidate).Serialize(badProject),"Corrupt assembly setup failed");
        const auto assembly=Project::GetAssetFileSystemPath(project->GetConfig().ScriptModulePath);
        const auto backup=m_Directory/"valid-scripts.dll";
        std::filesystem::copy_file(assembly,backup,std::filesystem::copy_options::overwrite_existing);
        std::ofstream(assembly,std::ios::binary|std::ios::trunc)<<"corrupt assembly";
        Check(!e.OpenProject(badProject),"Corrupt assembly project reported success"); preserved();
        Check(!e.ReloadScripts(),"Corrupt reload reported success"); preserved();
        std::filesystem::copy_file(backup,assembly,std::filesystem::copy_options::overwrite_existing);
        const auto core=m_Directory/"assets/Scripts/Hazel-ScriptCore.dll";
        const auto coreBackup=m_Directory/"valid-core.dll";
        std::filesystem::copy_file(core,coreBackup,std::filesystem::copy_options::overwrite_existing);
        std::filesystem::remove(core);
        Check(!e.OpenProject(badProject),"Missing ScriptCore reported success"); preserved();
        std::ofstream(core,std::ios::binary|std::ios::trunc)<<"corrupt ScriptCore";
        Check(!e.OpenProject(badProject),"Corrupt ScriptCore reported success"); preserved();
        // A valid managed image with the wrong ScriptCore API must also fail before commitment.
        std::filesystem::copy_file(backup,core,std::filesystem::copy_options::overwrite_existing);
        Check(!e.OpenProject(badProject),"Incompatible ScriptCore reported success"); preserved();
        std::filesystem::copy_file(coreBackup,core,std::filesystem::copy_options::overwrite_existing);
        const auto priorScene=Read(scenePath), priorProject=Read(projectPath);
        Check(!e.SerializeScene(authored,m_Directory/"missing-dir/save.hazel"),"Failed scene save reported success"); preserved();
        const auto blocked=m_Directory/"blocked.hazel";
        std::filesystem::create_directories(blocked); std::ofstream(blocked/"sentinel")<<"intact";
        Check(!e.SerializeScene(authored,blocked) && Read(blocked/"sentinel")=="intact","Failed scene replacement damaged destination"); preserved();
        e.m_ProjectPath=m_Directory/"missing-dir/save.hproj";
        Check(!e.SaveProject(),"Failed project save reported success"); e.m_ProjectPath=projectPath; preserved();
        Check(Read(scenePath)==priorScene && Read(projectPath)==priorProject,"Failed save changed prior scene/project bytes");
    }
    Scope<FontFamilyPanel> m_FamilyFixture;
    Ref<Scene> m_OverflowFixture;
    SceneHierarchyPanel m_OverflowFixturePanel;
    Ref<Framebuffer> m_OverflowPreview;
    uint64_t m_OverflowTarget=0;
    Ref<Scene> m_ContainerFixture;
    SceneHierarchyPanel m_ContainerFixturePanel;
    Ref<Framebuffer> m_ContainerPreview;
    uint64_t m_ContainerIcon=0;
    EditorLayer& m_Editor;
    Ref<Scene> m_HierarchyCapture;
    Ref<Framebuffer> m_HierarchyPreviewCapture;
    SceneHierarchyPanel m_HierarchyCapturePanel;
    std::filesystem::path m_Directory;
    bool& m_Done;
    Ref<Texture2D> m_PreviewBeforeReload;
    std::string m_NativeEnvironmentAcceptance;
    std::filesystem::path m_CloseEnvironment;
    int m_CloseInput = 0, m_CloseCycle = 0;
    bool m_CloseCancelDone = false;
    bool m_CloseFixture = false, m_CloseRelaunch = false;
    int m_ImportPhase=0,m_ImportWait=0;
    uint64_t m_ActivatedToolReport=0;
    EditorPreferences m_ImportPreferences;
    std::chrono::steady_clock::time_point m_ImportStarted;
    std::filesystem::path m_NativeImportManifest;
    EditorTexture m_BrowserImage;
    bool m_FirstImportRetried=false;
    uint64_t m_NativeImportGeneration=0;
    std::string m_NativeImportJSON,m_NativeImportBin,m_NativeImportAuthored,m_NativeAcceptedManifest;
    std::string m_GameBaseline;
    const std::filesystem::path m_SwitchProject = FileSystem::GetEnvironmentPath("HAZEL_TEST_EDITOR_SWITCH_PROJECT");
#ifdef HZ_PLATFORM_MACOS
    Scope<StillJob> m_Still;
    unsigned m_StillFrames=0;
    int m_PathMoves=0, m_PathPreviews=0;
    glm::vec4 m_PathBackground{};
    std::vector<double> m_PathTimes;
    std::chrono::steady_clock::time_point m_PathLast;
#endif
    int m_Frame = 0;
    bool m_Trickle = true;
    std::chrono::steady_clock::time_point m_MinimizedStart;
};
}
static int CaptionCPU() {
    using namespace Hazel;
    Log::Init();
    CaptionLayout layout{{-30,0,300,30},{180,0,30,30},{210,0,30,30},{240,0,30,30}};
    Check(layout.Hit(0,15)==CaptionHit::Drag && layout.Hit(185,15)==CaptionHit::Minimize && layout.Hit(215,15)==CaptionHit::Maximize && layout.Hit(245,15)==CaptionHit::Close, "Caption controls lost priority over drag area");
    Check(layout.Hit(270,15)==CaptionHit::Client && layout.Hit(-31,15)==CaptionHit::Client && layout.Hit(0,30)==CaptionHit::Client, "Caption hit regions captured client edges");
    CaptionLayout scaled{{0,0,400,60},{400,0,60,60},{460,0,60,60},{520,0,60,60}};
    Check(scaled.Hit(490,30)==CaptionHit::Maximize && scaled.Hit(580,30)==CaptionHit::Client && scaled.Hit(NAN,0)==CaptionHit::Client, "Scaled/nonfinite caption coordinates were misclassified");
    Check(CaptionLayout{}.Hit(0,0)==CaptionHit::Client && !CaptionRect{0,0,-1,2}.Contains(0,0), "Empty/invalid layout stole input");
    EditorStateChecks();
    std::cout<<"PASS: caption control/drag/client hit boundaries, scaled/negative coordinates and scoped preference persistence/reset/conflicts (CPU)\n";return 0;
}
static int HierarchyCPU() {
    using namespace Hazel;
    Log::Init();auto scene=CreateRef<Scene>();SceneHierarchyPanel panel(scene);
    Check(panel.AddEntity("Rig"),"Add Entity failed");auto root=panel.GetSelectedEntity();
    root.GetComponent<TransformComponent>().Translation={3,2,0};
    Check(panel.AddEntity("Lantern"),"Add Entity did not create root");auto child=panel.GetSelectedEntity();
    child.GetComponent<TransformComponent>().Translation={4,2,0};const auto world=scene->GetWorldTransform(child);
    const auto saved=SceneSerializer(scene).SerializeAuthoredSnapshot();
    Check(panel.DropEntity(scene->GetIdentity(),child.GetUUID(),root.GetUUID()) && scene->GetWorldTransform(child)==world && panel.GetSelectedEntity()==child,"Row drop lost pose/selection");
    const auto parented=SceneSerializer(scene).SerializeAuthoredSnapshot();Check(parented!=saved,"Drop did not dirty content");
    Check(!panel.DropEntity(scene->GetIdentity(),root.GetUUID(),child.GetUUID()) && SceneSerializer(scene).SerializeAuthoredSnapshot()==parented,"Cycle drop mutated content");
    Check(!panel.DropEntity(scene->GetIdentity()+1,child.GetUUID(),0),"Cross-scene drop accepted");
    auto body=scene->CreateEntity("Body");body.AddComponent<Rigidbody2DComponent>();
    const auto physics=SceneSerializer(scene).SerializeAuthoredSnapshot();
    Check(!panel.DropEntity(scene->GetIdentity(),body.GetUUID(),root.GetUUID()) && SceneSerializer(scene).SerializeAuthoredSnapshot()==physics,"Physics drop mutated content");
    Check(panel.DropEntity(scene->GetIdentity(),child.GetUUID(),0) && scene->GetWorldTransform(child)==world && panel.GetSelectedEntity()==child,"Scene Root drop failed");
    auto stretch=scene->CreateEntity("Stretch");auto skew=scene->CreateEntity("Skew");
    stretch.GetComponent<TransformComponent>().Scale={2,1,1};skew.GetComponent<TransformComponent>().Rotation.z=.6f;scene->Reparent(skew,stretch,TransformPolicy::KeepLocal);
    const auto retained=SceneSerializer(scene).SerializeAuthoredSnapshot();
    Check(!panel.DropEntity(scene->GetIdentity(),skew.GetUUID(),0) && SceneSerializer(scene).SerializeAuthoredSnapshot()==retained && panel.GetSelectedEntity()==child,"Failed keep-world drop changed content/selection");
    auto reopened=CreateRef<Scene>();Check(SceneSerializer(reopened).DeserializeText(SceneSerializer(scene).SerializeText()) && reopened->GetWorldTransform(reopened->GetEntityByUUID(child.GetUUID()))==world,"Drop save/reopen changed pose");
    panel.Availability=[](EditorAction){return ActionAvailability{"Pending operation"};};
    Check(!panel.DropEntity(scene->GetIdentity(),child.GetUUID(),root.GetUUID()) && SceneSerializer(scene).SerializeAuthoredSnapshot()==retained,"Availability bypass");
    std::cout<<"PASS: production panel root/row drops, selection/dirty state, cycle/cross-scene/physics/shear/availability rejection and save/reopen (CPU)\n";return 0;
}
#ifdef HZ_PLATFORM_MACOS
#include "../macos/PavilionEditorResize.h"
#endif
int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "--document-budget") {
        try { return Hazel::EditorWorkflowSmoke::CheckDocumentBudget(std::filesystem::u8path(argv[2])); }
        catch (const std::exception& error) { std::cerr << "FAIL " << error.what() << std::endl; return 1; }
    }
#ifdef HZ_PLATFORM_MACOS
    if (argc==5 && std::string_view(argv[1])=="--scaled-interaction") {
        try { return Hazel::EditorWorkflowSmoke::CheckScaledInteraction(argv[2],argv[3],argv[4]); }
        catch(const std::exception& e) { std::cerr<<"FAIL: "<<e.what()<<'\n'; return 1; }
    }
    if (argc == 6 && std::string_view(argv[1]) == "--pavilion-resize") {
        try {
            Hazel::Check(std::string_view(argv[4]) == "metal", "Pavilion resize requires Metal");
            return Hazel::PavilionEditorResize(std::filesystem::absolute(argv[2]),
                std::filesystem::absolute(argv[3]),
                std::filesystem::absolute(argv[5]));
        } catch (const std::exception& error) {
            std::cerr << "FAIL: " << error.what() << '\n';
            return 1;
        }
    }
#endif
    if(argc==2 && std::string(argv[1])=="--caption-cpu")try{return CaptionCPU();}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
    if(argc==2 && std::string(argv[1])=="--hierarchy-cpu")try{return HierarchyCPU();}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}

#ifdef HZ_PLATFORM_WINDOWS
    auto encoded = Hazel::WindowsCommandLineUTF8();
    std::vector<char*> pointers;
    for (auto& argument : encoded) pointers.push_back(argument.data());
    argc = static_cast<int>(pointers.size()); pointers.push_back(nullptr); argv = pointers.data();
#endif
    using namespace Hazel;
#if defined(HZ_PLATFORM_LINUX) || defined(HZ_PLATFORM_MACOS)
    if(argc>=3 && std::string(argv[1])=="--probe-closed-descriptor") {
        bool closed=fcntl(std::stoi(argv[2]),F_GETFD)==-1 && errno==EBADF;
        if(argc==4)std::ofstream(std::filesystem::u8path(argv[3]))<<(closed?"closed":"inherited");
        return closed?0:1;
    }
#endif
    if(argc>1 && std::string(argv[1])=="--console-stream-probe") {
        std::cout<<"stdout é\n"<<std::flush;std::cerr<<"stderr warning\n"<<std::flush;return 0;
    }
    if(argc>1 && std::string(argv[1])=="-I") {
        auto name=std::filesystem::u8path(argv[0]).filename().u8string();
        if(name.find("valid")!=std::string::npos || name.find("older")!=std::string::npos) {
            // Match pathlib.Path(sys.executable).resolve() in the real probe,
            // rather than the OS-specific spelling returned by module lookup.
            std::cout<<"{\"version\":[3,"<<(name.find("older")!=std::string::npos?9:14)<<",1],\"ok\":true,\"executable\":"<<std::quoted(std::filesystem::canonical(FileSystem::GetExecutablePath()).generic_u8string())<<"}\n";return 0;
        }
        if(name.find("unsupported")!=std::string::npos){std::cout<<"{\"version\":[3,8,0],\"ok\":true,\"executable\":\"/missing\"}\n";return 0;}
        if(name.find("malformed")!=std::string::npos){std::cout<<"malformed probe output\n";return 0;}
        if(name.find("hang")!=std::string::npos)std::this_thread::sleep_for(std::chrono::seconds(10));
        return 7;
    }
#ifdef HZ_PLATFORM_MACOS
    if (argc == 4 && std::string_view(argv[1]) == "--installed-setup")
    {
        try
        {
            Log::Init();
            const auto directory = std::filesystem::absolute(std::filesystem::u8path(argv[2]));
            ConsoleSession console;
            bool done = false;
            {
                ApplicationSpecification spec;
                spec.Name = "Hazelnut";
                Check(std::string_view(argv[3]) == "metal", "Installed editor smoke requires Metal");
                char noRestore[] = "--no-restore";
                char *arguments[] = {argv[0], noRestore};
                spec.CommandLineArgs = {(std::getenv("HAZEL_TEST_SKELETAL_RELAUNCH") || std::getenv("HAZEL_TEST_CAPSULE_RELAUNCH") || std::getenv("HAZEL_TEST_CHARACTER_RELAUNCH") ||
                                         std::getenv("HAZEL_TEST_REACH_RELAUNCH") || std::getenv("HAZEL_TEST_REFINEMENT")) ? 1 : 2, arguments};
                if (std::getenv("HAZEL_TEST_GRAPH_CANVAS") || std::getenv("HAZEL_TEST_POSE_SCALE")) CountGraphImGuiAllocations();
                Application application(spec);
                if (MetalEditorTest() && (std::getenv("HAZEL_EDITOR_RECORD") || std::getenv("HAZEL_EDITOR_CAPTURE")))
                    static_cast<MetalRendererAPI&>(RenderCommand::Backend()).EnableEditorReadbackForTesting();
                auto editor = CreateScope<EditorLayer>(console.Model);
                auto *observer = editor.get();
                application.PushLayer(std::move(editor));
                auto workflow = CreateScope<EditorWorkflowSmoke>(*observer, directory, done);
                workflow->UseInstalledSetup();
                auto *runner = workflow.get();
                application.PushLayer(std::move(workflow));
                application.Run();
                runner->SaveNativeCapture();
            }
            Check(done && !Application::TryGet(), "Installed editor setup did not complete");
            return 0;
        }
        catch (const std::exception &error)
        {
            std::cerr << "FAIL: " << error.what() << '\n';
            return 1;
        }
    }
#endif
    if (argc == 3 && std::string(argv[1]) == "--close-fixture-relaunch")
    {
        try {
            Log::Init();
            const auto directory = std::filesystem::u8path(argv[2]);
            ConsoleSession console;
            bool done = false;
            {
                ApplicationSpecification spec;
                spec.Name = "Migration Editor";
                if (std::getenv("HAZEL_TEST_METAL_EDITOR")) spec.GraphicsAPI = RendererAPI::API::Metal;
                spec.Resources.Root = directory/"assets";
                spec.CommandLineArgs = {1, argv};
                Application application(spec);
#ifdef HZ_PLATFORM_MACOS
                const bool record=MetalEditorTest() && (std::getenv("HAZEL_TEST_GALLERY") || std::getenv("HAZEL_TEST_SPRITE_AUTHORING") || std::getenv("HAZEL_TEST_SPRITE_GRAPH")) && std::getenv("HAZEL_EDITOR_RECORD");
                if(record) static_cast<MetalRendererAPI&>(RenderCommand::Backend()).EnableEditorReadbackForTesting();
#endif
                auto editor = CreateScope<EditorLayer>(console.Model);
                auto *observer = editor.get();
                application.PushLayer(std::move(editor));
                auto workflow=CreateScope<EditorWorkflowSmoke>(*observer,directory,done,true,true);
                auto* fixture=workflow.get();
                application.PushLayer(std::move(workflow));
                application.Run();
#ifdef HZ_PLATFORM_MACOS
                if(record) fixture->SaveNativeCapture();
#else
                (void)fixture;
#endif
            }
            Check(done && !Application::TryGet(), "Close fixture relaunch did not complete");
            if (!std::getenv("HAZEL_TEST_SPRITE_AUTHORING") && !std::getenv("HAZEL_TEST_SPRITE_GRAPH"))
                std::cout << "PASS: new editor process restored the saved Gallery entity and material focus\n";
            return 0;
        } catch (const std::exception &error) {
            std::cerr << "FAIL: " << error.what() << '\n';
            return 1;
        }
    }
    const auto previous = std::filesystem::current_path();
    const auto directory = std::filesystem::temp_directory_path() / std::filesystem::u8path("hazel-editor-é-" + std::to_string(std::random_device{}()));
    try {
        Log::Init(); Check(argc == 4, "Usage: EditorSmoke Core.dll Regression.dll test-environment-dir");
        auto core = std::filesystem::absolute(std::filesystem::u8path(argv[1]));
        auto scripts = std::filesystem::absolute(std::filesystem::u8path(argv[2]));
        auto source = std::filesystem::absolute(std::filesystem::u8path(argv[3]));
        std::filesystem::create_directory(directory);
        std::filesystem::create_directories(directory / "assets/Icons");
        for (const char* name : { "assets", "AuthoringProject" })
            std::filesystem::copy(source / name, directory / name, std::filesystem::copy_options::recursive);
        std::filesystem::create_directories(directory / "typography");
        for(const auto* name:{"DejaVuSans.ttf","LICENSE-DejaVu.txt"})
            std::filesystem::copy_file(source/"typography"/name,directory/"typography"/name);
        std::filesystem::create_directories(directory / "assets/Scripts");
        std::filesystem::create_directories(directory / "AuthoringProject/Assets/Scripts/Binaries");
        std::filesystem::copy_file(core, directory / "assets/Scripts/Hazel-ScriptCore.dll");
        std::filesystem::copy_file(scripts, directory / "AuthoringProject/Assets/Scripts/Binaries/Regression.dll", std::filesystem::copy_options::overwrite_existing);
        const auto closeFixture = FileSystem::GetEnvironmentPath("HAZEL_TEST_EDITOR_CLOSE_PROJECT");
        if (!closeFixture.empty())
            std::filesystem::copy(closeFixture.parent_path(), directory/"EditorRetest",
                                  std::filesystem::copy_options::recursive);
        if (closeFixture.filename()=="SpriteEditing.hproj" && std::getenv("HAZEL_TEST_SPRITE_AUTHORING"))
            std::filesystem::copy(closeFixture.parent_path().parent_path()/"Tutorial/Assets/Fonts",
                                  directory/"EditorRetest/Assets/Fonts",std::filesystem::copy_options::recursive);
        auto project = closeFixture.empty() ? directory / "AuthoringProject/Authoring.hproj"
                                            : directory / "EditorRetest" / closeFixture.filename();
#ifdef HZ_PLATFORM_MACOS
        if (!closeFixture.empty() && std::getenv("HAZEL_TEST_ASSET_BROWSER"))
        {
            // Like /var and /private/var, these names resolve to the same project.
            auto alias = directory / "ShowcaseAlias";
            std::filesystem::create_directory_symlink(project.parent_path(), alias);
            project = alias / project.filename();
        }
#endif
        auto projectArgument = project.lexically_relative(directory).generic_u8string();
        char executable[] = "EditorSmoke"; char* arguments[] = { executable, projectArgument.data() };
#ifdef HZ_PLATFORM_MACOS
        std::shared_ptr<MetalProofObserver> studioProof;
#endif
        bool done = false;
        ConsoleSession console;
        {
            ApplicationSpecification spec; spec.Name = "Migration Editor";
            spec.Resources.Root = directory / "assets"; std::filesystem::current_path(directory); spec.CommandLineArgs = { 2, arguments };
            Application application(spec);
#ifdef HZ_PLATFORM_MACOS
            if (std::getenv("HAZEL_TEST_RENDER_STUDIO"))
                studioProof=static_cast<MetalRendererAPI&>(RenderCommand::Backend()).Observe();
            if (MetalEditorTest() && (std::getenv("HAZEL_EDITOR_CAPTURE") || std::getenv("HAZEL_EDITOR_RECORD")))
                static_cast<MetalRendererAPI&>(RenderCommand::Backend()).EnableEditorReadbackForTesting();
#endif
            if(std::getenv("HAZEL_EDITOR_CAPTURE"))
                glfwSetWindowSize(static_cast<GLFWwindow*>(application.GetWindow().GetNativeWindow()),
                                  std::getenv("HAZEL_BACKEND_CAPTURE")?1280:1024,std::getenv("HAZEL_BACKEND_CAPTURE")?1100:640);
            auto editor = CreateScope<EditorLayer>(console.Model); auto* observer = editor.get();
            application.PushLayer(std::move(editor));
            auto workflow=CreateScope<EditorWorkflowSmoke>(*observer,directory,done,!closeFixture.empty());auto* workflowObserver=workflow.get();
            application.PushLayer(std::move(workflow));
            application.Run();workflowObserver->SaveNativeCapture();
        }
#ifdef HZ_PLATFORM_MACOS
        if (studioProof) {
            const auto proof=studioProof->Snapshot();
            std::cout<<"STUDIO shutdown errors="<<proof.Errors<<" in_flight="<<proof.InFlight
                     <<" tracked="<<proof.TrackedBytes<<" UI="<<proof.ImGuiResourceBytes<<" detached="<<proof.SurfaceDetached
                     <<" complete="<<proof.ShutdownComplete<<" device_released="<<proof.DeviceReleased<<std::endl;
            Check(!proof.Errors && !proof.InFlight && !proof.TrackedBytes && !proof.ImGuiResourceBytes &&
                  proof.ShutdownComplete && proof.SurfaceDetached && proof.DeviceReleased,"Studio retirement");
            if (FileSystem::GetEnvironmentPath("HAZEL_TEST_RENDER_STUDIO")=="export") {
                const auto out=FileSystem::GetEnvironmentPath("HAZEL_EDITOR_RECORD");
                Check(!std::filesystem::exists(out/"during-close"),"Cancelled shutdown export published");
                for (const auto& item:std::filesystem::directory_iterator(out))
                    Check(item.path().filename().string().find(".hazel-still-")!=0,"Staging leaked on quit");
            }
        }
#endif
        console.Model->Pump();
        Check(!console.Model->Entries().empty(),"Application logging was disconnected during its lifetime");
        Check(done && !ScriptEngine::IsInitialized() && !Application::TryGet(), "Editor workflow/shutdown failed");
        if (!closeFixture.empty() && !std::getenv("HAZEL_TEST_RENDER_STUDIO") && !std::getenv("HAZEL_TEST_PATH_VIEW") && !std::getenv("HAZEL_TEST_SPRITE_BASELINE") &&
            !std::getenv("HAZEL_TEST_BROWSER_PRESENTATION") && !std::getenv("HAZEL_TEST_BROWSER_JOURNEY"))
        {
            const auto child = Process::Run(FileSystem::GetExecutablePath(),
                                            {"--close-fixture-relaunch", directory.generic_u8string()},
                                            directory, std::chrono::seconds(45));
            std::cout << child.Output;
            Check(child.ExitCode == 0 && !child.TimedOut, "Close fixture relaunch process failed");
        }
        std::filesystem::current_path(previous);
#ifdef HZ_PLATFORM_WINDOWS
        // Diagnose the reproduced Windows-only cleanup lock separately from the
        // actual editor/shutdown assertions; keep deletion strict for this probe.
        std::error_code cleanupError; std::filesystem::remove_all(directory, cleanupError);
        if (cleanupError) {
            wchar_t nativeDirectory[32768]{};
            GetCurrentDirectoryW(32768, nativeDirectory);
            std::cerr << "Cleanup diagnostic: error=" << cleanupError.value()
                << "; cwd=" << std::filesystem::current_path().generic_u8string()
                << "; native-cwd=" << std::filesystem::path(nativeDirectory).generic_u8string() << '\n';
            std::error_code scanError;
            for (auto it = std::filesystem::recursive_directory_iterator(directory, scanError);
                 !scanError && it != std::filesystem::recursive_directory_iterator(); it.increment(scanError))
                std::cerr << "Remaining fixture: " << it->path().generic_u8string() << '\n';
            throw std::filesystem::filesystem_error("Editor fixture cleanup", directory, cleanupError);
        }
#else
        std::filesystem::remove_all(directory);
#endif
        if (!std::getenv("HAZEL_TEST_SCRIPT_FAULT") && FileSystem::GetEnvironmentPath("HAZEL_TEST_EDITOR_SWITCH_PROJECT").empty() &&
            !std::getenv("HAZEL_TEST_RETAINED_SCRIPTS") && !std::getenv("HAZEL_TEST_IMPORT_RECOVERY"))
            std::cout << "PASS: actual docked editor/panels, Unicode content paths, save/reopen/project, duplicate, gizmo shortcuts/drawing, play/pause/step/simulate/stop and shutdown\n";
        return 0;
    } catch (const std::exception& error) {
        std::error_code ignored; std::filesystem::current_path(previous, ignored);
        std::filesystem::remove_all(directory, ignored);
        std::cerr << "FAIL: " << error.what() << '\n'; return 1;
    }
}
