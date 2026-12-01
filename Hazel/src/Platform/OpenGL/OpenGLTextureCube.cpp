#include "hzpch.h"
#include "OpenGLTextureCube.h"
#include "OpenGLCapabilities.h"
#include <glad/glad.h>
namespace Hazel
{
namespace
{
struct CubeUpload
{
    GLenum Target;
    GLint Texture, Buffer;
    static constexpr std::array<GLenum, 7> Unpack{
        GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS,
        GL_UNPACK_SWAP_BYTES, GL_UNPACK_IMAGE_HEIGHT, GL_UNPACK_SKIP_IMAGES};
    std::array<GLint, Unpack.size()> Saved{};
    explicit CubeUpload(GLenum target) : Target(target)
    {
        glGetIntegerv(target == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_BINDING_CUBE_MAP :
                                                     GL_TEXTURE_BINDING_CUBE_MAP_ARRAY, &Texture);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &Buffer);
        for (size_t i = 0; i < Unpack.size(); ++i)
        {
            glGetIntegerv(Unpack[i], &Saved[i]);
            glPixelStorei(Unpack[i], Unpack[i] == GL_UNPACK_ALIGNMENT ? 1 : 0);
        }
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    }
    ~CubeUpload()
    {
        glBindTexture(Target, Texture);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, Buffer);
        for (size_t i = 0; i < Unpack.size(); ++i)
            glPixelStorei(Unpack[i], Saved[i]);
    }
};
void CubeParameters(GLenum target, GLuint id, GLint last, GLint minFilter)
{
    glBindTexture(target,id);
    glTexParameteri(target, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, last);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, minFilter);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    for (auto wrap : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R})
        glTexParameteri(target, wrap, GL_CLAMP_TO_EDGE);
}
} // namespace
OpenGLTextureCube::OpenGLTextureCube(const LightingImage &d)
{
    d.Validate();
    if (d.Faces() != 6 || d.Side > OpenGLCapabilities::Get().MaxCubeSize)
        throw std::runtime_error("Cubemap exceeds detected cube size or has invalid faces");
    const CubeUpload upload(GL_TEXTURE_CUBE_MAP);
    glGenTextures(1, &m_ID);
    if (!m_ID)
        throw std::runtime_error("Cannot allocate cubemap identity");
    try
    {
        CubeParameters(GL_TEXTURE_CUBE_MAP, m_ID, GLint(d.Mips.size() - 1),
                       d.Mips.size() > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
        unsigned side = d.Side;
        for (unsigned mip = 0; mip < d.Mips.size(); ++mip)
        {
            for (unsigned face = 0; face < 6; ++face)
            {
                auto target = GL_TEXTURE_CUBE_MAP_POSITIVE_X + face;
                glTexImage2D(target, mip, GL_RGB32F, side, side, 0, GL_RGB, GL_FLOAT,
                             d.Mips[mip].data() + size_t(face) * side * side * 3);
                GLint width = 0, format = 0;
                glGetTexLevelParameteriv(target, mip, GL_TEXTURE_WIDTH, &width);
                glGetTexLevelParameteriv(target, mip, GL_TEXTURE_INTERNAL_FORMAT, &format);
                if (width != int(side) || format != GL_RGB32F)
                    throw std::runtime_error("OpenGL float cubemap allocation/format failed");
            }
            side = std::max(1u, side / 2);
        }
    }
    catch (...)
    {
        glDeleteTextures(1, &m_ID);
        m_ID = 0;
        throw;
    }
}
OpenGLTextureCube::OpenGLTextureCube(const LightingCubeArray::Images &images,
                                    LightingCubeArray::Layout layout) : m_Array(true)
{
    constexpr GLenum target = GL_TEXTURE_CUBE_MAP_ARRAY;
    const GLint layers = GLint(6 * layout.CubeCount);
    if (layout.Side > OpenGLCapabilities::Get().MaxCubeSize)
        throw std::runtime_error("Lighting cube array exceeds detected cube size");
    const CubeUpload upload(target);
    glGenTextures(1, &m_ID);
    if (!m_ID)
        throw std::runtime_error("Cannot allocate lighting cube array identity");
    try
    {
        CubeParameters(target, m_ID, GLint(layout.Levels - 1), GL_LINEAR_MIPMAP_NEAREST);
        for (unsigned mip = 0; mip < layout.Levels; ++mip)
        {
            const auto side = GLsizei(layout.Side >> mip);
            glTexImage3D(target, GLint(mip), GL_RGB32F, side, side, layers, 0, GL_RGB, GL_FLOAT, nullptr);
            GLint width = 0, depth = 0, format = 0;
            glGetTexLevelParameteriv(target, GLint(mip), GL_TEXTURE_WIDTH, &width);
            glGetTexLevelParameteriv(target, GLint(mip), GL_TEXTURE_DEPTH, &depth);
            glGetTexLevelParameteriv(target, GLint(mip), GL_TEXTURE_INTERNAL_FORMAT, &format);
            if (width != side || depth != layers || format != GL_RGB32F)
                throw std::runtime_error("OpenGL lighting cube array storage allocation failed");
        }
        for (unsigned i = 0; i < layout.CubeCount; ++i)
        {
            if (const auto *image = images[i])
            {
                for (unsigned mip = 0; mip < image->Mips.size(); ++mip)
                {
                    const auto side = GLsizei(image->Side >> mip);
                    glTexSubImage3D(target, GLint(layout.Mips[i] + mip), 0, 0, GLint(i * 6), side, side, 6,
                                    GL_RGB, GL_FLOAT, image->Mips[mip].data());
                }
            }
        }
    }
    catch (...)
    {
        glDeleteTextures(1, &m_ID);
        m_ID = 0;
        throw;
    }
}
OpenGLTextureCube::~OpenGLTextureCube()
{
    if (m_ID)
        glDeleteTextures(1, &m_ID);
}
void OpenGLTextureCube::Bind(uint32_t slot) const
{
    if (slot >= OpenGLCapabilities::Get().MaxTextureBindings)
        throw std::runtime_error("Cubemap sampler slot exceeds device limit");
    glActiveTexture(GL_TEXTURE0 + slot);
    glBindTexture(m_Array ? GL_TEXTURE_CUBE_MAP_ARRAY : GL_TEXTURE_CUBE_MAP, m_ID);
    glBindSampler(slot, 0);
}
} // namespace Hazel
