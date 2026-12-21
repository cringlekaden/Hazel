// Modified in this fork from TheCherno/Hazel 1feb705.
#pragma once

#include "Hazel/Renderer/RendererAPI.h"

namespace Hazel {

    class RenderCommand
    {
    public:
        // Configure before Window::Create; immutable until its context is destroyed.
        static void Configure(RendererAPI::API api);
        static bool IsConfigured() { return bool(s_RendererAPI); }
        static RendererAPI& Backend();
        static void Init(const RendererSettings& settings = {});
        static void Shutdown();
        static const RendererCapabilities& GetCapabilities() { return s_RendererAPI->GetCapabilities(); }
        static const RendererResolution& GetResolution() { return s_RendererAPI->GetResolution(); }
        static const RendererSettings& GetSettings() { return s_RendererAPI->GetSettings(); }

        class StateScope
        {
          public:
            StateScope()
            {
                s_RendererAPI->PushState();
            }
            ~StateScope()
            {
                s_RendererAPI->PopState();
            }
            StateScope(const StateScope &) = delete;
        };
        static void SetPickingMask(glm::bvec4 mask){s_RendererAPI->SetPickingMask(mask);}
        static RasterState GetRasterState() {return s_RendererAPI->GetRasterState();}
        static void SetRasterState(const RasterState& state) {s_RendererAPI->SetRasterState(state);}

        static void SetViewport(uint32_t x, uint32_t y, uint32_t width, uint32_t height)
        {
            s_RendererAPI->SetViewport(x, y, width, height);
        }

        static void SetClearColor(const glm::vec4& color)
        {
            s_RendererAPI->SetClearColor(color);
        }

        static void Clear()
        {
            s_RendererAPI->Clear();
        }

        static void DrawIndexed(const Ref<VertexArray>& vertexArray, std::uint32_t indexCount = 0, std::uint32_t firstIndex = 0)
        {
            s_RendererAPI->DrawIndexed(vertexArray, indexCount, firstIndex);
            ++s_DrawSubmissionCount;
        }
        static std::uint32_t GetMaxTextureSlots() { return s_RendererAPI->GetMaxTextureSlots(); }
        // Monotonic within the current renderer lifetime; counts engine API
        // submissions, independently of Renderer2D's primitive/batch statistics.
        static void RecordDrawSubmission() { ++s_DrawSubmissionCount; }
        static std::uint64_t GetDrawSubmissionCount() { return s_DrawSubmissionCount; }
    private:
        friend class Application;
        static void Release(); // only Application, after window/context destruction
        inline static std::uint64_t s_DrawSubmissionCount = 0;
        static Scope<RendererAPI> s_RendererAPI;
    };
}
