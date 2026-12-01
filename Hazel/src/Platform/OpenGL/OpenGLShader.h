// Adapted target pipeline: SPIR-V reflection/cache plus portable GLSL program loading.
#pragma once

#include "Hazel/Renderer/Resources/Shader.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>

// TODO: REMOVE!
typedef unsigned int GLenum;

namespace Hazel {

	class OpenGLShader : public Shader
	{
	public:
        using ProgramLoadingPath = Shader::ProgramLoadingPath;
        ProgramLoadingPath GetProgramLoadingPath() const override { return m_LoadingPath; }
		OpenGLShader(const std::string& filepath, std::string_view fragmentDefines = {});
		OpenGLShader(const std::string& name, const std::string& vertexSrc, const std::string& fragmentSrc);
		virtual ~OpenGLShader();

		virtual void Bind() const override;
		virtual void Unbind() const override;

		virtual void SetInt(const std::string& name, int value) override;
		virtual void SetIntArray(const std::string& name, const int* values, uint32_t count) override;
		virtual void SetFloat(const std::string& name, float value) override;
		virtual void SetFloat2(const std::string& name, const glm::vec2& value) override;
		virtual void SetFloat3(const std::string& name, const glm::vec3& value) override;
		virtual void SetFloat4(const std::string& name, const glm::vec4& value) override;
		virtual void SetMat4(const std::string& name, const glm::mat4& value) override;

		virtual const std::string& GetName() const override { return m_Name; }
        uint32_t GetActiveSamplerCount() const;

		void UploadUniformInt(const std::string& name, int value);
		void UploadUniformIntArray(const std::string& name, const int* values, uint32_t count);

		void UploadUniformFloat(const std::string& name, float value);
		void UploadUniformFloat2(const std::string& name, const glm::vec2& value);
		void UploadUniformFloat3(const std::string& name, const glm::vec3& value);
		void UploadUniformFloat4(const std::string& name, const glm::vec4& value);

		void UploadUniformMat3(const std::string& name, const glm::mat3& matrix);
		void UploadUniformMat4(const std::string& name, const glm::mat4& matrix);
	private:
		std::string ReadFile(const std::string& filepath);
		std::unordered_map<GLenum, std::string> PreProcess(const std::string& source);

		void CompileOrGetVulkanBinaries(const std::unordered_map<GLenum, std::string>& shaderSources);
		void CompileOrGetOpenGLBinaries();
		void CreateProgram();
		void Reflect(GLenum stage, const std::vector<uint32_t>& shaderData);
        void CompileLegacy(const std::unordered_map<GLenum, std::string>& sources);
        void CompilePipeline(const std::unordered_map<GLenum, std::string>& sources);
        void ApplyResourceBindings();
        std::unordered_map<GLenum, std::string> m_CacheKeys;
        std::unordered_map<std::string, uint32_t> m_UniformBufferBindings, m_SamplerBindings, m_SamplerCounts;
	private:
		uint32_t m_RendererID = 0;
        ProgramLoadingPath m_LoadingPath = ProgramLoadingPath::LegacyGLSL;
		std::string m_FilePath;
		std::string m_Name;

		std::unordered_map<GLenum, std::vector<uint32_t>> m_VulkanSPIRV;
		std::unordered_map<GLenum, std::vector<uint32_t>> m_OpenGLSPIRV;

		std::unordered_map<GLenum, std::string> m_OpenGLSourceCode;
	};

}
