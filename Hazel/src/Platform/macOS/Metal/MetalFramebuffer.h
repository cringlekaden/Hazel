#pragma once
#include "Hazel/Renderer/Resources/Framebuffer.h"
#include <Metal/Metal.hpp>
#include <array>
#include <memory>
#include <atomic>

namespace Hazel {
class MetalDevice;
struct MetalSpatialScaler;
struct MetalFXTemporal;
class ExposureSubmission;
struct SceneCameraView;
struct PathImage;
struct AmbientOcclusionTiming;
struct AmbientOcclusionSettings;
struct MetalAOPipelines;
struct MetalAOResources;
struct MetalAOCounters;
enum class MetalTemporalRole { None, Radiance, Center, Jittered, Coverage, Shutter };
struct MetalTemporalPipeline;
struct MetalTemporalHistory;
struct MetalTemporalCounters;
struct TemporalTiming;
class MetalRendererAPI;
struct MetalRenderer2DFrame;
struct MetalDirectionalTrial;
namespace GPU { struct Receipt; }
// Immutable attachment identity. Each submitted generation is completion-retained.
struct MetalFramebufferAttachments
{
    uint32_t Width = 0, Height = 0;
    std::array<NS::SharedPtr<MTL::Texture>, 6> Targets;
    mutable const char* Role = "display_readback";
    // Queue-ordered depth scratch can be shared by retained packets. The
    // device thread records which packet actually stored this generation.
    mutable std::weak_ptr<const MetalRenderer2DFrame> DepthWriter;
    mutable uint64_t DepthRecording = 0;
    // A committed display export pins the target through every host read.
    mutable uint64_t EditorSerial = 0;
    // Native gain version, published at queue commit only.
    mutable std::weak_ptr<ExposureSubmission> GainWriter;
    mutable std::shared_ptr<const GPU::Receipt> GainReceipt;
    // The submitted version of this reusable TAA history set. Issued after commit.
    mutable std::shared_ptr<const GPU::Receipt> TemporalWriter;

};
// The packet, both attachment aliases and ray work pin one indivisible set.
// Only the device thread may publish or recycle a set.
struct MetalDirectionalStorage
{
    std::array<MetalFramebufferAttachments, 2> Planes;
    NS::SharedPtr<MTL::Texture> Visibility;
    std::shared_ptr<const GPU::Receipt> LastUse;
    std::shared_ptr<struct MetalRayBuffers> Buffers;
    uint64_t LastRequest = 0;
};
// A UI lease pins just the encoded generation, never the scene or its draw list.
// A queued export is usable only in its own batch until queue commit.
struct MetalEditorExport {
    std::shared_ptr<const MetalFramebufferAttachments> Target;
    std::shared_ptr<const GPU::Receipt> Submission;
    Ref<ViewportRayFrame> Rays;
    bool Abandoned = false;
    bool HasWriter() const;
};
class MetalFramebuffer final : public Framebuffer
{
public:
    MetalFramebuffer(std::shared_ptr<MetalDevice> device, const FramebufferSpecification& specification);
    ~MetalFramebuffer() override = default;
    MetalFramebuffer(const MetalFramebuffer&) = delete;
    MetalFramebuffer& operator=(const MetalFramebuffer&) = delete;
    void TrackViewportRays(const Ref<ViewportRayFrame>&) override;
    void AttachTrial(std::shared_ptr<MetalDirectionalTrial>, const struct SceneSubmission&);
    void PrepareAmbientOcclusion(const Ref<Framebuffer>& depth, const SceneCameraView& camera, const AmbientOcclusionSettings& settings, unsigned debugView, const std::shared_ptr<AmbientOcclusionTiming>& timing, unsigned temporalPhase = 0, bool halfResolution = false);
    // Per-attempt identity, separate from the queue-reusable scratch allocation.
    void SetTemporalProducer(MetalTemporalRole role, const std::shared_ptr<std::atomic<bool>>& owner);
    void BeginOpaqueMultisampling(unsigned samples);
    void EndOpaqueMultisampling();
    void UseOpaqueCoverageSpecialization();
    void AttachSpatialReflectionCenter(const Ref<Framebuffer>& center, const std::shared_ptr<std::atomic<bool>>& submitted);
    bool TemporalReconstructionActive() const override { return m_TemporalActive; }
    std::shared_ptr<MetalFXTemporal> SelectTemporal(const ViewResolution& layout, bool eligible, std::shared_ptr<MetalFXTemporal>& history, glm::uvec4& previousExtent);
    void SetOpticalGuideExtent(glm::uvec2 extent) { m_OpticalExtent = extent; }
    void TrackPath(const PathImage&,const std::shared_ptr<std::atomic<uint32_t>>& progress);
    void SetWorldProducer(); // Private world intermediate, consumed only by CompositeWorldTo.
    // Double-size input integrates four spatial samples. The coverage study
    // accepts a shared or lower-rate shaded grid with exact output-size motion.
    void ReconstructOpaque(const Ref<Framebuffer>& radiance, const Ref<Framebuffer>& motion,
        glm::vec2 jitter, bool valid, unsigned debug, const glm::mat4& skyMotion, unsigned skyMode,
        const std::shared_ptr<std::atomic<bool>>& submitted, const std::shared_ptr<std::atomic<bool>>& predecessor,
        const std::shared_ptr<TemporalTiming>& timing,
        unsigned coverageLayers = 0, const Ref<Framebuffer>& coverageRaster = {});
    void ReconstructTemporal(const Ref<Framebuffer>& color, const Ref<Framebuffer>& motion, const Ref<Framebuffer>& stable,
        const std::shared_ptr<MetalFXTemporal>& scaler, glm::vec2 jitter, bool valid,
        const std::shared_ptr<std::atomic<bool>>& submitted, const std::shared_ptr<std::atomic<bool>>& previous);
    void Bind() override;
    void Unbind() override;
    void EndLocalShadowRegion(int light, glm::ivec4 viewport);
    void PrepareShadowDepth(const Ref<Framebuffer>& depth, ShadowMapKind kind) override;
    void BorrowWorldShadows(const Ref<Framebuffer>& unboundWorld = {});
    void BeginTransmission(const Ref<Framebuffer>& snapshot, const Ref<Framebuffer>& lighting) override;
    // Resume an unsubmitted CPU packet after a narrow producer pass.
    void Resume();
    void Resume(glm::vec4 clearColor); // Inspection color override preserves picking/depth clears.
    void Resize(uint32_t width, uint32_t height) override;
    void DispatchColorTo(const Ref<Framebuffer>& destination, const Ref<ComputePipeline>& pipeline, const std::vector<uint8_t>& parameters) override;
    void Clear(glm::vec4 color) override;
    Ref<const FramebufferReadback> Submit() override;
    Ref<const FramebufferReadback> SubmitDepthForTesting();
    Ref<const FramebufferReadback> SubmitForTiming(); // Offscreen benchmarks only. Retain completion metadata.
    void Poll() override;
    void Cancel() override;
    glm::vec4 ReadColorPixel(uint32_t attachment, int x, int y) override;
    int ReadPixel(uint32_t attachment, int x, int y) override;
    float ReadDepthPixel(int x, int y) override;
    void ClearAttachment(uint32_t attachment, int value) override;
    void ReconstructTo(const Ref<Framebuffer>& destination) override;
        void EncodeOutput(const Ref<Framebuffer>& destination = {}, bool editorPicking = true) override;
    void DrawEntityOutlineTo(const Ref<Framebuffer>& destination, int entity, int radius, glm::vec4 color) override;
    void ResolveReflectionsTo(const Ref<Framebuffer>& destination, const ScreenReflectionResolve& parameters,
                                          const Ref<Framebuffer>& planar = {}) override;
    void CompositeWorldTo(const Ref<Framebuffer>& destination, float exposure,
        const BloomPyramid* bloom = nullptr, const ExposureMeterPass* meter = nullptr,
        const DepthOfFieldPass* defocus = nullptr, const CameraMotionPass* shutter = nullptr,
        const LensEffectsPass* optics = nullptr, const ColorGradePass* color = nullptr) override;
    EditorTexture GetEditorTexture() const override;
    bool m_FocusDepth = false;
    void ResetEditorReadback() override { m_EditorReadback.reset(); m_EditorPendingReadbacks.clear(); }
    void BeginEditorOverlays() override;
    Ref<const FramebufferReadback> EditorReadbackTicket() const override {
        return m_EditorPendingReadbacks.empty() ? nullptr : m_EditorPendingReadbacks.back();
    }
    void RequestFocusDepth(bool enabled) override { m_FocusDepth = enabled; }
    float ReadFocusDepth(int x, int y) override;
    int ReadEditorEntity(int x, int y) override;
    const FramebufferSpecification& GetSpecification() const override { return m_Specification; }
    std::shared_ptr<const MetalFramebufferAttachments> Snapshot() const { return m_Attachments; }
private:
    friend struct ShadowPacketCheck;
    friend struct TemporalPacketCheck;
    static void Validate(const FramebufferSpecification& specification);
    std::shared_ptr<const MetalFramebufferAttachments> Allocate(uint32_t width, uint32_t height,
        bool temporalHistory = false, bool layeredHistory = false) const;
    void PrepareReconstruction();
    MetalRendererAPI& Backend() const;
    size_t ReadIndex(int x, int y);
    std::shared_ptr<MetalDevice> m_Device;
    std::vector<std::shared_ptr<MetalSpatialScaler>> m_SpatialPool;
    FramebufferSpecification m_Specification;
    std::shared_ptr<const MetalFramebufferAttachments> m_Attachments;
    std::shared_ptr<MetalRenderer2DFrame> m_Frame;
    std::shared_ptr<MetalEditorExport> m_EditorExport;
    Ref<const FramebufferReadback> m_Readback, m_EditorReadback;
    std::vector<Ref<const FramebufferReadback>> m_EditorPendingReadbacks;
    std::shared_ptr<MetalAOPipelines> m_AOPipelines;
    std::shared_ptr<MetalAOResources> m_AOResources;
    std::vector<std::shared_ptr<MetalAOCounters>> m_AOCounters;
    bool m_TemporalActive = false;
    glm::uvec2 m_OpticalExtent{0};
    std::shared_ptr<MetalFramebuffer> m_OpticalGuide;
    std::string m_FXReason;
    std::shared_ptr<MetalTemporalPipeline> m_GeometryCompositePipeline;
    std::shared_ptr<MetalTemporalPipeline> m_TemporalPipeline, m_SpatialPipeline, m_TemporalCoveragePipeline,
        m_TemporalLayeredPipeline;
    std::shared_ptr<MetalTemporalHistory> m_TemporalPrevious;
    std::vector<std::shared_ptr<const MetalFramebufferAttachments>> m_TemporalColors;
    std::vector<std::shared_ptr<MetalTemporalCounters>> m_TemporalCounters;
    MetalTemporalRole m_TemporalRole{};
    std::shared_ptr<std::atomic<bool>> m_TemporalOwner;
    bool m_TemporalProducer=false, m_WorldProducer=false, m_DepthProducer=false;
    bool m_SubmittedGeneration = false;
    std::vector<std::shared_ptr<const MetalFramebufferAttachments>> m_Available;
};
}
