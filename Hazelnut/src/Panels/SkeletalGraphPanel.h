#pragma once
#include <imgui.h>
#include "Hazel/Animation/SkeletalGraph.h"
#include "Hazel/Core/FileDocument.h"
#include "UI/AssetPicker.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "Hazel/Scene/Scene.h"
#include <map>
#include <set>
#include <optional>

namespace ax::NodeEditor { struct EditorContext; }

namespace Hazel
{
class SkeletalGraphPanel
{
public:
    void Open(const Ref<ProjectAssets> &assets, const std::filesystem::path &path);
    void Create(const Ref<ProjectAssets> &assets, const std::filesystem::path &path, const MeshAsset &mesh);
    void Close();
    void Save(const Ref<const MeshAsset> &mesh);
    void Render(const Ref<const MeshAsset> &mesh, SkeletalGraphPlayback *live, bool editable, const Scene::CharacterMotion* motion = nullptr,
                Scene* scene = nullptr, const Entity* rig = nullptr);
    void Tick(double timestep);
    bool ShowsSceneRig() const { return HasDocument() && m_Visible && (m_Tool == Tool::Rig || m_InspectReachNode || m_ShowFeet); }
    void DrawSceneRig(Scene& scene, Entity rig, const glm::mat4& viewProjection, glm::vec2 origin, glm::vec2 size) const;
    std::function<void(uint64_t)> SelectSceneControl;
    Ref<const MeshAsset> IsolatedRig() const;
    uint64_t PinnedActor() const { return m_PinnedActor; }
    bool UndoRedo(bool redo);
    bool HasDocument() const { return !m_Reference.empty(); }
    bool Dirty() const { return m_Dirty || m_LayoutDirty || m_MarkersDirty; }
    bool Focused() const { return m_Focused; }
    uint64_t Identity() const { return m_Identity; }
    const std::filesystem::path &Reference() const { return m_Reference; }
    std::string Name() const { return m_Reference.generic_u8string(); }
    std::string CopyDraftText() const { return WriteSkeletalGraph(m_Draft); }
    std::function<void()> RequestSave, RequestClose;
    std::function<void(uint64_t)> BindActor;
private:
    friend class EditorWorkflowSmoke;
    Ref<SkeletalGraphPlayback> BuildPreview(const MeshAsset &mesh);
    void Compile(const MeshAsset &mesh);
    enum class Tool { Selection, Inputs, Clips, Rig, Preview };
    Tool m_Tool = Tool::Selection;
    uint64_t m_PinnedActor = 0, m_OverrideActor = 0, m_AttemptedEpoch = 0;
    bool m_InspectReachNode = false, m_ShowFeet = false;
    bool m_NewInput = false;
    bool m_LayoutEdit = false;
    uint64_t m_ContentRevision = 0;
    std::optional<uint64_t> m_AttemptedRevision;
    Ref<const MeshAsset> m_AttemptedRig;
    SkeletalGraphState m_LibraryClip;
    std::string m_Rename;
    bool DrawClips(const Ref<const MeshAsset>& mesh, const Entity* rig);
    bool DrawInputs(SkeletalGraphPlayback* live, Scene* scene, const Entity* rig, bool editable);
    bool DrawTransition();
    bool DrawStateProperties();
    bool DrawController();
    bool PlaceBlendSample(const std::string& clip,const std::string& name,const std::filesystem::path& library,
                         std::optional<glm::vec2> position,int hit = -1);
    bool DrawSampleLibrary(const Ref<const MeshAsset>& mesh);
    void DrawPreview(const Ref<const MeshAsset>& mesh, Scene* scene, const Entity* rig, bool editable);
    void ValidateRevision(const Ref<const MeshAsset>& mesh);
    bool DrawPoseCanvas(const SkeletalGraphPlayback* evaluation, bool editable, const Ref<const MeshAsset>& mesh);
    std::string m_Scope, m_InspectNode;
    std::string ViewSettingsPath(const std::string& scope) const;
    std::string m_PoseViewFile, m_StateViewFile;
    std::string m_CanvasScope, m_DragInput, m_DragClipName;
    std::set<uintptr_t> m_PosePlaced;
    unsigned m_FitFrames = 0;
    bool m_StateMachine = false, m_FrameGraph = false, m_AddNode = false, m_Arrange = false;
    void ArrangePoseGraph(const PoseSubgraph& graph);
    std::shared_ptr<ax::NodeEditor::EditorContext> m_PoseCanvas;
    bool DrawStateCanvas(const SkeletalGraphPlayback *evaluation, bool editable);
    std::filesystem::path LayoutPath() const;
    std::optional<FileDocument> m_LayoutFile;
    void DrawCharacter(const Ref<const MeshAsset> &mesh, Scene* scene, const Entity* rig);
    void ConnectFinalReach(PoseSubgraph& graph, const std::string& id);
    void RemoveFinalReach(PoseSubgraph& graph, const std::string& id);
    void DrawLiveSelection(const SkeletalGraphPlayback& live, const Scene::CharacterMotion* motion);
    bool DrawFootInspector(const Ref<const MeshAsset>& mesh);
    bool DrawReachInspector(const Ref<const MeshAsset>& mesh, Scene* scene);
    void DrawReachOverlay(const ReachDiagnostics& reach, const glm::mat4& viewProjection, glm::vec2 origin, glm::vec2 size) const;
    void OpenClip(const Ref<const SkeletalAnimation>& clip, const SkeletalGraphState& state,
                  const std::filesystem::path& source);
    void SaveMarkers();
    void DrawClipMarkers(bool editable);
    void DrawTrajectory(const Ref<const SkeletalAnimation>& clip, const ClipRootMotion& root, double time);
    void RefreshCharacter(const Ref<const MeshAsset>& mesh);
    std::string RootLabel(const std::string& key) const;
    FileDocument m_File, m_MarkerFile;
    std::filesystem::path m_MarkerPath;
    ClipMarkerLibrary m_ClipMarkers;
    std::string m_MarkerClip;
    bool m_MarkersDirty = false;
    bool m_ShowReachOverlay = true, m_ShowSkeleton = false, m_ShowAttachments = false;
    int m_HighlightReach = -1;
    Ref<SkeletalLocalPose> m_ReachPreviewPose;
    Ref<ProjectAssets> m_Assets;
    std::filesystem::path m_Reference;
    uint64_t m_Identity = 0;
    SkeletalGraph m_Draft;
    struct Revision
    {
        SkeletalGraph Graph;
        std::map<std::string, glm::vec2> Positions;
        std::string State, Edge;
        uint64_t Number = 0, Content = 0;
    };
    Revision Snapshot() const;
    Revision m_Baseline;
    uint64_t m_Revision = 0, m_SavedRevision = 0, m_NextRevision = 0;
    std::vector<Revision> m_Undo, m_Redo;
    bool m_Moving = false;
    void InsertState(bool duplicate);
    bool RemoveState();
    bool DrawBlendSpace(SkeletalGraphState& state, SkeletalGraphPlayback* playback, bool editable, Scene* scene, const Entity* rig);
    int m_DragSample = -1;
    std::string m_SelectedSample;
    float m_BlendScale = 1;
    glm::vec2 m_BlendCenter{};
    bool m_BlendDragChanged = false, m_EditingBlend = false;
    PhysicsClock3D m_PreviewClock;
    Ref<SkeletalGraphPlayback> m_Preview;
    Ref<const SkeletalAnimation> m_PreviewRig;
    uint64_t m_PreviewEpoch = 0;
    Ref<const SkeletalAnimation> m_InspectedClip;
    std::filesystem::path m_InspectedSource;
    bool m_InspectedLoop = true;
    std::unique_ptr<SkeletalPlayback> m_ClipPreview, m_TrajectoryPreview;
    Ref<const SkeletalAnimation> m_TrajectoryClip;
    Ref<const MeshAsset> m_RootLabelMesh;
    std::map<std::string, std::string> m_RootLabels;
    ClipRootMotion m_TrajectoryRoot;
    std::vector<PlanarMotion> m_TrajectoryPoints;
    std::string m_TrajectoryError;
    ClipRootMotion m_InspectedRoot;
    Ref<Framebuffer> m_Target, m_Output;
    SceneRenderView m_View;
    Ref<const MeshAsset> m_RenderedMesh;
    std::vector<glm::mat4> m_RenderedPose;
    std::vector<SubmittedMesh> m_RenderedAttachments;
    std::map<uint64_t,std::filesystem::path> m_RenderedOverrides;
    glm::mat4 m_RenderedCamera{1};
    uint64_t m_RenderedEpoch = 0;
    std::string m_Error, m_ValidationDetail;
    AssetPickerState m_MeshClipPicker, m_StandaloneClipPicker, m_RigPicker;
    std::filesystem::path m_IsolatedRig;
    std::string m_ParameterID;
    int m_ParameterType = 0;
    char m_Filter[80]{};
    ImGuiTextFilter m_ParameterFilter;
    unsigned m_NewDestination = 0;
    void SeekPreview(int tick);
    void ReplayPreview(int tick, const SkeletalGraphPlayback& inputs);
    float m_PreviewSpeed = 0, m_PlaybackRate = 1;
    double m_PreviewSeconds = 0;
    glm::vec2 m_Orbit{.464f,.22f};
    float m_Zoom = 1;
    std::string m_SelectedState, m_SelectedEdge;
    unsigned StateIndex() const;
    int EdgeIndex() const;
    std::map<std::string, glm::vec2> m_StatePositions;
    std::shared_ptr<ax::NodeEditor::EditorContext> m_Canvas;
    std::map<char, std::map<std::string, uintptr_t, std::less<>>> m_CanvasIDs;
    std::set<uintptr_t> m_UsedCanvasIDs;
    glm::vec2 m_ContextPosition{};
    char m_NodeSearch[64]{};
    std::string m_DragClip;
    std::filesystem::path m_DragClipSource;
    uintptr_t m_InspectorFocus = 0;
    std::map<unsigned, std::vector<std::string>> m_ParallelInputs;
    std::set<std::string> m_ParallelEdges, m_ReturnEdges;
    std::set<unsigned> m_ReturnSources, m_ReturnTargets;
    void RefreshTransitionLanes();
    struct Clipboard
    {
        std::vector<SkeletalGraphState> States;
        std::vector<SkeletalGraphTransition> Edges;
        std::map<std::string,PoseSubgraph> Bodies;
        std::map<std::string,glm::vec2> Positions;
    } m_Clipboard;
    bool PasteStates();
    void CopySelection();
    std::set<uintptr_t> m_Placed;
    uintptr_t CanvasID(char kind, std::string_view id);
    void AddTransition(unsigned from, unsigned to);
    void FinishEdit();
    unsigned m_EditWidget = 0;
    bool m_EditPending = false;
    bool m_PreviewGrounded = true, m_PreviewRising = false;
    bool m_LayoutDirty = false;
    bool m_Visible = false;
    bool m_Grounded = false, m_Dirty = false, m_Playing = false, m_Focused = false;
};
}
