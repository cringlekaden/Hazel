#include "Hazel.h"
#include "../macos/LoadedImages.h"
#ifdef HZ_PLATFORM_WINDOWS
#include "Platform/Windows/WindowsCommandLine.h"
#endif
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Events/KeyEvent.h"
#include "Hazel/Scene/RuntimeSession.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "Hazel/Scene/Prefab.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include <glad/glad.h>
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
    FramebufferSpecification spec;spec.Width=width;spec.Height=height;spec.Attachments={FramebufferTextureFormat::RGBA8};
    auto output=Framebuffer::Create(spec);CaptureSource->EncodeOutput(output);output->Bind();
    std::vector<unsigned char> pixels(width*height*3);
    glReadBuffer(GL_COLOR_ATTACHMENT0);glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadPixels(0,0,width,height,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
    std::filesystem::create_directories(path.parent_path());
    FileSystem::WriteFileAtomically(path,[&](std::ostream& out) {
        out<<"P6\n"<<width<<' '<<height<<"\n255\n";
        for(unsigned row=height;row>0;--row)out.write(reinterpret_cast<char*>(pixels.data()+(row-1)*width*3),width*3);
    });
    glPixelStorei(GL_PACK_ALIGNMENT,4);CaptureSource->Bind();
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
        Check(argc==5,"Usage: ExampleGamesSmoke VesperPost.hproj CairnRelay.hproj captures Tutorial.hproj");Log::Init();
        ApplicationSpecification spec;spec.Name="Example regression";spec.EnableImGui=false;Application app(spec);
        glfwHideWindow(static_cast<GLFWwindow*>(app.GetWindow().GetNativeWindow()));
        FramebufferSpecification frame;frame.Width=960;frame.Height=720;
        frame.Attachments={FramebufferTextureFormat::RGBA16F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::DEPTH24STENCIL8};
        auto framebuffer=Framebuffer::Create(frame);CaptureSource=framebuffer;
        struct CaptureCleanup{~CaptureCleanup(){CaptureSource.reset();}} captureCleanup;
        framebuffer->Bind();
        auto tick=[&](RuntimeSession& session,float dt=.016f) { RenderCommand::SetClearColor(session.GetScene()->Presentation().Background);RenderCommand::Clear();session.Update(dt); };
        std::filesystem::create_directories(temporary);
        {
            const auto source=std::filesystem::u8path(argv[1]);const auto copied=temporary/"VesperPost";
            std::filesystem::copy(source.parent_path(),copied,std::filesystem::copy_options::recursive);
            auto project=Project::Load(copied/source.filename());Check(bool(project),"Cannot open scoped-menu example");ScriptEngine::Init(Project::GetAssetFileSystemPath(project->GetConfig().ScriptModulePath));
            ValidateExampleDocuments(project);
            auto menu=project->LoadScene(project->GetConfig().StartScene);const auto authored=SceneSerializer(menu).CaptureAuthoredState();RuntimeSession session;session.Resize(960,720);session.ResizeFramebuffer(960,720);session.Start(project,menu);
            GameUI::DeviceSample sample;sample.Point={900,700};session.SetInput(sample.Point,true);session.RouteUIInput(sample,.016f,true);
            Check(session.GetScene()->GetUIDiagnostics().Scope==10&&session.GetScene()->GetUIDiagnostics().EventOwner==10,"Example menu did not declare its Canvas owner");
            sample.Keys[Key::Enter]=true;session.RouteUIInput(sample,.016f,true);auto old=session.GetScene();old->OnUpdateRuntime(.016f);
            session.SetInput(sample.Point,false);tick(session);
            Check(session.GetScene()!=old&&session.GetScene()->GetName()=="Glasshouse"&&old->GetUISnapshot().Scope==0,"Scoped menu Play event did not transition/retire its scope");
            session.Stop();Check(SceneSerializer(menu).CaptureAuthoredState()==authored,"Scoped menu changed authored content");
            std::cout<<"PASS: VesperPost declared Canvas owner, synthetic production Accept, typed Play delivery, real scene transition and retired scope\n";
        }
        {
            auto project=Project::Load(std::filesystem::u8path(argv[2]));
            Check(bool(project),"Cannot open Cairn Relay");
            ScriptEngine::Init(Project::GetAssetFileSystemPath(project->GetConfig().ScriptModulePath));
            Check(ScriptEngine::EntityClassExists("CairnRelay.Surveyor") && !ScriptEngine::EntityClassExists("VesperPost.Dispatch"),
                  "Managed classes leaked across projects");
            ValidateExampleDocuments(project);
            auto scene=project->LoadScene(project->GetConfig().StartScene);
            const auto baseline=SceneSerializer(scene).CaptureAuthoredState();
            RuntimeSession session;session.Resize(960,720);session.ResizeFramebuffer(960,720);
            for(int i=0;i<2;++i) {
                session.Start(project,scene);
                session.SetRenderTarget(framebuffer);
                tick(session);
                session.Stop();
                Check(SceneSerializer(scene).CaptureAuthoredState()==baseline,"Play changed the authored causeway");
            }
        }
        TutorialIntegrationChecks(std::filesystem::u8path(argv[4]),std::filesystem::u8path(argv[3]),framebuffer);
        PrintLoadedNativeImages();
        ScriptEngine::Shutdown();framebuffer->Unbind();std::filesystem::remove_all(temporary);
        std::cout<<"PASS: project class isolation, repeated Cairn Relay startup and authored scene isolation\n";
    }catch(const std::exception& error) {
        std::cerr<<"FAIL: "<<error.what()<<'\n';std::error_code ignored;std::filesystem::remove_all(temporary,ignored);return 1;
    }
}
