#pragma once
#include "Hazel/Assets/Environment.h"
#include "Hazel/Renderer/Resources/Texture.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>
namespace Hazel
{
// RuntimeBRDF_v2 RGBA: A/B plus exact cosine averages of the mu=t^4
// endpoint-grid interpolant. Historical environment LUT artifacts are not rewritten.
LightingImage ReadRuntimeBRDF();
std::vector<float> PackBRDFTable(const LightingImage &image);
Ref<Texture2D> CreateMaterialEnergyAtlas(bool anisotropy, bool sheen);

// Render-thread realization; accepted CPU definitions have no backend identities.
class TextureCube
{
  public:
    virtual ~TextureCube() = default;
    virtual void Bind(uint32_t slot) const = 0;
    virtual bool Idle() const = 0;
    virtual void Upload(const LightingImage& image, uint64_t generation) = 0;
    static Ref<TextureCube> Create(const LightingImage &image);
};
// Both kernels belong to local specular prefiltering. The dense cosine mip
// is evaluated through the same irradiance-over-pi endpoint as global IBL.
struct ReflectionProbeResources
{
    Ref<TextureCube> Specular, Cosine;
    // Both uploads share a fresh physical publication, even when two
    // different accepted environments happen to use the same asset key.
    const uint64_t Generation;
    const uint64_t AssetGeneration;
    const std::string Identity, Artifacts;
    explicit ReflectionProbeResources(const PreparedEnvironment &environment);
    bool Matches(const PreparedEnvironment &environment) const;
};
class EnvironmentResources
{
  public:
    Ref<TextureCube> Background, Irradiance, Specular;
    Ref<Texture2D> BRDF;
    explicit EnvironmentResources(const PreparedEnvironment &accepted);
    EnvironmentResources(const PreparedEnvironment& sky, Ref<Texture2D> sharedBRDF);
    bool Idle() const;
    void Upload(const PreparedEnvironment& sky);
    uint64_t Generation=0;
    // The GPU entry may outlive CPU eviction and a same-key re-read.
    const std::string Artifacts;
    std::weak_ptr<const PreparedEnvironment> Source;
};
} // namespace Hazel
