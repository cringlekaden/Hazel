#include "UI/PreviewPass.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Core/Log.h"
#include "Hazel/Project/Project.h"
#include "MaterialPreview.h"
#include "Hazel/ImGui/ImGuiLayer.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <algorithm>
#include <chrono>
#include <map>
#include <tuple>
#include <future>
#include <fstream>

namespace Hazel::MaterialPreview
{
namespace
{
// One producer surface (RGBA32F, ID and depth on Metal), no per-entry scratch.
static_assert(Capacity && size_t(Resolution) * Resolution * 24 <= 8 * 1024 * 1024);
constexpr size_t VersionLimit = Capacity + (2u * 1024 * 1024) / ImageBytes;
struct Entry
{
    Ref<const MaterialDefinition> Material;
    Ref<Framebuffer> Output;
    Ref<Texture2D> Bitmap;
    std::filesystem::path Path;
    SpriteID Region = 0;
    unsigned Width=Resolution,Height=Resolution;
    std::string SourceHash;
    uint64_t PixelHash=0;
    bool BitmapReady=false, DirectLights=false;
    std::vector<uint64_t> Dependencies;
    uint64_t Epoch = 0, Access = 0, WaitingSince = 0;
    uint64_t DecodeTicket = 0;
    int Priority = 0;
    bool Pending = true, Unresolved = true;
    std::string Error;
};
using PreviewKey = std::tuple<std::filesystem::path,bool,SpriteID>;
struct BitmapPixels
{
    std::vector<uint8_t> RGBA;
    unsigned Width=0,Height=0;
    std::string SourceHash;
};
struct Cache
{
    Ref<ProjectAssets> Assets;
    Ref<MeshAsset> Sphere;
    Ref<MaterialDefinition> Clay;
    Ref<Framebuffer> Surface;
    SceneRenderView View;
    std::map<PreviewKey,Entry> Entries, Candidates;
    uint64_t ScanStart = 0;
    int Frame = -1;
    bool Full = false, StudioUnavailable = false;
    uint64_t Clock = 0, DependencyEpoch = 0;
    std::map<std::filesystem::path,uint64_t> Digests;
};
Scope<Cache> cache;

// These can outlive a project switch. The worker captures only paths and a
// region. Never destroy a running async future on the project switch path.
struct Decoder
{
    std::future<BitmapPixels> Work;
    PreviewKey Key;
    uint64_t Ticket = 0;
};
Decoder decoder;
std::vector<std::weak_ptr<const void>> versions;

bool VersionAvailable()
{
    versions.erase(std::remove_if(versions.begin(), versions.end(),
        [](const auto& owner) { return owner.expired(); }), versions.end());
    return versions.size() < VersionLimit;
}

template<class T>
void TrackVersion(const Ref<T>& resource)
{
    auto image = resource->GetEditorTexture();
    if (!image.Owner) image.Owner = resource;
    versions.emplace_back(image.Owner);
}

void BeginScan()
{
    const int frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : 0;
    if (cache->Frame == frame) return;
    // The previous scan may have been suspended for a still.
    cache->Frame = frame;
    cache->ScanStart = cache->Clock;
    cache->Candidates.clear();
}

void Forget(const PreviewKey& key)
{
    cache->Entries.erase(key);
    cache->Candidates.erase(key);
}

// Editor-owned immutable data. Never resolve Studio.henv from a project's
// asset root. Keep GPU realization and retirement on the normal renderer path.
bool LightWithStudio(SceneSubmission& frame)
{
    if (cache->StudioUnavailable) return false;
    try
    {
        static const auto studio = [] {
            auto prepared = ReadPreparedEnvironment(Resources::Resolve("MaterialStudio/v1"), "Studio.henv");
            if (prepared.Identity != "a4bcbd72a607baa41770dbae25e7e885a6d942b5ee169287296b2ad2c8206432" ||
                prepared.Artifacts != "6465695f89038f6121d653b8752e6fbf8ecbb88c38e37532f6f009c4224098de")
                throw std::runtime_error("Unexpected material studio version");
            return CreateRef<const PreparedEnvironment>(std::move(prepared));
        }();
        // Check admission before recording the pass. Do not pin a project GPU
        // cache slot between draws or retry a failed admission on every tile.
        frame.Assets->RealizeEnvironment(studio);
        frame.Environment = studio;
        frame.Presentation.Environment.Asset = "MaterialStudio/v1/Studio.henv";
        frame.Presentation.Environment.Background = false;
        return true;
    }
    catch (const std::exception& error)
    {
        cache->StudioUnavailable = true;
        HZ_CORE_WARN("Material studio unavailable, using direct lights: {}", error.what());
        return false;
    }
}

// Sky rays are parallel in the orthographic preview. An unlit card behind
// the sphere also covers alpha-test holes. Blur only the camera background,
// never the lighting mips. No external texture or per-frame filter pass.
SubmittedMesh MakeStudioBackdrop(const LightingImage& background)
{
    auto card = CreateRef<MeshAsset>();
    card->Definition.ID = ReadAssetKey(AssetHash("Hazelnut material studio backdrop v1").substr(0,16));
    auto& geometry = card->Geometry;
    geometry.Mesh = 1;
    constexpr unsigned cells = 16;
    constexpr double weights[] = {1, 6, 15, 20, 15, 6, 1};
    for (unsigned y = 0; y <= cells; ++y)
        for (unsigned x = 0; x <= cells; ++x)
        {
            const double u = 2.0 * x / cells - 1, v = 2.0 * y / cells - 1;
            glm::dvec3 sum(0);
            for (int j = -3; j <= 3; ++j)
                for (int i = -3; i <= 3; ++i)
                {
                    const auto direction = glm::normalize(glm::dvec3(u + .24*i, v + .24*j, 1));
                    sum += weights[i+3] * weights[j+3] * SampleBackgroundCube(background,direction);
                }
            MeshVertex vertex;
            vertex.Position = {float(1.17*u), float(1.17*v), -1.25f};
            const glm::vec3 base(.024f,.031f,.044f);
            vertex.Color = glm::vec4(base + glm::vec3(sum * (.014 / 4096.0)), 1.f);
            geometry.Vertices.push_back(vertex);
            if (x && y)
            {
                const unsigned c = unsigned(geometry.Vertices.size()-1), a = c-cells-2;
                geometry.Indices.insert(geometry.Indices.end(), {a,a+1,c,a,c,c-1});
            }
        }
    geometry.Primitives.push_back({1,0,uint32_t(geometry.Indices.size()),MeshColor0,{}});
    geometry.UpdateBounds();
    card->Generation = ReadAssetKey(AssetHash(EncodeGeometry(geometry)).substr(0,16));
    auto unlit = CreateRef<MaterialDefinition>();
    unlit->Model = MaterialModel::Unlit;
    SubmittedMesh draw;
    draw.Geometry = card;
    draw.Materials = {unlit};
    return draw;
}

Ref<MeshAsset> MakeSphere()
{
    auto sphere = CreateRef<MeshAsset>();
    sphere->Definition.ID = ReadAssetKey(AssetHash("Hazelnut material studio sphere").substr(0,16));
    auto& g = sphere->Geometry;
    g.Mesh = 1;
    constexpr unsigned rings = 32, sectors = 64;
    for (unsigned j = 0; j <= rings; ++j)
        for (unsigned i = 0; i <= sectors; ++i)
        {
            const float u = float(i)/sectors, v = float(j)/rings;
            const float a = u*6.2831853f, b = v*3.14159265f;
            MeshVertex vert;
            vert.Position = vert.Normal = {std::sin(b)*std::cos(a), std::cos(b), std::sin(b)*std::sin(a)};
            vert.Tangent = {-std::sin(a),0,std::cos(a),1};
            vert.UV = vert.UV1 = {u,v};
            g.Vertices.push_back(vert);
            if (j && i)
            {
                const unsigned right = unsigned(g.Vertices.size()-1), left = right-1;
                const unsigned above = right-sectors-1;
                if (j > 1) g.Indices.insert(g.Indices.end(), {above-1,above,left});
                if (j < rings) g.Indices.insert(g.Indices.end(), {above,right,left});
            }
        }
    g.Primitives.push_back({1,0,uint32_t(g.Indices.size()),MeshUV0|MeshUV1,{}});
    g.UpdateBounds();
    sphere->Generation = ReadAssetKey(AssetHash(EncodeGeometry(g)).substr(0,16));
    return sphere;
}

// Fit the actual pixels into the same square used by all illustrated controls.
BitmapPixels Bitmap(const std::filesystem::path& root, std::filesystem::path reference, SpriteID region)
{
    PixelRect crop;
    bool cropped = false;
    if (reference.extension() == ".hsprites")
    {
        auto sheet = ReadSpriteSheet(Project::ResolveOwnedAsset(root,reference));
        if (sheet.Regions.empty()) throw std::runtime_error("Sheet has no sprite regions");
        crop = region ? sheet.Region(region).Rect : sheet.Regions.front().Rect;
        cropped = true;
        reference = sheet.Texture;
    }
    auto file = root.empty() ? reference : Project::ResolveOwnedAsset(root, reference);
    TextureImage image;
    std::string sourceHash;
    RadianceImage hdr;
    if (file.extension()==".henv")
    {
        if (std::filesystem::is_regular_file(root/EnvironmentAcceptance(reference)))
        {
            auto prepared=ReadPreparedEnvironment(root,reference);
            hdr.Width=Resolution;
            hdr.Height=Resolution/2;
            hdr.RGB.reserve(size_t(hdr.Width)*hdr.Height*3);
            constexpr double pi=3.14159265358979323846;
            for (unsigned y=0;y<hdr.Height;++y)
            {
                const double theta=pi*(y+.5)/hdr.Height;
                const double sine=std::sin(theta);
                for (unsigned x=0;x<hdr.Width;++x)
                {
                    const double phi=2*pi*((x+.5)/hdr.Width-.5);
                    auto rgb=SampleBackgroundCube(prepared.Background,{sine*std::cos(phi),std::cos(theta),sine*std::sin(phi)});
                    for (unsigned c=0;c<3;++c) hdr.RGB.push_back(float(rgb[c]));
                }
            }
        }
        else
        {
            auto descriptor=ReadEnvironment(file);
            if (descriptor.SceneCapture) throw std::runtime_error("Capture needs preparation");
            hdr=DecodeRadianceHDR(ReadAssetBytes(Project::ResolveOwnedAsset(root,descriptor.Image),64*1024*1024));
        }
        image.Width=hdr.Width;
        image.Height=hdr.Height;
    }
    else if (file.extension() == ".hdr")
    {
        hdr = DecodeRadianceHDR(ReadAssetBytes(file, 64 * 1024 * 1024));
        image.Width = hdr.Width;
        image.Height = hdr.Height;
    }
    else if (file.extension() == ".htex")
    {
        std::ifstream input(file, std::ios::binary);
        auto info = ReadCookedTextureInfo(input);
        auto level = info.Levels.begin();
        while (!cropped && level + 1 != info.Levels.end() &&
               std::max(level[1].Width, level[1].Height) >= Resolution) ++level;
        image.Width = level->Width;
        image.Height = level->Height;
        image.Pixels = ReadCookedTextureLevel(input, level->RGBA8);
    }
    else
    {
        if (std::filesystem::file_size(file) > 64 * 1024 * 1024)
            throw std::runtime_error("Preview unavailable above 64 MiB. Import checks the full image.");
        auto bytes = ReadAssetBytes(file, 64 * 1024 * 1024);
        if (root.empty()) sourceHash = AssetHash(bytes);
        image = Texture2D::ReadImageBytes(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(),
                                          ImageFormat::RGBA8, 64u * 1024 * 1024, false);
    }
    if (!cropped) crop = {0,0,image.Width,image.Height};
    if (!crop.Width || !crop.Height || uint64_t(crop.X)+crop.Width > image.Width ||
        uint64_t(crop.Y)+crop.Height > image.Height) throw std::runtime_error("Invalid preview crop");
    const float scale = float(Resolution) / float(std::max(crop.Width,crop.Height));
    const unsigned width = std::clamp(unsigned(std::round(float(crop.Width)*scale)),1u,Resolution);
    const unsigned height = std::clamp(unsigned(std::round(float(crop.Height)*scale)),1u,Resolution);
    std::vector<uint8_t> pixels(Resolution*Resolution*4);
    for (unsigned y=0; y<height; ++y)
        for (unsigned x=0; x<width; ++x)
        {
            const size_t row = crop.Y + uint64_t(y)*crop.Height/height;
            const size_t src = row*image.Width + crop.X + uint64_t(x)*crop.Width/width;
            auto* dst = pixels.data()+4*((y+(Resolution-height)/2)*Resolution+x+(Resolution-width)/2);
            if (hdr.RGB.empty()) std::copy_n(image.Pixels.data()+4*src,4,dst);
            else
            {
                for (unsigned c=0;c<3;++c)
                {
                    float v=hdr.RGB[3*src+c];
                    dst[c]=uint8_t(std::round(255.f*std::pow(v/(1.f+v),1.f/2.2f)));
                }
                dst[3]=255;
            }
        }
    return {std::move(pixels),width,height,std::move(sourceHash)};
}

Ref<Texture2D> Upload(const std::vector<uint8_t>& pixels)
{
    TextureSpecification spec;
    spec.Width = spec.Height = Resolution;
    spec.GenerateMips = false;
    spec.MinFilter = spec.MagFilter = TextureFilter::Nearest;
    auto texture = Texture2D::Create(spec);
    texture->SetData(pixels.data(),uint32_t(pixels.size()));
    return texture;
}

Ref<Framebuffer> Target(bool output)
{
    FramebufferSpecification spec;
    spec.Width = spec.Height = Resolution;
    if (output) spec.Attachments = {FramebufferTextureFormat::RGBA8};
    else spec.Attachments = {FramebufferTextureFormat::RGBA16F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::Depth};
    return Framebuffer::CreateEditor(spec);
}
}

void Bind(const Ref<ProjectAssets>& assets)
{
    cache.reset();
    if (assets)
    {
        cache = CreateScope<Cache>();
        cache->Assets = assets;
    }
}

void ForgetDraft(const Ref<ProjectAssets>& assets,const std::filesystem::path& path)
{
    if (cache && cache->Assets == assets) Forget({path,true,0});
}

Result Cached(const Ref<ProjectAssets>& assets,const std::filesystem::path& path)
{
    if (!cache || cache->Assets!=assets) return {{},"Loading"};
    auto found = cache->Entries.find({path,false,0});
    if (found == cache->Entries.end()) return {{},cache->Full ? OnSelection : "Loading"};
    if (found->second.Epoch != assets->Epoch()) return {{},"Loading"};
    auto& entry=found->second;
    EditorTexture texture;
    if (entry.BitmapReady)
    {
        texture=entry.Bitmap->GetEditorTexture();
        if (!texture.Owner) texture.Owner=entry.Bitmap;
    }
    else if (entry.Output)
    {
        texture=entry.Output->GetEditorTexture();
        if (!texture.Owner) texture.Owner=entry.Output;
    }
    return {texture,texture.Handle ? "" : entry.Error.empty() ? "Loading" : entry.Error,
            entry.Width,entry.Height,entry.DirectLights};
}

static void Resolve(Entry& entry, const std::filesystem::path& path, SpriteID region,
                    const MaterialDefinition* draft)
{
    auto& assets = cache->Assets;
    if (!draft && path.extension() != ".hmat")
    {
        if (entry.Path.empty() || assets->Epoch() != entry.Epoch)
        {
            entry.Path = path;
            entry.Region = region;
            entry.Epoch = assets->Epoch();
            entry.Pending = true;
            entry.Error.clear();
            entry.Output.reset();
            // Keep storage for identical pixels, but publish only after the
            // replacement has actually decoded in this project epoch.
            entry.BitmapReady = false;
        }
    }
    else if (entry.Unresolved || !entry.Material || assets->Epoch() != entry.Epoch || (draft && !(*draft == *entry.Material)))
    {
        auto accepted = assets->Material(path);
        if (!draft && (!accepted.Accepted || !accepted.Error.empty()))
        {
            std::error_code ec;
            const bool regular = std::filesystem::is_regular_file(assets->Root() / path, ec);
            const bool missing = !regular && (!ec || ec == std::errc::no_such_file_or_directory);
            throw std::runtime_error(missing ? "Missing" : accepted.Error);
        }
        auto material = draft ? CreateRef<MaterialDefinition>(*draft) : accepted.Accepted;
        if (cache->DependencyEpoch != assets->Epoch())
        {
            cache->Digests.clear();
            cache->DependencyEpoch = assets->Epoch();
        }
        std::vector<uint64_t> dependencies;
        for (const auto& map : material->Textures)
            if (!map.Image.empty())
            {
                auto found = cache->Digests.find(map.Image);
                if(found == cache->Digests.end())
                {
                    // Reimport may preserve size and mtime. Hash each visible dependency
                    // once at the explicit project publication boundary, with bounded scratch.
                    std::ifstream file(Project::ResolveOwnedAsset(assets->Root(),map.Image),std::ios::binary);
                    uint64_t hash=14695981039346656037ULL;
                    std::array<char,32768> buffer;
                    while (file)
                    {
                        file.read(buffer.data(),buffer.size());
                        for (std::streamsize i=0;i<file.gcount();++i)
                            hash=(hash^static_cast<unsigned char>(buffer[size_t(i)]))*1099511628211ULL;
                    }
                    if (!file.eof()) throw std::runtime_error("Cannot read " + map.Image.generic_u8string());
                    if (cache->Digests.size() >= Capacity * MaterialTextureCount) cache->Digests.clear();
                    found=cache->Digests.emplace(map.Image,hash).first;
                }
                dependencies.push_back(found->second);
            }
        if (entry.Unresolved || !entry.Material || !entry.Error.empty() ||
            !(*entry.Material == *material) || dependencies != entry.Dependencies)
        {
            entry.Output.reset();
            entry.Error.clear();
            entry.Pending = true;
        }
        entry.Dependencies = std::move(dependencies);
        entry.Material = std::move(material);
        entry.Epoch = assets->Epoch();
    }
    entry.Unresolved = false;
}

static Result RequestPreview(const Ref<ProjectAssets>& assets, const std::filesystem::path& path, int priority,
                             const MaterialDefinition* draft, SpriteID region, bool external)
try
{
    if (!assets || !cache || assets != cache->Assets || path.empty()) return {{}, "Missing"};
    if (path.is_absolute() != external) return {{},"Invalid preview source"};
    BeginScan();
    auto key = std::make_tuple(path, draft != nullptr, region);
    priority = draft ? 4 : std::clamp(priority, 1, 3);
    const auto access = ++cache->Clock;
    auto resident = cache->Entries.find(key);
    if (resident == cache->Entries.end())
    {
        // Cold demand carries no resolved assets, work or output. Keep up to
        // one cache worth, even if a large list scans thousands of tiles.
        auto& candidates = cache->Candidates;
        if (candidates.size() == Capacity && !candidates.count(key))
        {
            if (priority == 1) return {{}, OnSelection};
            auto lowest = std::min_element(candidates.begin(), candidates.end(),
                [](const auto& a, const auto& b) {
                    if (a.second.Priority != b.second.Priority) return a.second.Priority < b.second.Priority;
                    return a.second.Access > b.second.Access;
                });
            if (priority <= lowest->second.Priority && !draft) return {{}, OnSelection};
            candidates.erase(lowest);
        }
        auto& candidate = candidates[key];
        candidate.Epoch = assets->Epoch();
        candidate.Priority = std::max(candidate.Priority,priority);
        if (!candidate.Access || draft) candidate.Access = access;
        candidate.WaitingSince = candidate.Access;
        if (draft) candidate.Material = CreateRef<MaterialDefinition>(*draft);
        return {{}, cache->Full && priority == 1 ? OnSelection : "Loading"};
    }
    auto& entry = resident->second;
    entry.Priority = entry.Access > cache->ScanStart ? std::max(entry.Priority,priority) : priority;
    entry.Access = access;
    if (entry.Unresolved)
    {
        entry.Epoch = assets->Epoch();
        if (draft && !(*entry.Material == *draft)) entry.Material = CreateRef<MaterialDefinition>(*draft);
        return {{}, "Loading"};
    }
    if (entry.Epoch != assets->Epoch() || (draft && (!entry.Material || !(*draft == *entry.Material))))
    {
        entry.DecodeTicket = 0;
        try { Resolve(entry,path,region,draft); }
        catch (const std::exception& error)
        {
            entry.Material = draft ? CreateRef<MaterialDefinition>(*draft) : nullptr;
            entry.Output.reset();
            entry.Epoch = assets->Epoch();
            entry.Pending = false;
            entry.Error = error.what();
        }
        if (entry.Pending) entry.WaitingSince = access;
    }
    if (entry.BitmapReady)
    {
        auto texture = entry.Bitmap->GetEditorTexture();
        if (!texture.Owner) texture.Owner = entry.Bitmap;
        return {texture,{},entry.Width,entry.Height};
    }
    if (!entry.Output) return {{},entry.Error.empty() ? "Loading" : entry.Error,entry.Width,entry.Height};
    auto texture = entry.Output->GetEditorTexture();
    if (!texture.Handle) {
        // The editor may have dropped the whole producer batch.
        if (!entry.Pending) entry.WaitingSince = access;
        entry.Output.reset();
        entry.Pending = true;
        return {{}, "Loading"};
    }
    if (!texture.Owner) texture.Owner = entry.Output;
    if (entry.DirectLights) return {texture,{},entry.Width,entry.Height,true};
    return {texture,{}};
}
catch (const std::exception& error) { return {{},error.what()}; }

Result Request(const Ref<ProjectAssets>& assets,const std::filesystem::path& path,int priority,
               const MaterialDefinition* draft,SpriteID region)
{
    return RequestPreview(assets,path,priority,draft,region,false);
}

size_t ResidentImageBytes()
{
    if (!cache) return 0;
    return size_t(std::count_if(cache->Entries.begin(),cache->Entries.end(),
        [](const auto& item){return bool(item.second.Output || item.second.Bitmap);})) * Resolution * Resolution * 4;
}

// Called after the UI demand scan. Active residents win ties to keep the
// visible subset stable. Inactive residents occupy only otherwise free space.
static void Admit()
{
    auto& entries = cache->Entries;
    auto& candidates = cache->Candidates;
    if (entries.size() + candidates.size() > Capacity)
    {
        struct Choice
        {
            const PreviewKey* Key;
            int Priority;
            bool Resident;
            uint64_t Access;
        };
        std::vector<Choice> choices;
        choices.reserve(entries.size() + candidates.size());
        for (const auto& [key,entry] : entries)
            choices.push_back({&key, entry.Access > cache->ScanStart ? entry.Priority : 0, true, entry.Access});
        for (const auto& [key,entry] : candidates)
            choices.push_back({&key, entry.Priority, false, entry.Access});
        std::sort(choices.begin(),choices.end(),[](const Choice& a, const Choice& b) {
            if (a.Priority != b.Priority) return a.Priority > b.Priority;
            if (a.Priority == 4) return a.Access > b.Access;
            if (a.Resident != b.Resident) return a.Resident;
            return a.Resident ? a.Access > b.Access : a.Access < b.Access;
        });
        for (size_t i = Capacity; i < choices.size(); ++i)
        {
            if (choices[i].Resident) entries.erase(*choices[i].Key);
            else candidates.erase(*choices[i].Key);
        }
    }
    entries.merge(candidates);
}

static void PollBitmap(uint64_t start)
{
    if (!decoder.Work.valid() || decoder.Work.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    auto found = cache->Entries.find(decoder.Key);
    Entry* entry = found != cache->Entries.end() && found->second.DecodeTicket == decoder.Ticket ?
        &found->second : nullptr;
    if (entry && (entry->Access <= start || entry->Epoch != cache->Assets->Epoch()))
    {
        entry->Pending = true;
        entry = nullptr;
    }
    if (entry && !VersionAvailable()) return;
    try
    {
        auto image = decoder.Work.get();
        if (entry)
        {
            uint64_t hash = 14695981039346656037ULL;
            for (auto byte : image.RGBA) hash = (hash^byte)*1099511628211ULL;
            if (!entry->Bitmap || entry->PixelHash != hash)
            {
                entry->Bitmap = Upload(image.RGBA);
                TrackVersion(entry->Bitmap);
            }
            entry->Width = image.Width;
            entry->Height = image.Height;
            entry->SourceHash = std::move(image.SourceHash);
            entry->PixelHash = hash;
            entry->BitmapReady = true;
            entry->Error.clear();
        }
    }
    catch (const std::exception& e) { if (entry) { entry->Bitmap.reset(); entry->Error = e.what(); } }
}

void RenderNext()
{
    if (!cache) return;
    BeginScan();
    Admit();
    const auto start = cache->ScanStart;
    cache->ScanStart = cache->Clock;
    PollBitmap(start);

    Entry* next = nullptr;
    const PreviewKey* nextKey = nullptr;
    size_t visible = 0;
    for (auto& [key,entry] : cache->Entries)
    {
        if (entry.Access <= start || entry.Epoch != cache->Assets->Epoch()) continue;
        ++visible;
        if (!entry.Pending) continue;
        const auto& path = std::get<0>(key);
        if (decoder.Work.valid() && !std::get<1>(key) && path.extension() != ".hmat" && path.extension() != ".hmesh") continue;
        const bool preferred = next && entry.Priority == next->Priority &&
            (entry.Priority == 4 ? entry.Access > next->Access : entry.WaitingSince < next->WaitingSince);
        if (!next || entry.Priority > next->Priority || preferred)
        {
            next = &entry;
            nextKey = &key;
        }
    }
    cache->Full = visible == Capacity;
    if (!next || !VersionAvailable()) return;
    try
    {
        if (next->Unresolved) Resolve(*next,std::get<0>(*nextKey),std::get<2>(*nextKey),next->Material.get());
        next->Pending = false;
        if (!next->Path.empty() && next->Path.extension() != ".hmesh")
        {
            decoder.Key = *nextKey;
            next->DecodeTicket = ++decoder.Ticket;
            const auto root=next->Path.is_absolute() ? std::filesystem::path{} : cache->Assets->Root();
            decoder.Work = std::async(std::launch::async,Bitmap,root,next->Path,next->Region);
            return;
        }
        if (!cache->Sphere) cache->Sphere = MakeSphere();
        if (!cache->Surface) cache->Surface = Target(false);
        SceneSubmission frame;
        frame.Assets = cache->Assets;
        frame.Presentation.SceneReferred = true;
        frame.Presentation.Background = {.024f,.031f,.044f,1};
        frame.Camera.Position = {0,0,3};
        frame.Camera.Orthographic = true;
        frame.Camera.View = glm::lookAt(frame.Camera.Position,glm::vec3(0),glm::vec3(0,1,0));
        frame.Camera.Projection = glm::ortho(-1.16f,1.16f,-1.16f,1.16f,.1f,10.f);
        frame.Camera.ViewProjection = frame.Camera.Projection * frame.Camera.View;
        next->DirectLights = next->Material && !LightWithStudio(frame);
        if (!next->Material || next->DirectLights)
        {
            frame.Light = SubmittedDirectional{glm::normalize(glm::vec3(-.45f,.6f,1)),glm::vec3(3.5f)};
            SubmittedLocalLight fill;
            fill.Position = {2.f,.7f,2.f};
            fill.Range = 8;
            fill.Incident = {4.f,4.3f,5.f};
            frame.LocalLights.push_back(fill);
        }
        SubmittedMesh draw;
        draw.Geometry = cache->Sphere;
        draw.Materials = {next->Material};
        if (next->Path.extension() == ".hmesh")
        {
            auto mesh = cache->Assets->Mesh(next->Path);
            if (!mesh.Accepted || !mesh.Error.empty()) throw std::runtime_error(mesh.Error);
            draw.Geometry = mesh.Accepted;
            const auto bounds = mesh.Accepted->Geometry.Bounds;
            const auto center = .5f*(bounds.Min+bounds.Max);
            const float radius = std::max(.00001f,.5f*glm::length(bounds.Max-bounds.Min));
            auto orientation = glm::rotate(glm::mat4(1),.3f,glm::vec3(1,0,0));
            orientation = glm::rotate(orientation,-.55f,glm::vec3(0,1,0));
            draw.SetWorld(glm::translate(glm::scale(orientation,glm::vec3(1.f/radius)),-center));
            if (!cache->Clay)
            {
                cache->Clay=CreateRef<MaterialDefinition>();
                cache->Clay->BaseColor={.48f,.52f,.58f,1};
                cache->Clay->Metallic=0;
                cache->Clay->Roughness=.55f;
            }
            draw.Materials.assign(mesh.Accepted->Geometry.Primitives.size(),cache->Clay);
        }
        if (frame.Environment)
        {
            static const auto backdrop = MakeStudioBackdrop(frame.Environment->Background);
            frame.Meshes.push_back(backdrop);
        }
        frame.Meshes.push_back(std::move(draw));
        auto output = Target(true);
        RenderPreview(cache->Surface,output,[&] {
            cache->Surface->ClearEditor(frame.Presentation.Background);
            cache->Surface->ClearAttachment(1,-1);
            SceneRenderer::Render(frame,cache->View,cache->Surface,[]{},[]{});
        });
        TrackVersion(output);
        next->Output = std::move(output);
    }
    catch (const std::exception& error)
    {
        next->Unresolved = next->Pending = false;
        next->Error = error.what();
    }
}

static void DrawImage(const Result& result)
{
    const float width=std::min(440.f,ImGui::GetContentRegionAvail().x);
    if (!result.Image.Handle)
    {
        ImGui::TextWrapped("%s",result.Status.c_str());
        return;
    }
    const float left=float((Resolution-result.Width)/2)/Resolution;
    const float top=float((Resolution-result.Height)/2)/Resolution;
    const float bottom=top+float(result.Height)/Resolution;
    const float scale=std::min(width/float(result.Width),220.f/float(result.Height));
    ImGui::Image(ImGuiLayer::Texture(result.Image),{scale*float(result.Width),scale*float(result.Height)},
        {left,result.Image.FlipY ? 1.f-top : top},
        {left+float(result.Width)/Resolution,result.Image.FlipY ? 1.f-bottom : bottom});
}

void Panorama(const Ref<ProjectAssets>& assets,const std::filesystem::path& path)
{
    DrawImage(Request(assets,path,3));
}
void SelectSource(const Ref<ProjectAssets>& assets,const std::filesystem::path& chosenFile)
{
    if (cache && cache->Assets==assets && chosenFile.is_absolute())
        Forget({chosenFile,false,0});
}

void SourceReview(const Ref<ProjectAssets>& assets, const std::filesystem::path& chosenFile,
                  const std::string& expectedHash)
{
    const auto ext=chosenFile.extension();
    if (ext==".hdr" || ext==".png" || ext==".jpg" || ext==".jpeg" || ext==".bmp" || ext==".tga")
    {
        const auto preview = RequestPreview(assets, chosenFile, 3, nullptr, 0, true);
        if (preview.Image.Handle && !expectedHash.empty() &&
            cache->Entries.at({chosenFile, false, 0}).SourceHash != expectedHash)
            ImGui::TextWrapped("Source changed. Cancel and select it again to review the new pixels.");
        else
            DrawImage(preview);
    }
}

void Tile(const Ref<ProjectAssets>& assets,const std::filesystem::path& path,float size,int priority,
          const MaterialDefinition* draft, SpriteID region)
{
    if (!ImGui::IsRectVisible({size,size})) { ImGui::Dummy({size,size}); return; }
    auto result = Request(assets,path,priority,draft,region);
    if (result.Image.Handle)
    {
        ImGuiLayer::Image(result.Image,size,size);
        if (result.DirectLights) ImGui::TextWrapped("Studio unavailable · Direct lights");
    }
    else
    {
        ImGui::Button(result.Status == OnSelection ? "Select" :
            result.Status == "Loading" ? "Loading" : result.Status == "Missing" ? "Missing" : "Unavailable",{size,size});
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",result.Status.c_str());
    }
}
}
