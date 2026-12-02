// Adapted upstream texture specifications and loading with bind-based 4.1 operations.
#include "hzpch.h"
#include "Platform/OpenGL/OpenGLTexture.h"
#include "Platform/OpenGL/OpenGLCapabilities.h"
#include <limits>
#include <stdexcept>

namespace Hazel {
struct OpenGLCookedImage
{
    GLuint ID = 0;
    CookedTextureStorage Storage;
    ~OpenGLCookedImage() { if (ID) glDeleteTextures(1, &ID); }
};
namespace Utils {
static GLenum Filter(TextureFilter value) {
    switch(value) {
        case TextureFilter::Nearest: return GL_NEAREST;
        case TextureFilter::Linear: return GL_LINEAR;
        case TextureFilter::NearestMipmapNearest: return GL_NEAREST_MIPMAP_NEAREST;
        case TextureFilter::LinearMipmapNearest: return GL_LINEAR_MIPMAP_NEAREST;
        case TextureFilter::NearestMipmapLinear: return GL_NEAREST_MIPMAP_LINEAR;
        case TextureFilter::LinearMipmapLinear: return GL_LINEAR_MIPMAP_LINEAR;
    }
    throw std::invalid_argument("Invalid texture filter");
}
static GLenum Wrap(TextureWrap value) {
    switch(value) {
        case TextureWrap::Repeat: return GL_REPEAT;
        case TextureWrap::ClampToEdge: return GL_CLAMP_TO_EDGE;
        case TextureWrap::MirroredRepeat: return GL_MIRRORED_REPEAT;
    }
    throw std::invalid_argument("Invalid texture wrap");
}
static GLenum HazelImageFormatToGLDataFormat(ImageFormat format)
{
    switch (format) {
        case ImageFormat::R8: return GL_RED;
        case ImageFormat::RG32F: return GL_RG;
        case ImageFormat::RGB8: return GL_RGB;
        case ImageFormat::RGBA8: case ImageFormat::RGBA16F: case ImageFormat::RGBA32F: return GL_RGBA;
        default: throw std::invalid_argument("Unsupported texture image format");
    }
}
static GLenum HazelImageFormatToGLInternalFormat(ImageFormat format)
{
    switch (format) {
        case ImageFormat::R8: return GL_R8;
        case ImageFormat::RG32F: return GL_RG32F;
        case ImageFormat::RGB8: return GL_RGB8;
        case ImageFormat::RGBA8: return GL_RGBA8;
        case ImageFormat::RGBA16F: return GL_RGBA16F;
        case ImageFormat::RGBA32F: return GL_RGBA32F;
        default: throw std::invalid_argument("Unsupported texture image format");
    }
}
// Named-operation equivalent: preserve the caller's active-unit binding and packing state.
struct TextureUploadState {
    GLint Texture=0, Alignment=0, RowLength=0, SkipRows=0, SkipPixels=0, Buffer=0, Swap=0;
    explicit TextureUploadState(GLuint texture) {
        glGetIntegerv(GL_TEXTURE_BINDING_2D,&Texture);
        glGetIntegerv(GL_UNPACK_ALIGNMENT,&Alignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH,&RowLength);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS,&SkipRows);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS,&SkipPixels);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&Buffer);
        glGetIntegerv(GL_UNPACK_SWAP_BYTES,&Swap);
        glBindTexture(GL_TEXTURE_2D,texture);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);
        glPixelStorei(GL_UNPACK_ALIGNMENT,1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH,0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS,0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS,0);
        glPixelStorei(GL_UNPACK_SWAP_BYTES,GL_FALSE);
    }
    ~TextureUploadState() {
        glBindTexture(GL_TEXTURE_2D,Texture);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER,Buffer);
        glPixelStorei(GL_UNPACK_ALIGNMENT,Alignment);
        glPixelStorei(GL_UNPACK_ROW_LENGTH,RowLength);
        glPixelStorei(GL_UNPACK_SKIP_ROWS,SkipRows);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS,SkipPixels);
        glPixelStorei(GL_UNPACK_SWAP_BYTES,Swap);
    }
};
}

OpenGLTexture2D::OpenGLTexture2D(const TextureSpecification& specification)
    : m_Specification(specification), m_Width(specification.Width), m_Height(specification.Height)
{
    HZ_PROFILE_FUNCTION();
    m_Specification.Validate();
    m_InternalFormat=specification.Encoding==TextureEncoding::SRGB ? (specification.Format==ImageFormat::RGB8?GL_SRGB8:GL_SRGB8_ALPHA8) : Utils::HazelImageFormatToGLInternalFormat(specification.Format);
    m_DataFormat=Utils::HazelImageFormatToGLDataFormat(specification.Format);
    m_DataType=specification.Format==ImageFormat::RGBA16F ? GL_HALF_FLOAT : (specification.Format==ImageFormat::RGBA32F || specification.Format==ImageFormat::RG32F) ? GL_FLOAT : GL_UNSIGNED_BYTE;
    m_BytesPerPixel=specification.Format==ImageFormat::R8 ? 1u :
                    specification.Format==ImageFormat::RGB8 ? 3u :
                    specification.Format==ImageFormat::RGBA8 ? 4u : (specification.Format==ImageFormat::RG32F || specification.Format==ImageFormat::RGBA16F) ? 8u : 16u;
    AllocateStorage(nullptr);
}

OpenGLTexture2D::OpenGLTexture2D(const std::string& path, const TextureSpecification& specification)
    : m_Specification(specification), m_Path(std::filesystem::absolute(std::filesystem::u8path(path)).lexically_normal().generic_u8string())
{
    HZ_PROFILE_FUNCTION();
    specification.Validate(true);
    auto image=Texture2D::ReadImage(std::filesystem::u8path(path),specification.Format);
    if(image.Format==ImageFormat::R8 && specification.Encoding==TextureEncoding::SRGB && specification.Format==ImageFormat::None) {
        std::vector<uint8_t> color; color.reserve(image.Pixels.size()*4);
        for(auto gray:image.Pixels){color.push_back(gray);color.push_back(gray);color.push_back(gray);color.push_back(255);}
        image.Pixels=std::move(color);image.Format=ImageFormat::RGBA8;
    }
    if((specification.Width && specification.Width!=image.Width) || (specification.Height && specification.Height!=image.Height))
        throw std::runtime_error("Texture dimensions changed: "+path);
    m_Specification.Width=m_Width=image.Width; m_Specification.Height=m_Height=image.Height;
    m_Specification.Format=image.Format;
    m_Specification.Validate();
    m_InternalFormat=m_Specification.Encoding==TextureEncoding::SRGB ? (image.Format==ImageFormat::RGB8?GL_SRGB8:GL_SRGB8_ALPHA8) : Utils::HazelImageFormatToGLInternalFormat(image.Format);
    m_DataFormat=Utils::HazelImageFormatToGLDataFormat(image.Format);
    m_BytesPerPixel=image.Format==ImageFormat::R8?1:image.Format==ImageFormat::RGB8?3:4;
    AllocateStorage(image.Pixels.data());
}

void OpenGLTexture2D::AllocateStorage(const void* data)
{
    const auto maximum=OpenGLCapabilities::Get().MaxTextureSize;
    if (!m_Width || !m_Height || m_Width>static_cast<uint32_t>(maximum) || m_Height>static_cast<uint32_t>(maximum))
        throw std::invalid_argument("Texture dimensions exceed supported positive range");
    glGenTextures(1,&m_RendererID);
    if (!m_RendererID) throw std::runtime_error("Failed to create OpenGL texture");
    try {
        Utils::TextureUploadState state(m_RendererID);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,Utils::Filter(m_Specification.MinFilter));
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,Utils::Filter(m_Specification.MagFilter));
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,Utils::Wrap(m_Specification.WrapS));
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,Utils::Wrap(m_Specification.WrapT));
        glTexImage2D(GL_TEXTURE_2D,0,m_InternalFormat,static_cast<GLsizei>(m_Width),static_cast<GLsizei>(m_Height),
                     0,m_DataFormat,m_DataType,data);
        GLint width=0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_WIDTH,&width);
        if (width!=static_cast<GLint>(m_Width)) throw std::runtime_error("OpenGL texture allocation failed");
        if (m_Specification.GenerateMips) glGenerateMipmap(GL_TEXTURE_2D);
        m_IsLoaded=true;
    } catch (...) {
        glDeleteTextures(1,&m_RendererID); m_RendererID=0;
        throw;
    }
}

OpenGLTexture2D::~OpenGLTexture2D()
{
    HZ_PROFILE_FUNCTION();
    if (m_CookedSampler) glDeleteSamplers(1, &m_CookedSampler);
    if (!m_CookedImage && m_RendererID) glDeleteTextures(1,&m_RendererID);
}

OpenGLTexture2D::OpenGLTexture2D(const std::string& path, const TextureSpecification& specification,
                                 const CookedTextureInfo& info, std::istream& file)
    : m_Specification(specification), m_Path(path), m_Width(info.Width), m_Height(info.Height),
      m_CookedImage(std::make_shared<OpenGLCookedImage>())
{
    const auto maximum = OpenGLCapabilities::Get().MaxTextureSize;
    if (m_Width > maximum || m_Height > maximum)
        throw std::runtime_error("Cooked texture dimensions exceed OpenGL device limit");
    const bool forced = ForceCookedRGBA8();
    const bool compressed = info.HasBC7 && !forced && OpenGLCapabilities::SupportsBC7();
    const auto format = compressed ? CookedTextureFormat::BC7 : CookedTextureFormat::RGBA8;
    const bool srgb = specification.Encoding == TextureEncoding::SRGB;
    m_InternalFormat = compressed ? (srgb ? GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM : GL_COMPRESSED_RGBA_BPTC_UNORM) :
                                   (srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8);
    glGenTextures(1, &m_CookedImage->ID);
    m_RendererID = m_CookedImage->ID;
    if (!m_RendererID) throw std::runtime_error("Cannot allocate cooked OpenGL image");
    Utils::TextureUploadState state(m_RendererID);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, GLint(info.Levels.size() - 1));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    for (unsigned i = 0; i < info.Levels.size(); ++i)
    {
        const auto &level = info.Levels[i];
        const auto data = ReadCookedTextureLevel(file, compressed ? level.BC7 : level.RGBA8);
        if (compressed)
            glCompressedTexImage2D(GL_TEXTURE_2D, GLint(i), m_InternalFormat, GLsizei(level.Width),
                GLsizei(level.Height), 0, GLsizei(data.size()), data.data());
        else
            glTexImage2D(GL_TEXTURE_2D, GLint(i), GLint(m_InternalFormat), GLsizei(level.Width),
                GLsizei(level.Height), 0, GL_RGBA, GL_UNSIGNED_BYTE, data.data());
        GLint width = 0, native = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, GLint(i), GL_TEXTURE_WIDTH, &width);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, GLint(i), GL_TEXTURE_INTERNAL_FORMAT, &native);
        if (width != GLint(level.Width) || native != GLint(m_InternalFormat))
            throw std::runtime_error("OpenGL did not allocate the selected cooked mip format");
    }
    m_CookedImage->Storage = {format, info.Source, uint32_t(info.Levels.size()), info.PayloadBytes(format), 0,
        compressed ? "BPTC supported" : forced ? "forced RGBA8" : info.HasBC7 ? "BPTC unavailable" : "RGBA8 only"};
    CreateCookedSampler();
    m_IsLoaded = true;
}

OpenGLTexture2D::OpenGLTexture2D(const OpenGLTexture2D& source, const TextureSpecification& specification)
    : m_Specification(specification), m_Path(source.m_Path), m_IsLoaded(true), m_Width(source.m_Width),
      m_Height(source.m_Height), m_RendererID(source.m_RendererID), m_CookedImage(source.m_CookedImage)
{
    CreateCookedSampler();
}

void OpenGLTexture2D::CreateCookedSampler()
{
    glGenSamplers(1, &m_CookedSampler);
    if (!m_CookedSampler) throw std::runtime_error("Cannot allocate cooked OpenGL sampler");
    glSamplerParameteri(m_CookedSampler, GL_TEXTURE_MIN_FILTER, GLint(Utils::Filter(m_Specification.MinFilter)));
    glSamplerParameteri(m_CookedSampler, GL_TEXTURE_MAG_FILTER, GLint(Utils::Filter(m_Specification.MagFilter)));
    glSamplerParameteri(m_CookedSampler, GL_TEXTURE_WRAP_S, GLint(Utils::Wrap(m_Specification.WrapS)));
    glSamplerParameteri(m_CookedSampler, GL_TEXTURE_WRAP_T, GLint(Utils::Wrap(m_Specification.WrapT)));
}

const CookedTextureStorage* OpenGLTexture2D::GetCookedStorage() const
{
    return m_CookedImage ? &m_CookedImage->Storage : nullptr;
}

Ref<Texture2D> OpenGLTexture2D::WithCookedSampler(const TextureSpecification& specification) const
{
    if (!m_CookedImage || specification.Encoding != m_Specification.Encoding ||
        specification.Width != m_Width || specification.Height != m_Height ||
        specification.Format != ImageFormat::RGBA8)
        throw std::invalid_argument("Incompatible OpenGL cooked sampler binding");
    specification.Validate();
    return Ref<Texture2D>(new OpenGLTexture2D(*this, specification));
}

void OpenGLTexture2D::SetData(const void* data,uint32_t size)
{
    HZ_PROFILE_FUNCTION();
    if (m_CookedImage) throw std::logic_error("Cooked textures are immutable");
    const uint64_t expected=static_cast<uint64_t>(m_Width)*m_Height*m_BytesPerPixel;
    if (!data || size!=expected) throw std::invalid_argument("Texture data must cover the entire texture");
    Utils::TextureUploadState state(m_RendererID);
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,static_cast<GLsizei>(m_Width),static_cast<GLsizei>(m_Height),m_DataFormat,m_DataType,data);
    if (m_Specification.GenerateMips) glGenerateMipmap(GL_TEXTURE_2D);
}

void OpenGLTexture2D::Bind(uint32_t slot) const
{
    HZ_PROFILE_FUNCTION();
    const auto maximum=OpenGLCapabilities::Get().MaxTextureBindings;
    if (slot>=static_cast<uint32_t>(maximum)) throw std::out_of_range("Texture slot exceeds hardware limit");
    glActiveTexture(GL_TEXTURE0+slot);
    glBindTexture(GL_TEXTURE_2D,m_RendererID);
    glBindSampler(slot,m_CookedSampler); // Outer pass restores caller state.
}
}
