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
constexpr size_t Capacity = 48;
struct Entry
{
    Ref<const MaterialDefinition> Material;
    Ref<Framebuffer> Output;
    Ref<Texture2D> Bitmap;
    std::filesystem::path Path;
    SpriteID Region = 0;
    unsigned Width=Resolution,Height=Resolution;
    uint64_t PixelHash=0;
    std::vector<uint64_t> Dependencies;
    uint64_t Epoch = 0, Access = 0;
    int Priority = 0;
    bool Pending = false;
    std::string Error;
};
using PreviewKey = std::tuple<std::filesystem::path,bool,SpriteID>;
struct BitmapPixels
{
    std::vector<uint8_t> RGBA;
    unsigned Width=0,Height=0;
};
struct Cache
{
    Ref<ProjectAssets> Assets;
    Ref<MeshAsset> Sphere;
    Ref<MaterialDefinition> Clay;
    Ref<Framebuffer> Surface;
    SceneRenderView View;
    std::map<PreviewKey,Entry> Entries;
    std::future<BitmapPixels> Decode;
    PreviewKey DecodeKey;
    uint64_t DecodeEpoch=0;
    uint64_t Clock = 0, DependencyEpoch = 0;
    std::map<std::filesystem::path,uint64_t> Digests;
};
Scope<Cache> cache;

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
    else image = Texture2D::ReadImage(file, ImageFormat::RGBA8);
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
    return {std::move(pixels),width,height};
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
    if (cache && cache->Assets == assets) cache->Entries.erase({path,true,0});
}

Result Cached(const Ref<ProjectAssets>& assets,const std::filesystem::path& path)
{
    if (!cache || cache->Assets!=assets) return {{},"Loading"};
    auto found = cache->Entries.find({path,false,0});
    if (found==cache->Entries.end()) return {{},"Loading"};
    auto& entry=found->second;
    EditorTexture texture;
    if (entry.Bitmap)
    {
        texture=entry.Bitmap->GetEditorTexture();
        if (!texture.Owner) texture.Owner=entry.Bitmap;
    }
    else if (entry.Output)
    {
        texture=entry.Output->GetEditorTexture();
        if (!texture.Owner) texture.Owner=entry.Output;
    }
    return {texture,texture.Handle ? "" : entry.Error.empty() ? "Loading" : entry.Error};
}

static Result RequestPreview(const Ref<ProjectAssets>& assets, const std::filesystem::path& path, int priority,
                             const MaterialDefinition* draft, SpriteID region, bool external)
try
{
    if (!assets || !cache || assets != cache->Assets || path.empty()) return {{}, "Missing"};
    if (path.is_absolute() != external) return {{},"Invalid preview source"};
    auto key = std::make_tuple(path, draft != nullptr, region);
    if (!cache->Entries.count(key) && cache->Entries.size() >= Capacity)
    {
        auto oldest = std::min_element(cache->Entries.begin(),cache->Entries.end(),
            [](const auto& a,const auto& b){return a.second.Access < b.second.Access;});
        cache->Entries.erase(oldest);
    }
    auto& entry = cache->Entries[key];
    entry.Access = ++cache->Clock;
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
            // Keep the previous bitmap available during a replacement decode.
        }
    }
    else if (!entry.Material || assets->Epoch() != entry.Epoch || (draft && !(*draft == *entry.Material)))
    {
        auto accepted = assets->Material(path);
        if (!draft && (!accepted.Accepted || !accepted.Error.empty()))
        {
            std::error_code ec;
            const bool regular = std::filesystem::is_regular_file(assets->Root() / path, ec);
            const bool missing = !regular && (!ec || ec == std::errc::no_such_file_or_directory);
            return {{}, missing ? "Missing" : accepted.Error};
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
                    found=cache->Digests.emplace(map.Image,file.eof()?hash:0).first;
                }
                dependencies.push_back(found->second);
            }
        if (!entry.Material || !(*entry.Material == *material) || dependencies != entry.Dependencies)
        {
            entry.Output.reset();
            entry.Error.clear();
            entry.Pending = true;
        }
        entry.Dependencies = std::move(dependencies);
        entry.Material = std::move(material);
        entry.Epoch = assets->Epoch();
    }
    entry.Priority = std::max(entry.Priority,priority);
    if (entry.Bitmap)
    {
        auto texture = entry.Bitmap->GetEditorTexture();
        if (!texture.Owner) texture.Owner = entry.Bitmap;
        return {texture,{},entry.Width,entry.Height};
    }
    if (!entry.Output) return {{},entry.Error.empty() ? "Loading" : entry.Error};
    auto texture = entry.Output->GetEditorTexture();
    if (!texture.Owner) texture.Owner = entry.Output;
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

void RenderNext()
{
    if (!cache) return;
    if (cache->Decode.valid())
    {
        if (cache->Decode.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
        auto found=cache->Entries.find(cache->DecodeKey);
        Entry* entry=found!=cache->Entries.end() && found->second.Epoch==cache->DecodeEpoch &&
            cache->Assets->Epoch()==cache->DecodeEpoch ? &found->second : nullptr;
        try
        {
            auto image=cache->Decode.get();
            if (entry)
            {
                uint64_t hash=14695981039346656037ULL;
                for (auto byte : image.RGBA) hash=(hash^byte)*1099511628211ULL;
                if (!entry->Bitmap || entry->PixelHash!=hash) entry->Bitmap=Upload(image.RGBA);
                entry->Width=image.Width;
                entry->Height=image.Height;
                entry->PixelHash=hash;
                entry->Error.clear();
            }
        }
        catch (const std::exception& e) { if (entry) entry->Error=e.what(); }
        return;
    }
    Entry* next = nullptr;
    for (auto& item : cache->Entries)
        if (item.second.Pending && (!next || item.second.Priority > next->Priority)) next = &item.second;
    if (!next) return;
    next->Pending = false;
    next->Priority = 0;
    try
    {
        if (!next->Path.empty() && next->Path.extension() != ".hmesh")
        {
            cache->DecodeKey={next->Path,false,next->Region};
            cache->DecodeEpoch=next->Epoch;
            const auto root=next->Path.is_absolute() ? std::filesystem::path{} : cache->Assets->Root();
            cache->Decode=std::async(std::launch::async,Bitmap,root,next->Path,next->Region);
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
        frame.Light = SubmittedDirectional{glm::normalize(glm::vec3(-.45f,.6f,1)),glm::vec3(3.5f)};
        SubmittedLocalLight fill;
        fill.Position = {2.f,.7f,2.f};
        fill.Range = 8;
        fill.Incident = {4.f,4.3f,5.f};
        frame.LocalLights.push_back(fill);
        SubmittedMesh draw;
        draw.Geometry = cache->Sphere;
        draw.Materials = {next->Material};
        if (next->Path.extension() == ".hmesh")
        {
            auto mesh = cache->Assets->Mesh(next->Path);
            if (!mesh.Accepted) throw std::runtime_error(mesh.Error);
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
        frame.Meshes.push_back(std::move(draw));
        auto output = Target(true);
        cache->Surface->Bind();
        try
        {
            cache->Surface->ClearEditor(frame.Presentation.Background);
            cache->Surface->ClearAttachment(1,-1);
            SceneRenderer::Render(frame,cache->View,cache->Surface,[]{},[]{});
        }
        catch (...) {cache->Surface->Unbind();throw;}
        cache->Surface->Unbind();
        cache->Surface->EncodeOutput(output);
        next->Output = std::move(output);
    }
    catch (const std::exception& error) {next->Error = error.what();}
}

static void DrawImage(const Result& result)
{
    const float width=std::min(440.f,ImGui::GetContentRegionAvail().x);
    if (!result.Image.Handle)
    {
        ImGui::TextDisabled("%s",result.Status.c_str());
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
void SourceReview(const Ref<ProjectAssets>& assets,const std::filesystem::path& chosenFile)
{
    const auto ext=chosenFile.extension();
    if (ext==".hdr" || ext==".png" || ext==".jpg" || ext==".jpeg" || ext==".bmp" || ext==".tga")
        DrawImage(RequestPreview(assets,chosenFile,3,nullptr,0,true));
}

void Tile(const Ref<ProjectAssets>& assets,const std::filesystem::path& path,float size,int priority,
          const MaterialDefinition* draft, SpriteID region)
{
    if (!ImGui::IsRectVisible({size,size})) { ImGui::Dummy({size,size}); return; }
    auto result = Request(assets,path,priority,draft,region);
    if (result.Image.Handle) ImGuiLayer::Image(result.Image,size,size);
    else
    {
        ImGui::Button(result.Status == "Loading" ? "Loading" : result.Status == "Missing" ? "Missing" : "Unavailable",{size,size});
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",result.Status.c_str());
    }
}
}
