// Adapted from TheCherno/Hazel 1feb705 with preserved ownership/error handling.
#pragma once

#include "Hazel/Core/Base.h"
#include "EditorTexture.h"
#include "Hazel/Renderer/Scene/PresentationResolution.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <initializer_list>
#include <vector>
#include <string>

namespace Hazel {
    struct ExposureMeterPass;
    struct DepthOfFieldPass;
    struct CameraMotionPass;
    struct LensEffectsPass;
    struct ColorGradePass;

	enum class FramebufferTextureFormat
	{
		None = 0,

		// Color
		RGBA8,
        RGBA16F,
        RGBA32F,
        RED_INTEGER,

		// Depth/stencil
		DEPTH24STENCIL8,
        DEPTH32F,
        RGB10A2Unorm,

		// Defaults
		Depth = DEPTH24STENCIL8
	};

	struct FramebufferTextureSpecification
	{
		FramebufferTextureSpecification() = default;
		FramebufferTextureSpecification(FramebufferTextureFormat format)
			: TextureFormat(format) {}

		FramebufferTextureFormat TextureFormat = FramebufferTextureFormat::None;
		// TODO: filtering/wrap
	};

	struct FramebufferAttachmentSpecification
	{
		FramebufferAttachmentSpecification() = default;
		FramebufferAttachmentSpecification(std::initializer_list<FramebufferTextureSpecification> attachments)
			: Attachments(attachments) {}

		std::vector<FramebufferTextureSpecification> Attachments;
	};

	struct FramebufferSpecification
	{
        enum class CameraScratch { None, Exposure, Defocus, MotionBlur };
		uint32_t Width = 0, Height = 0;
		FramebufferAttachmentSpecification Attachments;
		uint32_t Samples = 1;

		bool SwapChainTarget = false;
        CameraScratch Scratch = CameraScratch::None;
	};

    // Render-thread polling publishes CPU-owned data only after GPU completion.
    // Handles remain valid independently of framebuffer resize/destruction.
    struct FramebufferReadback
    {
        uint64_t Serial = 0;
        uint32_t Width = 0, Height = 0;
        bool Completed = false;
        std::string Error;
        std::vector<glm::vec4> Color;
        std::vector<int32_t> Entity;
        std::vector<float> Depth;
    };

    // Raw diagnostics use the opaque raster grid and preserve the receiver picking ID.
    enum class ReflectionResolveView {
        Shaded, Hit, Status, Receiver, Opaque, Weight, Fallback, PlanarSample, Composed
    };
    enum class ReflectionTraceTermination {
        Ineligible, Horizon, Degenerate, ScreenExit, RayEnd, Budget, Thickness, Backface, SelfHit, Supported
    };

    // std140 input to the linear HDR reflection resolve.
    struct alignas(16) ScreenReflectionResolve {
        glm::mat4 Projection, InverseProjection, View;
        glm::vec4 Trace, Camera;
        glm::mat4 ViewToPlanar{1};
        glm::vec4 FloorBounds{0};
        glm::vec4 Floor{0}; // Height, enabled, plane distance tolerance, geometric-normal tolerance.
        glm::ivec4 Options{0}; // ReflectionResolveView, receiver picking ID, SSR enabled, spatial factor.
    };
    static_assert(sizeof(ScreenReflectionResolve) == 336);
    struct BloomPyramid;
    class ComputePipeline;
    enum class ShadowMapKind { Directional, Spot, Point };
	class Framebuffer
	{
	public:
		virtual ~Framebuffer() = default;
        void SetReconstruction(ReconstructionMode mode) { m_UseSceneReconstruction = false; m_Reconstruction = mode; m_ReportReconstruction = true; }
        void ConfigureSceneReconstruction() {
            SetReconstruction(RequestedReconstructionMode());
            m_UseSceneReconstruction = std::getenv("HAZEL_RECONSTRUCTION") == nullptr;
        }
        ReconstructionMode RequestedReconstruction() const { return m_Reconstruction; }
        // Output-density world presentation prepared by a scene-linear reconstruction pass.
        bool HasReconstructedPresentation() const { return bool(m_ReconstructedPresentation); }
        virtual bool TemporalReconstructionActive() const { return false; }
        void ToggleReconstruction();
        const std::string& ReconstructionStatus() const { return m_ReconstructionStatus; }
        void SetOutputSize(glm::uvec2 output) { m_OutputSize = output; }
        ViewResolution PresentationResolution() const {
            const auto& spec = GetSpecification();
            const glm::uvec2 scene{spec.Width, spec.Height};
            return ViewResolution::Fit(scene, m_OutputSize.value_or(scene));
        }

		virtual void Bind() = 0;
		virtual void Unbind() = 0;

		virtual void Resize(uint32_t width, uint32_t height) = 0;
        // Explicit asynchronous offscreen pass boundary. Unsupported backends throw.
        // Bind starts a clear/store pass; EndScene then Unbind precede Submit.
        virtual void Clear(glm::vec4 color);
        void ClearEditor(glm::vec4 color) { Clear(color); }
        // Consume an unbound, depth-only atlas before this view's forward draws.
        virtual void PrepareShadowDepth(const Ref<Framebuffer>& depth, ShadowMapKind kind) = 0;
        // Continue an unbound HDR raster with its opaque color/depth frozen in
        // snapshot and with the unbound optical lighting raster as inputs.
        virtual void BeginTransmission(const Ref<Framebuffer>& snapshot, const Ref<Framebuffer>& lighting) = 0;
        // Captures an unbound producer into an empty, equal-size FP32 destination.
        // IDs/depth are preserved; a later render pass or Submit consumes the result.
        virtual void DispatchColorTo(const Ref<Framebuffer>& destination, const Ref<ComputePipeline>& pipeline, const std::vector<uint8_t>& parameters);
        virtual Ref<const FramebufferReadback> Submit(); // null: busy; retry unchanged packet
        virtual void Poll(); // nonblocking; readback fields publish on the render thread
        virtual void Cancel(); // discard unsubmitted work; submitted work is never aborted
        virtual float ReadDepthPixel(int x, int y);
        // Display-linear attachment 0 -> encoded RGBA8 output (or window).
        // Does not touch entity IDs. ImGui samples the encoded output unchanged.
        bool NeedsOutputComposition() const {
            const auto layout = PresentationResolution();
            return layout.Scene.Extent != layout.Output.Extent;
        }
        Ref<Framebuffer> BeginOutputComposition(Ref<Framebuffer>& storage);
        // Mark the ordered 2D suffix reserved for this editor viewport.
        virtual void BeginEditorOverlays() = 0;
        virtual void EncodeOutput(const Ref<Framebuffer>& destination = {}, bool editorPicking = true) = 0;
        // Optional editor presentation operation: reads depth-resolved ID coverage,
        // writes only a separate encoded RGBA8 output. Radius is framebuffer pixels.
        virtual void DrawEntityOutlineTo(const Ref<Framebuffer>& destination,int entity,int radius,glm::vec4 encodedColor) = 0;
        virtual void ResolveReflectionsTo(const Ref<Framebuffer>& destination, const ScreenReflectionResolve& parameters,
                                          const Ref<Framebuffer>& planar = {}) = 0;
        virtual void CompositeWorldTo(const Ref<Framebuffer> &destination, float exposure,
            const BloomPyramid* bloom = nullptr, const ExposureMeterPass* meter = nullptr,
            const DepthOfFieldPass* defocus = nullptr, const CameraMotionPass* shutter = nullptr,
            const LensEffectsPass* optics = nullptr, const ColorGradePass* color = nullptr) = 0;
        virtual glm::vec4 ReadColorPixel(uint32_t attachment, int x, int y) = 0;
        // The exact ticket just encoded, never an older completed readback.
        virtual Ref<const FramebufferReadback> EditorReadbackTicket() const { return {}; }
        virtual void RequestFocusDepth(bool) {}
        virtual float ReadFocusDepth(int, int) { return 1.f; }
        virtual void ResetEditorReadback() {}
        virtual int ReadEditorEntity(int x, int y) { return ReadPixel(1, x, y); }
        virtual int ReadPixel(uint32_t attachmentIndex, int x, int y) = 0;

		virtual void ClearAttachment(uint32_t attachmentIndex, int value) = 0;


        virtual void TrackViewportRays(const Ref<ViewportRayFrame>&) {}
        virtual EditorTexture GetEditorTexture() const = 0;

		virtual const FramebufferSpecification& GetSpecification() const = 0;

        static Ref<Framebuffer> CreateEditor(const FramebufferSpecification& spec);
		static Ref<Framebuffer> Create(const FramebufferSpecification& spec);
    protected:
        void ReportReconstruction(const std::string& active);
        ReconstructionMode m_Reconstruction = ReconstructionMode::Basic;
        virtual void ReconstructTo(const Ref<Framebuffer>& destination) = 0;
    private:
        friend class SceneRenderer;
        Ref<Framebuffer> m_ReconstructedPresentation;
        bool m_UseSceneReconstruction = false;
        bool m_ReportReconstruction = false; // Only a configured view reports its selection to the owner.
        std::string m_ReconstructionStatus;
        std::optional<glm::uvec2> m_OutputSize;
	};


}
