#pragma once
#include "Hazel/Renderer/Resources/Texture.h"
#include "Hazel/Renderer/Resources/EnvironmentResources.h"
#include "Hazel/Renderer/Graph/RenderGraph.h"
#include <Metal/Metal.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace Hazel {
class MetalDevice;
namespace GPU { struct Receipt; }
struct MetalTextureVersion;
struct MetalSamplerBinding
{
    NS::SharedPtr<MTL::SamplerState> State;
    std::weak_ptr<const MetalTextureVersion> Binding;
};
struct MetalImage
{
    NS::SharedPtr<MTL::Texture> Texture;
    mutable std::map<uint32_t, MetalSamplerBinding> Samplers;
    bool Complete = false, DispatchProduced = false, ExternalProduced = false;
    // Accepted material textures have at most one write after upload,
    // generation of the remaining mips. Poll the publishing queue on its
    // own thread. Both the event and successful feedback are required.
    bool ReadyForStill(const std::shared_ptr<const GPU::Receipt>& writer,
                       const std::shared_ptr<GPU::Epoch>& owner, uint64_t completed) const {
        if (!owner || DispatchProduced || ExternalProduced || owner->Failed) return false;
        if (!writer) return Complete;
        return !Complete && writer->Device == owner && writer->Valid(completed);
    }
    mutable uint64_t Recording = 0;
    // For all prepared cubes. One bit per successful replaceRegion, in mip/face order.
    mutable uint64_t HostGeneration=0, HostRanges=0;
};
using MetalImageLease = GPU::Handle<GPU::Kind::Image, MetalImage>;
enum class MetalCubeSource { Static, Probe, Daylight };
struct MetalTextureVersion
{
    MetalImageLease Image;
    uint64_t CubeGeneration=0;
    MetalCubeSource CubeSource=MetalCubeSource::Static;
    LightingImageKind CubeKind{};
    NS::SharedPtr<MTL::Texture> Texture;
    bool LevelsReady = false; // complete at creation, no deferred mip producer
    NS::SharedPtr<MTL::SamplerState> Sampler;
    // Returns true if this import needs a mip producer in this submission.
    bool DeclareImage(GPU::Graph&, GPU::Pass& generate, GPU::Pass& consumer, GPU::Stage) const;
    static void DeclareSampler(GPU::Graph&, GPU::Pass&, GPU::Stage, MTL::SamplerState*, MetalDevice&);
};
class MetalTextureCube final : public TextureCube
{
public:
    friend struct DaylightGraphChecks;
    MetalTextureCube(std::shared_ptr<MetalDevice> device, const LightingImage& image, uint64_t generation, MetalCubeSource source);
    bool Idle() const override;
    void Upload(const LightingImage& image, uint64_t generation) override;
    void Bind(uint32_t slot) const override;
private:
    std::shared_ptr<MetalDevice> m_Device;
    std::shared_ptr<const MetalTextureVersion> m_Version;
};
class MetalTexture2D final : public Texture2D
{
public:
    static MetalImageLease PathStorage(MetalDevice&,glm::uvec2,MTL::PixelFormat,MTL::TextureUsage,bool external=false);
    static Ref<MetalTexture2D> PathMean(const std::shared_ptr<MetalDevice>&, glm::uvec2,
        MTL::PixelFormat format=MTL::PixelFormatRGBA32Float, MTL::TextureUsage usage=0);
    MetalTexture2D(std::shared_ptr<MetalDevice> device, const TextureSpecification& specification, std::string path = {});
    const TextureSpecification& GetSpecification() const override { return m_Specification; }
    uint32_t GetWidth() const override { return m_Specification.Width; }
    uint32_t GetHeight() const override { return m_Specification.Height; }
    EditorTexture GetEditorTexture() const override { auto version = Snapshot(); return {reinterpret_cast<uintptr_t>(version->Texture.get()), version, false, reinterpret_cast<uintptr_t>(version->Sampler.get())}; }
    const std::string& GetPath() const override { return m_Path; }
    void SetData(const void* data, uint32_t size) override;
    void Bind(uint32_t slot) const override;
    bool IsLoaded() const override;
    bool operator==(const Texture& other) const override { return this == &other; }
    void UploadCooked(const CookedTextureInfo& info, std::istream& file);
    const CookedTextureStorage* GetCookedStorage() const override { return m_CookedStorage ? &*m_CookedStorage : nullptr; }
    Ref<Texture2D> WithCookedSampler(const TextureSpecification& specification) const override;
    std::shared_ptr<const MetalTextureVersion> Snapshot() const;
private:
    std::shared_ptr<MetalDevice> m_Device;
    TextureSpecification m_Specification;
    std::string m_Path;
    bool m_PathOutput=false;
    std::optional<CookedTextureStorage> m_CookedStorage;
    mutable std::mutex m_Mutex;
    std::shared_ptr<const MetalTextureVersion> m_Version;
};
}
