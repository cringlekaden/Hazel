// Modified in this fork from TheCherno/Hazel 1feb705.
#pragma once

#include "Hazel/Renderer/Resources/VertexArray.h"
#include "Hazel/Renderer/RendererCapabilities.h"
#include "Hazel/Renderer/RendererPolicy.h"

#include <glm/glm.hpp>
#include <chrono>
#include <functional>
#include <memory>

namespace Hazel {

enum class DepthCompare
{
    Less,
    LessEqual,
    Always
};
enum class CullFace
{
    None,
    Back,
    Front
};
struct RasterState
{
    bool SeamlessCubes = false;
    bool DepthTest = true, DepthWrite = true, Blend = true, SRGB = false, Clockwise = false,
         ClipEnabled = false;
    DepthCompare Compare = DepthCompare::Less;
    CullFace Cull = CullFace::None;
    glm::ivec4 ClipRect{}, Viewport{};
    float LineWidth = 1;
    glm::bvec4 PickingMask{true}, ColorMask{true};
};

    struct RenderRevision;
    struct RayRequest;
    struct RayBatch;
    class RendererAPI
    {
    public:
        enum class API
        {
            None = 0,
            Metal = 2
        };

        virtual ~RendererAPI() = default;
        // Device-thread ownership. The editor keeps its last image while a still owns transport.
        bool ViewportSuspended() const { return !m_Still.expired(); }
        // Snapshot on this device thread, invoke once on the new owner.
        // No queue, command state or pending GPU writer can cross this boundary.
        using StillFactory=std::function<Scope<RendererAPI>()>;
        virtual StillFactory CaptureStillDevice(const RenderRevision&) const { return {}; }
        virtual uint64_t StillHeadroom() const { return 0; }
    private:
        friend class StillJob;
        std::weak_ptr<void> m_Still;
    public:
        
        virtual void Init(const RendererSettings& settings = {}) = 0;
        virtual void Shutdown() {}
        virtual const RendererCapabilities& GetCapabilities() const = 0;
        virtual const RendererSettings& GetSettings() const = 0;
        virtual const RendererResolution& GetResolution() const = 0;
        virtual void PushState() = 0;
        virtual void PopState() = 0;
        virtual void SetPickingMask(glm::bvec4 mask) = 0;
        virtual RasterState GetRasterState() const = 0;
        virtual void SetRasterState(const RasterState& state) = 0;
        virtual void SetViewport(uint32_t x, uint32_t y, uint32_t width, uint32_t height) = 0;
        virtual void SetClearColor(const glm::vec4& color) = 0;
        virtual void Clear() = 0;
        virtual void DrawIndexed(const Ref<VertexArray>& vertexArray, std::uint32_t indexCount = 0, std::uint32_t firstIndex = 0) = 0;
        // Device thread. A full submission ring returns null. Poll before
        // consuming an inspection. Dropping the hot set never cancels readers.
        virtual Ref<const RayBatch> InspectRays(const RayRequest&) = 0;
        virtual bool PreparePathTracing() = 0;
        virtual void PollRays() = 0;
        // Device thread only. A wake is a hint to poll, never permission to read.
        virtual bool WaitForQueueProgress(std::chrono::steady_clock::time_point) { return false; }
        virtual void ReleaseAcceleration() = 0;
        virtual std::uint32_t GetMaxTextureSlots() const = 0;

        static BackendAvailability GetBackendAvailability();
        static API GetAPI() { return s_API; }
        static Scope<RendererAPI> Create();
    private:
        friend class RenderCommand;
        static void Select(API api) { s_API = api; }
        static API s_API;
    };
}
