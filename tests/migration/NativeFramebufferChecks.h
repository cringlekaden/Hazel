#pragma once
#include "Hazel/Renderer/Resources/Framebuffer.h"
#include "Hazel/Scene/Scene.h"
#include <chrono>
#include <array>
#include <cmath>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>

inline Hazel::Ref<Hazel::Framebuffer> MakeNativeTestFramebuffer(unsigned width, unsigned height)
{
    Hazel::FramebufferSpecification spec;
    spec.Width = width;
    spec.Height = height;
    spec.Attachments = {Hazel::FramebufferTextureFormat::RGBA32F,
        Hazel::FramebufferTextureFormat::RED_INTEGER, Hazel::FramebufferTextureFormat::DEPTH32F};
    return Hazel::Framebuffer::Create(spec);
}

inline Hazel::Ref<const Hazel::FramebufferReadback> FinishNativeTestFramebuffer(
    const Hazel::Ref<Hazel::Framebuffer>& framebuffer)
{
    framebuffer->Unbind();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    Hazel::Ref<const Hazel::FramebufferReadback> result;
    do {
        framebuffer->Poll();
        if (!result) result = framebuffer->Submit();
        if (result && result->Completed) {
            if (!result->Error.empty()) throw std::runtime_error(result->Error);
            return result;
        }
        std::this_thread::yield();
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("Native test framebuffer readback timed out");
}

inline std::array<uint8_t,4> NativeTestColorBytes(glm::vec4 color)
{
    std::array<uint8_t,4> bytes{};
    for (int channel=0;channel<4;++channel)
        bytes[channel]=static_cast<uint8_t>(std::lround(glm::clamp(color[channel],0.f,1.f)*255));
    return bytes;
}

// Capture the composed linear target with the display transfer function.
inline std::array<uint8_t,4> NativeTestDisplayBytes(glm::vec4 color)
{
    for(int channel=0;channel<3;++channel) {
        const auto c=std::max(0.f,color[channel]);
        color[channel]=c<=.0031308f ? 12.92f*c : 1.055f*std::pow(c,1.f/2.4f)-.055f;
    }
    return NativeTestColorBytes(color);
}

inline void SaveNativeTestPPM(const std::filesystem::path& path, const Hazel::FramebufferReadback& frame)
{
    std::ofstream out(path,std::ios::binary);
    out<<"P6\n"<<frame.Width<<' '<<frame.Height<<"\n255\n";
    for(unsigned row=frame.Height;row>0;--row)
        for(unsigned x=0;x<frame.Width;++x) {
            const auto rgb=NativeTestDisplayBytes(frame.Color[(row-1)*frame.Width+x]);
            out.write(reinterpret_cast<const char*>(rgb.data()),3);
        }
    if(!out) throw std::runtime_error("Could not write native capture");
}

inline void RunNativeSceneTick(const Hazel::Ref<Hazel::Scene>& scene, Hazel::Timestep dt)
{
    auto target=MakeNativeTestFramebuffer(400,300);
    target->Bind();target->Clear({0,0,0,1});
    scene->OnUpdateRuntime(dt,nullptr,target);
    target->Cancel();
}
