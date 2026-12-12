#pragma once
#include "ProjectAssets.h"
#include "Hazel/Core/FileDocument.h"
#include <deque>
namespace Hazel {
// One native authoring document. UI interactions/selection never enter persisted metadata.
class SpriteSheetDocument {
public:
    explicit SpriteSheetDocument(Ref<ProjectAssets> assets):m_Assets(std::move(assets)) {}
    void Open(const std::filesystem::path& reference);
    void Create(const std::filesystem::path& texture,const std::filesystem::path& destination);
    void Save(const std::filesystem::path& recoveryRoot = {});
    void Discard();
    void SelectTexture(const std::filesystem::path& texture);
    void DeleteRegion(SpriteID id);
    void DeleteClip(SpriteID id);
    std::vector<std::string> References(SpriteID id,bool clip=false) const;
    const SpriteClip& PreviewClip(SpriteID id) const;
    SpriteSheetDefinition& Draft() {return m_Draft;}
    const SpriteSheetDefinition& Draft() const {return m_Draft;}
    void Changed();
    bool CanUndo() const {return m_Cursor > 0;}
    bool CanRedo() const {return m_Cursor < m_History.size();}
    bool UndoRedo(bool redo);
    bool Dirty() const {return m_Dirty;}
    const FileDocument& File() const {return m_File;}
    const std::filesystem::path& Reference() const {return m_Reference;}
    Ref<ProjectAssets> Assets() const {return m_Assets;}
private:
    Ref<ProjectAssets> m_Assets;
    struct Snapshot {
        SpriteSheetDefinition Value;
        size_t Bytes = 0;
    };
    void ResetHistory();
    SpriteSheetDefinition m_Draft, m_Saved, m_Checkpoint;
    std::deque<Snapshot> m_History;
    size_t m_Cursor = 0, m_HistoryBytes = 0;
    std::filesystem::path m_Reference;
    FileDocument m_File;
    bool m_Dirty=false;
};
}
