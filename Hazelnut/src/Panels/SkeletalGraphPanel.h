#pragma once
#include <imgui.h>
#include "FootMapping.h"
#include "BlendAuthoring.h"
#include "StateLanes.h"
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
std::string GraphStateLabel(const SkeletalGraph& graph, unsigned index);

class SkeletalGraphPanel
{
public:
    void Open(const Ref<ProjectAssets> &assets, const std::filesystem::path &path);
    void Create(const Ref<ProjectAssets> &assets, const std::filesystem::path &path, const MeshAsset &mesh);
    void Close();
    void OpenMachine();
    bool InMachine() const { return m_StateMachine; }
    enum class Member { Graph, Layout, Markers };
    bool Dirty(Member member) const;
    static const char* MemberName(Member member);
    std::filesystem::path MemberPath(Member member) const;
    void SaveCopy(Member member, const std::filesystem::path& target) const;
    std::string Save(const Ref<const MeshAsset> &mesh);
    void Render(Scene* scene, Entity selected, bool editable);
    Entity InspectActor(Scene* scene, Entity selected);
    void Tick(double timestep);
    bool ShowsSceneRig() const { return HasDocument() && m_Visible && (m_Tool == Tool::Rig || m_InspectReachNode || m_ShowFeet); }
    void DrawSceneRig(Scene& scene, Entity rig, const glm::mat4& viewProjection, glm::vec2 origin, glm::vec2 size) const;
    std::function<void(uint64_t)> SelectSceneControl;
    Ref<const MeshAsset> IsolatedRig() const;
    uint64_t PinnedActor() const { return m_PinnedActor; }
    bool UndoRedo(bool redo);
    bool PointerGesture() const { return RuleGesture() || m_Moving || m_DragSample>=0 || m_BlendDragChanged; }
    bool CanUndo() const { return HasDocument() && !HasRuleDraft() && !m_EditPending && !PointerGesture() && !m_Undo.empty(); }
    bool CanRedo() const { return HasDocument() && !HasRuleDraft() && !m_EditPending && !PointerGesture() && !m_Redo.empty(); }
    bool GestureActive() const { return m_EditPending || PointerGesture(); }
    void CancelGesture();
    void PrepareSave();
    bool HasDocument() const { return !m_Reference.empty(); }
    bool Dirty() const { return m_Dirty || m_LayoutDirty || m_MarkersDirty || HasRuleDraft(); }
    bool Focused() const { return m_Focused; }
    uint64_t Identity() const { return m_Identity; }
    const std::filesystem::path &Reference() const { return m_Reference; }
    std::string Name() const { return m_Reference.generic_u8string(); }
    std::string CopyDraftText() const { return WriteSkeletalGraph(m_Draft); }
    std::function<void()> RequestSave, RequestClose;
    std::function<void(const PublicationError&)> ReportConflict;
    std::function<void(uint64_t)> BindActor;
    std::function<void(const std::filesystem::path&)> RevealAsset;
private:
    friend class EditorWorkflowSmoke;
    Ref<SkeletalGraphPlayback> BuildPreview(const MeshAsset &mesh);
    void Compile(const MeshAsset &mesh);
    void AcceptPreview(const MeshAsset& mesh, Ref<SkeletalGraphPlayback> preview);
    enum class Tool { Selection, Inputs, Clips, Rig, Preview };
    Tool m_Tool = Tool::Selection;
    enum class EvaluationSource { None, Preview, Play };
    EvaluationSource m_Source = EvaluationSource::None;
    bool m_Paused = false, m_Runtime = false;
    uint64_t m_OwnerScene = 0, m_OwnerActor = 0, m_SavedContent = 0;
    uint32_t m_OwnerHandle = 0;
    std::filesystem::path m_OwnerBinding, m_OwnerMesh;
    ContentDigest m_SavedDigest{};
    SkeletalGraphPlayback* CurrentPreview() const;
    SkeletalGraphPlayback* ObservedPlay(Scene& scene, UUID actor, const MeshAsset& mesh) const;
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
    bool CanConnect(unsigned from,unsigned to) const;
    void BeginTransition(unsigned from,unsigned to);
    void SelectTransition(unsigned index);
    bool DeleteTransition(unsigned index);
    bool HasRuleDraft() const { return m_RuleDraft.has_value(); }
    bool HasRule() const { return HasRuleDraft() || EdgeIndex() >= 0; }
    void CancelRule();
    bool CommitRule();
    void DrawRuleLinks(unsigned source, bool editable = true);
    bool DrawRulePanel(const SkeletalGraphPlayback* playback, bool editable);
    std::string TransitionSummary(const SkeletalGraphTransition& edge) const;
    std::string RuleIssue(const SkeletalGraphTransition& edge) const;
    std::optional<SkeletalGraphTransition> m_RuleDraft;
    std::string m_RuleSource, m_RuleTarget, m_RulePriorEdge, m_RulePriorState;
    bool m_RuleAlways = false;
    float m_RuleHeight = 289;
    // View data, never serialized. Edits to incomplete connections live only in
    // m_RuleDraft. Each row still has exactly one typed condition.
    enum class RuleSocket { Input, Left, Result, Join, Transition };
    struct RulePort
    {
        int Row;
        RuleSocket Kind;
        ImVec2 Position;
    };
    struct RuleView
    {
        std::map<int, ImVec2> Offsets;
        int Selection = -1;
    };
    std::map<std::string, RuleView> m_RuleViews;
    RuleView m_RewireView;
    std::optional<RuleSocket> m_RuleOrigin;
    std::vector<RulePort> m_RulePorts;
    std::optional<RulePort> m_RuleWire;
    int m_RuleMove = -1, m_RuleContext = -1;
    ImVec2 m_RuleMoveStart{};
    bool m_ReplaceRule = false;
    enum { MissingInput = 1, MissingResult = 2 };
    std::map<int, unsigned> m_LooseTests;
    ImGuiTextFilter m_TestFilter;
    bool DrawRuleDetails(bool editable);
    void EditRuleConnections(const SkeletalGraphTransition& edge);
    bool RuleGesture() const { return m_RuleWire.has_value() || m_RuleMove>=0; }
    void CancelRuleGesture();
    void RequestBlendCreation(const std::string& primary, const std::string& second, std::optional<glm::vec2> at = {})
    {
        m_BlendPair = {primary, second};
        RequestBlendCreation(at);
    }
    std::pair<std::string, std::string> m_BlendPair;
    bool DrawSampleDetails(const Ref<const MeshAsset>& mesh, bool editable);
    bool DrawSampleChoices(const MeshAsset* mesh, int replace, std::optional<glm::vec2> position);
    int m_SampleContext = -1;
    double m_ContextAxis = 0, m_AxisStart = 0, m_AxisTick = 1;
    uint64_t m_ContextBlendRevision = 0, m_ContextBlendDocument = 0;
    std::string m_ContextBlendState;
    ImGuiTextFilter m_SampleFilter;
    std::string BlendAxisLabel(const SkeletalGraphState& state, const char* key, const std::string& legacy,
                               std::string& binding) const;
    std::pair<std::string,std::string> m_ClipPair;
    float m_RailWidth = 218;
    bool m_ShowClips = true, m_ShowParameters = true;
    bool DrawStateProperties();
    bool DrawBlendCreation(const Ref<const MeshAsset>& mesh,bool editable);
    void RequestBlendCreation(std::optional<glm::vec2> at = {}) { m_AskBlend=true; m_BlendLocation=at; }
    std::optional<glm::vec2> m_BlendLocation;
    bool m_AskBlend = false;
    BlendAuthoring::Review m_BlendReview;
    std::string m_BlendProblem;
    bool DrawLinearAxis(SkeletalGraphState& state,SkeletalGraphPlayback* playback,bool editable,Scene* scene,
                        const Entity* rig,const std::string& title,const std::string& input);
    bool DrawController();
    bool PlaceBlendSample(const std::string& clip,const std::string& name,const std::filesystem::path& library,
                         std::optional<glm::vec2> position,int hit = -1);
    bool DrawSampleLibrary(const Ref<const MeshAsset>& mesh);
    void DrawPreview(const Ref<const MeshAsset>& mesh, Scene* scene, const Entity* rig, bool editable);
    void ValidateRevision(const Ref<const MeshAsset>& mesh);
    bool DrawPoseCanvas(const SkeletalGraphPlayback* evaluation, bool editable, const Ref<const MeshAsset>& mesh);
    std::string m_Scope, m_InspectNode;
    std::string ViewSettingsPath(const std::string& scope) const;
    struct PoseView
    {
        std::string File, Selection;
        std::shared_ptr<ax::NodeEditor::EditorContext> Canvas;
    };
    std::map<std::string,PoseView> m_PoseViews;
    std::string m_StateViewFile;
    void NormalizeScope();
    void OpenRoot();
    void OpenState(unsigned index);
    void OpenBlend(unsigned index);
    void GoBack();
    void OpenSelection();
    bool StartMachine(const MeshAsset& mesh);
    bool DrawDetails(const Ref<const MeshAsset>& mesh, SkeletalGraphPlayback* live, bool editable,
                     const Scene::CharacterMotion* motion, Scene* scene, const Entity* rig);
    bool m_StateHintFits = false;
    void DrawSources(const MeshAsset* mesh, bool editable, const SkeletalGraphPlayback* sample);
    ImGuiTextFilter m_SourceFilter;
    bool m_Sources = true;
    bool m_Details = false;
    bool m_ShortRail = false;
    ImGuiTextFilter m_PoseSearch;
    struct DragPort
    {
        std::string Node, Key;
        PoseType Type;
        bool Output;
    };
    std::optional<DragPort> m_FromPort;
    std::string m_CanvasScope, m_DragInput, m_DragClipName;
    std::set<uintptr_t> m_PosePlaced;
    unsigned m_FitFrames = 0;
    bool m_StateMachine = false, m_FrameGraph = false, m_AddNode = false, m_Arrange = false;
    void ArrangePoseGraph(const PoseSubgraph& graph);
    std::shared_ptr<ax::NodeEditor::EditorContext> m_PoseCanvas;
    // Views into one inspected evaluation, consumed within the current draw.
    struct MachineActivity
    {
        const SkeletalGraphState* Source = nullptr;
        const SkeletalGraphState* Destination = nullptr;
        std::string_view Transition;
        float Progress = 0;
        float Contribution(std::string_view id) const
        {
            if (Source && Source->ID==id) return 1.f-Progress;
            return Destination && Destination->ID==id ? Progress : 0.f;
        }
    };
    static MachineActivity InspectMachine(const SkeletalGraph& graph, const SkeletalGraphPlayback::Evaluation& evaluation);
    void DrawPath(bool editable, const MachineActivity& activity);
    bool DrawStateCanvas(const MachineActivity& activity, bool editable);
    std::filesystem::path LayoutPath() const;
    std::optional<FileDocument> m_LayoutFile;
    void DrawCharacter(const Ref<const MeshAsset> &mesh, Scene* scene, const Entity* rig);
    void ConnectFinalReach(PoseSubgraph& graph, const std::string& id);
    void RemoveFinalReach(PoseSubgraph& graph, const std::string& id);
    void DrawLiveSelection(const SkeletalGraphPlayback& live, const Scene::CharacterMotion* motion);
    bool DrawFootInspector(const Ref<const MeshAsset>& mesh, PoseNode& node);
    std::optional<FootMapping> m_Mapping;
    Ref<const MeshAsset> m_MappingMesh;
    uint64_t m_MappingEpoch = 0, m_MappingActor = 0;
    void BeginFootMapping(const Ref<const MeshAsset>& mesh);
    bool ApplyFootMapping(const Ref<const MeshAsset>& mesh);
    void CancelFootMapping();
    bool AddOrRevealFeet();
    bool m_RevealNode = false;
    bool ConnectPose(PoseSubgraph& graph, const std::string& source, const std::string& destination, const std::string& port);
    bool DrawPoseConnections(PoseSubgraph& graph, const PoseNode& node);
    void SelectPoseNode(PoseSubgraph& graph);
    std::string PoseLabel(const PoseSubgraph& graph, const PoseNode& node) const;
    bool DrawReachInspector(const Ref<const MeshAsset>& mesh, Scene* scene);
    void DrawReachOverlay(const ReachDiagnostics& reach, const glm::mat4& viewProjection, glm::vec2 origin, glm::vec2 size) const;
    void OpenClip(const Ref<const SkeletalAnimation>& clip, const SkeletalGraphState& state,
                  const std::filesystem::path& source);
    std::string MarkerText() const;
    std::string LayoutText() const;
    void SaveLayout();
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
        std::string State, Edge, Sample;
        uint64_t Layout = 0, Content = 0;
    };
    Revision Snapshot() const;
    Revision m_Baseline;
    uint64_t m_LayoutRevision = 0, m_SavedLayout = 0, m_NextRevision = 0;
    std::vector<Revision> m_Undo, m_Redo;
    bool m_Moving = false, m_WaitForRelease = false;
    void InsertState(bool duplicate);
    bool RemoveState();
    bool DrawBlendSpace(SkeletalGraphState& state, SkeletalGraphPlayback* playback, bool editable, Scene* scene, const Entity* rig);
    int m_DragSample = -1;
    std::string m_SelectedSample;
    double m_AxisLow = 0, m_AxisHigh = 1, m_AxisOffset = 0;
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
    ImGuiTextFilter m_NodeSearch;
    std::string m_DragClip;
    std::filesystem::path m_DragClipSource;
    uintptr_t m_InspectorFocus = 0;
    StateLanes m_StateMap;
    int m_HoveredTransition = -1;
    std::string m_ArrowSource, m_ContextState;
    bool DropStateClip(glm::vec2 position, int replace = -1);
    bool StateMenu(bool editable, int hoveredState, ImVec2 mouse);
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
    void FinishEdit();
    unsigned m_EditWidget = 0;
    bool m_EditPending = false;
    bool m_PreviewGrounded = true, m_PreviewRising = false;
    bool m_LayoutDirty = false;
    bool m_Visible = false;
    bool m_Grounded = false, m_Dirty = false, m_Playing = false, m_Focused = false;
};
}
