#include "hzpch.h"
#include "Hazel/Text/TextSpanSerialization.h"
#include "Hazel/Audio/AudioPlayback.h"
#include "ProjectAssets.h"
#include "AssetData.h"
#ifdef HZ_PLATFORM_MACOS
#include <sys/clonefile.h>
#endif
#include "ImportedAssetAudit.h"
#include <chrono>
#include <climits>
#include "Hazel/Scene/Components.h"
#include "Hazel/UI/RuntimeUIConfig.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "Hazel/Scene/Prefab.h"
#include "Hazel/Core/DocumentSchema.h"
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Core/FileLease.h"
#include "Hazel/Core/OperationProgress.h"
#include "Hazel/Project/Project.h"
#include <yaml-cpp/yaml.h>
#include <set>
#include <sstream>
#include <cmath>
#include <map>
#include <fstream>
#include "Hazel/Scene/RuntimeSession.h"
#include "Hazel/Scene/RuntimeReadiness.h"
namespace Hazel {
namespace {
std::string TextureKey(const std::filesystem::path& path,const TextureSpecification& s) {
    return path.generic_u8string()+"|"+std::to_string(int(s.Encoding))+"|"+std::to_string(s.Width)+"|"+std::to_string(s.Height)+"|"+std::to_string(static_cast<int>(s.Format))+"|"+TextureFilterName(s.MinFilter)+"|"+TextureFilterName(s.MagFilter)+"|"+TextureWrapName(s.WrapS)+"|"+TextureWrapName(s.WrapT)+(s.GenerateMips?"|mips":"|base");
}
std::string ReferenceKey(const std::filesystem::path& path,SpriteID id) {return Project::NormalizeAssetPath(path).lexically_normal().generic_u8string()+"|"+SpriteIDText(id);}
}
ProjectAssets::~ProjectAssets() {
    // Family document/coverage services are CPU-only. Metadata entries alone
    // must not invoke rendering-thread teardown in native authoring/export tools.
    bool usedFaces=false;const std::weak_ptr<Font> empty;
    for(const auto& family:m_Families)for(const auto& face:family.second.Faces)
        usedFaces |= face.Accepted.owner_before(empty) || empty.owner_before(face.Accepted);
    if(usedFaces)Font::ReleaseRoot(m_Root);
}
void ProjectAssets::ReloadFamily(const std::string& key,FamilyEntry& entry) {
    try {
        auto def=key.empty()?DefaultFontFamily():ReadFontFamily(Project::ResolveOwnedAsset(m_Root,std::filesystem::u8path(key)));
        if(!key.empty())for(unsigned i=0;i<4;++i)if(!def.Faces[i].File.empty()) {
            try {
                Font::ValidateFile(Project::ResolveOwnedAsset(m_Root,def.Faces[i].File));
                for(auto& notice:def.Faces[i].Notices)if(!std::filesystem::is_regular_file(Project::ResolveOwnedAsset(m_Root,notice)))throw std::runtime_error("Missing notice: "+notice.generic_u8string());
            }catch(const std::exception& error){throw std::runtime_error(std::string(FontStyleName(FontStyle(i)))+" ["+def.Faces[i].File.generic_u8string()+"]: "+error.what());}
        }
        entry.Accepted=CreateRef<FontFamilyDefinition>(std::move(def));entry.Error.clear();
        for(auto& face:entry.Faces){face.Loaded=false;face.Error.clear();}
    }catch(const std::exception& error){
        if(entry.Error!=error.what())HZ_CORE_WARN("Font family '{}': {}. Accepted family retained, or engine default; Reload to retry.",key,error.what());
        entry.Error=error.what();
    }
}
ProjectAssets::FamilyEntry* ProjectAssets::FamilyEntryFor(const std::filesystem::path& reference) {
    FontSelection{reference}.Validate();const auto key=reference.generic_u8string();
    auto it=m_Families.find(key);
    if(it==m_Families.end()) {
        if(m_Families.size()>=128){if(!m_FontLimitReported){HZ_CORE_WARN("Project font-family reference limit (128); additional families use engine default");m_FontLimitReported=true;}return nullptr;}
        it=m_Families.emplace(key,FamilyEntry{}).first;ReloadFamily(key,it->second);
    }
    return &it->second;
}
Ref<const FontFamilyDefinition> ProjectAssets::Family(const std::filesystem::path& reference) {
    auto* entry=FamilyEntryFor(reference);return entry?entry->Accepted:nullptr;
}
Ref<Font> ProjectAssets::ResolveFamilyFace(const std::string& key,FamilyEntry& entry,FontStyle requested) {
    if(!entry.Accepted)return Font::GetDefault();
    auto selected=entry.Accepted->Select(requested);auto& face=entry.Faces[unsigned(selected)];
    auto accepted=face.Accepted.lock();
    if(!face.Loaded || (!accepted && face.Error.empty())) {
        face.Loaded=true;
        try {
            auto path=key.empty()?DefaultFontFace(selected):Project::ResolveOwnedAsset(m_Root,entry.Accepted->Faces[unsigned(selected)].File);
            accepted=key.empty() && selected==FontStyle::Regular?Font::GetDefault():Font::Load(path,accepted);
            face.Accepted=accepted;face.Error.clear();
        }catch(const std::exception& error){
            if(face.Error!=error.what())HZ_CORE_WARN("Font family '{}' / {}: {}. Keeping accepted face or engine Regular; Reload to retry.",key,FontStyleName(selected),error.what());
            face.Error=error.what();
        }
    }
    return accepted?accepted:Font::GetDefault();
}
Ref<Font> ProjectAssets::FamilyFont(const FontSelection& selection) {
    selection.Validate();auto fallback=Font::GetDefault(); // reserve safe fallback before custom admission
    auto* entry=FamilyEntryFor(selection.Family);
    return entry?ResolveFamilyFace(selection.Family.generic_u8string(),*entry,selection.Style):fallback;
}
FamilyResolution ProjectAssets::FamilyStatus(const FontSelection& selection) {
    auto actual=FamilyFont(selection);FamilyResolution result;result.Actual=actual;result.Requested=selection.Style;result.Face=actual->GetPath();
    auto* entry=FamilyEntryFor(selection.Family);
    if(!entry){result.DefaultFallback=true;result.Error="Project font-family reference limit (128)";return result;}
    result.Error=entry->Error;
    if(!entry->Accepted){result.DefaultFallback=true;return result;}
    result.Selected=entry->Accepted->Select(selection.Style);result.StyleFallback=result.Selected!=selection.Style;
    const auto& face=entry->Faces[unsigned(result.Selected)];
    if(!face.Error.empty()){if(!result.Error.empty())result.Error+="; ";result.Error+=face.Error;}
    result.DefaultFallback=face.Accepted.expired();return result;
}
Ref<Font> ResolveTextFont(TextComponent& text,const Ref<ProjectAssets>& assets) {
    const auto epoch=assets?assets->Epoch():1;
    const bool sameOwner=!text.FontOwner.owner_before(assets) && !assets.owner_before(text.FontOwner);
    if(!text.ResolvedFont || text.ResolvedSelection!=text.Font || text.FontEpoch!=epoch || !sameOwner) {
        text.Font.Validate();
        text.ResolvedFont=assets?assets->FamilyFont(text.Font):text.Font.Family.empty()?(text.Font.Style==FontStyle::Regular?Font::GetDefault():Font::Load(DefaultFontFace(text.Font.Style),text.ResolvedFont)):Font::GetDefault();
        text.ResolvedSelection=text.Font;text.FontEpoch=epoch;text.FontOwner=assets;
    }
    return text.ResolvedFont;
}
const FontPalette& ResolveTextFonts(TextComponent& text,const Ref<ProjectAssets>& assets,const std::vector<Text::Span>& spans) {
    auto base=ResolveTextFont(text,assets);Text::ValidateSpanFields(spans);uint8_t mask=0;
    for(const auto& span:spans)if(span.Face)mask|=1u<<unsigned(*span.Face);
    const auto epoch=assets?assets->Epoch():1;
    const bool sameOwner=!text.FacesOwner.owner_before(assets)&&!assets.owner_before(text.FacesOwner);
    if(text.ResolvedFaces[0]==base&&text.FacesEpoch==epoch&&text.FacesSelection==text.Font&&text.FaceRequests==mask&&sameOwner)return text.ResolvedFaces;
    auto next=text.ResolvedFaces;next[0]=base;
    for(unsigned i=0;i<4;++i)if(mask&(1u<<i))next[i+1]=assets?assets->FamilyFont({text.Font.Family,FontStyle(i)}):Font::Load(DefaultFontFace(FontStyle(i)),next[i+1]);else next[i+1].reset();
    text.ResolvedFaces=std::move(next);text.FacesEpoch=epoch;text.FacesSelection=text.Font;text.FaceRequests=mask;text.FacesOwner=assets;return text.ResolvedFaces;
}
void ProjectAssets::ImportFontFile(const std::filesystem::path& source,const std::filesystem::path& destination,bool face) {
    // Native asset import. Never overwrite an existing file; descriptor assignment remains a draft edit.
    auto path=Project::ResolveOwnedAsset(m_Root,destination);
    if(face){Font::ValidateFile(source);FontSelection probe;auto ext=path.extension();if(ext!=".ttf" && ext!=".otf")throw std::runtime_error("Imported face needs .ttf/.otf extension");}
    std::ifstream in(source,std::ios::binary|std::ios::ate);auto size=in?in.tellg():std::streampos(-1);
    const uint64_t cap=face?4*1024*1024:1024*1024;
    if(size<=0 || uint64_t(size)>cap)throw std::runtime_error("Imported face/notice is empty or exceeds its input limit");
    std::string bytes(size_t(size),'\0');in.seekg(0);if(!in.read(bytes.data(),std::streamsize(bytes.size())))throw std::runtime_error("Cannot read imported dependency");
    std::filesystem::create_directories(path.parent_path());
    FileSystem::WriteFileAtomically(path,[&](auto& out){out.write(bytes.data(),std::streamsize(bytes.size()));},WriteMode::CreateNew);
}
Ref<const SpriteSheetDefinition> ProjectAssets::Sheet(const std::filesystem::path& reference) {
    auto path=Project::ResolveOwnedAsset(m_Root,reference); if(path.extension()!=".hsprites") throw std::runtime_error("Expected .hsprites asset");
    auto key=path.generic_u8string(); auto it=m_Sheets.find(key);
    if(it!=m_Sheets.end()) {if(!it->second.Error.empty()) throw std::runtime_error(it->second.Error);return it->second.Data;}
    try { auto s=CreateRef<SpriteSheetDefinition>(ReadSpriteSheet(path)); m_Sheets.emplace(key,SheetEntry{s,{}}); return s; }
    catch(const std::exception& e) {m_Sheets[key].Error=e.what();throw;}
}
Ref<Texture2D> ProjectAssets::Texture(const std::filesystem::path& reference,const TextureSpecification& spec,bool owned) {
    auto path=owned?Project::ResolveOwnedAsset(m_Root,reference):Project::ResolveAssetPath(m_Root,reference);
    path = std::filesystem::weakly_canonical(path);
    return LoadTexture(path, spec, m_Textures);
}

// Never reopen an authored path for a retained revision. Keep the complete
// cooked mip chains file-backed, including the alternative device format.
AcceptedImage::AcceptedImage(const std::filesystem::path &source, uint64_t version, bool allowClone)
    : Version(version)
{
    namespace fs = std::filesystem;
    const size_t limit = source.extension() == ".htex" ? CookedTextureByteLimit : size_t(INT_MAX);
    const auto stamp = fs::last_write_time(source);
    const auto size = fs::file_size(source);
    if (size > limit)
        throw std::runtime_error("Material image exceeds file budget: " + source.generic_u8string());
#ifdef HZ_PLATFORM_MACOS
    const auto base = FileSystem::GetUserDataDirectory().parent_path() / "Caches";
#else
    const auto base = fs::temp_directory_path();
#endif
    fs::create_directories(base);
    // Independently publishing projects can snapshot on different threads.
    static std::atomic<uint64_t> sequence{0};
    const auto directory = base / ("Hazel-Image-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
        "-" + std::to_string(++sequence));
    Snapshot = directory / source.filename();
    if (!fs::create_directory(directory)) throw std::runtime_error("Image snapshot directory collision");
    try {
        fs::permissions(directory, fs::perms::owner_all);
#ifdef HZ_PLATFORM_MACOS
        Cloned = allowClone && clonefile(source.c_str(), Snapshot.c_str(), CLONE_NOFOLLOW) == 0;
#else
        (void)allowClone;
#endif
        if (!Cloned && !fs::copy_file(source, Snapshot))
            throw std::runtime_error("Cannot retain image " + source.generic_u8string());
        Bytes = fs::file_size(Snapshot);
        if (Bytes != size || fs::is_symlink(Snapshot) || fs::last_write_time(source) != stamp ||
            fs::file_size(source) != size)
            throw std::runtime_error("Image changed during snapshot");
        if (Snapshot.extension() == ".htex") {
            std::ifstream file(Snapshot, std::ios::binary);
            Cooked = ReadCookedTextureInfo(file);
            Width = Cooked->Width;
            Height = Cooked->Height;
        } else Texture2D::InspectImage(Snapshot, Width, Height);
    } catch (...) {
        std::error_code ignored;
        fs::remove(Snapshot, ignored);
        fs::remove(directory, ignored);
        throw;
    }
}

AcceptedImage::~AcceptedImage()
{
    std::error_code ignored;
    std::filesystem::remove(Snapshot, ignored);
    std::filesystem::remove(Snapshot.parent_path(), ignored);
}

Ref<const AcceptedImage> ProjectAssets::Image(const std::filesystem::path &reference)
{
    auto &entry = m_Images[reference];
    if (auto pinned = entry.lock()) return pinned;
    auto image = CreateRef<AcceptedImage>(Project::ResolveOwnedAsset(m_Root, reference), ++m_ImageVersion);
    image->Scope = m_ImageScope;
    image->Slot = m_ImageSlots.try_emplace(reference, m_ImageSlots.size() + 1).first->second;
    entry = image;
    return image;
}

Ref<Texture2D> ProjectAssets::LoadTexture(const std::filesystem::path &path, const TextureSpecification &spec,
    std::unordered_map<std::string, Ref<Texture2D>> &cache)
{
    auto key = TextureKey(path, spec);
    if (path.extension() != ".htex") {
        if (auto it = cache.find(key); it != cache.end()) return it->second;
        auto texture = Texture2D::Create(path.generic_u8string(), spec);
        cache.emplace(key, texture);
        return texture;
    }
    const auto policy = Texture2D::ForceCookedRGBA8() ? "|rgba8" : "|device";
    key += policy;
    if (auto it = cache.find(key); it != cache.end()) return it->second;
    const auto imageKey = path.generic_u8string() + "|cooked-image|" +
        std::to_string(static_cast<int>(spec.Encoding)) + policy;
    Ref<Texture2D> texture;
    if (auto shared = cache.find(imageKey); shared != cache.end()) {
        const auto& image = *shared->second;
        spec.Validate(true);
        if ((spec.Width && spec.Width != image.GetWidth()) ||
            (spec.Height && spec.Height != image.GetHeight()) ||
            (spec.Format != ImageFormat::None && spec.Format != ImageFormat::RGBA8))
            throw std::invalid_argument("Cooked texture differs from the requested RGBA8 dimensions or format");
        auto sampling = spec;
        sampling.Width = image.GetWidth();
        sampling.Height = image.GetHeight();
        sampling.Format = ImageFormat::RGBA8;
        texture = image.WithCookedSampler(sampling);
    } else {
        texture = Texture2D::Create(path.generic_u8string(), spec);
        cache.emplace(imageKey, texture);
    }
    cache.emplace(key, texture);
    return texture;
}
Ref<const ResolvedSprite> ProjectAssets::Resolve(const SpriteSource& source) {
    auto draw=CreateRef<ResolvedSprite>();
    if(auto t=std::get_if<TextureSpriteSource>(&source)) {
        if(!std::isfinite(t->TilingFactor) || t->TilingFactor<0) throw std::runtime_error("Invalid sprite tiling");
        if(t->Texture.empty() && !t->Resource)return draw;
        draw->Texture=t->Resource?t->Resource:Texture(t->Texture,TextureSpecification::FileDefaults(),false); draw->TilingFactor=t->TilingFactor; return draw;
    }
    if(auto r=std::get_if<SpriteReference>(&source)) {
        if(!r->Region && r->Sheet.empty())return draw;
        auto key=ReferenceKey(r->Sheet,r->Region);auto it=m_Sprites.find(key);if(it!=m_Sprites.end()) return it->second;
        auto sheet=Sheet(r->Sheet);auto region=sheet->Region(r->Region);
        draw->Texture=Texture(sheet->Texture,sheet->Sampling); draw->UV=SpriteUV(region.Rect,sheet->Sampling.Width,sheet->Sampling.Height);draw->Corners=SpriteCorners(region.Pivot);draw->SourceSize={region.Rect.Width,region.Rect.Height};
        m_Sprites.emplace(key,draw);
    }
    return draw;
}
Ref<const ResolvedClip> ProjectAssets::Clip(const AnimationReference& reference) {
    auto key=ReferenceKey(reference.Sheet,reference.Clip);auto it=m_Clips.find(key);if(it!=m_Clips.end()) return it->second;
    auto sheet=Sheet(reference.Sheet);const auto& definition=sheet->Clip(reference.Clip);SpritePlayback::Duration(definition);
    auto result=CreateRef<ResolvedClip>();result->Sheet=sheet;result->ID=reference.Clip;
    for(auto frame:definition.Frames) result->Frames.push_back(Resolve(SpriteReference{reference.Sheet,frame.Region}));
    m_Clips.emplace(key,result);return result;
}
Ref<const ResolvedSpriteGraph> ProjectAssets::Graph(const std::filesystem::path& reference)
{
    const auto key = SpriteGraphReference(reference).generic_u8string();
    if (auto found = m_Graphs.find(key); found != m_Graphs.end()) return found->second;
    auto result = CreateRef<ResolvedSpriteGraph>();
    result->Definition = ReadSpriteGraph(m_Root, reference);
    result->Definition.Validate();
    for (const auto& state : result->Definition.States)
    {
        try { result->Clips.emplace(state.ID, Clip(state.Clip)); }
        catch (const std::exception& error)
        {
            throw std::runtime_error(state.Name + " [" + state.Clip.Sheet.generic_u8string() + "]: " + error.what());
        }
    }
    m_Graphs.emplace(key, result);
    return result;
}
SkeletalClipLibrary ProjectAssets::SkeletalClips(const std::filesystem::path &reference)
{
    if (reference.extension() == ".hmesh")
    {
        auto mesh = Mesh(reference);
        if (!mesh.Accepted) throw std::runtime_error(mesh.Error);
        return mesh.Accepted->Geometry.Clips;
    }
    AssetPath(reference, ".hclips");
    const auto found = m_StandaloneClips.find(reference);
    if (found != m_StandaloneClips.end())
        return found->second;
    auto clips = ReadStandaloneClips(Project::ResolveOwnedAsset(m_Root, reference));
    if (m_StandaloneClips.size() >= 8)
        m_StandaloneClips.erase(m_StandaloneClips.begin());
    return m_StandaloneClips.emplace(reference, std::move(clips)).first->second;
}
void ProjectAssets::Reload(const std::filesystem::path& reference) {
    if (reference.extension() == ".himport") m_Images.clear();
    else m_Images.erase(reference);
    if (reference.extension() == ".hclips")
    {
        m_StandaloneClips.erase(reference);
        ++m_Epoch;
        return;
    }
    if (reference.extension() == ".hskgraph")
    {
        ++m_Epoch;
        return;
    }
    if(reference.extension()==".hsgraph"){m_Graphs.erase(SpriteGraphReference(reference).generic_u8string());++m_Epoch;return;}
    if(reference.extension()==".henv"){(void)Environment(reference);auto it=m_Environments.find(reference.generic_u8string());if(it!=m_Environments.end())ReloadEnvironment(it->first,it->second);++m_Epoch;return;}
    if(reference.extension()==".hmesh"){(void)Mesh(reference);auto it=m_Meshes.find(reference.generic_u8string());if(it!=m_Meshes.end())ReloadMesh(it->first,it->second);++m_Epoch;return;}
    if(reference.extension()==".hmat"){(void)Material(reference);auto it=m_Materials.find(reference.generic_u8string());if(it!=m_Materials.end())ReloadMaterial(it->first,it->second);++m_Epoch;return;}
    if(reference.extension()==".himport"){for(auto& entry:m_Meshes)if(!entry.second.Accepted||entry.second.Accepted->Definition.Import==reference)ReloadMesh(entry.first,entry.second);++m_Epoch;return;}

    if(reference.extension()==".hstyle") {auto resolution=Style(reference);auto it=m_Styles.find(reference.generic_u8string());if(it!=m_Styles.end())ReloadStyle(it->first,it->second);++m_Epoch;return;}
    if(reference.empty() || reference.extension()==".hfont") {
        auto* entry=FamilyEntryFor(reference);if(entry)ReloadFamily(reference.generic_u8string(),*entry);
        ++m_Epoch;return;
    }
    if(reference.extension()==".ttf"||reference.extension()==".otf"){
        // Faces are owned only through accepted families, never a second raw map.
        (void)Project::ResolveOwnedAsset(m_Root,reference);
        // A direct face reload invalidates families using it, including cached failures.
        for(auto& pair:m_Families)ReloadFamily(pair.first,pair.second);
        ++m_Epoch;return;
    }
    auto path=Project::ResolveOwnedAsset(m_Root,reference);const auto key=path.generic_u8string();
    // Drop derived resolutions and image resources only at this deliberate authoring boundary.
    ++m_Epoch;m_Sprites.clear();m_Clips.clear();m_Graphs.clear();m_Textures.clear();
    try {
        auto candidate=CreateRef<SpriteSheetDefinition>(ReadSpriteSheet(path));
        auto image=Texture2D::ReadImage(Project::ResolveOwnedAsset(m_Root,candidate->Texture),candidate->Sampling.Format);
        if(image.Width!=candidate->Sampling.Width || image.Height!=candidate->Sampling.Height) throw std::runtime_error("Texture dimensions changed: "+candidate->Texture.generic_u8string());
        m_Sheets[key]={candidate,{}};
    } catch(const std::exception& e) {m_Sheets[key].Error=e.what();throw;}
}
void ProjectAssets::Refresh() {
    m_Images.clear();
    m_StandaloneClips.clear();
    RefreshMeshes();
    RefreshEnvironments();
    // Explicit freshness boundary: retire unpinned metadata, then retry live styles.
    for(auto it=m_Styles.begin();it!=m_Styles.end();)if(!it->second.Accepted||it->second.Accepted.use_count()==1){m_StyleBytes-=it->second.Bytes;it=m_Styles.erase(it);}else{ReloadStyle(it->first,it->second);++it;}
    std::vector<std::filesystem::path> paths;for(auto& p:m_Sheets) paths.push_back(std::filesystem::u8path(p.first).lexically_relative(m_Root));
    for(auto& p:paths) {
        try{Reload(p);}catch(const std::exception& e){HZ_CORE_WARN("Sprite asset refresh: {}",e.what());}
    }
    for(auto& entry:m_Families)ReloadFamily(entry.first,entry.second);
    ++m_Epoch;m_Textures.clear();m_Sprites.clear();m_Clips.clear();m_Graphs.clear();
}
void ProjectAssets::ImportTexture(const std::filesystem::path& source,const std::filesystem::path& destination,
                                  const std::string& expectedHash)
{
    const auto path=Project::ResolveOwnedAsset(m_Root,destination);
    auto lock=Project::ResolveOwnedAsset(m_Root,std::filesystem::path("Intermediates/ImageImports")/
                                         (AssetHash(destination.generic_u8string())+".lock"));
    std::filesystem::create_directories(lock.parent_path());
    auto lease=FileLease::Try(lock);
    if (!lease) throw std::runtime_error("Another import is publishing this texture");
    FileDocument previous;
    if (!expectedHash.empty())
    {
        previous.Open(path);
        if (AssetHash(previous.Original())!=expectedHash)
            throw std::runtime_error("Destination image changed since review. Reopen Reimport to review the current image.");
    }
    OperationProgress::Report("Decoding image");
    const auto bytes=ReadAssetBytes(source,source.extension()==".htex" ? CookedTextureByteLimit : size_t(INT_MAX));
    if (source.extension()==".htex")
    {
        std::istringstream stream(bytes);
        const auto info=ReadCookedTextureInfo(stream);
        (void)ReadCookedTextureLevel(stream,info.Levels.front().RGBA8);
    }
    else Texture2D::ReadImageBytes(reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size(),ImageFormat::None,67108864);
    OperationProgress::Report("Publishing validated texture");
    std::filesystem::create_directories(path.parent_path());
    if (!expectedHash.empty()) previous.Save(bytes);
    else FileSystem::WriteFileAtomically(path,[&](std::ostream& out){out.write(bytes.data(),std::streamsize(bytes.size()));},
                                         WriteMode::CreateNew);
    m_Images.erase(destination);
    ++m_Epoch;
}
static std::vector<SpriteAssetUse> InspectSpriteUses(const std::filesystem::path& root,const std::vector<std::filesystem::path>& files,std::set<std::string>* requiredScripts, bool exportAudit) {
    std::vector<SpriteAssetUse> result;
    for(auto file:files) {
        if(file.extension()==".hsgraph") {
            try {
                for(const auto& state:ReadSpriteGraph(root,file).States)
                    result.push_back({file,file.generic_u8string()+" state "+state.Name,{},state.Clip});
            } catch(const UnsupportedSpriteGraph&) {
                // A future format can only be inspected by a compatible editor.
            }
        }
        if(file.extension()!=".hazel" && file.extension()!=".hprefab") continue;
        auto path=Project::ResolveOwnedAsset(root,file);auto doc=YAML::Load(FileDocument::Read(path));
        Ref<Scene> authored;
        if(file.extension()==".hprefab")authored=Prefab::Load(root,file,true,ResourceLoading::MetadataOnly);
        else {
            auto scene=CreateRef<Scene>();SceneSerializer loader(scene,root,true);
            if(!loader.DeserializeText(FileDocument::Read(path),false,ResourceLoading::MetadataOnly))throw std::runtime_error(file.generic_u8string()+": "+loader.Report().Error);
            authored=scene;
        }
        if (exportAudit) {
            ValidatePhysicsReadiness(*authored);
            authored->ValidateRectLights(file.extension() == ".hprefab");
        }
        if(requiredScripts){const auto names=RuntimeSession::RequiredScriptClasses(authored);requiredScripts->insert(names.begin(),names.end());}
        if(!doc.IsMap() || !doc["Scene"] || (doc["Entities"] && !doc["Entities"].IsSequence())) throw std::runtime_error("Malformed scene/prefab: "+file.generic_u8string());
        for(auto entity:doc["Entities"]) {
            const auto location=file.generic_u8string()+" entity "+entity["Entity"].as<std::string>();
            if(auto s=entity["SpriteRendererComponent"]) {
                auto source=ReadSpriteSource(s); if(auto r=std::get_if<SpriteReference>(&source)) result.push_back({file,location,*r,{}});
            }
            if(auto b=entity["UIButtonComponent"]){auto c=ReadUIButtonComponent(b);for(auto& source:c.Images)if(auto r=std::get_if<SpriteReference>(&source))result.push_back({file,location+" UI state",*r,{}});}
            if(auto a=entity["SpriteAnimationComponent"]) {
                if(!entity["SpriteRendererComponent"])throw std::runtime_error(location+": Animation requires Sprite Renderer");
                result.push_back({file,location+" animation",{},ReadSpriteAnimationSettings(a).DefaultClip});
            }
            for(auto f:entity["ScriptComponent"]["ScriptFields"]) {
                auto type=f["Type"].as<std::string>();auto at=location+" field "+f["Name"].as<std::string>();
                if(type=="Sprite" && f["Data"]) result.push_back({file,at,ReadSpriteReference(f["Data"]),{}});
                if(type=="SpriteAnimation" && f["Data"]) result.push_back({file,at,{},ReadAnimationReference(f["Data"])});
            }
        }
    } return result;
}
std::vector<SpriteAssetUse> FindSpriteAssetUses(const std::filesystem::path& root,const std::vector<std::filesystem::path>& files,std::set<std::string>* requiredScripts) {
    return InspectSpriteUses(root,files,requiredScripts,false);
}
std::vector<std::filesystem::path> AuditSpriteAssets(const std::filesystem::path& root,const std::vector<std::filesystem::path>& files,std::set<std::string>* requiredScripts, std::ostream* progress) {
    ImportedAssetAuditStats stats;
    ImportedAssetAudit imported(root, progress ? &stats : nullptr);
    auto phase = std::chrono::steady_clock::now();
    const auto finishPhase = [&](const char* name) {
        const auto now = std::chrono::steady_clock::now();
        if (progress)
            *progress << "AUDIT " << name << ' ' << std::chrono::duration<double>(now - phase).count()
                      << " s" << std::endl;
        phase = now;
    };
    std::map<std::string,SpriteSheetDefinition> sheets;std::set<std::filesystem::path> dependencies;
    std::set<std::filesystem::path> auditedFamilies;
    auto family=[&](const std::filesystem::path& reference) {
        auto owned=Project::ResolveOwnedAsset(root,reference);
        if(auditedFamilies.insert(owned).second)for(auto& dependency:AuditFontFamily(root,reference))dependencies.insert(dependency);
    };
    auto get=[&](const std::filesystem::path& ref)->const SpriteSheetDefinition& {
        auto path=Project::ResolveOwnedAsset(root,ref);auto key=path.generic_u8string();auto it=sheets.find(key);
        if(it==sheets.end()) {
            auto s=ReadSpriteSheet(path);s.Validate(true);
            auto image=Texture2D::ReadImage(Project::ResolveOwnedAsset(root,s.Texture),s.Sampling.Format);
            if(image.Width!=s.Sampling.Width || image.Height!=s.Sampling.Height) throw std::runtime_error("Sheet texture dimensions changed: "+ref.generic_u8string());
            dependencies.insert(path.lexically_relative(std::filesystem::weakly_canonical(root)));dependencies.insert(s.Texture);
            it=sheets.emplace(key,std::move(s)).first;
        } return it->second;
    };
    std::set<std::filesystem::path> graphs;
    auto graph=[&](const std::filesystem::path& reference) {
        if(!graphs.insert(reference).second) return;
        try {
            const auto definition=ReadSpriteGraph(root,reference);
            definition.Validate();
            dependencies.insert(reference);
            for(const auto& state:definition.States) {
                const auto& clip=get(state.Clip.Sheet).Clip(state.Clip.Clip);
                SpritePlayback::Duration(clip);
            }
        } catch(const std::exception& error) {
            throw std::runtime_error("Graph "+reference.generic_u8string()+": "+error.what());
        }
    };
    auto style=[&](const std::filesystem::path& reference){
        auto definition=ReadUIStyle(Project::ResolveOwnedAsset(root,reference));dependencies.insert(reference);
        for(auto& dep:AuditUIStyle(root,definition))dependencies.insert(dep);
    };
    for(auto file:files) {
        if(file.extension()==".henv")for(auto& dep:AuditEnvironment(root,file))dependencies.insert(dep);
        if(file.extension()==".hmesh")imported.VisitMesh(file);
        if(file.extension()==".hmat")imported.Material(file);
        if(file.extension()==".himport")imported.Import(file);
        if(file.extension()==".hstyle")style(file);
        if(file.extension()==".hsprites")get(file);
        if(file.extension()==".hsgraph")graph(file);
        if(file.extension()==".hfont")family(file);
    }
    finishPhase("inventory resources");
    for(auto use:InspectSpriteUses(root,files,requiredScripts,true)) {
        try { if(use.Sprite.Region) get(use.Sprite.Sheet).Region(use.Sprite.Region);if(use.Animation.Clip) get(use.Animation.Sheet).Clip(use.Animation.Clip); }
        catch(const std::exception& e) {throw std::runtime_error(use.Location+": "+e.what());}
    }
    finishPhase("scene and prefab sprite references");
    // Whole texture sources are also validated by the same canonical parser/decoder.
    for(auto file:files) if(file.extension()==".hazel" || file.extension()==".hprefab") {
        auto doc=YAML::Load(FileDocument::Read(Project::ResolveOwnedAsset(root,file)));
        DocumentSchema::Scene(doc,file.extension()==".hprefab");
        auto environment=SceneDefaults::ReadPresentation(doc["Presentation"]).Environment.Asset;
        if(!environment.empty())for(auto &dep:AuditEnvironment(root,environment))dependencies.insert(dep);
        for(auto e:doc["Entities"]) {
            if (auto n = e["ReflectionProbeComponent"])
            {
                const auto probe = ReadReflectionProbe(n);
                if (!probe.Environment.empty())
                {
                    const auto environment = ReadPreparedEnvironment(root, probe.Environment);
                    ValidateReflectionProbeEnvironment(environment);
                    dependencies.insert(environment.Dependencies.begin(), environment.Dependencies.end());
                }
            }
            if(auto n=e["SpriteAnimationComponent"]) {
                const auto settings=ReadSpriteAnimationSettings(n);
                if(!settings.Graph.empty())graph(settings.Graph);
            }
            if(auto n=e["MeshRendererComponent"])imported.Binding(ReadMeshBinding(n));
            // Python consumes this same dependency closure for package inventory
            // exclusions; it does not carry a second prefab-reference schema.
            for(auto field:e["ScriptComponent"]["ScriptFields"]) {
                if(field["Type"].as<std::string>()=="Prefab" && field["Data"] && !field["Data"].as<std::string>().empty()) {
                    auto reference=std::filesystem::u8path(field["Data"].as<std::string>());
                    auto path=Prefab::Resolve(root,reference);
                    if(!std::filesystem::is_regular_file(path))throw std::runtime_error("Missing prefab reference: "+reference.generic_u8string());
                    dependencies.insert(path.lexically_relative(std::filesystem::weakly_canonical(root)));
                }
            }
            if(auto n=e["UIAppearanceComponent"]){auto selection=ReadUIAppearanceComponent(n).Selection;if(!selection.Asset.empty()){try{style(selection.Asset);ReadUIStyle(Project::ResolveOwnedAsset(root,selection.Asset)).Find(selection.Variant);}catch(const std::exception& error){throw std::runtime_error(file.generic_u8string()+" style "+selection.Asset.generic_u8string()+": "+error.what());}}else DefaultUIStyle().Find(selection.Variant);}
            if(auto n=e["UINineSliceComponent"]) {
                UIStyleValues appearance;
                auto nine=ReadUINineSliceComponent(n);appearance.Slice={nine.Borders,nine.BorderScale};
                if(e["SpriteRendererComponent"])appearance.Image=ReadSpriteSource(e["SpriteRendererComponent"]);
                if(auto button=e["UIButtonComponent"]){auto b=ReadUIButtonComponent(button);appearance.States={b.Colors,b.Images};}
                if(auto node=e["UIAppearanceComponent"]){auto c=ReadUIAppearanceComponent(node);if(c.Styled){
                    auto resolved=c.Selection.Asset.empty()?DefaultUIStyle().Find(c.Selection.Variant):ReadUIStyle(Project::ResolveOwnedAsset(root,c.Selection.Asset)).Find(c.Selection.Variant);
                    CopyUIStyleGroups(resolved,appearance,c.Overrides);appearance=std::move(resolved);
                }}
                const auto borders=appearance.Slice.Borders;
                auto validate=[&](const SpriteSource& source){glm::vec2 size{};
                    if(auto image=std::get_if<SpriteReference>(&source);image&&image->Region){const auto rect=get(image->Sheet).Region(image->Region).Rect;size={rect.Width,rect.Height};}
                    if(auto image=std::get_if<TextureSpriteSource>(&source);image&&!image->Texture.empty()){auto pixels=Texture2D::ReadImage(Project::ResolveOwnedAsset(root,image->Texture));size={pixels.Width,pixels.Height};}
                    if(size.x<=0||size.y<=0||borders.x+borders.z>size.x||borders.y+borders.w>size.y)throw std::runtime_error(file.generic_u8string()+": nine-slice borders exceed source image");
                };
                if(!e["SpriteRendererComponent"])throw std::runtime_error("Nine-slice requires an image");
                validate(appearance.Image);
                if(e["UIButtonComponent"])for(auto& source:appearance.States.Images)if(source.index()!=0)validate(source);
            }
            if(auto n=e["TextComponent"])if(n["FontFamily"] && !n["FontFamily"].as<std::string>().empty()) {
                auto reference=std::filesystem::u8path(n["FontFamily"].as<std::string>());
                try{family(reference);}
                catch(const std::exception& error){throw std::runtime_error(file.generic_u8string()+" entity "+e["Entity"].as<std::string>()+" family "+reference.generic_u8string()+": "+error.what());}
            }
            if(auto n=e["TextComponent"];n&&n["Emphasis"]) {
                try {
                    auto source=n["TextString"].as<std::string>();auto spans=Text::ReadSpans(n["Emphasis"],source);
                    FontSelection font;if(n["FontFamily"])font.Family=std::filesystem::u8path(n["FontFamily"].as<std::string>());if(n["FontStyle"])font.Style=FontStyle(n["FontStyle"].as<unsigned>());
                    if(auto node=e["UIAppearanceComponent"]){auto c=ReadUIAppearanceComponent(node);if(c.Styled&&!(c.Overrides&UIStyleBit(UIStyleGroup::Font)))font=(c.Selection.Asset.empty()?DefaultUIStyle().Find(c.Selection.Variant):ReadUIStyle(Project::ResolveOwnedAsset(root,c.Selection.Asset)).Find(c.Selection.Variant)).Font;}
                    AuditTextEmphasis(root,font,source,spans);
                    for(auto parent:doc["Entities"])if(auto d=parent["UIDropdownComponent"];d&&d["Trigger"]&&d["Trigger"].as<uint64_t>()==e["Entity"].as<uint64_t>()&&!spans.empty())throw std::invalid_argument("Computed dropdown captions are plain; style option labels");
                }catch(const std::exception& error){throw std::runtime_error(file.generic_u8string()+" entity "+e["Entity"].as<std::string>()+" emphasis: "+error.what());}
            }
            if(auto n=e["UIButtonComponent"]){for(auto& source:ReadUIButtonComponent(n).Images)if(auto t=std::get_if<TextureSpriteSource>(&source)){if(!t->Texture.empty()){auto path=Project::ResolveOwnedAsset(root,t->Texture);Texture2D::ReadImage(path);dependencies.insert(path.lexically_relative(std::filesystem::weakly_canonical(root)));}}}
        }
        for(auto e:doc["Entities"]) if(auto n=e["AudioSourceComponent"]) {
            auto clip=std::filesystem::u8path(n["Clip"].as<std::string>());
            if(!clip.empty()) {
                try {
                    const auto path=Project::ResolveOwnedAsset(root,clip);
                    AudioPlayback::ValidateClip(path);
                    dependencies.insert(path.lexically_relative(std::filesystem::weakly_canonical(root)));
                } catch (const std::exception& error) {
                    throw std::runtime_error(file.generic_u8string()+" entity "+e["Entity"].as<std::string>()+
                        " Audio Source / Clip "+clip.generic_u8string()+": "+error.what()+
                        ". Restore this file or choose another clip and save the scene.");
                }
            }
        }
        for(auto e:doc["Entities"]) if(auto n=e["SpriteRendererComponent"]) {
            auto source=ReadSpriteSource(n); if(auto t=std::get_if<TextureSpriteSource>(&source)) {
                auto path=Project::ResolveOwnedAsset(root,t->Texture);Texture2D::ReadImage(path);dependencies.insert(path.lexically_relative(std::filesystem::weakly_canonical(root)));
            }
        }
    }
    dependencies.insert(imported.Dependencies().begin(), imported.Dependencies().end());
    finishPhase("scene and prefab resource closure");
    if (progress)
        *progress << "AUDIT imported resources: meshes " << stats.MeshRequests << '/' << stats.MeshReads
                  << ", manifests " << stats.ManifestRequests << '/' << stats.ManifestReads
                  << ", geometry " << stats.GeometryRequests << '/' << stats.GeometryReads
                  << " (" << stats.GeometryBytes << " bytes hashed and decoded)"
                  << ", materials " << stats.MaterialRequests << '/' << stats.MaterialReads
                  << " (" << stats.DocumentBytes << " total document bytes)"
                  << ", image bindings " << stats.ImageRequests
                  << ", legacy decodes " << stats.LegacyDecodes << " (" << stats.LegacyFileBytes
                  << " input bytes, " << stats.LegacyDecodedBytes << " decoded bytes)"
                  << ", cooked descriptors " << stats.CookedReads << " (" << stats.CookedDescriptorBytes
                  << " descriptor bytes)" << std::endl;
    return {dependencies.begin(),dependencies.end()};
}
std::vector<std::filesystem::path> AuditSpriteAssets(const std::filesystem::path& root,
    const std::vector<std::filesystem::path>& files, std::set<std::string>* requiredScripts)
{
    return AuditSpriteAssets(root, files, requiredScripts, nullptr);
}
}
