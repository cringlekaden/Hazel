#pragma once
#include "RendererCapabilities.h"
#include <optional>

namespace Hazel {
    enum class RendererBackend { Automatic, OpenGL, Metal, Unavailable };
    // OpenGL is a legacy project token only.
    inline constexpr RendererBackend DefaultRendererBackend = RendererBackend::Automatic;
    struct BackendAvailability {
        bool Metal = false;
        std::string MetalReason;
    };
    enum class ShaderLoadingRequest { Automatic, GLSLCompatibility };
    // Portable game requests only. Device facts and editor diagnostics never travel here.
    struct RuntimeRendererRequests {
        RendererBackend Backend = DefaultRendererBackend;
        bool VSync = true;
        // Version 1 batching includes the white slot. Version 2 uses the native default.
        uint32_t TextureSlots = 32;
        ShaderLoadingRequest ShaderLoading = ShaderLoadingRequest::Automatic;
        int Version = 2;
    };
    struct RendererResolution {
        RendererSettings Requested, Effective;
        std::string TextureReason;
    };
    namespace RendererPolicy {
        const char* BackendName(RendererBackend backend);
        RendererBackend ParseBackend(const std::string& value);
        RendererBackend SelectBackend(RendererBackend project, const std::optional<RendererBackend>& cli,
                                      const BackendAvailability& availability);
        std::optional<RendererBackend> ParseBackendOption(const std::string& argument);
        std::string BackendFailure(RendererBackend request, const BackendAvailability& availability);
        bool RequiresMigration(const RuntimeRendererRequests& requests);
        void Validate(const RuntimeRendererRequests &requests);
        RendererSettings Settings(const RuntimeRendererRequests &requests);
        // CPU only; uses the engine/backend's existing capability record.
        RendererResolution Resolve(const RendererSettings &requests,
                                   const RendererCapabilities &caps);
        std::string RestartReason(const RuntimeRendererRequests &requests,
                                  const RendererResolution &current,
                                  const RendererCapabilities &caps,
                                  RendererBackend launched);
        std::string Describe(const RendererResolution &resolution);
    } // namespace RendererPolicy
} // namespace Hazel
