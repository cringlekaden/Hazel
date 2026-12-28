#pragma once
#include "Authoring/EditorActions.h"
#include "Hazel/Assets/SpriteSheetDocument.h"
#include <functional>
namespace Hazel
{
class SpriteSheetPanel
{
    friend class EditorWorkflowSmoke;

  public:
    void Bind(const Ref<ProjectAssets> &assets);
    bool Open(const std::filesystem::path &path);
    // Request guarded replacement without clearing the current draft or recovery information.
    void RequestRetryOpen();
    void BeginCreate(const std::filesystem::path &texture);
    void BeginImport(const std::filesystem::path& folder = "Textures", bool sheet = true,
                     const std::filesystem::path& replace = {}, const std::filesystem::path& input = {});
    void Render(bool editable);
    void Tick(double timestep);
    bool Dirty() const
    {
        return m_Document && m_Document->Dirty();
    }
    bool Save();
    bool CanUndo() const {return m_Document && !m_Gesture && m_Document->CanUndo();}
    bool CanRedo() const {return m_Document && !m_Gesture && m_Document->CanRedo();}
    bool UndoRedo(bool redo);
    bool GestureActive() const { return m_Gesture != 0; }
    void CancelGesture() {m_Gesture = 0;}
    bool Discard();
    bool Focused() const
    {
        return m_Open && m_Focused;
    }
    bool HasDocument() const
    {
        return bool(m_Document);
    }
    uint64_t Identity() const
    {
        return m_Identity;
    }
    std::string Name() const
    {
        return m_Document ? m_Document->Reference().generic_u8string() : "No sheet";
    }
    const FileDocument* File() const {return m_Document?&m_Document->File():nullptr;}
    std::string CopyDraftText() const { if(!m_Document)throw std::runtime_error("No sheet document");return WriteSpriteSheetText(m_Document->Draft()); }
    bool Visible() const
    {
        return m_Open;
    }
    void Show()
    {
        if (m_Document)
            m_Open = true;
    }
    void Close();
    SpriteID SelectedRegion() const {return m_Selected;}
    SpriteID SelectedClip() const {return m_SelectedClip;}
    void RestoreSelection(SpriteID region,SpriteID clip,bool visible) {
        if(!m_Document)return;
        m_Selected=0;m_SelectedClip=0;m_SelectedFrame=0;
        for(const auto& r:m_Document->Draft().Regions)if(r.ID==region)m_Selected=region;
        for(const auto& c:m_Document->Draft().Clips)if(c.ID==clip)m_SelectedClip=clip;
        m_Open=visible;m_Playback.Reset();
        SelectDefaults();
    }
    std::function<ActionAvailability(EditorAction)> Availability;
    std::function<SceneTarget()> CaptureTarget;
    std::function<std::string(SceneTarget)> TargetName;
    std::function<bool(SpriteReference, SceneTarget)> AssignSprite;
    std::function<bool(AnimationReference, SceneTarget)> AssignClip;
    std::function<void()> RequestClose;
    std::function<bool(const std::filesystem::path&,const std::filesystem::path&,
                       const std::string&,const std::string&)> ImportImage;
    std::function<void()> CancelImage, OpenImageOperation;
    std::function<std::string()> ImageStatus;
    void FinishImageImport(bool success,const std::string& diagnostic);
    std::function<void()> AssetsChanged;
    std::function<void(const std::filesystem::path&)> RevealPublished;
    std::function<void(std::function<bool()>)> ReplaceDocument;
    std::function<bool()> GuardPending;
    std::function<void(const std::string &)> ReportError;

  private:
    void Canvas(bool editable, float height);
    void SelectDefaults();
    void SelectFrame(const SpriteClip &clip, size_t frame);
    void MoveFrame(SpriteClip &clip, size_t from, size_t to);
    void Filmstrip(SpriteClip &clip, bool editable);
    void Transport(const SpriteClip &clip, bool playable, const char *reason);
    void DeleteItem(SpriteID id, bool clip);
    void Regions(bool editable);
    void Clips(bool editable);
    void Sampling();
    void Grid();
    void FileControls(bool editable);
    void Rename(SpriteID id, bool clip, const std::string &name);
    void StartImageImport();
    void PreviewTexture();
    void Fail(const std::exception &);
    bool CanEdit() const;
    ActionAvailability RetryOpenAvailability() const;
    bool Assign(bool clip, SpriteID id);
    bool Assign(bool clip, SpriteID id, SceneTarget target);
    void Assignment(bool editable);
    Scope<SpriteSheetDocument> m_Document;
    Ref<ProjectAssets> m_Assets;
    Ref<Texture2D> m_Texture;
    uint64_t m_PreviewEpoch = 0;
    std::string m_Error, m_TextureError, m_AssignedTo, m_CreateTexture, m_CreateDestination;
    std::string m_RegionSearch, m_ClipSearch;
    bool m_ImagePending=false,m_FinishImage=false,m_ExistingImage=false;
    std::string m_ReplaceHash, m_SourceHash;
    std::string m_ImportSource, m_ImportDestination;
    std::filesystem::path m_RecoveryPath;
    std::string m_RecoveryError;
    bool m_Recovery = false;
    bool m_Import = false;
    bool m_ImportCreateSheet = true, m_Imported = false;
    bool m_ResumeImport = false, m_ResumeCreate = false;
    uint64_t m_Identity = 0;
    size_t m_SelectedFrame = 0;
    bool m_RevealFrame = false;
    bool m_Open = false, m_Focused = false, m_Create = false, m_PreviewStale = true;
    SpriteID m_Selected = 0, m_SelectedClip = 0, m_DeleteID = 0;
    bool m_DeleteClip = false, m_DeleteRequested = false;
    std::vector<std::string> m_DeleteUses;
    GridSliceOptions m_Grid;
    std::vector<SpriteRegion> m_GridPreview;
    SpritePlayback m_Playback;
    float m_Zoom = 1;
    bool m_Fit = true;
    glm::vec2 m_Pan{}, m_DragStart{};
    PixelRect m_Original, m_GestureRect;
    glm::vec2 m_GesturePivot{};
    enum class Tool
    {
        Select,
        Create
    };
    Tool m_Tool = Tool::Select;
    int m_Gesture = 0; // 1 create, 2 move, 3 bottom-right resize, 4 pivot
    bool m_PivotTool = false;
};
} // namespace Hazel
