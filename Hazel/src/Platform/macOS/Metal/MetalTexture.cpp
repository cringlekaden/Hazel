#include "hzpch.h"
#include "Hazel/Renderer/Scene/Daylight.h"
#include "MetalTexture.h"
#include "Hazel/Renderer/Scene/RenderRevision.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "MetalDevice.h"
#include "MetalRendererAPI.h"
#include "Hazel/Renderer/RenderCommand.h"
#include <stdexcept>
#include <filesystem>
#include <cstring>
#include <algorithm>
#include <chrono>
#include <fcntl.h>
#include <unistd.h>

namespace Hazel {
namespace {
// The cooked layout interleaves RGBA8 and BC7 at each mip. Advise only the
// selected ranges of this immutable snapshot while the uploader prepares it.
// A missed hint is harmless. The normal stream still validates every read.
void AdviseCookedLevels(const AcceptedImage& image, bool compressed)
{
    const auto& levels = image.Cooked->Levels;
    if (levels.empty() || levels.front().RGBA8.Length < 1024 * 1024)
        return;
    const int fd = open(image.Snapshot.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return;
    uint64_t remaining = 24 * 1024 * 1024;
    for (const auto& level : levels) {
        const auto& range = compressed ? level.BC7 : level.RGBA8;
        if (range.Length < 16384 || !remaining)
            break;
        const auto bytes = std::min(remaining, range.Length);
        radvisory hint{off_t(range.Offset), int(bytes)};
        if (fcntl(fd, F_RDADVISE, &hint) < 0)
            break;
        remaining -= bytes;
    }
    close(fd);
}

void BindVersion(const std::shared_ptr<MetalDevice>& device, uint32_t slot,
                 const std::shared_ptr<const MetalTextureVersion>& version)
{
    auto* backend = dynamic_cast<MetalRendererAPI*>(&RenderCommand::Backend());
    if (!backend || backend->Device() != device) throw std::logic_error("Metal texture binding requires its owning backend");
    backend->BindTexture(slot, version);
}
NS::SharedPtr<MTL::SamplerState> CreateSampler(MTL::Device* device, const TextureSpecification& specification)
{
    auto sampler = NS::TransferPtr(MTL::SamplerDescriptor::alloc()->init());
    sampler->setSupportArgumentBuffers(true);
    sampler->setMinFilter((specification.MinFilter == TextureFilter::Nearest || specification.MinFilter == TextureFilter::NearestMipmapNearest || specification.MinFilter == TextureFilter::NearestMipmapLinear) ? MTL::SamplerMinMagFilterNearest : MTL::SamplerMinMagFilterLinear);
    sampler->setMagFilter(specification.MagFilter == TextureFilter::Nearest ? MTL::SamplerMinMagFilterNearest : MTL::SamplerMinMagFilterLinear);
    sampler->setMipFilter(!specification.GenerateMips || unsigned(specification.MinFilter) < 2 ? MTL::SamplerMipFilterNotMipmapped :
        unsigned(specification.MinFilter) < 4 ? MTL::SamplerMipFilterNearest : MTL::SamplerMipFilterLinear);
    sampler->setSAddressMode(specification.WrapS == TextureWrap::Repeat ? MTL::SamplerAddressModeRepeat : specification.WrapS == TextureWrap::MirroredRepeat ? MTL::SamplerAddressModeMirrorRepeat : MTL::SamplerAddressModeClampToEdge);
    sampler->setTAddressMode(specification.WrapT == TextureWrap::Repeat ? MTL::SamplerAddressModeRepeat : specification.WrapT == TextureWrap::MirroredRepeat ? MTL::SamplerAddressModeMirrorRepeat : MTL::SamplerAddressModeClampToEdge);
    return NS::TransferPtr(device->newSamplerState(sampler.get()));
}
}
// The host publishes only fully initialized, immutable material images.
// A pending mip writer is a cache miss. Never wait for it or transfer its
// queue receipt, graph lease or sampler map to the independent still device.
struct MetalStillImages {
    using Key=std::pair<Ref<const AcceptedImage>,uint64_t>;
    std::map<Key,NS::SharedPtr<MTL::Texture>> Textures;
};
static uint64_t ImageVariant(bool cooked, TextureEncoding encoding, bool mips) {
    return uint64_t(encoding) | (uint64_t(!cooked && mips) << 1) |
           (uint64_t(cooked && Texture2D::ForceCookedRGBA8()) << 2);
}
RendererAPI::StillFactory MetalRendererAPI::CaptureStillDevice(const RenderRevision& root) const {
    auto images=std::make_shared<MetalStillImages>();
    auto& registry=Device()->Registry();
    const auto completed = Device()->m_Completed->signaledValue();
    for (const auto& entry:root.Images) {
        const auto& source=entry.second.Value;
        if (!source) continue;
        for (auto encoding : {TextureEncoding::Linear, TextureEncoding::SRGB}) {
            auto retain = [&](bool mips) {
                const auto variant = ImageVariant(bool(source->Cooked), encoding, mips);
                auto storage = registry.Find<MetalImage>(GPU::Identity<GPU::Kind::Image>{source->Scope, source->Slot, 1},
                                                         source->Version, variant, source);
                if (!storage || !storage->Native.ReadyForStill(storage->LastWriter, registry.Device(), completed))
                    return;
                images->Textures.emplace(MetalStillImages::Key{source,variant}, storage->Native.Texture);
            };
            retain(false);
            if (!source->Cooked) retain(true);
        }
    }
    return [images] {
        auto api=CreateScope<MetalRendererAPI>();
        api->m_StillImages=images;
        return api;
    };
}
std::shared_ptr<const MetalTextureVersion> MetalRendererAPI::ResolveImage(const std::shared_ptr<const AcceptedImage>& image,
                                 const TextureSpecification& spec)
{
    using namespace GPU;
    using Clock = std::chrono::steady_clock;
    auto& owner = *Device();
    const auto start = owner.m_GraphTrace ? Clock::now() : Clock::time_point{};
    spec.Validate(true);
    if (!image || !image->Width || !image->Height || image->Width > 16384 || image->Height > 16384 ||
        (spec.Width && spec.Width != image->Width) || (spec.Height && spec.Height != image->Height) ||
        spec.Format != ImageFormat::RGBA8)
        throw std::invalid_argument("Incompatible accepted material image");
    const auto& cooked = image->Cooked;
    const bool forced = cooked && Texture2D::ForceCookedRGBA8();
    const uint64_t variant = ImageVariant(bool(cooked), spec.Encoding, spec.GenerateMips);
    const uint32_t samplerKey = uint32_t(spec.MinFilter) | (uint32_t(spec.MagFilter) << 4) |
        (uint32_t(spec.WrapS) << 8) | (uint32_t(spec.WrapT) << 12) | (uint32_t(spec.GenerateMips) << 16);
    auto& registry = owner.Registry();
    const auto created = registry.Stats().Created;
    auto storage = registry.Acquire<MetalImage>(Identity<Kind::Image>{image->Scope,image->Slot,1},
        image->Version,variant,image,[&] {
            // Reserve native storage plus transient decode/cooked level staging.
            const uint64_t base = uint64_t(image->Width) * image->Height * 4;
            const auto format = cooked && cooked->HasBC7 && !forced && owner.NativeDevice()->supportsBCTextureCompression()
                ? CookedTextureFormat::BC7 : CookedTextureFormat::RGBA8;
            const uint64_t payload = cooked ? cooked->PayloadBytes(format) : base;
            const uint64_t staging = cooked ? payload : image->Bytes + 2 * base;
            return std::make_pair(2 * payload + staging + 65536, owner.AvailableMemory());
        }, [&] {
            if (m_StillImages) {
                auto it=m_StillImages->Textures.find({image,variant});
                if (it!=m_StillImages->Textures.end() && it->second->device()==owner.NativeDevice()) {
                    MetalImage native;
                    native.Texture=it->second;
                    native.Complete=true;
                    return Candidate<MetalImage>{std::move(native),it->second->allocatedSize(),0,it->second.get()};
                }
            }
            if (cooked)
                AdviseCookedLevels(*image, cooked->HasBC7 && !forced && owner.NativeDevice()->supportsBCTextureCompression());
            // Reuse the native uploader and BC policy. Keep only its native
            // objects, never the Texture2D wrapper's strong device reference.
            auto texture = std::dynamic_pointer_cast<MetalTexture2D>(
                LoadTexture(image->Snapshot.generic_u8string(), spec));
            if (!texture) throw std::logic_error("Foreign material texture backend");
            const auto version = texture->Snapshot();
            const auto* info = texture->GetCookedStorage();
            MetalImage native;
            native.Texture = version->Texture;
            native.Samplers.emplace(samplerKey,MetalSamplerBinding{version->Sampler,{}});
            native.Complete = version->LevelsReady || native.Texture->mipmapLevelCount() == 1;
            return Candidate<MetalImage>{std::move(native),version->Texture->allocatedSize(),
                info ? info->PayloadBytes : uint64_t(image->Width) * image->Height * 4,version->Texture.get()};
        });
    auto& samplers = storage->Native.Samplers;
    auto found = samplers.find(samplerKey);
    if (found == samplers.end()) {
        auto sampler = CreateSampler(owner.NativeDevice(), spec);
        if (!sampler) throw std::runtime_error("Cannot allocate material sampler");
        found = samplers.emplace(samplerKey,MetalSamplerBinding{std::move(sampler),{}}).first;
    }
    // Share an immutable binding across draws without a cycle back to the registry.
    auto binding = found->second.Binding.lock();
    if (!binding) {
        auto version = std::make_shared<MetalTextureVersion>();
        version->Image = storage;
        version->Texture = storage->Native.Texture;
        version->Sampler = found->second.State;
        found->second.Binding = version;
        binding = std::move(version);
    }
    if (owner.m_GraphTrace) {
        auto& stats = owner.m_GraphStats;
        (created == registry.Stats().Created ? stats.LookupUS : stats.RealizeUS) +=
            std::chrono::duration<double,std::micro>(Clock::now()-start).count();
    }
    return binding;
}
MetalTexture2D::MetalTexture2D(std::shared_ptr<MetalDevice> device, const TextureSpecification& specification, std::string path)
    : m_Device(std::move(device)), m_Specification(specification),
      m_Path(path.empty() ? std::string{} : std::filesystem::absolute(std::filesystem::u8path(path)).lexically_normal().generic_u8string())
{
    specification.Validate();
    if (!m_Device || specification.Width > 16384 || specification.Height > 16384 ||
        (specification.Format != ImageFormat::RGB8 && specification.Format != ImageFormat::RGBA8 && specification.Format != ImageFormat::RGBA32F && specification.Format != ImageFormat::RG32F && specification.Format != ImageFormat::RGBA16F))
        throw std::invalid_argument("Metal textures require <=16384x16384 RGB8/RGBA8, RG32F, RGBA16F or RGBA32F");
    if ((specification.Format == ImageFormat::RGBA32F || specification.Format == ImageFormat::RG32F) &&
        (specification.MinFilter == TextureFilter::Linear || specification.MagFilter == TextureFilter::Linear) &&
        !m_Device->NativeDevice()->supports32BitFloatFiltering())
        throw std::runtime_error("Metal device does not support filtered RGBA32F inputs");
}
Ref<MetalTexture2D> MetalTexture2D::PathMean(const std::shared_ptr<MetalDevice>& owner, glm::uvec2 extent,
    MTL::PixelFormat format, MTL::TextureUsage usage)
{
    TextureSpecification spec;
    spec.Width=extent.x;
    spec.Height=extent.y;
    spec.Format=format==MTL::PixelFormatRGBA16Float ? ImageFormat::RGBA16F : ImageFormat::RGBA32F;
    spec.GenerateMips=false;
    spec.MinFilter=spec.MagFilter=TextureFilter::Linear;
    spec.WrapS=spec.WrapT=TextureWrap::ClampToEdge;
    auto texture=CreateRef<MetalTexture2D>(owner,spec);
    auto binding=CreateRef<MetalTextureVersion>();
    binding->Sampler=CreateSampler(owner->NativeDevice(),spec);
    if (!binding->Sampler) throw std::runtime_error("Cannot allocate path sampler");
    binding->Image=PathStorage(*owner,extent,format,usage,format==MTL::PixelFormatRGBA16Float);
    binding->Texture=binding->Image->Native.Texture;
    binding->LevelsReady=true;
    texture->m_PathOutput=true;
    texture->m_Version=std::move(binding);
    return texture;
}
MetalImageLease MetalTexture2D::PathStorage(MetalDevice& owner,glm::uvec2 extent,
    MTL::PixelFormat format,MTL::TextureUsage usage,bool external)
{
    auto* device=owner.NativeDevice();
    auto descriptor=NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
    descriptor->setPixelFormat(format);
    descriptor->setWidth(extent.x);
    descriptor->setHeight(extent.y);
    descriptor->setStorageMode(MTL::StorageModePrivate);
    descriptor->setUsage(usage | MTL::TextureUsageShaderRead | MTL::TextureUsageShaderWrite);
    return owner.Registry().Allocate<GPU::Kind::Image,MetalImage>(
        device->heapTextureSizeAndAlign(descriptor.get()).size,owner.AvailableMemory(),[&] {
            auto texture=NS::TransferPtr(device->newTexture(descriptor.get()));
            if (!texture) throw std::runtime_error("Cannot allocate path texture");
            MetalImage native;
            native.Texture=texture;
            native.Complete=true;
            native.ExternalProduced=external;
            native.DispatchProduced=!native.ExternalProduced;
            return GPU::Candidate<MetalImage>{std::move(native),texture->allocatedSize(),0,texture.get()};
        });
}
void MetalTexture2D::SetData(const void* data, uint32_t size)
{
    if (m_PathOutput) throw std::logic_error("Path output textures are immutable");
    if (m_CookedStorage) throw std::logic_error("Cooked textures are immutable");
    const uint32_t pixelBytes = m_Specification.Format == ImageFormat::RGB8 ? 3 : m_Specification.Format == ImageFormat::RGBA8 ? 4 : (m_Specification.Format == ImageFormat::RG32F || m_Specification.Format == ImageFormat::RGBA16F) ? 8 : 16;
    if (!data || uint64_t(size) != uint64_t(GetWidth()) * GetHeight() * pixelBytes)
        throw std::invalid_argument("Metal texture upload requires the complete specified image");
    std::vector<uint8_t> expanded;
    if (pixelBytes == 3) {
        expanded.resize(size_t(GetWidth()) * GetHeight() * 4);
        const auto* source = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < size / 3; ++i) {
            std::memcpy(expanded.data() + i * 4, source + i * 3, 3);
            expanded[i * 4 + 3] = 255;
        }
        data = expanded.data();
    }
    auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    auto version = std::make_shared<MetalTextureVersion>();
    auto descriptor = NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
    descriptor->setTextureType(MTL::TextureType2D);
    auto format = m_Specification.Encoding == TextureEncoding::SRGB ? MTL::PixelFormatRGBA8Unorm_sRGB : MTL::PixelFormatRGBA8Unorm;
    if (m_Specification.Format == ImageFormat::RGBA16F) format = MTL::PixelFormatRGBA16Float;
    if (m_Specification.Format == ImageFormat::RGBA32F) format = MTL::PixelFormatRGBA32Float;
    if (m_Specification.Format == ImageFormat::RG32F) format = MTL::PixelFormatRG32Float;
    descriptor->setPixelFormat(format);
    descriptor->setWidth(GetWidth()); descriptor->setHeight(GetHeight());
    if (m_Specification.GenerateMips) {
        uint32_t levels = 1;
        for (uint32_t extent = std::max(GetWidth(), GetHeight()); extent > 1; extent /= 2) ++levels;
        descriptor->setMipmapLevelCount(levels);
    }
    descriptor->setStorageMode(MTL::StorageModeShared); descriptor->setUsage(MTL::TextureUsageShaderRead);
    version->Texture = NS::TransferPtr(m_Device->NativeDevice()->newTexture(descriptor.get()));
    version->Sampler = CreateSampler(m_Device->NativeDevice(), m_Specification);
    if (!version->Texture || !version->Sampler) throw std::runtime_error("Cannot allocate Metal texture/sampler version");
    // Top-left source rows are unchanged, matching the existing Texture2D contract.
    version->Texture->replaceRegion(MTL::Region(0, 0, GetWidth(), GetHeight()), 0, data, GetWidth() * (pixelBytes == 3 ? 4 : pixelBytes));
    if (version->Texture->mipmapLevelCount()>1) {
        // Dynamic uploads are outside the accepted-image cache. Borrow this
        // allocation for the graph without charging its native bytes twice.
        // Each SetData replaces both backing and lease, even at equal size.
        auto image=std::make_shared<GPU::Realization<GPU::Kind::Image,MetalImage>>();
        image->Device=m_Device->Registry().Device();
        image->ID={GPU::Kind::Image,0,0,0,0,0};
        image->Physical=version->Texture->gpuResourceID()._impl;
        image->Backing=version->Texture.get();
        image->Native.Texture=version->Texture;
        version->Image=std::move(image);
    }
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Version = std::move(version); // Earlier draws retain their immutable snapshots.
}
void MetalTexture2D::UploadCooked(const CookedTextureInfo& info, std::istream& file)
{
    if (m_PathOutput) throw std::logic_error("Path output textures are immutable");
    using Clock = std::chrono::steady_clock;
    const bool trace = TraceFileLoads();
    const auto started = trace ? Clock::now() : Clock::time_point{};
    auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    auto* device = m_Device->NativeDevice();
    const bool forced = ForceCookedRGBA8();
    const bool compressed = info.HasBC7 && !forced && device->supportsBCTextureCompression();
    const auto format = compressed ? CookedTextureFormat::BC7 : CookedTextureFormat::RGBA8;
    const bool srgb = m_Specification.Encoding == TextureEncoding::SRGB;
    const auto native = compressed ? (srgb ? MTL::PixelFormatBC7_RGBAUnorm_sRGB : MTL::PixelFormatBC7_RGBAUnorm) :
                                     (srgb ? MTL::PixelFormatRGBA8Unorm_sRGB : MTL::PixelFormatRGBA8Unorm);
    auto descriptor = NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
    descriptor->setTextureType(MTL::TextureType2D);
    descriptor->setPixelFormat(native);
    descriptor->setWidth(info.Width);
    descriptor->setHeight(info.Height);
    descriptor->setMipmapLevelCount(info.Levels.size());
    descriptor->setStorageMode(MTL::StorageModeShared);
    descriptor->setUsage(MTL::TextureUsageShaderRead);
    auto version = std::make_shared<MetalTextureVersion>();
    version->Texture = NS::TransferPtr(device->newTexture(descriptor.get()));
    version->Sampler = CreateSampler(device, m_Specification);
    if (!version->Texture || !version->Sampler)
        throw std::runtime_error("Cannot allocate selected cooked Metal texture or sampler");
    const auto allocated = trace ? Clock::now() : Clock::time_point{};
    Clock::duration readTime{}, uploadTime{};
    size_t stagingBytes = 0;
    for (size_t i = 0; i < info.Levels.size(); ++i)
    {
        const auto& level = info.Levels[i];
        const auto beforeRead = trace ? Clock::now() : Clock::time_point{};
        const auto bytes = ReadCookedTextureLevel(file, compressed ? level.BC7 : level.RGBA8);
        const auto beforeUpload = trace ? Clock::now() : Clock::time_point{};
        version->Texture->replaceRegion(MTL::Region(0, 0, level.Width, level.Height),
                                        i, bytes.data(), TextureRowBytes(format, level.Width));
        if (trace)
        {
            readTime += beforeUpload - beforeRead;
            uploadTime += Clock::now() - beforeUpload;
            stagingBytes = std::max(stagingBytes, bytes.size());
        }
    }
    version->LevelsReady = true;
    m_CookedStorage = CookedTextureStorage{format, info.Source, uint32_t(info.Levels.size()),
        info.PayloadBytes(format), version->Texture->allocatedSize(),
        compressed ? "Metal BC supported" : forced ? "forced RGBA8" : info.HasBC7 ? "Metal BC unavailable" : "RGBA8 only"};
    if (trace)
        HZ_CORE_INFO("Texture phase {} Metal cooked allocate_ms={:.3f} mip_read_ms={:.3f} upload_ms={:.3f} "
                     "staging_payload_bytes={} retained_cpu_pixels_bytes=0",
                     std::filesystem::u8path(m_Path).filename().generic_u8string(),
                     std::chrono::duration<double, std::milli>(allocated - started).count(),
                     std::chrono::duration<double, std::milli>(readTime).count(),
                     std::chrono::duration<double, std::milli>(uploadTime).count(), stagingBytes);
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Version = std::move(version);
}

Ref<Texture2D> MetalTexture2D::WithCookedSampler(const TextureSpecification& specification) const
{
    if (!m_CookedStorage || specification.Encoding != m_Specification.Encoding ||
        specification.Width != GetWidth() || specification.Height != GetHeight() ||
        specification.Format != ImageFormat::RGBA8)
        throw std::invalid_argument("Incompatible Metal cooked sampler binding");
    auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    auto wrapper = CreateRef<MetalTexture2D>(m_Device, specification, m_Path);
    auto version = std::make_shared<MetalTextureVersion>();
    version->Texture = Snapshot()->Texture;
    version->Sampler = CreateSampler(m_Device->NativeDevice(), specification);
    if (!version->Sampler) throw std::runtime_error("Cannot allocate cooked Metal sampler");
    version->LevelsReady = true;
    wrapper->m_Version = std::move(version);
    wrapper->m_CookedStorage = m_CookedStorage;
    return wrapper;
}

std::shared_ptr<const MetalTextureVersion> MetalTexture2D::Snapshot() const
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (!m_Version) throw std::logic_error("Upload Metal texture data before drawing");
    return m_Version;
}
bool MetalTexture2D::IsLoaded() const { std::lock_guard<std::mutex> lock(m_Mutex); return bool(m_Version); }
void MetalTexture2D::Bind(uint32_t slot) const
{
    BindVersion(m_Device, slot, Snapshot());
}
MetalTextureCube::MetalTextureCube(std::shared_ptr<MetalDevice> device, const LightingImage& image, uint64_t generation, MetalCubeSource source)
    : m_Device(device)
{
    image.Validate();
    if (!device || !generation || image.Faces() != 6 || image.Side > 16384) throw std::invalid_argument("Invalid Metal prepared cubemap");
    if (!device->NativeDevice()->supports32BitFloatFiltering()) throw std::runtime_error("Metal prepared IBL requires FP32 filtering");
    auto version = std::make_shared<MetalTextureVersion>();
    auto descriptor = NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
    descriptor->setTextureType(MTL::TextureTypeCube); descriptor->setPixelFormat(MTL::PixelFormatRGBA32Float);
    descriptor->setWidth(image.Side); descriptor->setHeight(image.Side); descriptor->setMipmapLevelCount(image.Mips.size());
    descriptor->setStorageMode(MTL::StorageModeShared); descriptor->setUsage(MTL::TextureUsageShaderRead);
    if (source==MetalCubeSource::Static) {
        // Immutable prepared sets keep the existing native allocation and
        // packet accounting. Borrow one lease for all reads of this backing.
        auto lease=std::make_shared<GPU::Realization<GPU::Kind::Image,MetalImage>>();
        lease->Device=device->Registry().Device();
        lease->ID={GPU::Kind::Image,0,0,0,0,0};
        version->Texture=NS::TransferPtr(device->NativeDevice()->newTexture(descriptor.get()));
        if (!version->Texture) throw std::runtime_error("Cannot allocate static cube");
        lease->Physical=version->Texture->gpuResourceID()._impl;
        lease->Backing=version->Texture.get();
        lease->Native.Texture=version->Texture;
        lease->Native.Complete=true;
        version->Image=std::move(lease);
    } else {
        // Dedicated shared cubes can exceed the private heap layout, especially
        // the small cosine layer. Reserve a page allowance for each slice.
        const uint64_t heap=device->NativeDevice()->heapTextureSizeAndAlign(descriptor.get()).size;
        const uint64_t reserve=std::max<uint64_t>(heap,image.Bytes()/3*4)+6*65536;
        version->Image=device->Registry().Allocate<GPU::Kind::Image,MetalImage>(
            reserve,device->AvailableMemory(),[&] {
                auto texture=NS::TransferPtr(device->NativeDevice()->newTexture(descriptor.get()));
                if (!texture) throw std::runtime_error("Cannot allocate lighting cube");
                MetalImage native;
                native.Texture=texture;
                if (DaylightTraceEnabled())
                    std::fprintf(stderr,"DAYLIGHT_ALLOC side=%u levels=%zu heap=%llu bytes=%llu\n",
                        image.Side,image.Mips.size(),(unsigned long long)heap,(unsigned long long)texture->allocatedSize());
                native.Complete=true; // No GPU mip generator. Host receipt is required separately.
                return GPU::Candidate<MetalImage>{std::move(native),texture->allocatedSize(),0,texture.get()};
            });
        version->Texture=version->Image->Native.Texture;
    }
    auto sampler = NS::TransferPtr(MTL::SamplerDescriptor::alloc()->init());
    sampler->setSupportArgumentBuffers(true);
    sampler->setMinFilter(MTL::SamplerMinMagFilterLinear); sampler->setMagFilter(MTL::SamplerMinMagFilterLinear);
    sampler->setMipFilter(image.Mips.size() > 1 ? MTL::SamplerMipFilterLinear : MTL::SamplerMipFilterNotMipmapped);
    sampler->setSAddressMode(MTL::SamplerAddressModeClampToEdge); sampler->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
    sampler->setRAddressMode(MTL::SamplerAddressModeClampToEdge);
    version->Sampler = NS::TransferPtr(device->NativeDevice()->newSamplerState(sampler.get()));
    if (!version->Texture || !version->Sampler) throw std::runtime_error("Cannot allocate prepared Metal cube");
    version->CubeSource=source;
    version->CubeKind=image.Kind;
    m_Version=std::move(version);
    Upload(image,generation);
}
bool MetalTextureCube::Idle() const
{
    return m_Version.use_count()==1 && m_Version->Image.use_count()==1 &&
           !m_Version->Image->LastWriter && m_Version->Image->Device==m_Device->Registry().Device();
}
void MetalTextureCube::Upload(const LightingImage& image,uint64_t generation)
{
    if (!generation || m_Version->CubeKind!=image.Kind ||
        (m_Version->CubeSource!=MetalCubeSource::Daylight && m_Version->LevelsReady))
        throw std::logic_error("Invalid or immutable lighting cube");
    if (!Idle()) throw std::logic_error("Environment image still leased");
    if (m_Version->LevelsReady) image.Validate(); // Constructor validates the first upload.
    if (image.Side!=m_Version->Texture->width() || image.Faces()!=6 ||
        image.Mips.size()!=m_Version->Texture->mipmapLevelCount() || image.Mips.size()>10)
        throw std::invalid_argument("Mismatched lighting cube");
    auto version=std::make_shared<MetalTextureVersion>(*m_Version);
    version->CubeGeneration=generation;
    version->Image->Native.HostGeneration=0;
    version->Image->Native.HostRanges=0;
    uint32_t side = image.Side;
    std::vector<float> rgba(size_t(side) * side * 4);
    for (size_t mip = 0; mip < image.Mips.size(); ++mip) {
        for (size_t face = 0; face < 6; ++face) {
            const auto* rgb = image.Mips[mip].data() + face * size_t(side) * side * 3;
            for (size_t pixel = 0; pixel < size_t(side) * side; ++pixel) {
                for (size_t c = 0; c < 3; ++c) rgba[pixel * 4 + c] = rgb[pixel * 3 + c];
                rgba[pixel * 4 + 3] = 1;
            }
            version->Texture->replaceRegion(MTL::Region(0, 0, side, side), mip, face, rgba.data(), size_t(side) * 16, size_t(side) * side * 16);
            version->Image->Native.HostRanges|=uint64_t(1)<<(mip*6+face);
        }
        side = std::max(1u, side / 2);
    }
    version->Image->Native.HostGeneration=generation;
    version->LevelsReady = true; // Complete prepared levels: never generate or reconstruct them.
    m_Version = std::move(version);
}
void MetalTextureCube::Bind(uint32_t slot) const
{
    BindVersion(m_Device, slot, m_Version);
}
}
