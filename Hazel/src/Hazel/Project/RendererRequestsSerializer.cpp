#include "hzpch.h"
#include "RendererRequestsSerializer.h"
#include "Hazel/Core/DocumentSchema.h"
namespace Hazel::RendererRequestsSerializer {
    RuntimeRendererRequests Read(const YAML::Node &node) {
        DocumentSchema::Structure(node);
        const auto version = node["Version"].as<int>();
        if (version == 1)
            DocumentSchema::Keys(node, {"Version", "VSync", "TextureSlots", "ShaderLoading", "Backend"}, "Rendering");
        else if (version == 2)
            DocumentSchema::Keys(node, {"Version", "VSync", "Backend"}, "Rendering");
        else
            throw std::runtime_error("Unsupported Rendering Version; use a compatible editor/runtime");
        RuntimeRendererRequests r;
        r.Version = version;
        if (node["Backend"])
            r.Backend = RendererPolicy::ParseBackend(node["Backend"].as<std::string>());
        if (version == 2 && (!node["Backend"] || !node["VSync"] || r.Backend == RendererBackend::OpenGL))
            throw std::runtime_error("Rendering Version 2 requires Automatic or Metal Backend and VSync");
        if (node["VSync"])
            r.VSync = node["VSync"].as<bool>();
        if (node["TextureSlots"])
            r.TextureSlots = node["TextureSlots"].as<uint32_t>();
        if (node["ShaderLoading"]) {
            const auto value = node["ShaderLoading"].as<std::string>();
            if (value == "Automatic")
                r.ShaderLoading = ShaderLoadingRequest::Automatic;
            else if (value == "GLSLCompatibility")
                r.ShaderLoading = ShaderLoadingRequest::GLSLCompatibility;
            else
                throw std::runtime_error("ShaderLoading must be Automatic or GLSLCompatibility");
        }
        RendererPolicy::Validate(r);
        return r;
    }
    void Write(YAML::Emitter &out, const RuntimeRendererRequests &r) {
        RendererPolicy::Validate(r);
        if (r.Version != 1 && r.Version != 2)
            throw std::runtime_error("Unsupported Rendering Version for serialization");
        if (r.Version == 2 && (RendererPolicy::RequiresMigration(r) || r.TextureSlots != RuntimeRendererRequests{}.TextureSlots))
            throw std::runtime_error("Rendering Version 2 accepts only native Backend and VSync");
        out << YAML::Key << "Rendering" << YAML::Value << YAML::BeginMap << YAML::Key << "Version"
            << YAML::Value << r.Version << YAML::Key << "Backend" << YAML::Value
            << (r.Backend == RendererBackend::Metal ? "Metal" : RendererPolicy::BackendName(r.Backend))
            << YAML::Key << "VSync" << YAML::Value << r.VSync;
        if (r.Version == 1) {
            out << YAML::Key << "TextureSlots" << YAML::Value << r.TextureSlots
                << YAML::Key << "ShaderLoading" << YAML::Value
                << (r.ShaderLoading == ShaderLoadingRequest::Automatic ? "Automatic" : "GLSLCompatibility");
        }
        out << YAML::EndMap;
    }
} // namespace Hazel::RendererRequestsSerializer
