// Adapted from TheCherno/Hazel 1feb705 for OpenGL 4.1/4.2 and preserved ownership/error handling.
#pragma once

#include "Hazel/Core/Base.h"
#include "Hazel/Assets/CookedTexture.h"
#include "EditorTexture.h"

#include <string>
#include <cstdint>
#include <vector>
#include <filesystem>

namespace Hazel {

	enum class ImageFormat
	{
		None = 0,
		R8,
		RGB8,
		RGBA8,
		RGBA32F,
		RG32F,
		RGBA16F
	};

	enum class TextureEncoding { Linear, SRGB };
	enum class TextureFilter { Nearest, Linear, NearestMipmapNearest, LinearMipmapNearest, NearestMipmapLinear, LinearMipmapLinear };
	enum class TextureWrap { Repeat, ClampToEdge, MirroredRepeat };
	const char* TextureFilterName(TextureFilter value);
	const char* TextureWrapName(TextureWrap value);
	TextureFilter ParseTextureFilter(const std::string& value);
	TextureWrap ParseTextureWrap(const std::string& value);

	struct TextureSpecification
	{
		uint32_t Width = 1;
		uint32_t Height = 1;
		ImageFormat Format = ImageFormat::RGBA8;
        TextureEncoding Encoding = TextureEncoding::Linear; // Generated data is already linear.
		bool GenerateMips = true;
		TextureFilter MinFilter = TextureFilter::LinearMipmapLinear;
		TextureFilter MagFilter = TextureFilter::Nearest;
		TextureWrap WrapS = TextureWrap::Repeat, WrapT = TextureWrap::Repeat;
		void Validate(bool file = false) const;
		static TextureSpecification ImGuiFile(); // Encoded bytes sampled by ImGui, whose output is unchanged.
        static TextureSpecification FileDefaults(); // zero dimensions/None format infer decoded values
	};

	// Shared file decode: top-left rows, unchanged bytes. Interpretation belongs to
    // TextureSpecification. Ordinary RGB(A) files default to sRGB; data opts into Linear.
	struct TextureImage {
		uint32_t Width = 0, Height = 0;
		ImageFormat Format = ImageFormat::None;
		std::vector<uint8_t> Pixels;
	};

    struct CookedTextureStorage
    {
        CookedTextureFormat Format = CookedTextureFormat::RGBA8;
        CookedTextureSource Source = CookedTextureSource::ETC1S;
        uint32_t Levels = 0;
        uint64_t PayloadBytes = 0, AllocatedBytes = 0;
        const char *Selection = "";
    };

	class Texture
	{
	public:
		virtual ~Texture() = default;

        virtual EditorTexture GetEditorTexture() const { return {uintptr_t(GetRendererID()), {}}; }

		virtual const TextureSpecification& GetSpecification() const = 0;

		virtual uint32_t GetWidth() const = 0;
		virtual uint32_t GetHeight() const = 0;
		virtual uint32_t GetRendererID() const = 0;

		// File textures report their resolved UTF-8 load location; serializers derive asset-root references.
		virtual const std::string& GetPath() const = 0;

		virtual void SetData(const void* data, uint32_t size) = 0;

		virtual void Bind(uint32_t slot = 0) const = 0;

		virtual bool IsLoaded() const = 0;

		virtual bool operator==(const Texture& other) const = 0;
	};

	class Texture2D : public Texture
	{
	public:
		static Ref<Texture2D> Create(const TextureSpecification& specification);
        static Ref<Texture2D> Create(uint32_t width, uint32_t height);
		static Ref<Texture2D> Create(const std::string& path);
		static Ref<Texture2D> Create(const std::string& path, const TextureSpecification& specification);
		static TextureImage ReadImage(const std::filesystem::path& path, ImageFormat format = ImageFormat::None);
        // CPU import decode; never creates GPU objects. Input and pixel counts are bounded before allocation.
        static TextureImage ReadImageBytes(const uint8_t* bytes, size_t size, ImageFormat format, uint64_t pixelLimit, bool embeddedPNGJPEG = false);
        virtual const CookedTextureStorage* GetCookedStorage() const { return nullptr; }
        virtual Ref<Texture2D> WithCookedSampler(const TextureSpecification& specification) const;
        static bool ForceCookedRGBA8();
        static bool TraceFileLoads();
	};

}
