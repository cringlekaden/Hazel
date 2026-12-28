#include "hzpch.h"
#include "SpriteSheetDocument.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Core/FileDocument.h"
#include <tuple>
namespace Hazel {
namespace {
bool SameSheet(const SpriteSheetDefinition& a, const SpriteSheetDefinition& b) {
    auto sampling = [](const TextureSpecification& s) {
        return std::tie(s.Width, s.Height, s.Format, s.Encoding, s.GenerateMips,
                        s.MinFilter, s.MagFilter, s.WrapS, s.WrapT);
    };
    auto sameRegion = [](const SpriteRegion& x, const SpriteRegion& y) {
        return x.ID == y.ID && x.Name == y.Name && x.Rect == y.Rect && x.Pivot == y.Pivot;
    };
    auto sameClip = [](const SpriteClip& x, const SpriteClip& y) {
        return x.ID == y.ID && x.Name == y.Name && x.Loop == y.Loop &&
            std::equal(x.Frames.begin(), x.Frames.end(), y.Frames.begin(), y.Frames.end(),
                       [](const SpriteFrame& f, const SpriteFrame& g) {
                           return f.Region == g.Region && f.Duration == g.Duration;
                       });
    };
    return a.Texture == b.Texture && sampling(a.Sampling) == sampling(b.Sampling) &&
        a.RetiredRegionIDs == b.RetiredRegionIDs && a.RetiredClipIDs == b.RetiredClipIDs &&
        std::equal(a.Regions.begin(), a.Regions.end(), b.Regions.begin(), b.Regions.end(), sameRegion) &&
        std::equal(a.Clips.begin(), a.Clips.end(), b.Clips.begin(), b.Clips.end(), sameClip);
}
size_t SheetBytes(const SpriteSheetDefinition& sheet) {
    size_t bytes = sizeof(sheet) + sheet.Texture.native().size() * sizeof(std::filesystem::path::value_type)
        + sheet.Regions.capacity() * sizeof(SpriteRegion) + sheet.Clips.capacity() * sizeof(SpriteClip)
        + (sheet.RetiredRegionIDs.capacity() + sheet.RetiredClipIDs.capacity()) * sizeof(SpriteID);
    for (const auto& region : sheet.Regions) bytes += region.Name.capacity();
    for (const auto& clip : sheet.Clips) bytes += clip.Name.capacity() + clip.Frames.capacity() * sizeof(SpriteFrame);
    return bytes;
}
}
void SpriteSheetDocument::ResetHistory() {
    m_History.clear();
    m_Cursor = m_HistoryBytes = 0;
    m_Saved = m_Checkpoint = m_Draft;
    m_Dirty = false;
}
void SpriteSheetDocument::Changed() {
    if (SameSheet(m_Draft, m_Checkpoint)) return;
    auto next = m_Draft;
    auto bytes = SheetBytes(m_Checkpoint);
    auto entry = m_History.emplace(m_History.begin() + m_Cursor);
    *entry = {std::move(m_Checkpoint), bytes};
    ++m_Cursor;
    while (m_History.size() > m_Cursor) {
        m_HistoryBytes -= m_History.back().Bytes;
        m_History.pop_back();
    }
    m_HistoryBytes += bytes;
    m_Checkpoint = std::move(next);
    m_Dirty = !SameSheet(m_Draft, m_Saved);
    while (m_History.size() > 100 || m_HistoryBytes > 16 * 1024 * 1024) {
        m_HistoryBytes -= m_History.front().Bytes;
        m_History.pop_front();
        --m_Cursor;
    }
}
bool SpriteSheetDocument::UndoRedo(bool redo) {
    if (redo ? !CanRedo() : !CanUndo()) return false;
    const auto index = redo ? m_Cursor : m_Cursor - 1;
    auto& entry = m_History[index];
    auto draft = entry.Value;
    const auto bytes = SheetBytes(m_Checkpoint);
    m_HistoryBytes = m_HistoryBytes - entry.Bytes + bytes;
    std::swap(entry.Value, m_Checkpoint);
    entry.Bytes = bytes;
    m_Draft = std::move(draft);
    m_Cursor = redo ? index + 1 : index;
    m_Dirty = !SameSheet(m_Draft, m_Saved);
    // If a large edit moved a larger snapshot into the redo side, retire the
    // farthest redo entries first, then the oldest undo entries.
    while (m_HistoryBytes > 16 * 1024 * 1024) {
        if (m_History.size() > m_Cursor) {
            m_HistoryBytes -= m_History.back().Bytes;
            m_History.pop_back();
        } else {
            m_HistoryBytes -= m_History.front().Bytes;
            m_History.pop_front();
            --m_Cursor;
        }
    }
    return true;
}
void SpriteSheetDocument::Open(const std::filesystem::path& reference) {
    FileDocument file;file.Open(Project::ResolveOwnedAsset(m_Assets->Root(),reference));
    bool defaults=false;auto candidate=ReadSpriteSheetText(file.Original(),&defaults);file.Check();
    if(defaults)file.PreserveOriginal();
    m_Draft=std::move(candidate);m_Reference=reference;m_File=std::move(file);ResetHistory();
}
void SpriteSheetDocument::Create(const std::filesystem::path& texture,const std::filesystem::path& destination) {
    SpriteSheetDefinition candidate;candidate.Texture=texture;
    auto image=Texture2D::ReadImage(Project::ResolveOwnedAsset(m_Assets->Root(),texture),candidate.Sampling.Format);
    candidate.Sampling.Width=image.Width;candidate.Sampling.Height=image.Height;
    SaveSpriteSheet(m_Assets->Root(),destination,candidate,WriteMode::CreateNew);
    FileDocument file;file.Open(Project::ResolveOwnedAsset(m_Assets->Root(),destination));
    if(file.Original()!=WriteSpriteSheetText(candidate))throw std::runtime_error("Created sheet changed externally; previous draft retained. Open the created file explicitly.");
    m_Draft=std::move(candidate);m_Reference=destination;m_File=std::move(file);ResetHistory();m_Assets->Reload(destination);
}
void SpriteSheetDocument::Save(const std::filesystem::path& recoveryRoot) {
    m_File.Check();
    const auto text=ValidateSpriteSheetSave(m_Assets->Root(),m_Reference,m_Draft);
    Changed();
    auto saved = m_Draft;
    m_File.Save(text,recoveryRoot);
    m_Saved = std::move(saved);
    m_Dirty = !SameSheet(m_Draft, m_Saved);
    m_Assets->Reload(m_Reference);
}
void SpriteSheetDocument::Discard() {Open(m_Reference);}
void SpriteSheetDocument::SelectTexture(const std::filesystem::path& texture) {
    auto image=Texture2D::ReadImage(Project::ResolveOwnedAsset(m_Assets->Root(),texture),m_Draft.Sampling.Format);
    m_Draft.Texture=texture;m_Draft.Sampling.Width=image.Width;m_Draft.Sampling.Height=image.Height;Changed();
}
void SpriteSheetDocument::DeleteRegion(SpriteID id) {
    m_Draft.Region(id);m_Draft.RetiredRegionIDs.push_back(id);
    m_Draft.Regions.erase(std::remove_if(m_Draft.Regions.begin(),m_Draft.Regions.end(),[id](auto& r){return r.ID==id;}),m_Draft.Regions.end());Changed();
}
void SpriteSheetDocument::DeleteClip(SpriteID id) {
    m_Draft.Clip(id);m_Draft.RetiredClipIDs.push_back(id);
    m_Draft.Clips.erase(std::remove_if(m_Draft.Clips.begin(),m_Draft.Clips.end(),[id](auto& c){return c.ID==id;}),m_Draft.Clips.end());Changed();
}
const SpriteClip& SpriteSheetDocument::PreviewClip(SpriteID id) const {
    const auto& clip=m_Draft.Clip(id);SpritePlayback::Duration(clip);
    for(auto frame:clip.Frames){const auto& region=m_Draft.Region(frame.Region);SpriteUV(region.Rect,m_Draft.Sampling.Width,m_Draft.Sampling.Height);SpriteCorners(region.Pivot);}
    return clip;
}
std::vector<std::string> SpriteSheetDocument::References(SpriteID id,bool clip) const {
    std::vector<std::filesystem::path> files;
    for(auto& entry:std::filesystem::recursive_directory_iterator(m_Assets->Root())) {
        if(entry.is_regular_file() && (entry.path().extension()==".hazel" || entry.path().extension()==".hprefab" || (clip && entry.path().extension()==".hsgraph"))) files.push_back(entry.path().lexically_relative(m_Assets->Root()));
    }
    std::vector<std::string> uses;
    for(auto& use:FindSpriteAssetUses(m_Assets->Root(),files)) {
        const auto& sheet=clip?use.Animation.Sheet:use.Sprite.Sheet;
        auto usedID=clip?use.Animation.Clip:use.Sprite.Region;
        if(usedID==id && Project::ResolveOwnedAsset(m_Assets->Root(),sheet)==Project::ResolveOwnedAsset(m_Assets->Root(),m_Reference)) uses.push_back(use.Location);
    }
    if(!clip) for(auto& c:m_Draft.Clips) for(auto& f:c.Frames) if(f.Region==id) {uses.push_back("Clip '"+c.Name+"'");break;}
    return uses;
}
}
