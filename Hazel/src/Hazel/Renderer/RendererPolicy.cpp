#include "hzpch.h"
#include "RendererPolicy.h"
#include <algorithm>
#include <stdexcept>
#include <sstream>

namespace Hazel::RendererPolicy {
    const char* BackendName(RendererBackend backend) {
        switch (backend) {
        case RendererBackend::Automatic: return "Automatic";
        case RendererBackend::OpenGL: return "OpenGL";
        case RendererBackend::Metal: return "Metal 4";
        case RendererBackend::Unavailable: return "Unavailable";
        }
        throw std::invalid_argument("Unsupported renderer backend request");
    }
    RendererBackend ParseBackend(const std::string& value) {
        if (value == "Automatic") return RendererBackend::Automatic;
        if (value == "OpenGL") return RendererBackend::OpenGL;
        if (value == "Metal") return RendererBackend::Metal;
        throw std::invalid_argument("Backend must be Automatic, OpenGL or Metal");
    }
    RendererBackend SelectBackend(RendererBackend project, const std::optional<RendererBackend>& cli,
                                  const BackendAvailability& availability) {
        const auto request = cli.value_or(project);
        if (project == RendererBackend::OpenGL || request == RendererBackend::OpenGL)
            return RendererBackend::Unavailable;
        if (availability.Metal &&
            (request == RendererBackend::Automatic || request == RendererBackend::Metal))
            return RendererBackend::Metal;
        return RendererBackend::Unavailable;
    }
    std::optional<RendererBackend> ParseBackendOption(const std::string& argument) {
        if (argument == "--opengl")
            throw std::invalid_argument("OpenGL was retired. Select --automatic or --metal.");
        if (argument == "--metal") return RendererBackend::Metal;
        if (argument == "--automatic") return RendererBackend::Automatic;
        return {};
    }
    std::string BackendFailure(RendererBackend request, const BackendAvailability& availability) {
        if (request == RendererBackend::OpenGL)
            return "OpenGL was retired. Open Project Settings in Hazelnut, choose Migrate to Automatic, and save.";
        return std::string(request == RendererBackend::Metal ? "Metal 4 requested but unavailable"
                                                            : "No supported native renderer available") +
               (availability.MetalReason.empty() ? "" : ": " + availability.MetalReason);
    }
    bool RequiresMigration(const RuntimeRendererRequests& requests) {
        return requests.Backend == RendererBackend::OpenGL ||
               requests.ShaderLoading == ShaderLoadingRequest::GLSLCompatibility;
    }
    void Validate(const RuntimeRendererRequests &r) {
        BackendName(r.Backend);
        if (r.Backend == RendererBackend::Unavailable)
            throw std::invalid_argument("Unavailable is not a project backend request");
        if (r.TextureSlots < 2 || r.TextureSlots > 32)
            throw std::invalid_argument("Texture batch slots must be 2–32, including white");
        if (r.ShaderLoading != ShaderLoadingRequest::Automatic &&
            r.ShaderLoading != ShaderLoadingRequest::GLSLCompatibility)
            throw std::invalid_argument("Unsupported shader loading request");
    }
    RendererSettings Settings(const RuntimeRendererRequests &r) {
        Validate(r);
        if (RequiresMigration(r))
            throw std::invalid_argument("Migrate this project's retired rendering settings in Project Settings and save.");
        RendererSettings result;
        result.TextureSlots = r.TextureSlots;
        return result;
    }
    RendererResolution Resolve(const RendererSettings &r, const RendererCapabilities &caps) {
        if (r.TextureSlots < 2)
            throw std::invalid_argument(
                "Renderer texture slots must include white and a textured slot");
        if (caps.MaxTextureSlots < 2)
            throw std::runtime_error("Device cannot provide textured batching");
        RendererResolution result;
        result.Requested = r;
        result.Effective = r;
        result.Effective.TextureSlots = std::min({r.TextureSlots, 32u, caps.MaxTextureSlots});
        if (result.Effective.TextureSlots != r.TextureSlots)
            result.TextureReason = "Limited by device texture units and the engine's 32-slot batch";
        return result;
    }
    std::string RestartReason(const RuntimeRendererRequests &r, const RendererResolution &current,
                              const RendererCapabilities &caps, RendererBackend launched) {
        if (RequiresMigration(r))
            return "Migrate this project's retired rendering settings in Project Settings and save.";
        if (r.Backend != launched && !caps.Metal)
            return "Restart Hazelnut with this saved project to apply its backend request.";
        const auto desired = Resolve(Settings(r), caps);
        if (desired.Effective.TextureSlots != current.Effective.TextureSlots)
            return "Restart Hazelnut with this saved project to apply its texture batching request.";
        return {};
    }
    std::string Describe(const RendererResolution &r) {
        std::ostringstream out;
        out << "Texture batch: requested " << r.Requested.TextureSlots << ", effective "
            << r.Effective.TextureSlots;
        if (!r.TextureReason.empty())
            out << " (" << r.TextureReason << ')';
        return out.str();
    }
} // namespace Hazel::RendererPolicy
