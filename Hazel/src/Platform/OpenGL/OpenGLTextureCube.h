#pragma once
#include "Hazel/Renderer/Resources/EnvironmentResources.h"
namespace Hazel
{
class OpenGLTextureCube final : public TextureCube
{
    uint32_t m_ID = 0;
    bool m_Array = false;

  public:
    explicit OpenGLTextureCube(const LightingImage &image);
    OpenGLTextureCube(const LightingImage &first, const LightingImage *second,
                      ReflectionProbeCosineArray::Layout layout);
    ~OpenGLTextureCube() override;
    void Bind(uint32_t slot) const override;
};
} // namespace Hazel
