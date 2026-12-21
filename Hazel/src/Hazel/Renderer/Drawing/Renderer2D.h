// Modified in this fork from TheCherno/Hazel 1feb705.
#pragma once
#include "Hazel/Renderer/Resources/Shader.h"

#include "Hazel/Renderer/Cameras/OrthographicCamera.h"

#include "Hazel/Renderer/Resources/Texture.h"

#include "Hazel/Renderer/Cameras/Camera.h"
#include "Hazel/Renderer/Cameras/NavigationCamera.h"
#include "Hazel/Renderer/Text/Font.h"

#include "Hazel/Scene/Components.h"

namespace Hazel {

	class Renderer2D
	{
	public:
		static void Init();
		static void Shutdown();

        static void BeginScene(const glm::mat4 &viewProjection);
        static void BeginScene(const Camera& camera, const glm::mat4& transform);
		static void BeginScene(const NavigationCamera& camera);
		static void BeginScene(const OrthographicCamera& camera); // TODO: Remove
		// Ordered runs are internal rendering policy, not an author-facing option.
        // Clip is absolute framebuffer x/y/width/height (bottom-left), captured
        // with each primitive. Negative width disables it for ordinary world data.
        static void BeginOrderedScene(const Camera& camera, const glm::mat4& transform);
        static void SetPickingEnabled(bool enabled); // ordered-run state; preserves underlying picking attachment
        static void SetPrimitiveClip(glm::ivec4 clip);
        static void EndScene();
        static void CancelScene(); // discard unsent CPU work after a failed pass
		enum class FlushReason { End, Primitive, Font, Textures, Capacity, External, Count };
        static void Flush(FlushReason reason = FlushReason::External);

		// Primitives
		static void DrawQuad(const glm::vec2& position, const glm::vec2& size, const glm::vec4& color);
		static void DrawQuad(const glm::vec3& position, const glm::vec2& size, const glm::vec4& color);
		static void DrawQuad(const glm::vec2& position, const glm::vec2& size, const Ref<Texture2D>& texture, float tilingFactor = 1.0f, const glm::vec4& tintColor = glm::vec4(1.0f));
		static void DrawQuad(const glm::vec3& position, const glm::vec2& size, const Ref<Texture2D>& texture, float tilingFactor = 1.0f, const glm::vec4& tintColor = glm::vec4(1.0f));

		static void DrawQuad(const glm::mat4& transform, const glm::vec4& color, int entityID = -1);
		static void DrawQuad(const glm::mat4& transform, const Ref<Texture2D>& texture, float tilingFactor = 1.0f, const glm::vec4& tintColor = glm::vec4(1.0f), int entityID = -1);

		static void DrawRotatedQuad(const glm::vec2& position, const glm::vec2& size, float rotation, const glm::vec4& color);
		static void DrawRotatedQuad(const glm::vec3& position, const glm::vec2& size, float rotation, const glm::vec4& color);
		static void DrawRotatedQuad(const glm::vec2& position, const glm::vec2& size, float rotation, const Ref<Texture2D>& texture, float tilingFactor = 1.0f, const glm::vec4& tintColor = glm::vec4(1.0f));
		static void DrawRotatedQuad(const glm::vec3& position, const glm::vec2& size, float rotation, const Ref<Texture2D>& texture, float tilingFactor = 1.0f, const glm::vec4& tintColor = glm::vec4(1.0f));

		static void DrawCircle(const glm::mat4& transform, const glm::vec4& color, float thickness = 1.0f, float fade = 0.005f, int entityID = -1);

		static void DrawLine(const glm::vec3& p0, const glm::vec3& p1, const glm::vec4& color, int entityID = -1);

		static void DrawRect(const glm::vec3& position, const glm::vec2& size, const glm::vec4& color, int entityID = -1);
		static void DrawRect(const glm::mat4& transform, const glm::vec4& color, int entityID = -1);

		static void DrawSprite(const glm::mat4& transform, SpriteRendererComponent& src, int entityID);
        static void DrawSprite(const glm::mat4& transform, const ResolvedSprite& sprite, const glm::vec4& color, int entityID = -1);

		struct TextParams
		{
			glm::vec4 Color{ 1.0f };
			float Kerning = 0.0f;
			float LineSpacing = 0.0f;
		};
        struct TextLine { std::string Text; float Width=0; Ref<const Text::Layout> Result; uint32_t Index=0; };
        struct TextGlyph {glm::vec2 Min,Max,UVMin,UVMax; Ref<const FontPage> Page; Ref<const Text::Face> BaseFace; uint32_t PaintSource=UINT32_MAX;};
        static void AppendTextLineGlyphs(const TextLine& line,const Ref<Font>& font,std::vector<TextGlyph>& glyphs,glm::vec2 offset={},const FontPalette& faces={});
        static void AppendTextGlyphs(const std::string& text,const Ref<Font>& font,const TextParams& params,
                                     std::vector<TextGlyph>& glyphs,glm::vec2 offset={});
        static void DrawTextGlyphs(const std::vector<TextGlyph>& glyphs,const Ref<Font>& font,
                                  const glm::mat4& transform,const glm::vec4& color,int entityID=-1,const std::vector<Text::Span>& spans={},glm::vec4 interaction=glm::vec4(1));
        static float MeasureText(const std::string& text, const Ref<Font>& font, float kerning=0);
        static Ref<const Text::Layout> LayoutText(const std::string& text,const Ref<Font>& font,float width,bool wrap,float kerning,std::vector<TextLine>& lines,float spacing=0,Text::Overflow overflow=Text::Overflow::Clip,uint32_t maxLines=0,float height=-1,const FontPalette& faces={},const std::vector<Text::Span>& spans={});
		static void DrawString(const std::string& string, Ref<Font> font, const glm::mat4& transform, const TextParams& textParams, int entityID = -1);
		static void DrawString(const std::string& string, const glm::mat4& transform, const TextComponent& component, int entityID = -1);

        // Physical framebuffer pixels, independent of camera/UI scale. Butt caps;
        // DrawRect connects four independent segments with normal source-over overlap.
		static float GetLineWidth();
		static void SetLineWidth(float width);

		// Stats
		struct Statistics
		{
			uint32_t DrawCalls = 0;
			uint32_t QuadCount = 0, GeometryCount=0;
            std::array<uint32_t, size_t(FlushReason::Count)> Flushes{};
            uint64_t UploadedBytes = 0;
            double SubmitMilliseconds = 0;
            uint32_t PrimitiveTransitions=0, FontTransitions=0, ClipTransitions=0;

			uint32_t GetTotalVertexCount() const { return QuadCount * 4; }
			uint32_t GetTotalIndexCount() const { return QuadCount * 6; }
		};
		static uint32_t GetGeometryCount();
        static void ResetStats();
		static Statistics GetStats();
        static Shader::ProgramLoadingPath GetQuadShaderLoadingPath();

	private:
		enum class Primitive { Quad, Circle, Line, Text };
        static void EnsureRunSpace();
        static void QueueRun(Primitive primitive, uint32_t count);
        static void FlushOrdered();
        static void StartBatch();
		static void NextBatch(FlushReason reason = FlushReason::Capacity);
	};

}
