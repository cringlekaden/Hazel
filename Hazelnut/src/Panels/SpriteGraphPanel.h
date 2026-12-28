#pragma once

#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Core/FileDocument.h"
#include <functional>
#include <optional>

namespace Hazel
{
class EditorWorkflowSmoke;

class SpriteGraphPanel
{
public:
    struct RunningSample
    {
        std::string EntityName;
        SpriteID State = 0;
        Ref<const ResolvedClip> Clip;
        size_t Frame = 0;
    };

    void Bind(Ref<ProjectAssets> assets);
    void Open(const std::filesystem::path& path);
    void Create(const std::filesystem::path& path);
    void BeginCreate(const std::filesystem::path& folder);
    void Close();
    void Show() { m_Visible = true; }
    void Save();
    void Tick(double timestep);
    void Render(bool editable, bool canSave, const std::string& target,
                const std::optional<RunningSample>& running);
    bool UndoRedo(bool redo);
    bool GestureActive() const { return m_Gesture || m_ConnectionFrom; }
    void CancelGesture();

    bool HasDocument() const { return m_Identity != 0; }
    bool Dirty() const { return m_Dirty; }
    bool Visible() const { return m_Visible; }
    bool Focused() const { return m_Focused; }
    bool CanUndo() const { return !m_Undo.empty(); }
    bool CanRedo() const { return !m_Redo.empty(); }
    uint64_t Identity() const { return m_Identity; }
    std::string Name() const { return m_Reference.generic_u8string(); }
    const std::filesystem::path& Reference() const { return m_Reference; }
    const std::string& ReadOnlyReason() const { return m_ReadOnly; }
    std::string CopyDraftText() const;

    std::function<void()> RequestClose, RequestSave;
    std::function<void(const std::filesystem::path&)> RequestCreate, Assign, OpenAsset;
    std::function<void(const std::string&)> ReportError;

private:
    friend class EditorWorkflowSmoke;
    struct Draft
    {
        SpriteStateGraph Graph;
        SpriteGraphLayout Layout;
    };
    struct ClipChoice
    {
        AnimationReference Reference;
        std::string Name;
    };
    struct ClipResult
    {
        Ref<const ResolvedClip> Clip;
        std::string Error;
    };

    void Commit(Draft before, bool evaluationChanged);
    void UpdateDirty();
    void RefreshAssets();
    const ClipResult& Resolve(const AnimationReference& reference);
    void RefreshPreview();
    void ResetPreview();
    void AddState(const ClipChoice& choice);
    void Connect(SpriteID from, SpriteID to);
    void DeleteSelection();
    void Canvas(float height, bool editable, SpriteID active);
    void Palette(bool editable, float height);
    void Inspector(bool editable);
    void Preview(const std::optional<RunningSample>& running);
    void DrawCreationDialog(bool editable);
    void FrameSelection(glm::vec2 canvasSize);
    void FitGraph();
    std::vector<SpriteGraphIssue> Diagnostics();
    glm::vec2 Position(SpriteID id) const;

    Ref<ProjectAssets> m_Assets;
    FileDocument m_File;
    Draft m_Draft;
    std::string m_Saved, m_ReadOnly, m_Error, m_Search, m_CreateName;
    std::filesystem::path m_Reference, m_CreateFolder;
    uint64_t m_Identity = 0, m_AssetEpoch = 0;
    std::vector<Draft> m_Undo, m_Redo;
    std::vector<ClipChoice> m_Choices;
    std::map<std::pair<std::filesystem::path, SpriteID>, ClipResult> m_Clips;
    std::optional<Draft> m_Gesture;
    std::optional<SpriteID> m_ConnectionFrom;
    SpriteID m_Selection = 0;
    glm::vec2 m_CanvasSize{0}, m_CanvasTop{0};
    float m_CanvasUIScale = 1;
    SpriteGraphInstance m_Preview;
    SpritePlayback m_Playback;
    bool m_PreviewValid = false, m_RecheckPreview = true;
    bool m_Visible = false, m_Focused = false, m_Dirty = false;
    bool m_CreateRequested = false, m_ReplaceClip = false, m_Panning = false;
};
}
