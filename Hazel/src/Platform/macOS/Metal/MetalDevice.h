#pragma once
#include "MetalProof.h"
#include "Hazel/Renderer/Graph/GraphInspection.h"
#include "Hazel/Renderer/Graph/RenderGraph.h"
#include "MetalMemoryAdmissionError.h"
#include "Hazel/Renderer/Resources/EditorTexture.h"
#include <glm/glm.hpp>
#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>
#include <dispatch/dispatch.h>
#include <array>
#include <chrono>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>
#include <string>
#include <set>

namespace Hazel {
struct RasterState;
struct MetalRenderer2DFrame;
class MetalShader;
class MetalScene;
struct MetalRayWork;
struct MetalRayState;
struct FramebufferReadback;
struct MetalFramebufferAttachments;
struct MetalDirectionalStorage;
struct MetalAOResources;
struct MetalExposurePipelines;
struct EditorTexture;
// All native execution and resource ownership stays here. Metal 4 command buffers
// retain neither referenced resources nor their allocator: slots own both explicitly.
class MetalDevice final {
public:
    static std::string AvailabilityReason();
    MetalDevice();
    ~MetalDevice();
    MTL::Device* NativeDevice() const { return m_Device.get(); }
    MTL4::CommandQueue* Queue() const { return m_Queue.get(); }
    std::shared_ptr<MetalProofObserver> Observer() const { return m_Observer; }
    void Present(const std::shared_ptr<CA::MetalLayer>& layer, uint32_t width, uint32_t height, uint32_t logicalWidth, uint32_t logicalHeight, double scale, bool visible, bool limitTo30FPS = false);
    void EnableEditorReadback();
    std::shared_ptr<MetalEditorCapture> CaptureEditorFrame();
    void InitEditor();
    void ShutdownEditor();
    void QueueEditorTextures(std::vector<EditorTexture> textures);
    void Drain();
    GPU::DeviceRegistry& Registry() { return m_Registry; }
    uint64_t AvailableMemory() const;
    const MetalGraphMetrics& GraphStats() const { return m_GraphStats; }
    void SetClear(const glm::vec4& color);
    void EnableTransferProof();
    void SkipNextDrawable() { m_SkipDrawable=true; }
    void OverrideNextExtent(uint32_t w,uint32_t h) { m_Override=true; m_Width=w; m_Height=h; }
    std::function<void()> GateQueue();
    void StartCapture(const std::filesystem::path& path);
    void StopCapture();
    const MetalScene& SceneForTesting() const { return *m_Scene; }
    void SetCriticalMemoryPressureForTesting(bool critical) { m_MemoryPressure.store(critical ? DISPATCH_MEMORYPRESSURE_CRITICAL : DISPATCH_MEMORYPRESSURE_NORMAL); }
    static void FailNextStartup(MetalStartupFailure point);
    static void CheckStartupFailure(MetalStartupFailure point);
private:
    friend class MetalRendererAPI;
    friend class MetalFramebuffer;
    friend struct TemporalPacketCheck;
    uint64_t m_TrackedBudget=0, m_NativeBudget=0, m_WorkingSet=0, m_PhysicalMemory=0;
    bool m_MemoryTrace=false;
    uint64_t m_LastMemoryRejectionSerial=0;
    void ReportPresentationRejection(const MetalMemoryAdmissionError& error);
    dispatch_queue_t m_MemoryPressureQueue=nullptr;
    dispatch_source_t m_MemoryPressureSource=nullptr;
    std::atomic<unsigned long> m_MemoryPressure{DISPATCH_MEMORYPRESSURE_NORMAL};
    void CheckMemoryGrowth(const char* resource) const;
    bool TrimIdleMemory() const { return m_MemoryPressure.load() != DISPATCH_MEMORYPRESSURE_NORMAL; }
    void PresentEditor(const std::shared_ptr<CA::MetalLayer>& layer, bool visible);
    std::shared_ptr<MetalEditorCapture> m_EditorCapture;
    bool m_EditorReadbackEnabled = false;
    bool m_Editor = false, m_EditorQueued = false;
    uint64_t m_EditorTimestampFrequency = 0;
    std::vector<std::shared_ptr<MetalRenderer2DFrame>> m_EditorFrames;
    std::vector<EditorTexture> m_EditorTextures;
    GPU::DeviceRegistry m_Registry;
    std::shared_ptr<MetalScene> m_Scene;
    MetalGraphMetrics m_GraphStats;
    bool m_GraphTrace = false;
    std::unique_ptr<GPU::GraphInspection> m_Inspection;
    uint64_t m_Recording = 0;
    void CompileImages(MetalRenderer2DFrame& frame);
    void Poll();
    bool WaitForProgress(std::chrono::steady_clock::time_point deadline);
    void SubmitOffscreen(const std::shared_ptr<MetalRenderer2DFrame>&, const std::shared_ptr<MetalRayWork>&);
    std::shared_ptr<MetalRayState> m_RayState;
    std::weak_ptr<MetalRayWork> m_DirectionalRecording;
    bool TrimDirectionalStorage();
    bool TrimDirectionalAcceleration(bool urgent);
    NS::SharedPtr<MTL::Buffer> AcquireRenderer2DBuffer(size_t bytes, const void* data = nullptr);
    NS::SharedPtr<MTL::DepthStencilState> GetDepthState(const RasterState& raster);
    std::array<NS::SharedPtr<MTL::DepthStencilState>, 6> m_DepthStates;
    std::shared_ptr<MetalExposurePipelines> m_ExposurePipelines;
    void PrepareExposure(const std::shared_ptr<MetalRenderer2DFrame>& frame);
    void EncodeExposure(const std::shared_ptr<MetalRenderer2DFrame>& frame);
    void PrepareDefocus(const std::shared_ptr<MetalRenderer2DFrame>& frame);
    void EncodeCamera(const std::shared_ptr<MetalRenderer2DFrame>& frame);
    void PrepareShutter(const std::shared_ptr<MetalRenderer2DFrame>& frame);
    void PrepareTemporal(const std::shared_ptr<MetalRenderer2DFrame>& frame);
    void EncodeTemporal(const std::shared_ptr<MetalRenderer2DFrame>& frame);
    void PrepareAmbientOcclusion(const std::shared_ptr<MetalRenderer2DFrame>& frame);
    void EncodeAmbientOcclusion(const std::shared_ptr<MetalRenderer2DFrame>& frame);
    void PrepareAndAdmit(const std::shared_ptr<MetalRenderer2DFrame>& frame);
    void PrepareDisplay(const std::shared_ptr<MetalRenderer2DFrame>& frame);
    NS::SharedPtr<MTL::SamplerState> m_EditorOutputSamplers[2];
    void PrepareRenderer2DFrame(const std::shared_ptr<MetalRenderer2DFrame>& frame,
                                MetalRenderer2DFrame** directional = nullptr);
    void EncodeRenderer2DFrame(const std::shared_ptr<MetalRenderer2DFrame>& frame,
                               const MetalRenderer2DFrame* spatialConsumer = nullptr);
    std::shared_ptr<MetalRenderer2DFrame> m_PresentFrame;
    std::shared_ptr<MetalShader> m_OutputShader, m_OutlineShader, m_SpatialShader;
    std::vector<std::weak_ptr<const MetalFramebufferAttachments>> m_AttachmentGenerations;
    std::shared_ptr<const FramebufferReadback> SubmitRenderer2DFrame(const std::shared_ptr<MetalRenderer2DFrame>& frame);
    struct Receipt { bool GPU=false, Presented=false; };
    // A diagnostic batch owns the actual acquired drawables. Only a committed
    // batch enters a frame slot. Its CPU images remain private until retirement.
    struct DrawableCapture {
        struct Host {
            uint32_t Viewport;
            NS::SharedPtr<CA::MetalDrawable> Drawable;
            MTL::Texture* Color = nullptr;
            NS::SharedPtr<MTL::Buffer> Staging{};
            size_t Row = 0;
        };
        std::shared_ptr<MetalEditorCapture> Request;
        std::vector<Host> Hosts;
        std::vector<MetalEditorCapture::Image> Images;
        uint64_t Recording = 0, Serial = 0;
        uint64_t InspectionPacket=0;
        size_t Stores = 0, Copies = 0;
        std::shared_ptr<const GPU::Receipt> Submission;
        void Admit(MetalDevice& owner, MTL::ResidencySet* residency);
        void Stored(MetalDevice& owner, uint32_t viewport, CA::MetalDrawable* drawable,
                    const MTL::RenderPassColorAttachmentDescriptor* color);
        void Encode(MetalDevice& owner);
        void Bind(MetalDevice& owner, const std::shared_ptr<GPU::Receipt>& submission);
        void Complete(const std::shared_ptr<GPU::Receipt>& submission, uint64_t serial, uint64_t completed,
                      const std::filesystem::path& directory);
    };
    struct Frame {
        NS::SharedPtr<MTL4::CommandAllocator> Allocator;
        NS::SharedPtr<MTL4::CommandBuffer> RecordingOwner;
        NS::SharedPtr<MTL4::ArgumentTable> Arguments;
        NS::SharedPtr<MTL::Buffer> Upload, Private, Readback;
        NS::SharedPtr<MTL::Texture> Texture;
        std::shared_ptr<Receipt> Completion;
        std::shared_ptr<GPU::Receipt> Submission;
        auto BeginSubmission(const std::shared_ptr<GPU::Epoch>& device, uint64_t serial)
        {
            if (device->Failed || Pending) throw std::logic_error("Unavailable submission slot");
            Submission = std::make_shared<GPU::Receipt>();
            Submission->Device = device;
            Submission->Serial = serial;
            return Submission;
        }
        uint64_t Serial=0;
        bool Pending=false;
        std::shared_ptr<MetalRenderer2DFrame> Quad;
        std::shared_ptr<MetalRayWork> Rays;
        std::vector<std::shared_ptr<MetalRenderer2DFrame>> EditorFrames;
        std::vector<EditorTexture> EditorTextures;
        std::unique_ptr<DrawableCapture> Capture;
        NS::SharedPtr<MTL4::CounterHeap> EditorCounters, PresentationCounters;
        std::vector<const char*> TimedRasterPasses;
        std::vector<NS::SharedPtr<CA::MetalDrawable>> EditorDrawables;
        std::vector<std::shared_ptr<CA::MetalLayer>> EditorLayers;
        NS::SharedPtr<MTL::ResidencySet> EditorResidency, DrawableResidency;
        std::vector<NS::SharedPtr<MTL::Buffer>> Renderer2DBuffers;
        size_t Renderer2DCursor = 0;
        std::vector<NS::SharedPtr<MTL4::CounterHeap>> LocalLightCounters;
        size_t LocalLightCursor=0;
    };
    void Verify(Frame& frame, bool successful);
    void EncodeTransfers(Frame& frame, uint64_t serial);
    std::vector<std::weak_ptr<MetalAOResources>> m_AOGenerations;
    void AccountAcceleration(std::set<const MTL::Allocation*>& out) const;
    void Account(const MetalRenderer2DFrame* preparing = nullptr, bool admit = false,
                 const MetalRayWork* rays = nullptr);
    NS::SharedPtr<MTL::Device> m_Device;
    NS::SharedPtr<MTL4::CommandQueue> m_Queue;
    void BeginCommands(Frame&);
    NS::SharedPtr<MTL4::CommandBuffer> m_Commands;
    NS::SharedPtr<MTL::SharedEvent> m_Completed, m_Gate;
    NS::SharedPtr<MTL::ResidencySet> m_Residency;
    std::array<Frame,3> m_Frames;
    friend struct ShadowPacketCheck;
    bool m_FailDirectionalForTesting = false;
    std::array<std::shared_ptr<MetalDirectionalStorage>, 3> m_DirectionalPool;
    std::shared_ptr<MetalDirectionalStorage> AcquireDirectionalStorage(uint32_t, uint32_t, bool mirror=false, bool editor=false);
    void DropDirectional(MetalRenderer2DFrame*);
    std::shared_ptr<MetalProofObserver> m_Observer=std::make_shared<MetalProofObserver>();
    uint64_t m_Serial=0;
    size_t m_Next=0;
    MTL::ClearColor m_Clear{0.08,0.18,0.3,1};
    bool CapturePresentationFrame() const;
    std::filesystem::path m_DrawableCaptureDirectory;
    bool m_CaptureSequence=false, m_CaptureTemporalCycles=false;
    uint64_t m_PresentationFrequency=0;
    bool m_Trace=false;
    bool m_Transfers=false, m_Stopped=false, m_Capturing=false, m_SkipDrawable=false, m_Override=false;
    uint32_t m_Width=0,m_Height=0;
};
}
