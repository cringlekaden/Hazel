#include "hzpch.h"
#include "Hazel/Renderer/Resources/EnvironmentResources.h"
#include "Hazel/Renderer/Renderer.h"
#include "Hazel/Renderer/Scene/ReflectionProbe.h"
#include "Hazel/Core/Resources.h"
#include <atomic>
#include <cmath>
#include <stdexcept>
#ifdef HZ_PLATFORM_MACOS
#include "Platform/macOS/Metal/MetalTexture.h"
#include "Platform/macOS/Metal/MetalRendererAPI.h"
#include "Hazel/Renderer/RenderCommand.h"
#endif
namespace Hazel
{
namespace
{
uint64_t NextStaticGeneration();
}
Ref<TextureCube> TextureCube::Create(const LightingImage &d)
{
    d.Validate();
    if (d.Kind == LightingImageKind::BRDF)
        throw std::runtime_error("Cubemap requires six RGB faces");
#ifdef HZ_PLATFORM_MACOS
    if (Renderer::GetAPI() == RendererAPI::API::Metal)
        return CreateRef<MetalTextureCube>(static_cast<MetalRendererAPI&>(RenderCommand::Backend()).Device(),
                                           d, NextStaticGeneration(), MetalCubeSource::Static);
#endif
    throw std::logic_error("Cube texture backend unavailable");
}
LightingImage ReadRuntimeBRDF()
{
    auto image = DecodeLightingImage(ReadAssetBytes(Resources::Get().Root / RuntimeBRDFResource,
                                                   LightingArtifactByteLimit));
    if (image.Kind != LightingImageKind::BRDF || image.Side < 2)
        throw std::runtime_error("RuntimeBRDF_v2 requires a BRDF endpoint grid with side >=2");
    return image;
}
std::vector<float> PackBRDFTable(const LightingImage &image)
{
    image.Validate();
    if (image.Kind != LightingImageKind::BRDF || image.Side < 2)
        throw std::runtime_error("RuntimeBRDF_v2 requires a BRDF endpoint grid with side >=2");
    const size_t side = image.Side;
    const auto &source = image.Mips[0];
    std::vector<float> packed(side * side * 4);
    const double step = 1. / double(side - 1);
    for (size_t y = 0; y < side; ++y)
    {
        glm::dvec2 average(0);
        auto at = [&](size_t x) {
            const size_t p = (y * side + x) * 2;
            return glm::dvec2(source[p], source[p + 1]);
        };
        for (size_t x = 0; x + 1 < side; ++x)
        {
            const double left = double(x) * step, right = double(x + 1) * step;
            // 2*mu*dmu = 8*t^7*dt. Integrate each linear t segment exactly.
            const double area = std::pow(right, 8) - std::pow(left, 8);
            const double rightWeight = (8 * (std::pow(right, 9) - std::pow(left, 9)) / 9 - left * area) / step;
            average += at(x) * (area - rightWeight) + at(x + 1) * rightWeight;
        }
        for (size_t x = 0; x < side; ++x)
        {
            const size_t p = y * side + x;
            packed[p * 4] = source[p * 2];
            packed[p * 4 + 1] = source[p * 2 + 1];
            packed[p * 4 + 2] = float(average.x);
            packed[p * 4 + 3] = float(average.y);
        }
    }
    return packed;
}
Ref<Texture2D> CreateMaterialEnergyAtlas(bool anisotropy, bool sheen)
{
    constexpr unsigned side = 256, viewNodes = 32, angleNodes = 16, tiles = 256;
    constexpr unsigned tilesPerRow = side / viewNodes;
    constexpr unsigned sheenWidth = 24, sheenRows = 16;
    const unsigned anisotropyRows = anisotropy ? tiles / tilesPerRow * angleNodes : 0;
    const unsigned height = side + anisotropyRows + (sheen ? sheenRows : 0);
    constexpr size_t byteCount = size_t(tiles) * viewNodes * angleNodes * 4 * 2;
    const auto base = ReadRuntimeBRDF();
    if (base.Side != side)
        throw std::runtime_error("Material energy atlas requires the 256x256 RuntimeBRDF_v2 grid");
    auto pixels = PackBRDFTable(base);
    pixels.resize(size_t(side) * height * 4);
    const auto unpack = [](const std::string& bytes, size_t& offset) {
        const auto low = uint8_t(bytes[offset++]);
        const auto high = uint8_t(bytes[offset++]);
        return float(low + 256 * high) / 65535.f;
    };
    if (anisotropy)
    {
        const auto source = ReadAssetBytes(Resources::Resolve("BRDF/AnisotropicGGX-v1.bin"), byteCount);
        if (source.size() != byteCount)
            throw std::runtime_error("Anisotropic energy table has an invalid size");
        size_t offset = 0;
        for (unsigned tile = 0; tile < tiles; ++tile)
            for (unsigned angle = 0; angle < angleNodes; ++angle)
                for (unsigned view = 0; view < viewNodes; ++view)
                {
                    const auto x = (tile % tilesPerRow) * viewNodes + view;
                    const auto y = side + (tile / tilesPerRow) * angleNodes + angle;
                    for (unsigned channel = 0; channel < 4; ++channel)
                        pixels[(y * side + x) * 4 + channel] = unpack(source, offset);
                }
    }
    if (sheen)
    {
        constexpr size_t sheenBytes = sheenWidth * sheenRows * 3 * 2;
        const auto source = ReadAssetBytes(Resources::Resolve("BRDF/CharlieSheen-v1.bin"), sheenBytes);
        if (source.size() != sheenBytes)
            throw std::runtime_error("Charlie energy table has an invalid size");
        size_t offset = 0;
        for (unsigned y = height - sheenRows; y < height; ++y)
            for (unsigned x = 0; x < sheenWidth; ++x)
                for (unsigned channel = 0; channel < 3; ++channel)
                    pixels[(y * side + x) * 4 + channel] = unpack(source, offset);
    }

    TextureSpecification spec;
    spec.Width = side;
    spec.Height = height;
    spec.Format = ImageFormat::RGBA32F;
    spec.GenerateMips = false;
    spec.MinFilter = spec.MagFilter = TextureFilter::Linear;
    spec.WrapS = spec.WrapT = TextureWrap::ClampToEdge;
    auto result = Texture2D::Create(spec);
    result->SetData(pixels.data(), uint32_t(pixels.size() * sizeof(float)));
    return result;
}

namespace
{
bool IsProbePair(const PreparedEnvironment &environment)
{
    return environment.Generation && !environment.GeneratedSky &&
        environment.Specular.Kind == LightingImageKind::Specular &&
        environment.Irradiance.Kind == LightingImageKind::Irradiance;
}

uint64_t NextStaticGeneration()
{
    // Asset generations are local to the prepared input. Give each set
    // its own upload receipt, separate from the daylight sequence.
    constexpr uint64_t first = uint64_t{1} << 63;
    static std::atomic<uint64_t> next{first};
    const auto generation = next.fetch_add(1, std::memory_order_relaxed);
    if (generation < first)
        throw std::overflow_error("Static lighting generation exhausted");
    return generation;
}
} // namespace

ReflectionProbeResources::ReflectionProbeResources(const PreparedEnvironment &environment)
    : Generation(NextStaticGeneration()), AssetGeneration(environment.Generation),
      Identity(environment.Identity), Artifacts(environment.Artifacts)
{
    ValidateReflectionProbeEnvironment(environment);
    if (!IsProbePair(environment))
        throw std::invalid_argument("Invalid prepared reflection probe");
#ifdef HZ_PLATFORM_MACOS
    if (Renderer::GetAPI() == RendererAPI::API::Metal)
    {
        auto device = static_cast<MetalRendererAPI&>(RenderCommand::Backend()).Device();
        Specular = CreateRef<MetalTextureCube>(device, environment.Specular, Generation, MetalCubeSource::Probe);
        Cosine = CreateRef<MetalTextureCube>(device, environment.Irradiance, Generation, MetalCubeSource::Probe);
        return;
    }
#endif
    throw std::logic_error("Reflection probe backend unavailable");
}

bool ReflectionProbeResources::Matches(const PreparedEnvironment &environment) const
{
    return Specular && Cosine && IsProbePair(environment) && AssetGeneration == environment.Generation &&
        Identity == environment.Identity && Artifacts == environment.Artifacts;
}

EnvironmentResources::EnvironmentResources(const PreparedEnvironment &a)
    : EnvironmentResources(a,nullptr) {}
EnvironmentResources::EnvironmentResources(const PreparedEnvironment& a, Ref<Texture2D> sharedBRDF)
    : Artifacts(a.Artifacts)
{
    if (a.Background.Kind!=LightingImageKind::Background || a.Irradiance.Kind!=LightingImageKind::Irradiance ||
        a.Specular.Kind!=LightingImageKind::Specular || (a.GeneratedSky && !a.Generation))
        throw std::invalid_argument("Invalid environment cube set");
#ifdef HZ_PLATFORM_MACOS
    if (Renderer::GetAPI()!=RendererAPI::API::Metal)
        throw std::logic_error("Cube texture backend unavailable");
    auto device=static_cast<MetalRendererAPI&>(RenderCommand::Backend()).Device();
    const auto source=a.GeneratedSky ? MetalCubeSource::Daylight : MetalCubeSource::Static;
    Generation=a.GeneratedSky ? a.Generation : NextStaticGeneration();
    Background=CreateRef<MetalTextureCube>(device,a.Background,Generation,source);
    Irradiance=CreateRef<MetalTextureCube>(device,a.Irradiance,Generation,source);
    Specular=CreateRef<MetalTextureCube>(device,a.Specular,Generation,source);
    if (a.GeneratedSky && sharedBRDF) { BRDF=std::move(sharedBRDF); return; }
#else
    throw std::logic_error("Cube texture backend unavailable");
#endif
    if (!a.GeneratedSky) {
        a.BRDF.Validate();
        if (a.BRDF.Kind != LightingImageKind::BRDF)
            throw std::runtime_error("Expected BRDF data LUT");
    }
    // Accepted environment A/B remains validated historical source data. Current
    // lighting uses the same engine-owned RuntimeBRDF_v2 for every environment.
    const auto runtime = ReadRuntimeBRDF();
    TextureSpecification spec;
    spec.Width = spec.Height = runtime.Side;
    spec.Format = ImageFormat::RGBA32F;
    spec.GenerateMips = false;
    spec.MinFilter = spec.MagFilter = TextureFilter::Linear;
    spec.WrapS = spec.WrapT = TextureWrap::ClampToEdge;
    BRDF = Texture2D::Create(spec);
    const auto packed = PackBRDFTable(runtime);
    BRDF->SetData(packed.data(), uint32_t(packed.size() * sizeof(float)));
}
bool EnvironmentResources::Idle() const
{
    return Background.use_count()==1 && Irradiance.use_count()==1 && Specular.use_count()==1 &&
        Background->Idle() && Irradiance->Idle() && Specular->Idle();
}
void EnvironmentResources::Upload(const PreparedEnvironment& sky)
{
    if (!sky.GeneratedSky || !sky.Generation || !Idle())
        throw std::logic_error("Cannot overwrite a retained daylight set");
    Generation=0; // Remains undiscoverable on partial failure.
    Source.reset();
    Background->Upload(sky.Background,sky.Generation);
    Irradiance->Upload(sky.Irradiance,sky.Generation);
    Specular->Upload(sky.Specular,sky.Generation);
    Generation=sky.Generation;
}
} // namespace Hazel
