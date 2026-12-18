#pragma once
#include <Hazel/Core/Resources.h>
#include <Hazel/Renderer/Scene/StillJob.h>
#include <Hazel/Renderer/Scene/RenderRevision.h>
#include <Hazel/Renderer/Text/Font.h>
#include <Hazel/Renderer/RenderCommand.h>
#include <Hazel/Project/Project.h>
#include <Hazel/Scene/Scene.h>
#include <charconv>
#include <chrono>
#include <csignal>
#include <iostream>
#include <map>
#include <thread>
#ifdef HZ_PLATFORM_MACOS
#include "Platform/macOS/Metal/MetalRendererAPI.h"
#endif

namespace Hazel::StillCommand {
constexpr auto Usage="  Nutella --render-still --project file.hproj --output new-directory [--camera primary|entity-id] "
                     "[--lens pinhole|thin] [--size 1920x1080] [--spp 256] [--depth 8] [--seed 1] [--format both|pfm|png]\n";
#ifdef HZ_PLATFORM_MACOS
using Clock=std::chrono::steady_clock;
static volatile std::sig_atomic_t Interrupted=0;
static void Interrupt(int) { Interrupted=1; }
template<typename T>
static T Number(std::string_view value) {
    T result{};
    auto end=value.data()+value.size();
    auto parsed=std::from_chars(value.data(),end,result);
    if (parsed.ec!=std::errc{} || parsed.ptr!=end) throw std::invalid_argument("Invalid still number "+std::string(value));
    return result;
}
static void Run(ApplicationCommandLineArgs args) {
    const auto start=Clock::now();
    std::map<std::string,std::string> options;
    for (int i=2;i<args.Count;i+=2) {
        if (i+1>=args.Count || !options.emplace(args[i],args[i+1]).second)
            throw std::invalid_argument(Usage);
    }
    auto take=[&](const char* name,std::string fallback="") {
        auto node=options.extract(name);
        return node.empty() ? fallback : node.mapped();
    };
    auto projectPath=take("--project"),output=take("--output"),camera=take("--camera","primary");
    auto size=take("--size","1920x1080"),format=take("--format","both");
    auto split=size.find('x');
    StillSettings cfg;
    const auto lens=take("--lens","pinhole");
    if (lens!="pinhole" && lens!="thin") throw std::invalid_argument("Use --lens pinhole or --lens thin");
    cfg.ThinLens=lens=="thin";
    cfg.Samples=Number<uint32_t>(take("--spp","256"));
    cfg.Seed=Number<uint32_t>(take("--seed","1"));
    cfg.Depth=Number<uint32_t>(take("--depth","8"));
    if (projectPath.empty() || output.empty() || !options.empty() || split==std::string::npos ||
        (format!="pfm" && format!="png" && format!="both")) throw std::invalid_argument(Usage);
    cfg.Extent={Number<uint32_t>(size.substr(0,split)),Number<uint32_t>(size.substr(split+1))};
    const uint64_t marker=camera=="primary" ? 0 : Number<uint64_t>(camera);
    if (!marker && camera!="primary") throw std::invalid_argument("Use primary or a positive camera entity ID");
    cfg.Project=std::filesystem::absolute(std::filesystem::u8path(projectPath));
    const auto path=std::filesystem::absolute(std::filesystem::u8path(output));
    if (!path.has_filename() || std::filesystem::exists(path) || !std::filesystem::is_directory(path.parent_path()))
        throw std::invalid_argument("Choose a new output directory inside an existing folder");
    std::signal(SIGINT,Interrupt);
    std::signal(SIGTERM,Interrupt);
    std::cout<<"STILL preparing "<<cfg.Project<<std::endl;
    Resources::Configure(Resources::Defaults("Nutella"));
    Font::Initialize();
    RenderCommand::Configure(RendererAPI::API::Metal);
    auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    auto close=[&] {
        api.ReleaseAcceleration();
        RenderCommand::Shutdown();
        Font::Shutdown();
        auto proof=api.Observe()->Snapshot();
        std::cout<<"STILL native_peak="<<proof.PeakNativeBytes<<" tracked_peak="<<proof.PeakTrackedBytes
                 <<" live="<<api.GraphStats().Live<<std::endl;
    };
    try {
        auto project=Project::LoadCandidate(cfg.Project);
        if (!project) throw std::runtime_error("Could not load still project");
        if (RendererPolicy::RequiresMigration(project->GetRendererRequests()))
            throw std::runtime_error("Migrate this project to Automatic in Hazelnut first");
        if (Interrupted) throw std::runtime_error("Still cancelled");
        auto scene=project->LoadScene(project->GetConfig().StartScene);
        if (!scene) throw std::runtime_error("Missing still start scene");
        if (Interrupted) throw std::runtime_error("Still cancelled");
        cfg.Camera=StillCamera::Capture(*scene,cfg.Extent,marker);
        std::string errors;
        auto root=scene->SealRenderScene(&errors);
        if (!errors.empty()) throw std::runtime_error(errors);
        StillJob job(api,root,cfg);
        const auto& p=job.Status();
        auto next=start;
        bool announced=false;
        auto poll=[&] {
            while (p.Busy()) {
                if (Interrupted) job.Cancel();
                job.Poll();
                if (!announced && p.Phase==StillPhase::Rendering) {
                    std::cout<<"STILL rendering "<<cfg.Extent.x<<"x"<<cfg.Extent.y<<" spp="<<cfg.Samples
                             <<" depth="<<cfg.Depth<<" seed="<<cfg.Seed<<" prepare_s="<<p.Preparation<<std::endl;
                    announced=true;
                }
                if (Clock::now()>=next || !p.Busy()) {
                    std::cout<<"STILL tiles="<<p.Tiles<<"/"<<p.TotalTiles<<" samples="<<p.PixelSamples<<"/"<<p.TotalSamples
                        <<" elapsed_s="<<p.Elapsed<<" eta_s="<<p.Remaining<<std::endl;
                    next=Clock::now()+std::chrono::seconds(2);
                }
                if (p.Busy()) std::this_thread::sleep_for(std::chrono::microseconds(p.Phase==StillPhase::Rendering ? 100 : 500));
            }
        };
        poll();
        if (p.Phase==StillPhase::Completed && !Interrupted) {
            std::cout<<"STILL exporting "<<path<<std::endl;
            job.Export(path,format=="both" ? StillFormat::Both : format=="png" ? StillFormat::PNG : StillFormat::PFM);
            poll();
        }
        std::cout<<"STILL prepare_s="<<p.Preparation<<" render_s="<<p.Rendering<<" gpu_s="<<p.Transport
            <<" cpu_encode_s="<<p.CPUEncode<<" max_gpu_s="<<p.MaxSubmission<<" max_poll_s="<<p.MaxPoll
            <<" max_render_poll_s="<<p.MaxRenderPoll<<" export_s="<<p.Export<<" wall_s="<<std::chrono::duration<double>(Clock::now()-start).count()
            <<" host="<<p.HostBytes<<" budget="<<p.RequiredBytes<<" available="<<p.AvailableBytes
            <<" resident="<<p.ResidentBytes<<" sum="<<p.SumBytes<<" mean="<<p.MeanBytes<<" scratch="<<p.ScratchBytes
            <<" image_bytes="<<p.ImageBytes<<" geometry_bytes="<<p.GeometryBytes<<" as_bytes="<<p.StructureBytes
            <<" sections="<<p.Sections<<" images="<<p.Images<<" builds="<<p.Builds<<" uploads="<<p.Uploads<<std::endl;
        if (p.Phase==StillPhase::Failed) throw std::runtime_error("Still failed. "+p.Error);
        if (p.Phase!=StillPhase::Published) throw std::runtime_error("Still cancelled");
        std::cout<<"STILL published "<<path<<std::endl;
    } catch (...) { close(); throw; }
    close();
}
#else
static void Run(ApplicationCommandLineArgs) { throw std::runtime_error("Still rendering requires native Metal 4"); }
#endif
}
