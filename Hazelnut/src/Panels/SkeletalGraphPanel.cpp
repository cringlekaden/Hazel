#include "UI/PreviewPass.h"
#include "SkeletalGraphPanel.h"
#include "GraphUI.h"
#include "FootContactUI.h"
#include "UI/PropertyUI.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Scene/Entity.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Core/UUID.h"
#include "Hazel/ImGui/ImGuiLayer.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Renderer/Resources/Framebuffer.h"
#include <imgui_node_editor.h>
#include "Hazel/Debug/Instrumentor.h"
#include <iomanip>
#include <limits>
#include <imgui.h>
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>
#include <glm/gtc/matrix_transform.hpp>
#include <sstream>
#include <cmath>
#include <yaml-cpp/yaml.h>

namespace Hazel
{
namespace
{
constexpr size_t MaxLayoutBytes = 256 * 1024;
std::filesystem::path LocalLayout(const ProjectAssets& assets, const std::filesystem::path& reference)
{
    return Resources::Get().UserData / "skeletal-graph-layouts" /
        AssetHash(assets.Root().generic_u8string() + "\n" + reference.generic_u8string());
}
std::filesystem::path LayoutFor(const ProjectAssets& assets, const std::filesystem::path& reference)
{
    if (auto project = Project::GetActive(); project && std::filesystem::equivalent(project->GetAssetRoot(),assets.Root()))
        return Project::ResolveOwnedAsset(Project::GetProjectDirectory(),
            std::filesystem::path("Editor/AnimationLayouts") / (reference.generic_u8string()+".layout"));
    return LocalLayout(assets,reference);
}
std::map<std::string,glm::vec2> ReadStatePositions(const FileDocument& file, const SkeletalGraph& graph)
{
    if (file.Original().size() > MaxLayoutBytes) throw std::runtime_error("Graph layout exceeds 256 KiB");
    std::istringstream in(file.Original());
    in.imbue(std::locale::classic());
    std::map<std::string,glm::vec2> result;
    const auto invalid = [&]{return std::runtime_error("Invalid graph layout in " + file.Path().generic_u8string());};
    int version = 0;
    if (!(in >> version) || version < 1 || version > 4) throw invalid();
    auto position = [&] {
        glm::vec2 p;
        if (!(in >> p.x >> p.y) || !std::isfinite(p.x) || !std::isfinite(p.y)) throw invalid();
        return p;
    };
    if (version == 4)
    {
        while ((in >> std::ws).peek() != std::char_traits<char>::eof())
        {
            std::string id;
            if (!(in >> std::quoted(id)) || id.empty() || !result.emplace(id,position()).second) throw invalid();
        }
    }
    else
    {
        const size_t count = version == 1 ? 3 : version == 2 ? 6 : 8;
        for (size_t i = 0; i < count; ++i)
        {
            auto p = position();
            if (i < graph.States.size()) result.emplace(graph.States[i].ID,p*glm::vec2(800,550));
        }
        if ((in >> std::ws).peek() != std::char_traits<char>::eof()) throw invalid();
    }
    return result;
}
}
std::string SkeletalGraphPanel::ViewSettingsPath(const std::string& scope) const
{
    const auto base=LocalLayout(*m_Assets,m_Reference);
    std::error_code error;
    std::filesystem::create_directories(base.parent_path(),error);
    return error ? std::string{} : base.string()+"-"+AssetHash(scope)+".view";
}
std::filesystem::path SkeletalGraphPanel::LayoutPath() const { return LayoutFor(*m_Assets,m_Reference); }
void SkeletalGraphPanel::Open(const Ref<ProjectAssets> &assets, const std::filesystem::path &path)
{
    const auto reference = path.is_absolute() ? path.lexically_relative(assets->Root()) : path;
    AssetPath(reference, ".hskgraph");
    FileDocument file;
    file.Open(Project::ResolveOwnedAsset(assets->Root(), reference));
    auto graph = ReadAnimationPoseGraph(file.Path(), reference);
    std::optional<FileDocument> layout;
    std::map<std::string,glm::vec2> positions;
    const auto projectLayout = LayoutFor(*assets,reference);
    const bool shared = std::filesystem::exists(projectLayout);
    const auto source = shared ? projectLayout : LocalLayout(*assets,reference);
    if (std::filesystem::exists(source))
    {
        layout.emplace().Open(source);
        positions = ReadStatePositions(*layout,graph);
        if (!shared) layout.reset();
    }
    Close();
    m_Draft = std::move(graph);
    m_SavedDigest = m_Draft.SourceDigest;
    m_Tool = m_Draft.Parameters.empty() ? Tool::Clips : Tool::Inputs;
    m_SelectedState = m_Draft.States.empty() ? std::string{} : m_Draft.States[m_Draft.Entry].ID;
    const auto speed = std::find_if(m_Draft.Parameters.begin(), m_Draft.Parameters.end(), [](const auto& p){ return p.ID == "Speed"; });
    m_PreviewSpeed = speed == m_Draft.Parameters.end() ? 0.f : float(speed->Default);
    m_File = std::move(file);
    m_Assets = assets;
    m_Reference = reference;
    m_Identity = UUID();
    m_LayoutFile = std::move(layout);
    m_StatePositions = std::move(positions);
    RefreshTransitionLanes();
    m_Baseline = Snapshot();
}
void SkeletalGraphPanel::Create(const Ref<ProjectAssets> &assets, const std::filesystem::path &path, const MeshAsset &mesh)
{
    AssetPath(path, ".hskgraph");
    if (mesh.Geometry.Clips.empty())
        throw std::runtime_error("Select the skinned Mesh Renderer with animation clips. Expand the prefab to find it.");
    SkeletalGraph graph;
    graph.ID = "graph-" + std::to_string(uint64_t(UUID()));
    graph.States.clear();
    graph.Poses.emplace().Root = EmptyPoseSubgraph();
    const auto destination = Project::ResolveOwnedAsset(assets->Root(), path);
    FileSystem::WriteFileAtomically(destination, [&](auto &out) { out << WriteSkeletalGraph(graph); }, WriteMode::CreateNew);
    Open(assets, path);
}
void SkeletalGraphPanel::Close()
{
    CancelRule();
    m_RuleViews.clear();
    m_SelectedSample.clear();
    m_ShowClips=m_ShowParameters=true;
    m_SourceFilter.Clear();
    m_BlendPair = m_ClipPair = {};
    m_AskBlend = false;
    m_BlendLocation.reset();
    m_BlendReview = {};
    m_BlendProblem.clear();
    CancelFootMapping();
    m_RevealNode = m_AddNode = false;
    m_Reference.clear();
    m_Assets.reset();
    m_Preview.reset();
    m_PreviewRig.reset();
    m_InspectedClip.reset();
    m_InspectedSource.clear();
    m_PreviewEpoch = 0;
    m_ClipPreview.reset();
    m_ReachPreviewPose.reset();
    m_MarkerFile = {};
    m_MarkerPath.clear();
    m_ClipMarkers.clear();
    m_MarkerClip.clear();
    m_MarkersDirty = false;
    m_TrajectoryPreview.reset();
    m_TrajectoryClip.reset();
    m_TrajectoryPoints.clear();
    m_TrajectoryError.clear();
    m_RootLabels.clear();
    m_RootLabelMesh.reset();
    m_LayoutFile.reset();
    m_RenderedMesh.reset();
    m_RenderedPose.clear();
    m_RenderedAttachments.clear();
    m_RenderedOverrides.clear();
    m_Visible = false;
    m_Scope.clear();
    m_LibraryClip = {};
    m_IsolatedRig.clear();
    m_RigPicker = {};
    m_Arrange = m_FrameGraph = m_EditingBlend = m_InspectReachNode = m_ShowFeet = false;
    m_InspectNode.clear();
    m_StateMachine = false;
    m_PoseCanvas.reset();
    m_PoseViews.clear();
    m_CanvasScope.clear();
    m_ParameterFilter.Clear();
    m_Tool = m_Draft.Parameters.empty() ? Tool::Clips : Tool::Inputs;
    m_OverrideActor = m_PinnedActor = 0;
    m_OwnerScene = m_OwnerActor = m_SavedContent = 0;
    m_OwnerHandle = 0;
    m_OwnerBinding.clear();
    m_OwnerMesh.clear();
    m_Source = EvaluationSource::None;
    m_Paused = m_Runtime = false;
    m_AttemptedRevision.reset();
    m_AttemptedRig.reset();
    m_NewInput = false;
    m_EditPending = false;
    m_EditWidget = 0;
    m_Target.reset();
    m_Output.reset();
    m_View.Reset();
    m_Undo.clear();
    m_Redo.clear();
    m_Error.clear();
    m_ValidationDetail.clear();
    m_Dirty = false;
    m_LayoutDirty = false;
    m_StatePositions.clear();
    m_Baseline = {};
    m_LayoutRevision = m_SavedLayout = m_NextRevision = m_ContentRevision = 0;
    m_LayoutEdit = false;
    m_Moving = m_WaitForRelease = false;
    m_DragSample = -1;
    m_BlendDragChanged = m_EditingBlend = false;
    m_Canvas.reset();
    m_Clipboard = {};
    m_ArrowSource.clear();
    m_ContextState.clear();
    m_HoveredTransition = -1;
    m_FromPort.reset();
    m_Details = false;
    m_SourceFilter.Clear();
    m_Sources = true;
    m_ShortRail = false;
    m_CanvasIDs.clear();
    m_UsedCanvasIDs.clear();
    m_InspectorFocus = 0;
    m_Placed.clear();
    m_PreviewGrounded = true;
    m_PreviewRising = false;
    m_Playing = false;
    m_SelectedState.clear();
    m_SelectedEdge.clear();
    m_PlaybackRate = m_Zoom = 1;
    m_Orbit = {.464f,.22f};
    m_PreviewSeconds = 0;
    m_Grounded = true;
    m_PreviewSpeed = 0;
    m_ParameterID.clear();
    m_ParameterType = int(GraphParameterType::Float);
    m_Filter[0] = '\0';
}
Ref<SkeletalGraphPlayback> SkeletalGraphPanel::BuildPreview(const MeshAsset &mesh)
{
    auto resolved = CompileSkeletalGraph(m_Draft, mesh.Geometry.Clips, [&](const auto &reference) {
        return m_Assets->SkeletalClips(reference);
    });
    if (!m_Draft.Poses && m_Draft.Reach && !resolved.ReachChain)
        throw std::runtime_error("Choose a direct shoulder, elbow and wrist chain from the selected rig");
    return CreateRef<SkeletalGraphPlayback>(std::move(resolved));
}

void SkeletalGraphPanel::Compile(const MeshAsset &mesh)
{
    AcceptPreview(mesh, BuildPreview(mesh));
}

void SkeletalGraphPanel::AcceptPreview(const MeshAsset& mesh, Ref<SkeletalGraphPlayback> preview)
{
    m_Preview = std::move(preview);
    m_PreviewSeconds = 0;
    m_PreviewClock = {};
    m_PreviewRig = mesh.Geometry.Skeleton;
    m_View.Reset();
}
bool SkeletalGraphPanel::Dirty(Member member) const
{
    switch (member)
    {
    case Member::Graph: return m_Dirty;
    case Member::Layout: return m_LayoutDirty;
    case Member::Markers: return m_MarkersDirty;
    }
    return false;
}

const char* SkeletalGraphPanel::MemberName(Member member)
{
    switch (member)
    {
    case Member::Graph: return "graph";
    case Member::Layout: return "layout";
    case Member::Markers: return "markers";
    }
    throw std::logic_error("Unknown animation document");
}

std::filesystem::path SkeletalGraphPanel::MemberPath(Member member) const
{
    switch (member)
    {
    case Member::Graph: return m_File.Path();
    case Member::Layout: return LayoutPath();
    case Member::Markers: return m_MarkerPath;
    }
    throw std::logic_error("Unknown animation document");
}

std::string SkeletalGraphPanel::LayoutText() const
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << 4 << '\n' << std::setprecision(std::numeric_limits<float>::max_digits10);
    for (const auto& [id, pos] : m_StatePositions)
    {
        if (id.empty() || !std::isfinite(pos.x) || !std::isfinite(pos.y))
            throw std::runtime_error("Invalid node or position in graph layout");
        out << std::quoted(id) << ' ' << pos.x << ' ' << pos.y << '\n';
    }
    auto text = out.str();
    FileDocument::Admit(text.size(), MaxLayoutBytes);
    return text;
}

void SkeletalGraphPanel::SaveCopy(Member member, const std::filesystem::path& target) const
{
    if (!HasDocument() || !Dirty(member) || GestureActive() || HasRuleDraft())
        throw std::runtime_error("Finish editing and review the unsaved animation files before copying.");
    const auto source = MemberPath(member);
    if (source.empty() || target.extension() != source.extension() ||
        std::filesystem::weakly_canonical(source) == std::filesystem::weakly_canonical(target))
        throw std::runtime_error("Choose a new " + source.extension().string() + " file for this copy.");
    FileDocument copy;
    switch (member)
    {
    case Member::Graph: copy.Create(target, CopyDraftText()); break;
    case Member::Layout: copy.Create(target, LayoutText()); break;
    case Member::Markers: copy.Create(target, MarkerText()); break;
    }
}

void SkeletalGraphPanel::SaveLayout()
{
    const auto path = LayoutPath();
    const auto revision = m_LayoutRevision;
    const auto text = LayoutText();
    std::filesystem::create_directories(path.parent_path());
    if (m_LayoutFile)
        m_LayoutFile->Save(text, Resources::Get().UserData / "recovery");
    else
    {
        FileDocument layout;
        layout.Create(path, text);
        m_LayoutFile = std::move(layout);
    }
    m_SavedLayout = revision;
    m_LayoutDirty = m_LayoutRevision != m_SavedLayout || m_Moving || (m_EditPending && m_LayoutEdit);
}

void SkeletalGraphPanel::PrepareSave()
{
    // Typed Inspector values belong to the draft. A held drag is still provisional.
    if (PointerGesture()) CancelGesture();
    else FinishEdit();
}

std::string SkeletalGraphPanel::Save(const Ref<const MeshAsset> &mesh)
{
    if (HasRuleDraft()) throw std::runtime_error("Create or cancel the pending transition before saving.");
    PrepareSave();
    if (!Dirty())
    {
        if (mesh) Compile(*mesh);
        return "No animation changes to save.";
    }

    const auto revision = m_NextRevision;
    auto checkEdits = [&] {
        if (m_NextRevision != revision || GestureActive() || HasRuleDraft())
            throw std::runtime_error("The draft changed during save. Review it before retrying.");
    };
    std::string saved;
    auto record = [&](Member member) {
        if (!saved.empty()) saved += ", ";
        saved += MemberName(member);
    };
    auto report = [&] {
        std::string message;
        if (!saved.empty()) message = "Saved " + saved + ". ";
        if (Dirty())
        {
            message += "Still unsaved:";
            for (auto member : {Member::Graph, Member::Layout, Member::Markers})
                if (Dirty(member)) message += std::string(" ") + MemberName(member);
            message += ". ";
        }
        return message;
    };
    try
    {
        Ref<SkeletalGraphPlayback> preview;
        if (m_Dirty)
        {
            if (!mesh) throw std::runtime_error("Choose a rig in the graph or select a skinned character to validate it.");
            preview = BuildPreview(*mesh);
        }
        if (m_Dirty || m_LayoutDirty) m_File.Check();
        if (m_LayoutDirty)
        {
            if (m_LayoutFile) m_LayoutFile->Check();
            else if (std::filesystem::exists(LayoutPath()))
                throw PublicationError(PublicationFailure::Conflict, "A graph layout appeared at " + LayoutPath().generic_u8string());
        }

        // Each file commits independently. A later failure must leave earlier
        // revisions accepted and retry only the outstanding members.
        if (m_MarkersDirty)
        {
            SaveMarkers();
            record(Member::Markers);
            m_Assets->Refresh();
            if (m_MarkersDirty) throw std::runtime_error("Review the newer marker edits before retrying.");
            checkEdits();
        }
        if (preview)
        {
            const auto content = m_ContentRevision;
            m_File.Save(CopyDraftText(), Resources::Get().UserData / "recovery");
            m_SavedContent = content;
            m_Dirty = m_ContentRevision != m_SavedContent || (m_EditPending && !m_LayoutEdit);
            record(Member::Graph);
            m_SavedDigest = AssetSHA256(m_File.Original().data(), m_File.Original().size());
            m_Assets->Refresh();
            checkEdits();
            AcceptPreview(*mesh, std::move(preview));
        }
        if (m_LayoutDirty)
        {
            SaveLayout();
            record(Member::Layout);
        }
    }
    catch (const PublicationError& error)
    {
        throw PublicationError(error.Reason, report() + error.what());
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error(report() + error.what());
    }
    if (Dirty()) throw std::runtime_error(report() + "Review new edits before retrying.");
    return report();
}

SkeletalGraphPanel::Revision SkeletalGraphPanel::Snapshot() const
{
    return {m_Draft, m_StatePositions, m_SelectedState, m_SelectedEdge, m_SelectedSample, m_LayoutRevision, m_ContentRevision};
}
unsigned SkeletalGraphPanel::StateIndex() const
{
    const auto& states = m_Draft.States;
    auto it = std::find_if(states.begin(),states.end(),[&](const auto& state){return state.ID == m_SelectedState;});
    return it == states.end() ? m_Draft.Entry : unsigned(it-states.begin());
}

int SkeletalGraphPanel::EdgeIndex() const
{
    const auto& edges = m_Draft.Transitions;
    auto it = std::find_if(edges.begin(),edges.end(),[&](const auto& edge){return edge.ID == m_SelectedEdge;});
    return it == edges.end() ? -1 : int(it-edges.begin());
}

void SkeletalGraphPanel::CancelGesture()
{
    m_ArrowSource.clear();
    CancelRuleGesture();
    if (!m_EditPending && !PointerGesture()) return;
    // Node positions and blend samples are live until release. A cancelled
    // gesture never consumes redo or gets to replay the still-held button.
    if (ImGui::GetCurrentContext()) {
        if (m_EditWidget && m_EditWidget==ImGui::GetActiveID()) ImGui::ClearActiveID();
        m_WaitForRelease=ImGui::IsMouseDown(ImGuiMouseButton_Left);
    }
    m_Draft=m_Baseline.Graph;
    m_StatePositions=m_Baseline.Positions;
    m_SelectedState=m_Baseline.State;
    m_SelectedEdge=m_Baseline.Edge;
    m_LayoutDirty = m_LayoutRevision != m_SavedLayout;
    m_Dirty = m_ContentRevision != m_SavedContent;
    m_LayoutEdit=m_Moving=m_BlendDragChanged=m_EditPending=false;
    m_DragSample=-1;
    m_EditWidget=0;
    m_Placed.clear();
    m_PosePlaced.clear();
    m_InspectorFocus=0;
    RefreshTransitionLanes();
}
void SkeletalGraphPanel::FinishEdit()
{
    if (!m_EditPending) return;
    const bool moved = m_Baseline.Positions != m_StatePositions;
    if (m_LayoutEdit && !moved) {
        CancelGesture();
        return;
    }
    m_Undo.push_back(std::move(m_Baseline));
    if (m_Undo.size() > 64) m_Undo.erase(m_Undo.begin());
    m_Redo.clear();
    const auto revision = ++m_NextRevision;
    if (!m_LayoutEdit) m_ContentRevision = revision;
    if (moved) m_LayoutRevision = revision;
    m_Dirty = m_ContentRevision != m_SavedContent;
    m_LayoutDirty = m_LayoutRevision != m_SavedLayout;
    m_LayoutEdit = false;
    RefreshTransitionLanes();
    m_Baseline = Snapshot();
    m_EditPending = false;
    m_EditWidget = 0;
}
bool SkeletalGraphPanel::UndoRedo(bool redo)
{
    if (HasRuleDraft()) return false;
    FinishEdit();
    auto &from = redo ? m_Redo : m_Undo;
    auto &to = redo ? m_Undo : m_Redo;
    if (from.empty()) return false;
    CancelFootMapping();
    to.push_back(Snapshot());
    auto revision = std::move(from.back());
    m_Draft = std::move(revision.Graph);
    m_StatePositions = std::move(revision.Positions);
    m_SelectedState = std::move(revision.State);
    m_SelectedEdge = std::move(revision.Edge);
    m_SelectedSample = std::move(revision.Sample);
    m_Placed.clear();
    m_InspectorFocus = 0;
    m_LayoutRevision = revision.Layout;
    m_ContentRevision = revision.Content;
    m_PosePlaced.clear();
    if (!m_EditingBlend) m_InspectNode.clear();
    m_RevealNode = false;
    m_LayoutDirty = m_LayoutRevision != m_SavedLayout;
    NormalizeScope();
    RefreshTransitionLanes();
    m_Baseline = Snapshot();
    from.pop_back();
    m_Dirty = m_ContentRevision != m_SavedContent;
    return true;
}
void SkeletalGraphPanel::SeekPreview(int tick)
{
    ReplayPreview(tick,*m_Preview);
}
void SkeletalGraphPanel::ReplayPreview(int tick, const SkeletalGraphPlayback& source)
{
    const auto& parameters = source.Graph().Definition.Parameters;
    std::vector<double> inputs;
    inputs.reserve(parameters.size());
    for (const auto& p : parameters) inputs.push_back(source.ParameterValue(p.ID));
    m_Playing = false;
    m_Preview->Reset();
    m_PreviewClock = {};
    for (size_t i = 0; i < parameters.size(); ++i)
    {
        const auto& p = parameters[i];
        switch (p.Type)
        {
            case GraphParameterType::Float: m_Preview->SetFloat(p.ID, float(inputs[i])); break;
            case GraphParameterType::Boolean: m_Preview->SetBool(p.ID, inputs[i] != 0); break;
            case GraphParameterType::Integer: m_Preview->SetInteger(p.ID, int32_t(inputs[i])); break;
            case GraphParameterType::Target: m_Preview->SetTarget(p.ID,source.TargetValue(p.ID)); break;
            case GraphParameterType::Trigger: break;
        }
    }
    for (int i = 0; i < tick; ++i)
        m_Preview->Advance(PhysicsClock3D::Interval, m_Preview->ExtractsRootMotion(), false);
    m_PreviewSeconds = tick * PhysicsClock3D::Interval;
    m_View.Reset();
}
Entity SkeletalGraphPanel::InspectActor(Scene* scene, Entity selected)
{
    const auto identity = scene ? scene->GetIdentity() : 0;
    const bool runtime = scene && (scene->IsRunning() || scene->IsSimulating());
    // Keep the pin across Edit and its Play copy, never across unrelated scenes.
    if (m_OwnerScene && identity != m_OwnerScene && m_Runtime == runtime) m_PinnedActor = 0;
    if (scene && m_PinnedActor) selected = scene->GetEntityByUUID(m_PinnedActor);
    if (!scene || !selected.BelongsTo(scene) || !selected || !scene->IsEntityValid(selected.GetUUID()) ||
        !selected.HasComponent<MeshRendererComponent>()) selected = {};
    const auto* binding = selected ? &selected.GetComponent<MeshRendererComponent>() : nullptr;
    const auto actor = selected ? uint64_t(selected.GetUUID()) : 0;
    if (m_OwnerScene != identity || m_Runtime != runtime || m_OwnerActor != actor ||
        (binding && (m_OwnerHandle != uint32_t(selected) || m_OwnerBinding != binding->SkeletalGraph ||
                     m_OwnerMesh != binding->Mesh)))
    {
        m_OwnerScene = identity;
        m_Runtime = runtime;
        m_OwnerActor = actor;
        m_OwnerHandle = selected ? uint32_t(selected) : 0;
        if (binding) { m_OwnerBinding = binding->SkeletalGraph; m_OwnerMesh = binding->Mesh; }
        m_OverrideActor = 0;
        m_Preview.reset();
        m_PreviewRig.reset();
        m_AttemptedRevision.reset();
        m_Playing = m_Paused = false;
        m_PreviewSeconds = 0;
        m_Source = EvaluationSource::None;
        if (!m_ValidationDetail.empty()) { m_Error.clear(); m_ValidationDetail.clear(); }
    }
    return selected;
}

SkeletalGraphPlayback* SkeletalGraphPanel::CurrentPreview() const
{
    if (m_Runtime || !m_Visible || m_ClipPreview || !m_Assets || !m_AttemptedRig ||
        m_RootLabelMesh != m_AttemptedRig || m_PreviewRig != m_AttemptedRig->Geometry.Skeleton ||
        m_AttemptedEpoch != m_Assets->Epoch() || m_AttemptedRevision != m_ContentRevision ||
        !m_ValidationDetail.empty() || (m_EditPending && !m_LayoutEdit) || m_BlendDragChanged) return nullptr;
    return m_Preview.get();
}

SkeletalGraphPlayback* SkeletalGraphPanel::ObservedPlay(Scene& scene, UUID actor, const MeshAsset& mesh) const
{
    if (scene.GetAssets() != m_Assets || m_ContentRevision != m_SavedContent ||
        (m_EditPending && !m_LayoutEdit) || m_BlendDragChanged) return nullptr;
    auto* graph = scene.ObservedAnimationGraph(actor, mesh.Geometry, m_Reference);
    return graph && graph->Graph().Definition.SourceDigest == m_SavedDigest ? graph : nullptr;
}

void SkeletalGraphPanel::Tick(double timestep)
{
    if (!m_Playing || !m_Visible || m_Runtime) return;
    timestep *= m_PlaybackRate;
    if (m_ClipPreview)
    {
        if (!m_Details || m_Tool != Tool::Preview) return;
        const double before = m_ClipPreview->Time();
        m_ClipPreview->Advance(timestep);
        if (m_ClipPreview->Time() < before) m_View.Reset();
    }
    else if (CurrentPreview())
    {
        const bool fixed = m_Preview->NeedsFixedPose() || m_Preview->ExtractsRootMotion();
        const auto ticks = fixed ? m_PreviewClock.Advance(timestep, false) : 1u;
        m_PreviewSeconds += fixed ? ticks * PhysicsClock3D::Interval : timestep;
        for (unsigned tick = 0; tick < ticks; ++tick)
            if (m_Preview->Advance(fixed ? PhysicsClock3D::Interval : timestep, m_Preview->ExtractsRootMotion()))
                m_View.Reset();
    }
}
namespace
{
void ResolvePreviewMaterials(SubmittedMesh& draw, ProjectAssets& assets, const MeshBinding* binding)
{
    const auto& slots = draw.Geometry->Definition.Slots;
    for (const auto& primitive : draw.Geometry->Geometry.Primitives)
    {
        const auto slot = std::find_if(slots.begin(), slots.end(), [&](const auto& s){return s.ID == primitive.Slot;});
        if (slot == slots.end()) throw std::runtime_error("Preview mesh has an unresolved material slot");
        const auto& path = binding && binding->Materials.count(slot->ID) ? binding->Materials.at(slot->ID) : slot->Material;
        auto material = assets.Material(path);
        if (!material.Accepted) throw std::runtime_error(material.Error);
        ValidateMaterialCoordinates(*material.Accepted,primitive);
        draw.Materials.push_back(material.Accepted);
    }
}
}

void SkeletalGraphPanel::DrawCharacter(const Ref<const MeshAsset> &mesh, Scene* scene, const Entity* rig)
{
    if (!mesh || !mesh->Geometry.Skeleton)
        return;
    if (m_ClipPreview && mesh->Geometry.Skeleton->RigFingerprint() != m_InspectedClip->RigFingerprint())
        return;
    if (!m_ClipPreview && (!m_Preview || mesh->Geometry.Skeleton != m_PreviewRig))
        return;
    constexpr unsigned size = 256;
    const float shown = std::min(float(size), std::max(1.f, ImGui::GetContentRegionAvail().x));
    if (!ImGui::IsRectVisible({shown, shown})) { ImGui::Dummy({shown,shown}); return; }
    HZ_PROFILE_SCOPE("Skeletal preview submission");
    if (!m_Target)
    {
        FramebufferSpecification spec;
        spec.Width = spec.Height = size;
        spec.Attachments = {FramebufferTextureFormat::RGBA16F, FramebufferTextureFormat::RED_INTEGER,
                            FramebufferTextureFormat::Depth};
        m_Target = Framebuffer::CreateEditor(spec);
        spec.Attachments = {FramebufferTextureFormat::RGBA8};
        m_Output = Framebuffer::CreateEditor(spec);
    }
    SceneSubmission frame;
    frame.SceneIdentity = m_Identity;
    frame.Assets = m_Assets;
    frame.Presentation.SceneReferred = true;
    frame.Presentation.Background = {.025f,.028f,.032f,1};
    frame.Light = SubmittedDirectional{glm::normalize(glm::vec3(1,2,3)), glm::vec3(3)};
    SubmittedMesh submitted;
    submitted.Geometry = mesh;
    const auto* reach = m_ClipPreview || !m_Preview->Graph().Definition.Reach ? nullptr :
        &*m_Preview->Graph().Definition.Reach;
    if (reach)
    {
        m_Preview->CaptureLocalPose(m_ReachPreviewPose);
        ReachInputs inputs{reach->Target, reach->Pole, 1, {}};
        if (reach->Space == ReachSpace::World)
            inputs = scene && rig ? scene->ResolveReachInputs(*rig,*reach,m_Preview->UsesSceneReachTarget())
                                  : ReachInputs{{}, {}, 1, "Select a scene rig to resolve the world-space target"};
        m_Preview->SolveReach(*m_ReachPreviewPose, inputs);
    }
    const auto& pose = m_ClipPreview ? m_ClipPreview->Sample() : reach
        ? m_Preview->SampleLocalPose(*m_ReachPreviewPose, nullptr, 1) : m_Preview->Sample();
    auto bounds = mesh->Geometry.Bounds;
    if (m_ClipPreview && m_InspectedRoot.Policy == RootPolicy::KeepInPose)
    {
        const auto rest = bounds;
        const auto rigBasis = glm::rotate(glm::mat4(1), -float(m_InspectedRoot.RigToActorYaw), glm::vec3(0, 1, 0));
        for (const auto& sample : m_TrajectoryPoints)
        {
            const auto t = rigBasis * glm::vec4(float(sample.Translation.x), 0, float(sample.Translation.y), 0);
            const auto pose = glm::rotate(glm::translate(glm::mat4(1), glm::vec3(t)),
                                          float(sample.Yaw), glm::vec3(0, 1, 0));
            for (int corner = 0; corner < 8; ++corner)
            {
                const glm::vec4 point(corner & 1 ? rest.Max.x : rest.Min.x, corner & 2 ? rest.Max.y : rest.Min.y,
                                      corner & 4 ? rest.Max.z : rest.Min.z, 1);
                const auto world = glm::vec3(pose * point);
                bounds.Min = glm::min(bounds.Min, world);
                bounds.Max = glm::max(bounds.Max, world);
            }
        }
    }
    const auto center = (bounds.Min + bounds.Max) * .5f;
    const auto radius = std::max(.25f, glm::length(bounds.Max - bounds.Min) * .65f);
    const float elevation = std::cos(m_Orbit.y);
    frame.Camera.Position = center + 2.3f * radius * glm::vec3(elevation * std::sin(m_Orbit.x),
        std::sin(m_Orbit.y), elevation * std::cos(m_Orbit.x));
    frame.Camera.ToCamera = glm::normalize(frame.Camera.Position - center);
    frame.Camera.Orthographic = true;
    frame.Camera.View = glm::lookAt(frame.Camera.Position, center, {0, 1, 0});
    frame.Camera.Projection = glm::ortho(-radius*m_Zoom, radius*m_Zoom, -radius*m_Zoom, radius*m_Zoom, .01f, radius * 8);
    frame.Camera.ViewProjection = frame.Camera.Projection * frame.Camera.View;
    std::vector<SubmittedMesh> attachments;
    if (m_ShowAttachments && scene && rig)
    {
        const auto keys = mesh->Geometry.Skeleton->NodeKeys();
        for (auto id : scene->GetChildrenView(Entity(*rig).GetUUID()))
        {
            auto child = scene->GetEntityByUUID(id);
            if (!child.HasComponent<JointAttachmentComponent>()) continue;
            const auto& socket = child.GetComponent<JointAttachmentComponent>();
            auto joint = std::find(keys.begin(),keys.end(),socket.Joint);
            if (joint == keys.end() || socket.Rig != mesh->Geometry.Skeleton->RigFingerprint()) continue;
            std::map<uint64_t,glm::mat4> worlds;
            for (auto item : scene->GetSubtree(child))
            {
                auto entity = scene->GetEntityByUUID(item);
                const auto parent = scene->GetRelationship(entity).Parent;
                const auto& basis = item == id ? pose[size_t(joint-keys.begin())] : worlds.at(parent);
                const auto world = basis * entity.GetComponent<TransformComponent>().GetTransform();
                worlds.emplace(item,world);
                if (!entity.HasComponent<MeshRendererComponent>()) continue;
                const auto& binding = entity.GetComponent<MeshRendererComponent>();
                if (binding.Mesh.empty()) continue;
                auto prop = m_Assets->Mesh(binding.Mesh);
                if (!prop.Accepted) { ImGui::TextWrapped("%s",prop.Error.c_str()); continue; }
                SubmittedMesh draw;
                draw.Geometry = prop.Accepted;
                draw.Identity = item;
                try
                {
                    ResolvePreviewMaterials(draw,*m_Assets,&binding);
                    draw.SetWorld(world);
                    attachments.push_back(std::move(draw));
                }
                catch (const std::exception& e) { ImGui::TextWrapped("%s",e.what()); }
            }
        }
    }
    const bool sameAttachments = std::equal(attachments.begin(),attachments.end(),
        m_RenderedAttachments.begin(),m_RenderedAttachments.end(),[](const auto& a,const auto& b){
            return a.Identity == b.Identity && a.Geometry == b.Geometry && a.World == b.World && a.Materials == b.Materials;
        });
    const auto* binding = rig ? &Entity(*rig).GetComponent<MeshRendererComponent>() : nullptr;
    const bool sameOverrides = binding ? binding->Materials == m_RenderedOverrides : m_RenderedOverrides.empty();
    if (!m_Output->GetEditorTexture().Handle || !sameOverrides || !sameAttachments || m_RenderedMesh != mesh || m_RenderedEpoch != m_Assets->Epoch() ||
        m_RenderedCamera != frame.Camera.ViewProjection || m_RenderedPose != pose)
    {
        HZ_PROFILE_SCOPE("Skeletal preview render");
        submitted.Posed = CreateRef<SkinPose>(CreateRef<SkinEnvelope>(mesh->Geometry),pose);
        ResolvePreviewMaterials(submitted,*m_Assets,binding);
        frame.Meshes.push_back(std::move(submitted));
        frame.Meshes.insert(frame.Meshes.end(),attachments.begin(),attachments.end());
        RenderPreview(m_Target,m_Output,[&] {
            m_Target->ClearEditor(frame.Presentation.Background);
            m_Target->ClearAttachment(1, -1);
            SceneRenderer::Render(frame, m_View, m_Target, [] {}, [] {});
        });
        m_RenderedMesh = mesh;
        m_RenderedEpoch = m_Assets->Epoch();
        m_RenderedCamera = frame.Camera.ViewProjection;
        m_RenderedPose = pose;
        m_RenderedAttachments = std::move(attachments);
        if (binding) m_RenderedOverrides = binding->Materials;
        else m_RenderedOverrides.clear();
    }
    ImGuiLayer::Image(m_Output->GetEditorTexture(), shown, shown);
    if (m_ShowSkeleton || m_ShowAttachments)
    {
        const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        auto screen = [&](glm::vec4 at) {
            const auto clip = frame.Camera.ViewProjection * at;
            return ImVec2(min.x + (.5f + .5f * clip.x / clip.w) * shown,
                          min.y + (.5f - .5f * clip.y / clip.w) * shown);
        };
        auto* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(min, max, true);
        if (m_ShowSkeleton)
            for (unsigned i = 0; i < pose.size(); ++i)
            {
                const auto parent = mesh->Geometry.Skeleton->ParentTrack(i);
                if (parent >= 0) draw->AddLine(screen(pose[size_t(parent)][3]),screen(pose[i][3]),IM_COL32(109,211,201,215),1.5f);
            }
        if (m_ShowAttachments && scene && rig)
        {
            const auto keys = mesh->Geometry.Skeleton->NodeKeys();
            for (auto id : scene->GetChildrenView(Entity(*rig).GetUUID()))
            {
                auto child = scene->GetEntityByUUID(id);
                if (!child.HasComponent<JointAttachmentComponent>()) continue;
                const auto& binding = child.GetComponent<JointAttachmentComponent>();
                const auto joint = std::find(keys.begin(), keys.end(), binding.Joint);
                if (joint == keys.end() || binding.Rig != mesh->Geometry.Skeleton->RigFingerprint()) continue;
                const auto& model = pose[size_t(joint-keys.begin())];
                const auto at = screen((model * child.GetComponent<TransformComponent>().GetTransform())[3]);
                draw->AddLine(screen(model[3]), at, IM_COL32(224,173,98,240),2);
                draw->AddCircle(at,4,IM_COL32(249,199,109,255),0,2);
                draw->AddText({at.x+6,at.y-7},IM_COL32_WHITE,child.GetName().c_str());
            }
        }
        draw->PopClipRect();
    }
    if (ImGui::IsItemHovered())
    {
        const auto& io = ImGui::GetIO();
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right))
        {
            m_Orbit.x -= io.MouseDelta.x * .012f;
            m_Orbit.y = std::clamp(m_Orbit.y + io.MouseDelta.y * .012f, -1.48f, 1.48f);
        }
        m_Zoom = std::clamp(m_Zoom * std::pow(.9f, io.MouseWheel), .25f, 5.f);
        if (ImGui::IsMouseDoubleClicked(0)) { m_Zoom = 1; m_Orbit = {.464f,.22f}; }
    }
    if (reach)
    {
        const auto& diagnostics = m_Preview->InspectReach();
        if (m_ShowReachOverlay || m_HighlightReach >= 0)
            DrawReachOverlay(diagnostics,frame.Camera.ViewProjection,{ImGui::GetItemRectMin().x,ImGui::GetItemRectMin().y},{shown,shown});
        ImGui::TextWrapped("%s", diagnostics.Status.c_str());
        if (diagnostics.HasTarget) ImGui::Text("Residual %.1f mm", diagnostics.Residual * 1000);
    }
}
void SkeletalGraphPanel::InsertState(bool duplicate)
{
    if (m_Draft.States.empty()) return;
    auto state = m_Draft.States[StateIndex()];
    const auto original = state.ID;
    const std::string prefix = duplicate ? state.Name + " copy " : "Clip ";
    size_t suffix = duplicate ? 1 : m_Draft.States.size() + 1;
    do { state.Name = prefix + std::to_string(suffix++); }
    while (std::any_of(m_Draft.States.begin(), m_Draft.States.end(), [&](const auto& s){ return s.Name == state.Name; }));
    state.ID = "state-" + std::to_string(uint64_t(UUID()));
    if (!duplicate) { state.Blend.reset(); state.Directional.reset(); state.Terminal = false; }
    if (state.Directional)
        for (auto& point : state.Directional->Points) point.ID = "sample-" + std::to_string(uint64_t(UUID()));
    m_SelectedState = state.ID;
    m_Draft.States.push_back(std::move(state));
    if (m_Draft.Poses)
        {
        auto& bodies = m_Draft.Poses->States;
        auto body = duplicate && bodies.count(original) ? bodies.at(original) : MigratePoseGraph(m_Draft).States.at(m_SelectedState);
        for (auto& node : body.Nodes)
            if (node.Op != PoseOp::Input && node.Binding == original) node.Binding = m_SelectedState;
        bodies.emplace(m_SelectedState,std::move(body));
    }
    m_SelectedEdge.clear();
}

bool SkeletalGraphPanel::RemoveState()
{
    const auto index = StateIndex();
    const auto& id = m_Draft.States[index].ID;
    if (m_Draft.Poses)
    {
        const auto& poses = *m_Draft.Poses;
        if (poses.States.size() == 1 && poses.States.count(id)) { m_Error = "The machine needs one entry state."; return false; }
        auto used = [&](const PoseSubgraph& body) {
            return std::any_of(body.Nodes.begin(),body.Nodes.end(),[&](const auto& n){return n.Op != PoseOp::Input && n.Binding == id;});
        };
        if (used(poses.Root) || std::any_of(poses.States.begin(),poses.States.end(),[&](const auto& s){return s.first != id && used(s.second);}))
        { m_Error = "Another pose graph uses this motion."; return false; }
    }
    const auto references = [&](const auto& point){ return point.ClipState == id; };
    for (const auto& state : m_Draft.States)
        if ((state.Blend && std::any_of(state.Blend->Points.begin(), state.Blend->Points.end(), references)) ||
            (state.Directional && std::any_of(state.Directional->Points.begin(), state.Directional->Points.end(), references)))
        {
            m_Error = "Remove the sample from " + state.Name + " before deleting its clip state.";
            return false;
        }
    auto& edges = m_Draft.Transitions;
    edges.erase(std::remove_if(edges.begin(), edges.end(), [&](const auto& edge){
        return edge.From == index || edge.To == index;
    }), edges.end());
    for (auto& edge : edges) { edge.From -= edge.From > index; edge.To -= edge.To > index; }
    if (m_Draft.Entry == index)
    {
        const auto next = std::find_if(m_Draft.States.begin(),m_Draft.States.end(),[&](const auto& state) {
            return state.ID != id && (!m_Draft.Poses || m_Draft.Poses->States.count(state.ID));
        });
        m_Draft.Entry = next==m_Draft.States.end() ? 0 : unsigned(next-m_Draft.States.begin());
        if (m_Draft.Entry > index) --m_Draft.Entry;
    }
    else if (m_Draft.Entry > index) --m_Draft.Entry;
    if (m_Draft.Poses) m_Draft.Poses->States.erase(id);
    m_StatePositions.erase(id);
    m_Draft.States.erase(m_Draft.States.begin() + index);
    m_SelectedState = m_Draft.States.empty() ? std::string{} : m_Draft.States[m_Draft.Entry].ID;
    m_SelectedEdge.clear();
    return true;
}
#include "SkeletalRules.inl"
void SkeletalGraphPanel::RefreshCharacter(const Ref<const MeshAsset>& mesh)
{
    const bool meshChanged = m_RootLabelMesh != mesh;
    if (!meshChanged && m_PreviewEpoch == m_Assets->Epoch()) return;
    m_PreviewEpoch = m_Assets->Epoch();
    if (mesh && m_ClipPreview)
    {
        try
        {
            if (m_ClipPreview)
            {
                const auto clips = m_InspectedSource.empty() ? mesh->Geometry.Clips : m_Assets->SkeletalClips(m_InspectedSource);
                const auto found = std::find_if(clips.begin(), clips.end(), [&](const auto& clip) { return clip.ID == m_MarkerClip; });
                if (found == clips.end() || !mesh->Geometry.Skeleton ||
                    found->Animation->RigFingerprint() != mesh->Geometry.Skeleton->RigFingerprint())
                    throw std::runtime_error("Open clip no longer matches the selected rig. Choose a compatible take.");
                if (found->Animation != m_InspectedClip)
                {
                    auto preview = std::make_unique<SkeletalPlayback>(found->Animation);
                    preview->SetLoop(m_InspectedLoop);
                    preview->SetRootMotion(m_InspectedRoot);
                    preview->Seek(std::min(m_ClipPreview->Time(), double(found->Animation->Info().Duration)));
                    m_ClipPreview = std::move(preview);
                    m_InspectedClip = found->Animation;
                    m_View.Reset();
                }
            }
            m_Error.clear();
        }
        catch (const std::exception& error)
        {
            m_Error = std::string("Cannot refresh animation preview: ") + error.what();
        }
    }
    // Imported labels and the skeleton must describe the same accepted generation.
    CancelFootMapping();
    m_RootLabelMesh = mesh;
    m_RootLabels.clear();
    if (!mesh || mesh->Definition.Import.empty()) return;
    try
    {
        const auto& root = m_Assets->Root();
        const auto manifest = ReadImport(Project::ResolveOwnedAsset(root, mesh->Definition.Import));
        const auto prefab = YAML::Load(ReadAssetBytes(Project::ResolveOwnedAsset(root, manifest.Prefab), 16 * 1024 * 1024));
        std::map<uint64_t, std::string> names;
        for (const auto& entry : prefab["Entities"])
            names.emplace(entry["Entity"].as<uint64_t>(), entry["TagComponent"]["Tag"].as<std::string>());
        for (const auto& node : manifest.Nodes)
            if (const auto name = names.find(node.ID); name != names.end())
                m_RootLabels.emplace(node.SourceKey, name->second);
    }
    catch (const std::exception&)
    {
        // The cooked node key remains usable without producer metadata.
    }
}

std::string SkeletalGraphPanel::RootLabel(const std::string& key) const
{
    const auto found = m_RootLabels.find(key);
    return key.empty() ? "Unassigned" : found == m_RootLabels.end() ? key : found->second;
}

void SkeletalGraphPanel::DrawTrajectory(const Ref<const SkeletalAnimation>& clip, const ClipRootMotion& root, double time)
{
    if (!clip || root.Node.empty()) return;
    if (m_TrajectoryClip != clip || m_TrajectoryRoot.Node != root.Node ||
        m_TrajectoryRoot.RigToActorYaw != root.RigToActorYaw)
    {
        m_TrajectoryClip = clip;
        m_TrajectoryRoot = root;
        m_TrajectoryPoints.clear();
        m_TrajectoryError.clear();
        try
        {
            m_TrajectoryPreview = std::make_unique<SkeletalPlayback>(clip);
            m_TrajectoryPreview->SetRootMotion(root);
            constexpr int segments = 64;
            for (int i = 0; i <= segments; ++i)
            {
                m_TrajectoryPreview->Seek(double(clip->Info().Duration) * i / segments);
                m_TrajectoryPoints.push_back(m_TrajectoryPreview->InspectTrajectory());
            }
        }
        catch (const std::exception& e)
        {
            m_TrajectoryPoints.clear();
            m_TrajectoryError = e.what();
        }
    }
    ImGui::TextWrapped("%s", RootLabel(root.Node).c_str());
    if (!m_TrajectoryError.empty())
    {
        ImGui::TextWrapped("%s", m_TrajectoryError.c_str());
        return;
    }
    m_TrajectoryPreview->Seek(time);
    const auto current = m_TrajectoryPreview->InspectTrajectory();
    const auto end = m_TrajectoryPoints.back();
    ImGui::Text("XZ (m)  %+.2f, %+.2f   %+.1f deg", current.Translation.x, current.Translation.y, glm::degrees(current.Yaw));
    ImGui::TextDisabled("End   %+.2f, %+.2f   %+.1f deg", end.Translation.x, end.Translation.y, glm::degrees(end.Yaw));

    glm::dvec2 low(0), high(0);
    for (const auto& point : m_TrajectoryPoints)
    {
        low = glm::min(low, point.Translation);
        high = glm::max(high, point.Translation);
    }
    const auto origin = ImGui::GetCursorScreenPos();
    const float width = std::max(64.f, ImGui::GetContentRegionAvail().x), height = 96.f;
    const double scale = std::min((width - 18.) / std::max(.05, high.x - low.x),
                                  (height - 18.) / std::max(.05, high.y - low.y));
    const auto center = (high + low) * .5;
    const auto plot = [&](glm::dvec2 position) {
        return ImVec2(origin.x + width * .5f + float((position.x - center.x) * scale),
                      origin.y + height * .5f + float((position.y - center.y) * scale));
    };
    auto* canvas = ImGui::GetWindowDrawList();
    canvas->AddRectFilled(origin, {origin.x + width, origin.y + height}, IM_COL32(19, 23, 31, 255), 5);
    for (size_t i = 1; i < m_TrajectoryPoints.size(); ++i)
        canvas->AddLine(plot(m_TrajectoryPoints[i - 1].Translation), plot(m_TrajectoryPoints[i].Translation),
                        IM_COL32(91, 213, 192, 255), 2);
    canvas->AddCircleFilled(plot({0, 0}), 3, IM_COL32_WHITE);
    canvas->AddCircleFilled(plot(current.Translation), 4, IM_COL32(239, 217, 147, 255));
    canvas->AddText({origin.x + 7, origin.y + 5}, IM_COL32(184, 192, 210, 255), "+X right / -Z up");
    ImGui::Dummy({width, height});
}

// Follow the final pose backwards. A wire to an orphaned hand IK is not a path to the output.
static bool InFinalPoseChain(const PoseSubgraph& root, const std::string& id)
{
    auto node = std::find_if(root.Nodes.begin(), root.Nodes.end(), [](const auto& n) { return n.Op == PoseOp::Output; });
    for (size_t step = 0; step < root.Nodes.size() && node != root.Nodes.end(); ++step)
    {
        if (node->ID == id) return true;
        if (node->Op != PoseOp::Output && !IsPostContact(node->Op)) break;
        const auto wire = std::find_if(root.Wires.begin(), root.Wires.end(), [&](const auto& w) {
            return w.Destination == node->ID && w.Port == "Pose";
        });
        if (wire == root.Wires.end()) break;
        node = std::find_if(root.Nodes.begin(), root.Nodes.end(), [&](const auto& n) { return n.ID == wire->Source; });
    }
    return false;
}

void SkeletalGraphPanel::CancelFootMapping()
{
    m_Mapping.reset();
    m_MappingMesh.reset();
}

void SkeletalGraphPanel::BeginFootMapping(const Ref<const MeshAsset>& mesh)
{
    if (!mesh || !mesh->Geometry.Skeleton || !m_Draft.Feet) return;
    const auto& skeleton = *mesh->Geometry.Skeleton;
    std::vector<FootMapping::Joint> joints;
    for (auto key : skeleton.NodeKeys())
        joints.push_back({std::string(key), RootLabel(std::string(key)), skeleton.ParentTrack(unsigned(joints.size()))});
    m_Mapping = FootMapping::Propose(std::move(joints), *m_Draft.Feet);
    m_MappingMesh = mesh;
    m_MappingEpoch = m_Assets->Epoch();
}

bool SkeletalGraphPanel::ApplyFootMapping(const Ref<const MeshAsset>& mesh)
{
    if (!m_Mapping || !mesh || mesh != m_MappingMesh || m_MappingEpoch != m_Assets->Epoch() ||
        !m_Draft.Feet || FootMapping::Read(*m_Draft.Feet) != m_Mapping->Initial ||
        !m_Mapping->Error().empty())
        return false;
    auto next = *m_Draft.Feet;
    m_Mapping->Write(next);
    for (const auto& leg : next.Legs)
        if (!mesh->Geometry.Skeleton->ResolveReachChain(leg)) return false;
    const bool changed = m_Mapping->Choice != m_Mapping->Initial;
    if (changed) m_Draft.Feet = std::move(next);
    CancelFootMapping();
    return changed;
}

bool SkeletalGraphPanel::DrawFootInspector(const Ref<const MeshAsset>& mesh, PoseNode& node)
{
    if (!m_Draft.Feet || !mesh || !mesh->Geometry.Skeleton)
    {
        ImGui::TextWrapped("Select the skinned Mesh Renderer to review the joints.");
        return false;
    }
    auto& cfg = *m_Draft.Feet;
    if (m_Mapping)
    {
        auto& map = *m_Mapping;
        const auto issue = map.Error();
        const int named = int(std::count(map.Matches.begin(), map.Matches.end(), 1u));
        ImGui::TextWrapped("%d of 7 unique names · %s", named, issue.empty() ? "Chains valid" : "Review joints");
        if (!issue.empty()) ImGui::TextWrapped("%s", issue.c_str());
        ImGui::BeginDisabled(!issue.empty());
        const bool apply = ImGui::Button("Apply mapping");
        ImGui::EndDisabled();
        PropertyUI::WrapButton("Cancel");
        if (ImGui::Button("Cancel")) { CancelFootMapping(); return false; }
        if (apply) return ApplyFootMapping(mesh);
        for (size_t i = 0; i < 7; ++i)
        {
            ImGui::PushID(int(i));
            ImGui::TextWrapped("%s · %s", FootMapping::Labels[i], map.Status(i));
            auto label = RootLabel(map.Choice[i]);
            if (!map.Choice[i].empty() && label != map.Choice[i]) label += " · " + map.Choice[i];
            ImGui::SetNextItemWidth(-1.f);
            if (ImGui::BeginCombo("##mapping", label.c_str()))
            {
                for (const auto& joint : map.Joints)
                {
                    const auto text = joint.Label == joint.Key ? joint.Key : joint.Label + " · " + joint.Key;
                    ImGui::PushID(joint.Key.c_str());
                    if (ImGui::Selectable(text.c_str(), map.Choice[i] == joint.Key))
                    {
                        map.Choice[i] = joint.Key;
                        map.Manual[i] = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            if (map.Choice[i] != map.Initial[i] && !map.Initial[i].empty())
                ImGui::TextWrapped("Replaces %s · %s", RootLabel(map.Initial[i]).c_str(), map.Initial[i].c_str());
            ImGui::PopID();
        }
        return false;
    }

    bool changed = false;
    const auto fields = FootMapping::Read(cfg);
    if (ImGui::Button("Map humanoid joints")) BeginFootMapping(mesh);
    if (ImGui::CollapsingHeader("Current joints"))
        for (size_t i = 0; i < 7; ++i)
            ImGui::TextWrapped("%s · %s", FootMapping::Labels[i], RootLabel(fields[i]).c_str());
    const auto& root = m_Draft.Poses->Root;
    const auto wire = std::find_if(root.Wires.begin(), root.Wires.end(), [&](const auto& w) {
        return w.Destination == node.ID && w.Port == "Weight";
    });
    if (wire == root.Wires.end())
    {
        auto it = node.Defaults.find("Weight");
        double weight = it == node.Defaults.end() ? PoseInputs(PoseOp::Feet).at(1).Default : it->second;
        if (ImGui::InputDouble("Weight", &weight, 0, 0, "%.17g") && std::isfinite(weight))
        {
            node.Defaults["Weight"] = weight;
            changed = true;
        }
        ImGui::TextWrapped("Node weight · %.3g effective", std::clamp(weight, 0., 1.));
        if (it != node.Defaults.end() && ImGui::SmallButton("Reset weight"))
        {
            node.Defaults.erase("Weight");
            changed = true;
        }
    }
    else
    {
        auto driver = std::find_if(root.Nodes.begin(), root.Nodes.end(), [&](const auto& n) { return n.ID == wire->Source; });
        if (driver != root.Nodes.end())
        {
            ImGui::TextWrapped("Weight from %s", PoseLabel(root, *driver).c_str());
            if (driver->Op == PoseOp::Input && ImGui::SmallButton("Show input"))
            {
                m_ParameterFilter.Clear();
                m_Tool = Tool::Inputs;
            }
        }
    }
    if (ImGui::TreeNode("Contact settings"))
    {
        changed |= ImGui::DragFloat3("Left foot probe",&cfg.ProbeOffsets[0].x,.001f,-.5f,.5f,"%.3f");
        changed |= ImGui::DragFloat3("Right foot probe",&cfg.ProbeOffsets[1].x,.001f,-.5f,.5f,"%.3f");
        changed |= ImGui::SliderFloat("Sole offset",&cfg.Sole,0,.5f,"%.3f m");
        changed |= ImGui::SliderFloat("Query height",&cfg.CastHeight,.02f,1,"%.2f m");
        changed |= ImGui::SliderFloat("Pelvis limit",&cfg.PelvisLimit,0,.5f,"%.2f m");
        changed |= ImGui::DragFloatRange2("Plant / release",&cfg.PlantHeight,&cfg.ReleaseHeight,.001f,0,.5f,"%.3f m","%.3f m");
        changed |= ImGui::SliderFloat("Acquire",&cfg.AcquireSeconds,.017f,.5f,"%.3f s");
        changed |= ImGui::SliderFloat("Release",&cfg.ReleaseSeconds,.017f,.5f,"%.3f s");
        changed |= ImGui::DragFloatRange2("Knee limits",&cfg.MinKneeAngle,&cfg.MaxKneeAngle,.5f,0,180,"%.1f deg","%.1f deg");
        ImGui::TreePop();
    }
    return changed;
}

bool SkeletalGraphPanel::DrawReachInspector(const Ref<const MeshAsset>& mesh, Scene* scene)
{
    m_HighlightReach = -1;
    if (!m_Draft.Reach)
    {
        if (!ImGui::Button("Add Two-Bone IK")) return false;
        if (m_Draft.Poses)
        {
            auto& graph = m_Draft.Poses->Root;
            graph.Nodes.push_back({"node-"+std::to_string(uint64_t(UUID())),PoseOp::Reach,{},PoseType::Pose,{}});
            ConnectFinalReach(graph,graph.Nodes.back().ID);
        }
        else m_Draft.Reach.emplace().Space = ReachSpace::Model;
        return true;
    }

    ImGui::SeparatorText("Two-Bone Reach");

    auto& node = *m_Draft.Reach;
    const auto rig = mesh ? mesh->Geometry.Skeleton : nullptr;
    const auto keys = rig ? rig->NodeKeys() : std::vector<std::string_view>{};
    bool changed = false;
    const char* labels[] = {"Root joint", "Middle", "End joint"};
    const auto jointName = [&](const std::string& key) {
        const auto found = m_RootLabels.find(key);
        return found == m_RootLabels.end() ? (key.empty() ? "Unassigned" : key) : found->second;
    };
    const float jointField = ImGui::GetCursorScreenPos().x + 69.f;
    for (size_t i = 0; i < node.Joints.size(); ++i)
    {
        ImGui::PushID(labels[i]);
        ImGui::TextUnformatted(labels[i]);
        ImGui::SameLine();
        ImGui::SetCursorScreenPos({jointField, ImGui::GetCursorScreenPos().y});
        ImGui::SetNextItemWidth(-1);
        const bool open = ImGui::BeginCombo("##Joint", jointName(node.Joints[i]).c_str());
        if (ImGui::IsItemHovered() || open) m_HighlightReach = int(i);
        if (ImGui::IsItemHovered() && !node.Joints[i].empty()) ImGui::SetTooltip("%s", node.Joints[i].c_str());
        if (open)
        {
            for (const auto key : keys)
            {
                const std::string id(key);
                if (ImGui::Selectable(RootLabel(id).c_str(), node.Joints[i] == id))
                {
                    node.Joints[i] = id;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    if (rig && !rig->ResolveReachChain(node))
        ImGui::TextWrapped("Choose a root, its direct child, and a direct child of the middle joint.");
    int space = int(node.Space);
    if (ImGui::Combo("Space", &space, "Rig model\0World\0"))
    {
        node.Space = ReachSpace(space);
        if (node.Space == ReachSpace::Model) node.TargetEntity = 0;
        changed = true;
    }
    if (node.Space == ReachSpace::World)
    {
        const auto label = [&](uint64_t id) {
            if (!id) return std::string("Position");
            return scene && scene->IsEntityValid(id) ? scene->GetEntityByUUID(id).GetName() : std::string("Missing target");
        };
        const bool open = ImGui::BeginCombo("Target", label(node.TargetEntity).c_str());
        if (ImGui::IsItemHovered() || open) m_HighlightReach = 3;
        if (open)
        {
            if (ImGui::Selectable("Position", !node.TargetEntity)) { node.TargetEntity = 0; changed = true; }
            if (scene)
                for (const auto root : scene->GetChildren())
                    for (const auto id : scene->GetSubtree(scene->GetEntityByUUID(root)))
                        if (scene->IsEntityValid(id) && ImGui::Selectable((label(id) + "###" + std::to_string(id)).c_str(), node.TargetEntity == id))
                        { node.TargetEntity = id; changed = true; }
            ImGui::EndCombo();
        }
        if (node.TargetEntity) {
            if (scene && !scene->IsEntityValid(node.TargetEntity))
                ImGui::TextWrapped("Target #%llu is missing. Restore it or choose an entity or Position.",
                                   static_cast<unsigned long long>(node.TargetEntity));
            ImGui::TextWrapped("All rigs using this graph share target #%llu. Duplicates and prefab instances keep this target. Use a separate graph for a different target.",
                               static_cast<unsigned long long>(node.TargetEntity));
        }
    }
    if (!node.TargetEntity)
    {
        changed |= ImGui::DragFloat3("Target position", &node.Target.x, .01f);
        if (ImGui::IsItemHovered()) m_HighlightReach = 3;
    }
    changed |= ImGui::DragFloat3("Bend pole position", &node.Pole.x, .01f);
    if (ImGui::IsItemHovered()) m_HighlightReach = 4;
    if (!m_Draft.Poses) changed |= ImGui::SliderFloat("Weight",&node.Weight,0,1,"%.2f",ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::TreeNode("Bend limits"))
    {
        changed |= ImGui::DragFloat("Bend minimum (deg)", &node.MinAngle, .5f, 0, node.MaxAngle, "%.1f",
                                    ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::DragFloat("Bend maximum (deg)", &node.MaxAngle, .5f, node.MinAngle, 180, "%.1f",
                                    ImGuiSliderFlags_AlwaysClamp);
        ImGui::TreePop();
    }
    if (ImGui::Button("Remove Reach"))
    {
        if (m_Draft.Poses)
        {
            auto& graph = m_Draft.Poses->Root;
            const auto ik = std::find_if(graph.Nodes.begin(),graph.Nodes.end(),[](const auto& n){return n.Op==PoseOp::Reach;});
            if (ik!=graph.Nodes.end())
            {
                RemoveFinalReach(graph,ik->ID);
                graph.Nodes.erase(ik);
                m_InspectNode.clear();
            }
        }
        m_Draft.Reach.reset();
        return true;
    }
    return changed;
}

void SkeletalGraphPanel::DrawSceneRig(Scene& scene, Entity rig, const glm::mat4& viewProjection, glm::vec2 origin, glm::vec2 size) const
{
    if (rig.GetComponent<MeshRendererComponent>().SkeletalGraph != m_Reference) return;
    if (scene.IsRunning())
    {
        const auto mesh = scene.GetAssets()->Mesh(rig.GetComponent<MeshRendererComponent>().Mesh).Accepted;
        auto* live = mesh ? ObservedPlay(scene, rig.GetUUID(), *mesh) : nullptr;
        if (!live) return;
        if (m_Tool==Tool::Rig || m_InspectReachNode) DrawReachOverlay(live->InspectReach(),viewProjection*scene.GetRenderWorldTransform(rig),origin,size);
    }
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect({origin.x,origin.y},{origin.x+size.x,origin.y+size.y},true);
    float pelvis=0;
    if (m_ShowFeet)
        if (const auto* feet=scene.InspectFeet(rig.GetUUID(),pelvis))
        {
            const auto line=[&](glm::vec3 a,glm::vec3 b,ImU32 color)
            {
                const auto p=viewProjection*glm::vec4(a,1), q=viewProjection*glm::vec4(b,1);
                if (p.w<=.0001f || q.w<=.0001f) return;
                const auto screen=[&](glm::vec4 v){return ImVec2(origin.x+(.5f+.5f*v.x/v.w)*size.x,origin.y+(.5f-.5f*v.y/v.w)*size.y);};
                draw->AddLine(screen(p),screen(q),color,2);
            };
            DrawFootOverlay(*feet, pelvis, line);
        }
    for (auto id : scene.GetChildrenView(rig.GetUUID()))
    {
        auto child = scene.GetEntityByUUID(id);
        glm::vec3 position;
        if (!child.HasComponent<JointAttachmentComponent>() || !scene.JointAttachmentPosition(child,position)) continue;
        const auto clip = viewProjection*glm::vec4(position,1);
        if (clip.w <= .0001f) continue;
        const ImVec2 p{origin.x+(clip.x/clip.w*.5f+.5f)*size.x,origin.y+(.5f-clip.y/clip.w*.5f)*size.y};
        draw->AddCircle(p,5,IM_COL32(239,199,119,255),0,2);
        draw->AddText({p.x+8,p.y-6},IM_COL32(239,199,119,255),child.GetName().c_str());
    }
    draw->PopClipRect();
}

void SkeletalGraphPanel::DrawReachOverlay(const ReachDiagnostics& reach,const glm::mat4& viewProjection,glm::vec2 origin,glm::vec2 size) const
{
    if (!reach.HasLimb) return;
    const ImVec2 min{origin.x,origin.y}, max{origin.x+size.x,origin.y+size.y};
    auto visible = [&](glm::vec3 point){return (viewProjection*glm::vec4(point,1)).w > .0001f;};
    if (!std::all_of(reach.Solved.begin(),reach.Solved.end(),visible) ||
        !std::all_of(reach.Original.begin(),reach.Original.end(),visible) ||
        (reach.HasTarget && (!visible(reach.Target) || !visible(reach.Pole)))) return;
    const auto screen = [&](glm::vec3 model) {
        const auto clip = viewProjection * glm::vec4(model, 1);
        return ImVec2(min.x + (clip.x / clip.w * .5f + .5f) * size.x,
                      min.y + (.5f - clip.y / clip.w * .5f) * size.y);
    };
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(min, max, true);
    const auto original = IM_COL32(174, 195, 217, 180), solved = IM_COL32(77, 233, 193, 255);
    const auto gold = IM_COL32(255, 211, 101, 255), pole = IM_COL32(197, 155, 255, 255);
    if (m_ShowReachOverlay)
        for (size_t i = 1; i < reach.Solved.size(); ++i)
        {
            draw->AddLine(screen(reach.Original[i - 1]), screen(reach.Original[i]), original, 2);
            draw->AddLine(screen(reach.Solved[i - 1]), screen(reach.Solved[i]), solved, 2);
        }
    for (size_t i = 0; i < reach.Solved.size(); ++i)
        if (m_ShowReachOverlay || m_HighlightReach == int(i))
            draw->AddCircleFilled(screen(reach.Solved[i]), m_HighlightReach == int(i) ? 6.f : 3.f,
                                  m_HighlightReach == int(i) ? gold : solved);
    if (reach.HasTarget)
    {
        const auto target = screen(reach.Target);
        const float radius = m_HighlightReach == 3 ? 8.f : 5.f;
        if (m_ShowReachOverlay)
            draw->AddLine(screen(reach.Solved[2]), target, gold, 1);
        if (m_ShowReachOverlay || m_HighlightReach == 3)
        {
            draw->AddLine({target.x - radius, target.y}, {target.x + radius, target.y}, gold, 2);
            draw->AddLine({target.x, target.y - radius}, {target.x, target.y + radius}, gold, 2);
        }
        if (m_ShowReachOverlay || m_HighlightReach == 4)
        {
            draw->AddLine(screen(reach.Solved[1]), screen(reach.Pole), pole);
            draw->AddCircle(screen(reach.Pole), 5, pole);
        }
    }
    draw->PopClipRect();
}

void SkeletalGraphPanel::OpenClip(const Ref<const SkeletalAnimation>& clip, const SkeletalGraphState& state,
                                 const std::filesystem::path& source)
{
    auto preview = std::make_unique<SkeletalPlayback>(clip);
    preview->SetLoop(state.Loop);
    preview->SetRootMotion(state.Root);
    const auto path = source.empty() ? std::filesystem::path{} :
        Project::ResolveOwnedAsset(m_Assets->Root(), ClipMarkerPath(source));
    FileDocument file;
    if (!path.empty() && std::filesystem::exists(path)) file.Open(path, true);
    auto markers = path.empty() ? ClipMarkerLibrary{} : ReadClipMarkers(path);
    m_MarkerFile = std::move(file);
    m_MarkerPath = path;
    m_ClipMarkers = std::move(markers);
    m_MarkerClip = state.Clip;
    m_MarkersDirty = false;
    m_InspectedSource = source;
    m_InspectedLoop = state.Loop;
    m_InspectedRoot = state.Root;
    m_InspectedClip = clip;
    m_ClipPreview = std::move(preview);
    m_Playing = false;
    m_View.Reset();
    m_Error.clear();
}

std::string SkeletalGraphPanel::MarkerText() const
{
    if (m_MarkerPath.empty() || !m_InspectedClip)
        throw std::runtime_error("The clip marker document has no resolved source");
    for (const auto& marker : m_ClipMarkers.at(m_MarkerClip))
        if (marker.Time > m_InspectedClip->Info().Duration)
            throw std::runtime_error("Move or remove markers beyond this clip's duration");
    return WriteClipMarkers(m_ClipMarkers);
}

void SkeletalGraphPanel::SaveMarkers()
{
    if (!m_MarkersDirty) return;
    const auto bytes = MarkerText();
    if (m_MarkerFile.Path().empty())
        m_MarkerFile.Create(m_MarkerPath, bytes);
    else
        m_MarkerFile.Save(bytes, Resources::Get().UserData / "recovery");
    // A progress callback can edit this library during publication. Only the
    // submitted revision reached disk. Keep any newer draft in the close guard.
    try { m_MarkersDirty = MarkerText() != bytes; }
    catch (const std::exception& error)
    {
        m_MarkersDirty = true;
        throw std::runtime_error(std::string("Earlier markers saved. New edits need attention. ") + error.what());
    }
}

void SkeletalGraphPanel::DrawClipMarkers(bool editable)
{
    if (m_MarkerPath.empty()) return;
    ImGui::SeparatorText("Clip Markers");
    auto& markers = m_ClipMarkers[m_MarkerClip];
    const double duration = m_ClipPreview->Info().Duration;
    const auto origin = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const float line = ImGui::GetTextLineHeightWithSpacing();
    auto* draw = ImGui::GetWindowDrawList();
    const auto accent = IM_COL32(255, 211, 101, 255);
    draw->AddRectFilled(origin, {origin.x + width, origin.y + 4 * line}, IM_COL32(31, 39, 51, 255), 4);
    draw->AddLine({origin.x + 6, origin.y + line}, {origin.x + width - 6, origin.y + line}, IM_COL32(106, 127, 152, 255));
    const float ruler = std::max(1.f, width - 12);
    const float cursor = origin.x + 6 + float(m_ClipPreview->Time() / duration) * ruler;
    draw->AddLine({cursor, origin.y + 3}, {cursor, origin.y + 4 * line - 3}, IM_COL32(82, 224, 194, 255));
    draw->PushClipRect(origin, {origin.x + width, origin.y + 4 * line}, true);
    for (size_t i = 0; i < markers.size(); ++i)
    {
        const auto& marker = markers[i];
        const float x = origin.x + 6 + float(std::clamp(marker.Time / duration, 0., 1.)) * ruler;
        const float y = origin.y + line;
        draw->AddQuadFilled({x, y - 4}, {x + 4, y}, {x, y + 4}, {x - 4, y}, accent);
        const auto label = fmt::format("{}  {:.3f}s", marker.Name, marker.Time);
        const auto right = origin.x + width - ImGui::CalcTextSize(label.c_str()).x - 5;
        draw->AddText({std::max(origin.x + 4, std::min(x + 4, right)), y + 4 + float(i % 3) * line},
                      accent, label.c_str());
    }
    draw->PopClipRect();
    ImGui::Dummy({width, 4 * line});
    ImGui::BeginDisabled(!editable);
    for (size_t i = 0; i < markers.size(); ++i)
    {
        ImGui::PushID(int(i));
        auto& marker = markers[i];
        char name[65]{};
        marker.Name.copy(name, sizeof(name) - 1);
        if (ImGui::InputText("Name", name, sizeof(name)))
        {
            marker.Name = name;
            m_MarkersDirty = true;
        }
        constexpr double zero = 0;
        if (ImGui::SliderScalar("Time##Marker", ImGuiDataType_Double, &marker.Time, &zero, &duration, "%.3f s",
                                ImGuiSliderFlags_AlwaysClamp))
            m_MarkersDirty = true;
        if (ImGui::Button("Seek to marker"))
        {
            m_ClipPreview->Seek(marker.Time);
            m_Playing = false;
            m_View.Reset();
        }
        ImGui::SameLine();
        const bool remove = ImGui::Button("Remove");
        ImGui::PopID();
        if (remove)
        {
            markers.erase(markers.begin() + static_cast<std::ptrdiff_t>(i));
            m_MarkersDirty = true;
            break;
        }
    }
    ImGui::BeginDisabled(markers.size() >= ClipMarkerLimit);
    if (ImGui::Button("Add at playhead"))
    {
        markers.push_back({"Marker", m_ClipPreview->Time()});
        m_MarkersDirty = true;
    }
    ImGui::EndDisabled();
    if (m_MarkersDirty)
    {
        if (ImGui::Button("Save Markers"))
        {
            try
            {
                SaveMarkers();
                m_Assets->Refresh();
                m_Error = m_MarkersDirty ? "Earlier markers saved. New edits remain unsaved." : "";
            }
            catch (const PublicationError& error)
            {
                if (ReportConflict)
                    ReportConflict(PublicationError(error.Reason, std::string("Still unsaved: markers. ") + error.what()));
                else m_Error = error.what();
            }
            catch (const std::exception& error) { m_Error = error.what(); }
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard Marker Edits"))
        {
            try
            {
                FileDocument file;
                if (std::filesystem::exists(m_MarkerPath)) file.Open(m_MarkerPath, true);
                m_ClipMarkers = ReadClipMarkers(m_MarkerPath);
                m_MarkerFile = std::move(file);
                m_MarkersDirty = false;
                m_Error.clear();
            }
            catch (const std::exception& error) { m_Error = error.what(); }
        }
    }
    ImGui::EndDisabled();
}

static glm::vec2 NextSamplePosition(const std::vector<DirectionalSample>& points)
{
    constexpr std::array<glm::vec2,4> cardinal{{{0,1},{1,0},{0,-1},{-1,0}}};
    for (const auto p : cardinal)
        if (std::none_of(points.begin(),points.end(),[&](const auto& sample){return glm::distance(sample.Position,p)<1e-5f;}))
            return p;
    std::vector<double> angles;
    for (const auto& p : points) angles.push_back(std::atan2(p.Position.y,p.Position.x));
    std::sort(angles.begin(),angles.end());
    angles.push_back(angles.front()+6.283185307179586);
    double gap = 0, angle = 0;
    for (size_t i=1;i<angles.size();++i)
        if (angles[i]-angles[i-1]>gap) { gap=angles[i]-angles[i-1]; angle=angles[i-1]+gap*.5; }
    return {float(std::cos(angle)),float(std::sin(angle))};
}


static bool DrawBlendInspector(SkeletalGraph& graph, SkeletalGraphState& state, std::string& selectedSample, bool editing)
{
    bool changed = false;
    const char* label = state.Directional ? "Directional 2D" : state.Blend ? state.Blend->Parameter.c_str() : "Single clip";
    if (!editing && ImGui::BeginCombo("Blend input", label))
    {
        if (ImGui::Selectable("Single clip", !state.HasBlend()) && state.HasBlend())
        {
            state.Blend.reset();
            state.Directional.reset();
            changed = true;
        }
        if (ImGui::Selectable("Directional 2D", bool(state.Directional)) && !state.Directional)
        {
            state.Blend.reset();
            auto& directional = state.Directional.emplace();
            for (const auto& p : graph.Parameters)
                if (p.Type == GraphParameterType::Float)
                {
                    if (directional.ParameterX.empty()) directional.ParameterX = p.ID;
                    else { directional.ParameterY = p.ID; break; }
                }
            changed = true;
        }
        for (const auto& p : graph.Parameters)
        {
            if (p.Type != GraphParameterType::Float) continue;
            if (ImGui::Selectable(p.ID.c_str(), state.Blend && state.Blend->Parameter == p.ID) &&
                (!state.Blend || state.Blend->Parameter!=p.ID))
            {
                state.Directional.reset();
                if (!state.Blend) state.Blend.emplace();
                state.Blend->Parameter = p.ID;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    if (!editing) return changed;
    const auto stateName = [&](const std::string& id) {
        const auto it = std::find_if(graph.States.begin(), graph.States.end(), [&](const auto& s){ return s.ID == id; });
        return it == graph.States.end() ? "Missing clip state" : it->Name.c_str();
    };
    if (state.Directional)
    {
        auto& blend = *state.Directional;
        auto axis = [&](const char* name, std::string& value) {
            if (ImGui::BeginCombo(name,value.c_str()))
            {
                for (const auto& p : graph.Parameters)
                    if (p.Type == GraphParameterType::Float && ImGui::Selectable(p.ID.c_str(),value == p.ID))
                    {
                        value = p.ID;
                        changed = true;
                    }
                ImGui::EndCombo();
            }
        };
        if (!graph.Poses) { axis("Horizontal parameter",blend.ParameterX); axis("Vertical parameter",blend.ParameterY); }
        auto sample = std::find_if(blend.Points.begin(),blend.Points.end(),[&](const auto& p){return p.ID == selectedSample;});
        if (sample == blend.Points.end() && !blend.Points.empty()) sample = blend.Points.begin();
        if (sample != blend.Points.end())
        {
            ImGui::TextDisabled("Selected sample");
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##Sample", stateName(sample->ClipState)))
            {
                for (auto it = blend.Points.begin(); it != blend.Points.end(); ++it)
                    if (ImGui::Selectable((std::string(stateName(it->ClipState)) + "###" + it->ID).c_str(),it == sample)) { sample = it; selectedSample = it->ID; }
                ImGui::EndCombo();
            }
            ImGui::TextDisabled("Clip");
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##Sample clip",stateName(sample->ClipState)))
            {
                for (const auto& source : graph.States)
                    if (!source.HasBlend() && ImGui::Selectable(source.Name.c_str(),source.ID == sample->ClipState))
                    { sample->ClipState = source.ID; changed = true; }
                ImGui::EndCombo();
            }
            ImGui::TextDisabled("Position   X / Y");
            ImGui::SetNextItemWidth(-1);
            changed |= ImGui::InputFloat2("##Sample coordinates",&sample->Position.x,"%.2f");
            if (ImGui::SmallButton("Remove sample")) { blend.Points.erase(sample); changed = true; }
        }
        if (!graph.Poses && blend.Points.size() < 16 && ImGui::BeginCombo("Add sample","Select clip state"))
        {
            for (const auto& source : graph.States)
                if (!source.HasBlend() && ImGui::Selectable(source.Name.c_str()))
                {
                    glm::vec2 position = NextSamplePosition(blend.Points);
                    blend.Points.push_back({"sample-" + std::to_string(uint64_t(UUID())),source.ID,position});
                    changed = true;
                }
            ImGui::EndCombo();
        }
        return changed;
    }
    return changed;
}

bool SkeletalGraphPanel::PlaceBlendSample(const std::string& clip,const std::string& name,const std::filesystem::path& library,
                                         std::optional<glm::vec2> position,int hit)
{
    const auto owner = StateIndex();
    auto& states = m_Draft.States;
    if (owner>=states.size() || !m_RootLabelMesh || !m_RootLabelMesh->Geometry.Skeleton) return false;
    const auto& selected = states[owner];
    if (!selected.HasBlend()) return false;
    try
    {
        SkeletalClipLibrary external;
        if (!library.empty()) external=m_Assets->SkeletalClips(library);
        const auto* c=BlendAuthoring::Find(library.empty() ? m_RootLabelMesh->Geometry.Clips : external,clip);
        if (!c || c->Animation->RigFingerprint()!=m_RootLabelMesh->Geometry.Skeleton->RigFingerprint())
        {
            m_Error="Choose an available clip for this rig.";
            return false;
        }
    }
    catch (const std::exception& e) { m_Error=e.what(); return false; }
    if (selected.Blend && hit<0)
    {
        const auto& b=*selected.Blend;
        const double x=position ? position->x : BlendAuthoring::Position(b,b.Points.size())+1;
        if (!std::isfinite(x) || x<=b.Position || std::any_of(b.Points.begin(),b.Points.end(),
            [&](const auto& p){ return p.Position==x; }))
        {
            m_Error="Drop after the primary clip, at an unused position.";
            return false;
        }
    }
    if (hit==0)
    {
        if (states[owner].Blend) m_SelectedSample=states[owner].ID+"/0";
        if (states[owner].Clip==clip && states[owner].ClipMesh==library) return false;
        states[owner].Clip = clip;
        states[owner].ClipMesh = library;
        return true;
    }
    const auto size = selected.Directional ? selected.Directional->Points.size() : selected.Blend->Points.size();
    if ((hit<0 && size>=16) || hit>int(size)) return false;
    auto existing = std::find_if(states.begin(),states.end(),[&](const auto& motion) {
        return !motion.HasBlend() && motion.Clip==clip && motion.ClipMesh==library;
    });
    std::string source;
    if (existing != states.end()) source = existing->ID;
    else
    {
        if (states.size()>=128) return false;
        SkeletalGraphState motion;
        motion.ID = "motion-"+std::to_string(uint64_t(UUID()));
        motion.Name = name;
        for (unsigned suffix=2;std::any_of(states.begin(),states.end(),[&](const auto& s){return s.Name==motion.Name;});++suffix)
            motion.Name = name+" "+std::to_string(suffix);
        motion.Clip = clip;
        motion.ClipMesh = library;
        source = motion.ID;
        states.push_back(std::move(motion));
    }
    auto& motion = states[owner];
    if (motion.Directional)
    {
        auto& points = motion.Directional->Points;
        if (hit>0) { points[hit-1].ClipState = source; m_SelectedSample = points[hit-1].ID; }
        else
        {
            m_SelectedSample = "sample-"+std::to_string(uint64_t(UUID()));
            points.push_back({m_SelectedSample,source,position ? *position : NextSamplePosition(points)});
        }
    }
    else
    {
        auto& blend = *motion.Blend;
        if (hit>0)
        {
            if (blend.Points[hit-1].ClipState==source) return false;
            blend.Points[hit-1].ClipState = source;
            m_SelectedSample=motion.ID+"/"+std::to_string(hit);
        }
        else
        {
            const double x = position ? position->x : blend.Points.empty() ? blend.Position+1 : blend.Points.back().Position+1;
            const auto at = std::lower_bound(blend.Points.begin(),blend.Points.end(),x,[](const auto& p,double value){return p.Position<value;});
            m_SelectedSample=motion.ID+"/"+std::to_string(at-blend.Points.begin()+1);
            blend.Points.insert(at,{x,source});
        }
    }
    return true;
}

bool SkeletalGraphPanel::DrawSampleLibrary(const Ref<const MeshAsset>& mesh)
{
    const unsigned owner = StateIndex();
    const auto& motion = m_Draft.States[owner];
    if (!mesh) return false;
    if (motion.Blend && ImGui::BeginCombo("Primary clip","Replace take"))
    {
        bool replaced=false;
        for (const auto& clip : mesh->Geometry.Clips)
            if (clip.Animation && ImGui::Selectable((clip.Animation->Info().Name+"###"+clip.ID).c_str(),
                motion.ClipMesh.empty() && motion.Clip==clip.ID))
            {
                replaced=PlaceBlendSample(clip.ID,clip.Animation->Info().Name,{},std::nullopt,0);
                break;
            }
        ImGui::EndCombo();
        if (replaced) return true;
    }
    if ((motion.Directional && motion.Directional->Points.size() >= 16) ||
        (motion.Blend && motion.Blend->Points.size() >= 16)) return false;
    if (!ImGui::BeginCombo("Add clip","Choose a take")) return false;
    bool added = false;
    for (const auto& clip : mesh->Geometry.Clips)
    {
        const auto& name = clip.Animation->Info().Name;
        ImGui::PushID(clip.ID.c_str());
        const bool pick = ImGui::Selectable(name.c_str());
        ImGui::PopID();
        if (!pick) continue;
        added = PlaceBlendSample(clip.ID,name,{},std::nullopt);
        break;
    }
    ImGui::EndCombo();
    return added;
}

bool SkeletalGraphPanel::DrawClips(const Ref<const MeshAsset>& mesh, const Entity* rig)
{
    bool changed = false;
    ImGui::InputTextWithHint("##FilterClips", "Filter clips", m_Filter, sizeof(m_Filter));
    const bool library = m_Tool == Tool::Clips || m_Draft.States.empty();
    auto& selected = library ? m_LibraryClip : m_Draft.States[StateIndex()];
    if (ImGui::TreeNode("Clip library"))
    {
    auto meshSource = selected.ClipMesh.extension() == ".hmesh" ? selected.ClipMesh : std::filesystem::path{};
    auto clipSource = selected.ClipMesh.extension() == ".hclips" ? selected.ClipMesh : std::filesystem::path{};
    if (AssetPicker("MeshClipLibrary", "Imported mesh", meshSource, ".hmesh", m_Assets, m_MeshClipPicker))
    {
        selected.ClipMesh = std::move(meshSource);
        selected.Clip.clear();
        changed = true;
    }
    if (AssetPicker("StandaloneLibrary", "Clip asset", clipSource, ".hclips", m_Assets, m_StandaloneClipPicker))
    {
        selected.ClipMesh = std::move(clipSource);
        selected.Clip.clear();
        changed = true;
    }
        ImGui::TreePop();
    }
    SkeletalClipLibrary available;
    try
    {
        available = selected.ClipMesh.empty() ? (mesh ? mesh->Geometry.Clips : SkeletalClipLibrary{}) :
            m_Assets->SkeletalClips(selected.ClipMesh);
    }
    catch (const std::exception &error)
    {
        ImGui::TextWrapped("%s", error.what());
    }
    const bool compatible = mesh && mesh->Geometry.Skeleton && !available.empty() &&
        mesh->Geometry.Skeleton->RigFingerprint() == available.front().Animation->RigFingerprint();
    Ref<const SkeletalAnimation> selectedClip;
    if (compatible)
    {
        const auto clip = std::find_if(available.begin(), available.end(), [&](const auto& entry) {
            return entry.ID == selected.Clip;
        });
        if (clip != available.end()) selectedClip = clip->Animation;
    }
    if (!compatible)
        ImGui::TextWrapped("%s", !mesh ? "Select a skinned Mesh Renderer." :
                           available.empty() ? "No clips here. Choose a clip library." :
                           "Rig mismatch. Choose clips imported for this skeleton.");
    else if (library)
        ImGui::TextWrapped("Drag a take onto the canvas. To change a state, use Details > Assign clip.");
    else
        ImGui::TextWrapped("Assign a compatible take to %s", selected.Name.c_str());
    if (!library && selectedClip && ImGui::CollapsingHeader("Root motion"))
    {
        ImGui::SetNextItemWidth(-1.f);
        if (ImGui::BeginCombo("##Locomotion root", RootLabel(selected.Root.Node).c_str()))
        {
            if (ImGui::Selectable("Unassigned", selected.Root.Node.empty()))
            {
                selected.Root = {};
                changed = true;
            }
            for (const auto key : selectedClip->NodeKeys())
            {
                const std::string node(key);
                if (ImGui::Selectable(RootLabel(node).c_str(), selected.Root.Node == key))
                {
                    selected.Root.Node = node;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::BeginDisabled(selected.Root.Node.empty());
        int mode = int(selected.Root.Policy);
        ImGui::SetNextItemWidth(-1.f);
        if (ImGui::Combo("##Root policy", &mode, "In Place\0Extract XZ + Yaw\0Keep in Pose\0"))
        {
            selected.Root.Policy = RootPolicy(mode);
            changed = true;
        }
        float angle = float(glm::degrees(selected.Root.RigToActorYaw));
        ImGui::SetNextItemWidth(-1.f);
        if (ImGui::DragFloat("##Rig to actor", &angle, 1, -360, 360, "Rig to actor %.1f deg"))
        {
            selected.Root.RigToActorYaw = glm::radians(double(angle));
            changed = true;
        }
        ImGui::EndDisabled();
        ImGui::TextWrapped("Right-handed XZ, +Y yaw, actor forward -Z.");
        if (!m_Draft.LocomotionRoles.empty() && selected.Root.Policy == RootPolicy::KeepInPose)
            ImGui::TextDisabled("Standalone clip preview only");
    }
    ImGui::BeginDisabled(m_MarkersDirty);
    if (selectedClip && ImGui::Button("Open Clip Document"))
    {
        try
        {
            auto source = selected.ClipMesh;
            if (source.empty() && rig)
                source = Entity(*rig).GetComponent<MeshRendererComponent>().Mesh;
            OpenClip(selectedClip, selected, source);
            m_Tool = Tool::Preview;
        }
        catch (const std::exception& error) { m_Error = error.what(); }
    }
    ImGui::EndDisabled();
    ImGui::Separator();
    for (const auto &clip : available)
    {
            const auto &label = clip.Animation->Info().Name;
            if (label.find(m_Filter) == std::string::npos) continue;
            const bool duplicate = std::count_if(available.begin(), available.end(), [&](const auto &other) {
                return other.Animation->Info().Name == label;
            }) > 1;
            const auto display = duplicate ? label + "  ·  " + clip.ID.substr(0, 8) : label;
            ImGui::PushID(clip.ID.c_str());
            ImGui::BeginDisabled(!compatible);
            if (ImGui::Selectable(display.c_str(), selected.Clip == clip.ID))
            {
                selected.Clip = clip.ID;
                changed = true;
            }
            if (compatible && ImGui::BeginDragDropSource())
            {
                m_ClipPair = {};
                m_DragClipName = label;
                m_DragClip = clip.ID;
                m_DragClipSource = selected.ClipMesh;
                ImGui::SetDragDropPayload("HZ_GRAPH_CLIP", &m_Identity, sizeof(m_Identity));
                ImGui::TextUnformatted(label.c_str());
                ImGui::EndDragDropSource();
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !compatible)
                ImGui::SetTooltip("Local Pose cannot connect: the source rig differs from the character rig");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%.2f seconds", clip.Animation->Info().Duration);
            ImGui::PopID();
        }
    return changed && !library;
}

void SkeletalGraphPanel::DrawLiveSelection(const SkeletalGraphPlayback& live,const Scene::CharacterMotion* motion)
{
    const auto& graph = live.Graph().Definition;
    const auto evaluated = live.Inspect();
    auto bar = [](const char* label,double value) {
        ImGui::TextUnformatted(label);
        char percent[16];
        std::snprintf(percent,sizeof(percent),"%.0f%%",100*value);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram,{.20f,.58f,.43f,1});
        ImGui::ProgressBar(float(value),{std::min(240.f,ImGui::GetContentRegionAvail().x),ImGui::GetTextLineHeight()},percent);
        ImGui::PopStyleColor();
    };
    if (m_StateMachine && !m_EditingBlend)
    {
        if (!evaluated.MachineActive) { ImGui::TextDisabled("State machine inactive"); return; }
        const int selection = EdgeIndex();
        if (selection>=0)
        {
            const auto& edge = m_Draft.Transitions[selection];
            if (evaluated.Transitioning && evaluated.TransitionID==edge.ID) bar("Crossfade",evaluated.Weight);
            ImGui::TextDisabled("%s", m_Paused ? "Paused" : "Playing");
            ImGui::TextWrapped("%s   %.2f s",graph.States[evaluated.Active].Name.c_str(),evaluated.SourceTime);
        }
        else
        {
            ImGui::SeparatorText("State");
            ImGui::TextWrapped("%s",m_Draft.States[StateIndex()].Name.c_str());
            if (ImGui::Button("Open state pose")) OpenState(StateIndex());
            ImGui::TextDisabled("%s", m_Paused ? "Paused" : "Playing");
            ImGui::TextWrapped("%s   %.2f s",graph.States[evaluated.Active].Name.c_str(),evaluated.SourceTime);
        }
        return;
    }
    const auto& body = m_Scope.empty() ? m_Draft.Poses->Root : m_Draft.Poses->States.at(m_Scope);
    auto node = std::find_if(body.Nodes.begin(),body.Nodes.end(),[&](const auto& n){return n.ID==m_InspectNode;});
    if (m_EditingBlend)
    {
        ImGui::SeparatorText("Sample weights");
        const auto& owner = m_Draft.States[StateIndex()];
        auto running = live.InspectNode(m_StateMachine ? owner.ID : m_Scope,m_StateMachine ? "motion" : m_InspectNode);
        if (!running || running->Motion<0) { ImGui::TextDisabled("Inactive"); return; }
        const auto& sourceMotion = graph.States.at(unsigned(running->Motion));
        if (auto fan = live.InspectDirectional(*running))
        {
            bar("Neutral",fan->Neutral);
            for (const auto& p : sourceMotion.Directional->Points)
            {
                const auto source = std::find_if(graph.States.begin(),graph.States.end(),[&](const auto& s){return s.ID==p.ClipState;});
                if (source!=graph.States.end() && (p.ID==fan->SampleA || p.ID==fan->SampleB))
                    bar(source->Name.c_str(),p.ID==fan->SampleA ? fan->WeightA : fan->WeightB);
            }
        }
        else if (sourceMotion.Blend)
        {
            const auto pair = live.InspectLinear(unsigned(running->Motion));
            const auto sampleName = [&](size_t index) {
                if (!index) return sourceMotion.Name.c_str();
                const auto& id = sourceMotion.Blend->Points.at(index-1).ClipState;
                auto state = std::find_if(graph.States.begin(),graph.States.end(),[&](const auto& s){return s.ID==id;});
                return state==graph.States.end() ? "Sample" : state->Name.c_str();
            };
            bar(sampleName(pair.Lower),1.-pair.UpperWeight);
            if (pair.UpperWeight>0) bar(sampleName(pair.Upper),pair.UpperWeight);
        }
        return;
    }
    if (m_Tool==Tool::Rig || (node!=body.Nodes.end() && node->Op==PoseOp::Reach))
    {
        m_InspectReachNode = true;
        ImGui::SeparatorText("Two-Bone IK");
        ImGui::TextWrapped("%s",live.InspectReach().Status.c_str());
        if (graph.Reach) for (const auto& joint : graph.Reach->Joints) ImGui::TextWrapped("%s",RootLabel(joint).c_str());
    }
    else if (node!=body.Nodes.end())
    {
        ImGui::SeparatorText(PoseOpName(node->Op));
        if (auto running = live.InspectNode(m_Scope,node->ID))
        {
            bar("Contribution",running->Weight);
            if (running->Motion>=0 || node->Op==PoseOp::Machine)
            {
                ImGui::Text("Clip time   %.2f s",running->Time);
                bar("Phase",running->Phase);
            }
        }
        else ImGui::TextDisabled("Inactive");
    }
    else ImGui::TextDisabled("Select a node");
    if (motion && m_Tool==Tool::Rig)
    {
        ImGui::SeparatorText("Root motion");
        ImGui::TextUnformatted(motion->Blocked ? "Blocked" : motion->RootDriven ? "Driving character" : "In place");
        ImGui::Text("Travel   %.3f m / tick",glm::length(motion->ResolvedPlanar));
    }
}

bool SkeletalGraphPanel::DrawStateProperties()
{
    bool changed = false;
    auto &player = m_Draft.States[StateIndex()];

    changed |= ImGui::InputText("State name", &player.Name);
    if (m_Draft.LocomotionRoles.empty())
    {
        const auto& body = m_Draft.Poses->States.at(player.ID);
        const bool simple = std::all_of(body.Nodes.begin(),body.Nodes.end(),[&](const auto& n) {
            if (!n.Defaults.empty()) return false;
            if (n.ID=="output") return n.Op==PoseOp::Output;
            if (n.ID=="motion") return n.Binding==player.ID &&
                n.Op==(player.Blend ? PoseOp::Linear : player.Directional ? PoseOp::Directional : PoseOp::Player);
            return n.Op==PoseOp::Input &&
                ((n.ID=="axis-X" && ((player.Blend && n.Binding==player.Blend->Parameter) ||
                    (player.Directional && n.Binding==player.Directional->ParameterX))) ||
                 (n.ID=="axis-Y" && player.Directional && n.Binding==player.Directional->ParameterY));
        }) && body.Nodes.size()>=2 && body.Wires.size()+1==body.Nodes.size() &&
            std::all_of(body.Wires.begin(),body.Wires.end(),[](const auto& w) {
                return (w.ID=="final" && w.Source=="motion" && w.Destination=="output" && w.Port=="Pose") ||
                    (w.Destination=="motion" && w.Source==w.ID && (w.Port=="X" || w.Port=="Y") && w.ID=="axis-"+w.Port);
            });
        if (simple && DrawBlendInspector(m_Draft,player,m_SelectedSample,m_EditingBlend))
        {
            if (m_Draft.Poses) m_Draft.Poses->States[player.ID] = MigratePoseGraph(m_Draft).States.at(player.ID);
            changed = true;
        }
        if (player.HasBlend() && !m_EditingBlend && ImGui::Button("Edit blend")) OpenBlend(StateIndex());
        if (m_EditingBlend) return changed;
    }
    if (m_Draft.LocomotionRoles.empty() && ImGui::Checkbox("Terminal", &player.Terminal))
    {
        if (player.Terminal) player.Loop = false;
        changed = true;
    }
    if (player.Terminal) ImGui::TextWrapped("Terminal states cannot exit. For Jump, turn off Loop and leave Terminal off.");
    if (m_Draft.LocomotionRoles.empty() || m_Draft.GroundRole(StateIndex()))
    {
        if (m_Draft.Entry == StateIndex()) ImGui::TextUnformatted("Entry state");
        else if (ImGui::Button("Set Entry")) { m_Draft.Entry = StateIndex(); changed = true; }
        DrawRuleLinks(StateIndex());
    }
    else
    {
        const char* condition = StateIndex() == SkeletalGraph::Jump ? "Accepted jump" :
            StateIndex() == SkeletalGraph::Fall ? "Lost support or reached the apex" :
            StateIndex() == SkeletalGraph::Land ? "Ground contact, then exit at clip end" :
            "Grounded turn request, then exit at clip end";
        ImGui::TextWrapped("%s", condition);
    }
    if (!player.Clip.empty() && m_RootLabelMesh && player.ClipMesh.empty())
        for (const auto& take : m_RootLabelMesh->Geometry.Clips)
            if (take.ID == player.Clip)
                ImGui::TextWrapped("Take · %s", take.Animation->Info().Name.c_str());
    const auto& playerBody=m_Draft.Poses->States.at(player.ID);
    if (!player.HasBlend() && std::any_of(playerBody.Nodes.begin(),playerBody.Nodes.end(),[&](const auto& n) {
            return n.ID=="motion" && n.Op==PoseOp::Player && n.Binding==player.ID;
        }) && ImGui::Button("Assign clip"))
    {
        OpenState(StateIndex());
        m_InspectNode = "motion";
        m_Tool = Tool::Selection;
    }

    if (!player.Terminal && (!m_Draft.HasAirborne() || StateIndex() != m_Draft.Role(SkeletalGraph::Land)))
        changed |= ImGui::Checkbox("Loop", &player.Loop);
    double rate=player.Rate;
    constexpr double low=.05, high=16;
    if (ImGui::DragScalar("Rate",ImGuiDataType_Double,&rate,.05f,&low,&high,"%.17g",ImGuiSliderFlags_NoRoundToFormat)) {
        if (!std::isfinite(rate) || rate<=0 || rate>high)
            ImGui::TextWrapped("Enter a rate above 0 and at most 16.");
        else if (player.Rate!=rate) { player.Rate=rate; changed=true; }
    }
    float start=float(player.Start);
    if (ImGui::DragFloat("Start (s)", &start, .05f, 0, 60))
    { player.Start = start; changed = true; }
    return changed;
}

bool SkeletalGraphPanel::DrawController()
{
    bool changed = false;
    if (!m_Draft.LocomotionRoles.empty())
    {
        if (ImGui::Button("Edit as authored states")) ImGui::OpenPopup("Controller bindings");
        if (ImGui::BeginPopup("Controller bindings"))
        {
            ImGui::TextWrapped("Use authored transitions for this graph. This removes automatic controller role bindings for jumps, landings and turns. You can undo this edit.");
            if (ImGui::Button("Use authored transitions"))
            {
                m_Draft.LocomotionRoles.clear();
                changed = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    if (m_Draft.LocomotionRoles.size() == SkeletalGraph::Jump && ImGui::Button("Add Jump, Fall and Land"))
    {
        m_Draft.EnableAirborne();
        if (m_Draft.Poses)
        {
            const auto migrated = MigratePoseGraph(m_Draft);
            for (const auto& [id,body] : migrated.States) m_Draft.Poses->States.try_emplace(id,body);
        }
        m_SelectedState = m_Draft.States[SkeletalGraph::Jump].ID;
        m_SelectedEdge.clear();
        changed = true;
    }
    if (m_Draft.HasAirborne())
    {
        float fade = float(m_Draft.AirFade);
        if (ImGui::DragFloat("Airborne fade (s)", &fade, .01f, 0, 1))
        {
            m_Draft.AirFade = fade;
            changed = true;
        }
    }
    return changed;
}

void SkeletalGraphPanel::DrawPreview(const Ref<const MeshAsset>& mesh, Scene* scene, const Entity* rig, bool editable)
{
    if (!m_ClipPreview && !CurrentPreview())
    {
        ImGui::TextDisabled("Preview unavailable");
        return;
    }
    if (m_Draft.Feet) ImGui::TextWrapped("Pose only · Test contacts in Play");
    {
        ImGui::Checkbox("Skeleton", &m_ShowSkeleton);
        if (scene && rig) { ImGui::SameLine(); ImGui::Checkbox("Sockets", &m_ShowAttachments); }
    }
    if (m_Draft.Reach && !m_ClipPreview)
        ImGui::Checkbox("Reach overlay", &m_ShowReachOverlay);
    if (!m_ClipPreview)
        try { DrawCharacter(mesh, scene, rig); }
        catch (const std::exception& e) { ImGui::TextWrapped("%s", e.what()); }

    {
        if (m_ClipPreview)
        {
            ImGui::TextUnformatted(m_ClipPreview->Info().Name.c_str());
            ImGui::BeginDisabled(m_MarkersDirty);
            if (ImGui::Button("Return to graph"))
            {
                m_ClipPreview.reset();
                m_InspectedClip.reset();
                m_Playing = false;
                m_View.Reset();
            }
            ImGui::EndDisabled();
        }
        ImGui::BeginDisabled(!m_ClipPreview && !m_Preview);
        if (ImGui::Button(m_Playing ? "Pause" : "Play")) m_Playing = !m_Playing;
        ImGui::SameLine();
        if (ImGui::Button("Step"))
        {
            m_Playing = false;
            if (m_ClipPreview) m_ClipPreview->Advance(1. / 60);
            else if (m_Preview)
            {
                if (m_Preview->Advance(PhysicsClock3D::Interval, m_Preview->ExtractsRootMotion())) m_View.Reset();
                m_PreviewSeconds += PhysicsClock3D::Interval;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset"))
        {
            if (m_ClipPreview) m_ClipPreview->Seek(0);
            else if (m_Preview)
            {
                m_Preview->Reset();
                m_PreviewSeconds = 0;
                m_PreviewClock = {};
                m_PreviewSpeed = m_Preview->Inspect().Speed;
                m_PreviewGrounded = true;
                m_PreviewRising = false;
            }
            m_View.Reset();
        }
        ImGui::EndDisabled();
        if (m_ClipPreview)
        {
            auto time = m_ClipPreview->Time();
            const auto duration = double(m_ClipPreview->Info().Duration);
            constexpr double start = 0;
            ImGui::SliderFloat("Playback rate", &m_PlaybackRate, .1f, 3.f, "%.2fx");
            if (ImGui::Checkbox("Loop preview", &m_InspectedLoop)) m_ClipPreview->SetLoop(m_InspectedLoop);
            if (ImGui::SliderScalar("Time", ImGuiDataType_Double, &time, &start, &duration, "%.3f s"))
            {
                m_Playing = false;
                m_ClipPreview->Seek(time);
                m_View.Reset();
            }
        }
        else if (m_Preview)
        {
            if (ImGui::CollapsingHeader("Timeline"))
            {
                ImGui::SliderFloat("Playback rate", &m_PlaybackRate, .1f, 3.f, "%.2fx");
                int tick = int(std::min(600., std::round(m_PreviewSeconds / PhysicsClock3D::Interval)));
                if (ImGui::SliderInt("Seek from entry", &tick, 0, 600, "tick %d")) SeekPreview(tick);
                ImGui::TextDisabled("%.3f s   /   60 Hz", m_PreviewSeconds);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Seek holds current parameter values from entry. Trigger pulses apply during playback.");
            }
            for (const auto& p : m_Preview->Graph().Definition.Parameters)
            {
                const auto v = m_Preview->ParameterValue(p.ID);
                if (p.Type == GraphParameterType::Float)
                {
                    auto f = float(v);
                    if (ImGui::DragFloat(p.ID.c_str(), &f, .05f))
                    {
                        m_Preview->SetFloat(p.ID, f);
                        if (p.ID == "Speed") m_PreviewSpeed = f;
                    }
                }
                else if (p.Type == GraphParameterType::Boolean)
                {
                    bool b = v != 0;
                    if (ImGui::Checkbox(p.ID.c_str(), &b)) m_Preview->SetBool(p.ID, b);
                }
                else if (p.Type == GraphParameterType::Integer)
                {
                    int i = int(v);
                    if (ImGui::InputInt(p.ID.c_str(), &i)) m_Preview->SetInteger(p.ID, i);
                }
                else if (p.Type == GraphParameterType::Target)
                {
                    auto target = m_Preview->TargetValue(p.ID);
                    if (ImGui::DragFloat3(p.Label().c_str(),&target.x,.01f)) m_Preview->SetTarget(p.ID,target);
                }
                else if (ImGui::Button(p.Label().c_str())) m_Preview->SetTrigger(p.ID);
            }
            if (m_Preview->Graph().Definition.HasTurns())
            {
                if (ImGui::Button("Preview left turn")) m_Preview->RequestTurn(1);
                ImGui::SameLine();
                if (ImGui::Button("Preview right turn")) m_Preview->RequestTurn(-1);
            }
            if (m_Preview->Graph().Definition.HasAirborne())
            {
                const bool jump = ImGui::Button("Jump");
                if (jump)
                {
                    m_PreviewGrounded = false;
                    m_PreviewRising = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Fall"))
                {
                    m_PreviewGrounded = false;
                    m_PreviewRising = false;
                }
                ImGui::SameLine();
                const bool land = ImGui::Button("Land") && !m_PreviewGrounded;
                if (land)
                {
                    m_PreviewGrounded = true;
                    m_PreviewRising = false;
                }
                m_Preview->SetCharacterMotion(m_PreviewSpeed, m_PreviewSpeed, m_PreviewGrounded, m_PreviewRising, jump, land);
            }
        }
        if (m_ClipPreview)
        {
            DrawClipMarkers(editable);
            DrawTrajectory(m_InspectedClip, m_InspectedRoot, m_ClipPreview->Time());
            try { DrawCharacter(mesh, scene, rig); }
            catch (const std::exception& e) { ImGui::TextWrapped("%s", e.what()); }
        }
    }
}

bool SkeletalGraphPanel::DrawInputs(SkeletalGraphPlayback* live, Scene* scene, const Entity* rig, bool editable)
{
    bool changed = false;
    const uint64_t actor = rig ? uint64_t(Entity(*rig).GetUUID()) : 0;
    if (live && rig) ImGui::TextDisabled("Play · %s",Entity(*rig).GetName().c_str());
    else ImGui::TextDisabled("Authored defaults");
    if (!live && m_Draft.LocomotionRoles.empty() && m_Draft.Parameters.empty())
        ImGui::TextWrapped("With a Character Controller, add Speed (Float) and Grounded (Boolean). IDs are case sensitive.");
    if (live)
    {
        bool write = m_OverrideActor == actor && actor != 0;
        if (ImGui::Checkbox("Test this actor",&write)) m_OverrideActor = write ? actor : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Send a temporary input to this instance. Gameplay may change it on the next tick.");
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##Find inputs","Search inputs",m_ParameterFilter.InputBuf,sizeof(m_ParameterFilter.InputBuf))) m_ParameterFilter.Build();
    for (const auto& param : live ? live->Graph().Definition.Parameters : m_Draft.Parameters)
    {
        if (!m_ParameterFilter.PassFilter(param.Label().c_str()) && !m_ParameterFilter.PassFilter(param.ID.c_str())) continue;
        ImGui::PushID(param.ID.c_str());
        const auto type = size_t(param.Type);
        constexpr const char* symbols[]{"B","f","#","!","V"};
        constexpr ImVec4 colors[]{{.91f,.55f,.62f,1},{.70f,.83f,.49f,1},{.48f,.70f,.94f,1},{.99f,.70f,.34f,1},{.79f,.65f,.94f,1}};
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(colors[type],"%s",symbols[type]);
        ImGui::SameLine();
        ImGui::Selectable(param.Label().c_str(),false,ImGuiSelectableFlags_None,{std::max(50.f,ImGui::GetContentRegionAvail().x-84.f),ImGui::GetFrameHeight()});
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Script parameter: %s",param.ID.c_str());
        if (!live && editable && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
        {
            m_DragInput = param.ID;
            ImGui::SetDragDropPayload("HZ_GRAPH_INPUT",&m_Identity,sizeof(m_Identity));
            ImGui::TextUnformatted(param.Label().c_str());
            ImGui::EndDragDropSource();
        }
        bool remove = false;
        if (!live && editable && ImGui::BeginPopupContextItem("Edit input"))
        {
            if (ImGui::IsWindowAppearing()) m_Rename = param.Label();
            ImGui::InputText("Name",&m_Rename);
            auto it = std::find_if(m_Draft.Parameters.begin(),m_Draft.Parameters.end(),[&](const auto& p){return p.ID == param.ID;});
            ImGui::BeginDisabled(m_Rename.empty() || m_Rename.size()>80 || std::any_of(m_Draft.Parameters.begin(),m_Draft.Parameters.end(),[&](const auto& p){return p.ID != param.ID && p.Label() == m_Rename;}));
            if (ImGui::Button("Rename")) { it->Name = m_Rename; changed = true; ImGui::CloseCurrentPopup(); }
            ImGui::EndDisabled();
            const auto uses = [&](const PoseSubgraph& g){return std::any_of(g.Nodes.begin(),g.Nodes.end(),[&](const auto& n){return n.Op == PoseOp::Input && n.Binding == param.ID;});};
            const bool referenced = (!m_Draft.LocomotionRoles.empty() && param.ID == "Speed") || uses(m_Draft.Poses->Root) ||
                std::any_of(m_Draft.Poses->States.begin(),m_Draft.Poses->States.end(),[&](const auto& body){return uses(body.second);}) ||
                std::any_of(m_Draft.States.begin(),m_Draft.States.end(),[&](const auto& s){return (s.Blend && s.Blend->Parameter == param.ID) ||
                    (s.Directional && (s.Directional->ParameterX == param.ID || s.Directional->ParameterY == param.ID));}) ||
                std::any_of(m_Draft.Transitions.begin(),m_Draft.Transitions.end(),[&](const auto& t){return std::any_of(t.Conditions.begin(),t.Conditions.end(),[&](const auto& c){return c.Parameter == param.ID;});});
            ImGui::BeginDisabled(referenced);
            remove = ImGui::Button("Delete input");
            ImGui::EndDisabled();
            if (referenced) ImGui::TextDisabled("Used by the graph");
            ImGui::EndPopup();
        }
        ImGui::SameLine(std::max(ImGui::GetCursorPosX()+80,ImGui::GetWindowContentRegionMax().x-76));
        ImGui::SetNextItemWidth(72);
        const bool readonly = live ? m_OverrideActor != actor || !scene || !rig : !editable;
        ImGui::BeginDisabled(readonly);
        const auto observed = live ? live->InspectInput(size_t(&param-live->Graph().Definition.Parameters.data())) :
            SkeletalGraphPlayback::LatchedInput{param.Default,param.Target,SkeletalGraphPlayback::InputSource::Default};
        double value = observed.Value;
        bool edit = false;
        if (param.Type == GraphParameterType::Float) edit = ImGui::InputDouble("##value",&value,0,0,"%.3g");
        if (param.Type == GraphParameterType::Integer)
        { int v = int(value); edit = ImGui::InputInt("##value",&v,0,0); value = v; }
        if (param.Type == GraphParameterType::Boolean)
        { bool v = value != 0; edit = ImGui::Checkbox("##value",&v); value = v; }
        if (param.Type == GraphParameterType::Target)
        {
            auto target = observed.Target;
            if (ImGui::DragFloat3("##target",&target.x,.01f,0,0,"%.2f"))
            {
                if (live && rig && scene)
                {
                    if (scene->SetAnimationGraphTarget(Entity(*rig),param.ID,target)) live->MarkActorTest(param.ID);
                }
                else { m_Draft.Parameters[size_t(&param-m_Draft.Parameters.data())].Target = target; changed = true; }
            }
        }
        if (param.Type == GraphParameterType::Trigger)
        {
            if (live) { edit = ImGui::SmallButton("Fire"); value = 1; }
            else ImGui::TextDisabled("Pulse");
        }
        ImGui::EndDisabled();
        if (live && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            using Source = SkeletalGraphPlayback::InputSource;
            ImGui::SetTooltip("%s",observed.Source == Source::ActorTest ? "Last evaluated input: temporary actor test" :
                observed.Source == Source::Gameplay ? "Last evaluated input: gameplay" : "Evaluating the graph default");
        }
        const bool fresh = (live ? live->Graph().Definition : m_Draft).LocomotionRoles.empty();
        const bool supplied = (param.Type == GraphParameterType::Float && param.ID == "Speed") ||
            (fresh && ((param.Type == GraphParameterType::Float && param.ID == "ResolvedSpeed") ||
                       (param.Type == GraphParameterType::Boolean && (param.ID == "Grounded" || param.ID == "Rising")) ||
                       (param.Type == GraphParameterType::Integer && param.ID == "Turn") ||
                       (param.Type == GraphParameterType::Trigger && (param.ID == "Jumped" || param.ID == "Landed"))));
        using Source = SkeletalGraphPlayback::InputSource;
        const char* owner = live ? (observed.Source == Source::ActorTest ? "Actor test" :
            observed.Source == Source::Gameplay ? "Gameplay" : "Default") :
            supplied ? "Controller when active" : "Default or script";
        ImGui::TextWrapped("%s · %s · %s", param.ID.c_str(), PoseTypeName(PoseType(param.Type)), owner);
        if (edit && live)
        {
            if (!scene->SetAnimationGraphParameter(Entity(*rig),param.ID,param.Type,value)) m_Error = "Gameplay owns this input or rejected its value.";
            else live->MarkActorTest(param.ID);
        }
        else if (edit)
        {
            const auto i = size_t(&param-m_Draft.Parameters.data());
            m_Draft.Parameters[i].Default = value;
            changed = true;
        }
        ImGui::PopID();
        if (remove)
        {
            m_Draft.Parameters.erase(m_Draft.Parameters.begin()+(&param-m_Draft.Parameters.data()));
            changed = true;
            break;
        }
    }
    if (editable && !live)
    {
        if (ImGui::SmallButton("+ Input")) m_NewInput = !m_NewInput;
        if (m_NewInput)
        {
            ImGui::SetNextItemWidth(124);
            ImGui::InputText("Name",&m_ParameterID);
            ImGui::SetNextItemWidth(96);
            ImGui::Combo("Type",&m_ParameterType,"Boolean\0Float\0Integer\0Trigger\0Target\0");
            ImGui::BeginDisabled(m_ParameterID.empty() || m_ParameterID.size()>80 || m_Draft.Parameters.size()>=128 ||
                std::any_of(m_Draft.Parameters.begin(),m_Draft.Parameters.end(),[&](const auto& p){return p.ID == m_ParameterID || p.Label() == m_ParameterID;}));
            if (ImGui::Button("Create input"))
            {
                m_Draft.Parameters.push_back({m_ParameterID,GraphParameterType(m_ParameterType),0});
                m_ParameterID.clear(); m_NewInput = false; changed = true;
            }
            ImGui::EndDisabled();
        }
    }
    return changed;
}

void SkeletalGraphPanel::ValidateRevision(const Ref<const MeshAsset>& mesh)
{
    if (!mesh || m_EditPending || (m_AttemptedRig == mesh && m_AttemptedEpoch == m_Assets->Epoch() &&
                                    m_AttemptedRevision == m_ContentRevision)) return;
    m_AttemptedRig = mesh;
    m_AttemptedEpoch = m_Assets->Epoch();
    m_AttemptedRevision = m_ContentRevision;
    try
    {
        const auto old = m_Preview;
        const int tick = int(std::min(600.,std::round(m_PreviewSeconds/PhysicsClock3D::Interval)));
        const bool replay = m_Tool == Tool::Preview && !m_ClipPreview && old && m_PreviewRig == mesh->Geometry.Skeleton;
        const bool playing = m_Playing;
        Compile(*mesh);
        if (replay) { ReplayPreview(tick,*old); m_Playing = playing; }
        m_Error.clear();
        m_ValidationDetail.clear();
    }
    catch (const std::exception& e)
    {
        m_ValidationDetail = m_Error = e.what();
        const auto replace = [&](const std::string& id,const char* label) {
            if (id.empty()) return;
            const auto at = m_Error.find(id);
            if (at!=std::string::npos) m_Error.replace(at,id.size(),label);
        };
        const auto describe = [&](const PoseSubgraph& graph) {
            for (const auto& n : graph.Nodes)
                if (n.ID.compare(0,5,"node-")==0) replace(n.ID,PoseOpName(n.Op));
            for (const auto& wire : graph.Wires)
                if (wire.ID.compare(0,5,"wire-")==0) replace(wire.ID,wire.Port.c_str());
        };
        if (m_Draft.Poses)
        {
            describe(m_Draft.Poses->Root);
            for (const auto& state : m_Draft.Poses->States) describe(state.second);
        }
        for (const auto& state : m_Draft.States)
            if (state.ID.compare(0,7,"motion-")==0 || state.ID.compare(0,6,"state-")==0) replace(state.ID,state.Name.c_str());
    }
}

Ref<const MeshAsset> SkeletalGraphPanel::IsolatedRig() const
{
    return m_Assets && !m_IsolatedRig.empty() ? m_Assets->Mesh(m_IsolatedRig).Accepted : nullptr;
}
static bool Section(const char* title, bool* open = nullptr, float extra = 0)
{
    const float unit=ImGui::GetFontSize()/18;
    auto* draw=ImGui::GetWindowDrawList();
    auto a=ImGui::GetCursorScreenPos();
    const float width=ImGui::GetContentRegionAvail().x;
    if (open) ImGui::PushStyleColor(ImGuiCol_Button,0u);
    const bool hit=open && ImGui::Button((std::string("##")+title).c_str(),{std::max(1.f,width-extra),27*unit});
    if (open) ImGui::PopStyleColor();
    else ImGui::Dummy({width,27*unit});
    const auto* win=ImGui::GetCurrentWindow();
    draw->PushClipRect(win->ParentWindow->ClipRect.Min,win->ParentWindow->ClipRect.Max,false);
    draw->PushClipRect({a.x-10*unit,win->ClipRect.Min.y},{a.x+width+10*unit,win->ClipRect.Max.y},true);
    if (open && hit) *open=!*open;
    draw->AddRectFilled({a.x-10*unit,a.y},{a.x+width+10*unit,a.y+27*unit},
                        open && (ImGui::IsItemHovered() || ImGui::IsItemFocused()) ? IM_COL32(60,63,66,255) : IM_COL32(46,48,51,255));
    if (open)
        ImGui::RenderArrow(draw,{a.x-2*unit,a.y+7*unit},IM_COL32(169,172,175,255),
                           *open ? ImGuiDir_Down : ImGuiDir_Right,.7f);
    draw->AddText(ImGui::GetIO().Fonts->Fonts[0],16*unit,{a.x+(open?15:0)*unit,a.y+5*unit},IM_COL32(211,213,215,255),title);
    draw->PopClipRect();
    draw->PopClipRect();
    return !open || *open;
}

void SkeletalGraphPanel::DrawSources(const MeshAsset* mesh, bool editable, const SkeletalGraphPlayback* sample)
{
    const float s=ImGui::GetFontSize()/18;
    constexpr const char* kinds[] = {"Bool","Float","Int","Trigger","Target"};
    constexpr ImU32 colors[] = {GraphUI::Boolean,GraphUI::Number,IM_COL32(128,187,243,255),
                               IM_COL32(250,172,81,255),IM_COL32(194,151,235,255)};
    const bool show=Section("INPUTS",&m_ShowParameters,78*s);
    if (editable && !HasRuleDraft())
    {
        ImGui::SameLine(0,2*s);
        if (ImGui::Button("+ Input",{76*s,25*s})) { m_NewInput=true; m_Details=true; m_Tool=Tool::Inputs; }
    }
    if (show)
    {
        // Keep authored order within each type without sorting or allocating per frame.
        for (size_t kind=0; kind<std::size(kinds); ++kind)
        for (const auto& parameter : m_Draft.Parameters)
        {
            if (size_t(parameter.Type)!=kind) continue;
            ImGui::PushID(parameter.ID.c_str());
            const auto a=ImGui::GetCursorScreenPos();
            const auto room=ImGui::GetContentRegionAvail().x;
            if (ImGui::Selectable("##input",false,0,{0,23*s}))
            {
                m_ParameterFilter.Clear();
                m_Details=true;
                m_Tool=Tool::Inputs;
            }
            char number[32];
            const char* text=kinds[kind];
            if (sample && parameter.Type!=GraphParameterType::Target)
            {
                const auto& indices=sample->Graph().ParameterIndices;
                if (const auto it=indices.find(parameter.ID); it!=indices.end())
                {
                    const double value=sample->InspectInput(it->second).Value;
                    if (parameter.Type==GraphParameterType::Boolean) text=value ? "true" : "false";
                    else if (parameter.Type==GraphParameterType::Trigger) text=value ? "armed" : "idle";
                    else
                    {
                        std::snprintf(number,sizeof(number),parameter.Type==GraphParameterType::Integer ? "%.0f" : "%.5g",value);
                        text=number;
                    }
                }
            }
            const float start=a.x+room-ImGui::CalcTextSize(text).x-5*s;
            auto* draw=ImGui::GetWindowDrawList();
            draw->AddCircleFilled({a.x+6*s,a.y+11*s},4*s,colors[kind]);
            draw->PushClipRect(a,{start-6*s,a.y+24*s},true);
            draw->AddText({a.x+18*s,a.y+2*s},colors[kind],parameter.Label().c_str());
            draw->PopClipRect();
            draw->AddText({start,a.y+2*s},text==kinds[kind] ? IM_COL32(167,170,174,255) : IM_COL32(216,228,224,255),text);
            if (editable && ImGui::BeginDragDropSource())
            {
                m_DragInput = parameter.ID;
                ImGui::SetDragDropPayload("HZ_GRAPH_INPUT",&m_Identity,sizeof(m_Identity));
                ImGui::TextUnformatted(parameter.ID.c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s · %s\nDrag into the graph or click to edit defaults.",parameter.ID.c_str(),kinds[kind]);
            ImGui::PopID();
        }
    }
    ImGui::Dummy({0,7*s});
    if (!Section("CLIPS",&m_ShowClips) || !mesh) return;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##sources","Search clips",m_SourceFilter.InputBuf,sizeof(m_SourceFilter.InputBuf)))
        m_SourceFilter.Build();
    for (const auto& clip : mesh->Geometry.Clips)
    {
        if (!clip.Animation) continue;
        const auto& name = clip.Animation->Info().Name;
        if (!m_SourceFilter.PassFilter(name.c_str())) continue;
        ImGui::PushID(clip.ID.c_str());
        auto a=ImGui::GetCursorScreenPos();
        const bool selected=m_ClipPair.first==clip.ID || m_ClipPair.second==clip.ID;
        if (ImGui::Selectable("##clip",selected,m_ClipPair.second.empty()?ImGuiSelectableFlags_AllowDoubleClick:ImGuiSelectableFlags_None,{0,24*s}))
        {
            const auto& io=ImGui::GetIO();
            if (m_StateMachine && (io.KeyShift || io.KeyCtrl || io.KeySuper) && !m_ClipPair.first.empty())
            {
                if (selected) m_ClipPair={m_ClipPair.first==clip.ID ? m_ClipPair.second : m_ClipPair.first,{}};
                else m_ClipPair.second=clip.ID;
            }
            else m_ClipPair={clip.ID,{}};
            m_LibraryClip.ClipMesh.clear();
            m_LibraryClip.Clip = clip.ID;
            if (ImGui::IsMouseDoubleClicked(0) || (ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter)))
            { m_Details=true; m_Tool=Tool::Clips; }
        }
        GraphUI::Pin({a.x+6*s,a.y+12*s},IM_COL32(101,198,185,255),false,s);
        ImGui::GetWindowDrawList()->AddText({a.x+20*s,a.y+3*s},ImGui::GetColorU32(ImGuiCol_Text),name.c_str());
        if (editable && !HasRuleDraft() && ImGui::BeginDragDropSource())
        {
            if (!selected || !m_StateMachine) m_ClipPair={clip.ID,{}};
            m_DragClipName=name;
            m_DragClip=clip.ID;
            m_DragClipSource.clear();
            ImGui::SetDragDropPayload("HZ_GRAPH_CLIP",&m_Identity,sizeof(m_Identity));
            ImGui::TextUnformatted(m_ClipPair.second.empty()?name.c_str():"Create blend from 2 clips");
            ImGui::EndDragDropSource();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s · %.2f s\n%s\nDouble-click for clip details.",name.c_str(),clip.Animation->Info().Duration,
                m_StateMachine ? "Drop to create a state. Shift-select two clips for a blend." :
                m_EditingBlend ? "Drop on the axis or replace a point." : "Drop to create a clip player.");
        ImGui::PopID();
    }
    if (m_StateMachine && !m_ClipPair.second.empty() && editable && !HasRuleDraft() &&
        ImGui::Button("Blend selected clips")) RequestBlendCreation(m_ClipPair.first,m_ClipPair.second);
}

// The motion table includes samples and standalone players that do not have
// state bodies. A history jump can remove a machine while retaining its clips.
void SkeletalGraphPanel::NormalizeScope()
{
    if (!m_Draft.Poses) return;
    const auto& poses = *m_Draft.Poses;
    if (!m_Scope.empty() && !poses.States.count(m_Scope))
    {
        m_Scope.clear();
        m_EditingBlend = false;
        m_StateMachine = true;
    }
    if (m_StateMachine)
    {
        const bool machine = std::any_of(poses.Root.Nodes.begin(),poses.Root.Nodes.end(),
            [](const auto& node){ return node.Op==PoseOp::Machine; });
        if (!machine || poses.States.empty())
        {
            m_SelectedEdge.clear();
            m_StateMachine = m_EditingBlend = false;
            m_Scope.clear();
            m_InspectNode.clear();
            return;
        }
        if (!poses.States.count(m_SelectedState))
        {
            const auto& states = m_Draft.States;
            if (m_Draft.Entry<states.size() && poses.States.count(states[m_Draft.Entry].ID))
                m_SelectedState = states[m_Draft.Entry].ID;
            else
            {
                const auto item = std::find_if(states.begin(),states.end(),[&](const auto& s){return poses.States.count(s.ID);});
                if (item==states.end()) { m_StateMachine = false; return; }
                m_SelectedState = item->ID;
            }
        }
    }
    if (m_EditingBlend)
    {
        const auto& body = m_Scope.empty() ? poses.Root : poses.States.at(m_Scope);
        const auto owner = std::find_if(body.Nodes.begin(),body.Nodes.end(),[&](const auto& n) {
            return n.ID==m_InspectNode && n.Binding==m_SelectedState &&
                   (n.Op==PoseOp::Linear || n.Op==PoseOp::Directional);
        });
        if (owner==body.Nodes.end()) m_EditingBlend = false;
    }
    if (!m_SelectedEdge.empty() && EdgeIndex()<0) m_SelectedEdge.clear();
}

void SkeletalGraphPanel::OpenRoot()
{
    if (HasRuleDraft()) return;
    m_Scope.clear();
    m_StateMachine = m_EditingBlend = false;
    m_InspectNode = m_PoseViews[""].Selection;
    m_Tool = Tool::Selection;
}

void SkeletalGraphPanel::OpenMachine()
{
    if (!m_Draft.Poses || HasRuleDraft() || m_Draft.Entry >= m_Draft.States.size() || m_Draft.Poses->States.empty()) return;
    const auto& bodies = m_Draft.Poses->States;
    if (bodies.count(m_Scope)) m_SelectedState = m_Scope;
    else if (!bodies.count(m_SelectedState)) m_SelectedState = m_Draft.States[m_Draft.Entry].ID;
    m_Scope.clear();
    m_StateMachine = true;
    m_EditingBlend = false;
    m_Tool = Tool::Selection;
}

void SkeletalGraphPanel::OpenState(unsigned index)
{
    if (HasRuleDraft() || index >= m_Draft.States.size()) return;
    const auto& id = m_Draft.States[index].ID;
    if (!m_Draft.Poses->States.count(id)) return;
    m_SelectedState = m_Scope = id;
    m_SelectedEdge.clear();
    m_StateMachine = m_EditingBlend = false;
    m_InspectNode = m_PoseViews[id].Selection;
    if (m_InspectNode.empty()) m_InspectNode = "motion";
    m_Tool = Tool::Selection;
}

void SkeletalGraphPanel::OpenBlend(unsigned index)
{
    if (HasRuleDraft() || index >= m_Draft.States.size() || !m_Draft.States[index].HasBlend()) return;
    if (m_StateMachine)
    {
        OpenState(index);
        if (m_StateMachine) return;
        const auto& body = m_Draft.Poses->States.at(m_Scope);
        const auto player = std::find_if(body.Nodes.begin(),body.Nodes.end(),[&](const auto& node) {
            return node.Binding==m_SelectedState && (node.Op==PoseOp::Linear || node.Op==PoseOp::Directional);
        });
        if (player==body.Nodes.end()) return;
        m_InspectNode = player->ID;
    }
    m_SelectedState = m_Draft.States[index].ID;
    m_EditingBlend = true;
    m_Tool = Tool::Selection;
}

void SkeletalGraphPanel::GoBack()
{
    if (HasRuleDraft()) return;
    if (m_EditingBlend) m_EditingBlend = false;
    else if (!m_Scope.empty()) OpenMachine();
    else OpenRoot();
}

void SkeletalGraphPanel::OpenSelection()
{
    if (m_EditingBlend || HasRuleDraft()) return;
    if (m_StateMachine) { if (EdgeIndex()<0) OpenState(StateIndex()); return; }
    const auto& poses = *m_Draft.Poses;
    const auto& graph = m_Scope.empty() ? poses.Root : poses.States.at(m_Scope);
    for (const auto& n : graph.Nodes)
    {
        if (n.ID != m_InspectNode) continue;
        if (n.Op == PoseOp::Machine) OpenMachine();
        if (n.Op == PoseOp::Linear || n.Op == PoseOp::Directional)
            for (unsigned i=0; i<m_Draft.States.size(); ++i)
                if (m_Draft.States[i].ID == n.Binding) { OpenBlend(i); return; }
        return;
    }
}

bool SkeletalGraphPanel::StartMachine(const MeshAsset& mesh)
{
    auto& root = m_Draft.Poses->Root;
    const auto& clips = mesh.Geometry.Clips;
    if (clips.empty() || !m_Draft.States.empty() || !m_Draft.Poses->States.empty() || !root.Wires.empty() ||
        root.Nodes.size()!=1 || root.Nodes.front().Op!=PoseOp::Output) return false;
    const auto idle = std::find_if(clips.begin(),clips.end(),[](const auto& clip) {
        const auto& name=clip.Animation->Info().Name;
        return name=="Idle" || name=="Idle_Loop";
    });
    const auto& first = idle==clips.end() ? clips.front() : *idle;
    SkeletalGraphState entry;
    entry.ID = "state-" + std::to_string(uint64_t(UUID()));
    entry.Name = idle==clips.end() ? first.Animation->Info().Name : "Idle";
    entry.Loop = true;
    entry.Clip = first.ID;
    m_Draft.States.emplace_back(entry);
    m_Draft.Entry = 0;
    m_Draft.Poses->States.emplace(entry.ID,MigratePoseGraph(m_Draft).States.at(entry.ID));
    root.Nodes.push_back({"node-" + std::to_string(uint64_t(UUID())),PoseOp::Machine,{},PoseType::Pose,{}});
    ConnectPose(root,root.Nodes.back().ID,root.Nodes.front().ID,"Pose");
    m_PoseViews[""].Selection = root.Nodes.back().ID;
    m_FrameGraph = true;
    OpenMachine();
    return true;
}

void SkeletalGraphPanel::DrawPath(bool editable, const MachineActivity& activity)
{
    const float scale=ImGui::GetFontSize()/18.f;
    const auto origin=ImGui::GetCursorScreenPos();
    const auto width=ImGui::GetContentRegionAvail().x;
    const bool observed=m_Source!=EvaluationSource::None;
    const bool hint=(editable || observed) && m_StateMachine && m_StateHintFits && width>=375*scale;
    const bool status=observed && !hint && (width<550*scale || m_Paused);
    const auto flags=ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::BeginChild("Path",{0,(hint ? 84.f : 44.f)*scale},false,flags))
    {
        ImGui::SetCursorPos({16*scale,11*scale});
        const int depth=1+int(m_StateMachine || !m_Scope.empty())+int(!m_Scope.empty())+int(m_EditingBlend);
        // Collapse ancestors first, keeping the current scope readable.
        const char* label=m_Source==EvaluationSource::Play ? (m_Paused ? "Play paused" : "Play") :
            (m_Paused ? "Preview paused" : "Preview");
        const float reserved=status ? ImGui::CalcTextSize(label).x+8*scale : 0;
        float space=std::max(0.f,width-(32+12*(depth-1))*scale-reserved);
        int remaining=depth;
        auto crumb = [&](const std::string& name, const char* key, bool slash) {
            const float budget=std::max(24*scale,space-std::min(110*scale,space/std::max(1,remaining)+16*scale)*(remaining-1));
            const bool chosen=GraphUI::Breadcrumb(name,key,slash,scale,budget);
            space-=ImGui::GetItemRectSize().x;
            --remaining;
            return chosen;
        };
        auto& fonts=ImGui::GetIO().Fonts->Fonts;
        const bool heading=fonts.Size>2 && width>=590*scale;
        if (heading) ImGui::PushFont(fonts[2]);
        if (crumb(m_Reference.stem().u8string()+(Dirty()?" *":""),"root-path",false)) OpenRoot();
        if ((m_StateMachine || !m_Scope.empty()) && crumb("State Machine","machine-path",true)) OpenMachine();
        if (!m_Scope.empty())
            for (const auto& state : m_Draft.States)
                if (state.ID==m_Scope && crumb(state.Name,"body-path",true)) m_EditingBlend=false;
        if (m_EditingBlend && !m_Draft.States.empty())
            crumb(m_Draft.States[StateIndex()].Blend ? "Blend Space 1D" : "Blend Space 2D","blend-path",true);
        if (heading) ImGui::PopFont();
        if (status && ImGui::GetItemRectMax().x<origin.x+width-reserved-12*scale)
            ImGui::GetWindowDrawList()->AddText({origin.x+width-reserved-10*scale,origin.y+17*scale},GraphUI::Flow,label);
        if (hint && observed)
        {
            ImGui::SetCursorPos({19*scale,44*scale});
            ImGui::TextDisabled("%s",label);
            ImGui::SameLine();
            if (!activity.Source) ImGui::TextDisabled("·  Machine inactive");
            else
            {
                ImGui::Text("·  %s",activity.Source->Name.c_str());
                if (activity.Destination)
                {
                    ImGui::SameLine();
                    const auto p=ImGui::GetCursorScreenPos();
                    GraphUI::DirectionArrow(ImGui::GetWindowDrawList(),{p.x,p.y+10*scale},GraphUI::Flow,scale);
                    ImGui::Dummy({11*scale,18*scale});
                    ImGui::SameLine();
                    ImGui::Text("%s   %.0f%%",activity.Destination->Name.c_str(),100.f*activity.Progress);
                }
            }
        }
        else if (hint && editable)
        {
            ImGui::SetCursorPos({19*scale,44*scale});
            ImGui::TextDisabled("Double-click a state to edit its pose.\n"
#ifdef __APPLE__
                                "Option-drag"
#else
                                "Alt-drag"
#endif
                                " between states to create a transition.");
        }
    }
    ImGui::EndChild();
    ImGui::SetCursorScreenPos(origin);
}

bool SkeletalGraphPanel::DrawDetails(const Ref<const MeshAsset>& mesh, SkeletalGraphPlayback* live, bool editable,
                     const Scene::CharacterMotion* motion, Scene* scene, const Entity* rig)
{
    bool changed = false;
    const auto actor = rig ? uint64_t(Entity(*rig).GetUUID()) : 0;
    PoseNode* footNode = nullptr;
    if (m_Tool == Tool::Selection && !m_EditingBlend && !m_StateMachine)
    {
        auto& body = m_Scope.empty() ? m_Draft.Poses->Root : m_Draft.Poses->States.at(m_Scope);
        SelectPoseNode(body);
        for (auto& node : body.Nodes)
            if (node.ID == m_InspectNode && node.Op == PoseOp::Feet) footNode = &node;
    }
    if (!footNode) CancelFootMapping();
    if (footNode)
    {
        if (!m_Mapping)
        {
            ImGui::Checkbox("Show foot contacts in scene", &m_ShowFeet);
            PropertyUI::Help("Solid left probe, dashed right probe. White shows ankle movement.");
            std::function<void(uint64_t)> reveal;
            if (actor && SelectSceneControl)
                reveal = [&](uint64_t id) { m_PinnedActor = actor; SelectSceneControl(id); };
            if (live)
            {
                ImGui::TextWrapped("Node weight · %.3g", live->FootInfluence());
                const auto& graph = live->Graph().Definition;
                if (graph.Poses)
                {
                    const auto& root = graph.Poses->Root;
                    for (const auto& w : root.Wires)
                        if (w.Destination == footNode->ID && w.Port == "Weight")
                            for (const auto& source : root.Nodes)
                                if (source.ID == w.Source)
                                {
                                    ImGui::TextWrapped("Driven by %s", source.Op == PoseOp::Input ?
                                        source.Binding.c_str() : PoseOpName(source.Op));
                                    if (source.Op == PoseOp::Input && ImGui::SmallButton("Show inputs"))
                                    {
                                        m_ParameterFilter.Clear();
                                        m_Tool = Tool::Inputs;
                                    }
                                }
                }
            }
            DrawFootContactStatus(scene, rig, live, motion, reveal);
        }
        if (editable && !live)
        {
            auto& root = m_Draft.Poses->Root;
            if (!m_Mapping)
            {
                if (!InFinalPoseChain(root, footNode->ID))
                    ImGui::TextWrapped("Disconnected. Connect Foot Placement to Output Pose or the final IK.");
                if (std::none_of(root.Wires.begin(), root.Wires.end(), [&](const auto& w) {
                        return w.Destination == footNode->ID && w.Port == "Pose";
                    }))
                    ImGui::TextWrapped("Missing pose. Select a player or State Machine, then Connect to... > Foot Placement / Pose.");
            }
            changed |= DrawFootInspector(mesh, *footNode);
            if (!m_Mapping) changed |= DrawPoseConnections(root, *footNode);
        }
    }
    else if (m_Tool == Tool::Inputs) changed |= DrawInputs(live,scene,rig,editable);
    else if (m_Tool == Tool::Preview) DrawPreview(mesh,scene,rig,editable);
    else if (live && m_Tool!=Tool::Clips)
    {
        DrawLiveSelection(*live,motion);
        if (m_StateMachine && !m_Draft.States.empty()) DrawRuleLinks(StateIndex(),false);
    }
    else
    {
        ImGui::BeginDisabled(!editable || HasRuleDraft());
        if (m_Tool == Tool::Clips) changed |= DrawClips(mesh,rig);
        else if (m_Tool == Tool::Rig)
        {
            changed |= DrawReachInspector(mesh,scene);
            if (scene && rig && SelectSceneControl)
            {
                auto select = [&](uint64_t id) { m_PinnedActor = actor; SelectSceneControl(id); };
                if (m_Draft.Reach && scene->IsEntityValid(m_Draft.Reach->TargetEntity) && ImGui::SmallButton("Select target in scene"))
                    select(m_Draft.Reach->TargetEntity);
                for (auto id : scene->GetChildrenView(Entity(*rig).GetUUID()))
                {
                    auto child = scene->GetEntityByUUID(id);
                    if (child.HasComponent<JointAttachmentComponent>() && ImGui::Selectable(child.GetName().c_str())) select(id);
                }
            }
        }
        else if (m_EditingBlend)
        {
            ImGui::SeparatorText("Blend samples");
            changed |= DrawBlendInspector(m_Draft,m_Draft.States[StateIndex()],m_SelectedSample,true);
            if (m_Draft.States[StateIndex()].HasBlend()) changed |= DrawSampleLibrary(mesh);
        }
        else if (m_StateMachine && !m_Draft.States.empty())
        {
            if (HasRuleDraft() && EdgeIndex()<0) ImGui::TextWrapped("Finish or cancel the transition below the map.");
            else if (EdgeIndex() >= 0)
            {
                const auto& t = m_Draft.Transitions[EdgeIndex()];
                ImGui::TextWrapped("%s to %s",m_Draft.States[t.From].Name.c_str(),m_Draft.States[t.To].Name.c_str());
                DrawRuleLinks(t.From,!HasRuleDraft());
            }
            else
            {
                if (ImGui::Button("Open state pose"))
                OpenState(StateIndex());
                changed |= DrawStateProperties();
            }
            if (!HasRule() && m_Draft.LocomotionRoles.empty())
            {
                if (ImGui::SmallButton("Add clip state") && m_Draft.States.size()<128) { InsertState(false); changed = true; }
                if (ImGui::BeginPopupContextItem("State actions"))
                {
                    if (ImGui::MenuItem("Duplicate",nullptr,false,m_Draft.States.size()<128)) { InsertState(true); changed = true; }
                    if (ImGui::MenuItem("Delete state",nullptr,false,m_Draft.States.size()>1)) changed |= RemoveState();
                    ImGui::EndPopup();
                }
            }
            else if (!m_Draft.LocomotionRoles.empty() && ImGui::CollapsingHeader("Controller")) changed |= DrawController();
        }
        else
        {
            auto& scope = m_Scope.empty() ? m_Draft.Poses->Root : m_Draft.Poses->States.at(m_Scope);
            auto node = std::find_if(scope.Nodes.begin(),scope.Nodes.end(),[&](const auto& n){return n.ID == m_InspectNode;});
            if (node == scope.Nodes.end()) ImGui::TextDisabled("Select a node");
            else
            {
                changed |= DrawPoseConnections(scope, *node);
                if (node->Op == PoseOp::Machine && !m_Draft.States.empty() && ImGui::Button("Open states"))
                    OpenMachine();
                if ((node->Op == PoseOp::Linear || node->Op == PoseOp::Directional) && ImGui::Button("Edit samples"))
                    OpenSelection();
                if (node->Op == PoseOp::Player && !m_Draft.States.empty()) changed |= DrawClips(mesh,rig);
                if (node->Op == PoseOp::Reach) { m_InspectReachNode = true; changed |= DrawReachInspector(mesh,scene); }
                if (node->Op == PoseOp::Input) ImGui::TextUnformatted(node->Binding.c_str());
            }
        }
        ImGui::EndDisabled();
    }
    return changed;
}

void SkeletalGraphPanel::Render(Scene* scene, Entity selected, bool editable)
{
    m_Focused = false;
    m_Source = EvaluationSource::None;
    m_Paused = false;
    if (!HasDocument()) return;
    auto inspected = InspectActor(scene, selected);
    constexpr const char* title = "Animation Graph";
    if (!ImGui::FindWindowByName(title) && !ImGui::FindWindowSettingsByID(ImHashStr(title)))
    {
        auto* view = ImGui::FindWindowByName("Viewport");
        auto* props = ImGui::FindWindowByName("Properties");
        if (props && props->DockNode && view && view->DockNode && props->DockNode != view->DockNode)
        {
            auto* side = props->DockNode;
            if (side->ParentNode && side->ParentNode->SplitAxis == ImGuiAxis_X)
                side->SizeRef.x = side->ParentNode->Size.x*.59f;
            ImGui::SetNextWindowDockID(side->ID);
        }
        else if (view && view->DockNode && view->DockNode->IsLeafNode())
            ImGui::SetNextWindowDockID(ImGui::DockBuilderSplitNode(view->DockId,ImGuiDir_Down,.48f,nullptr,nullptr));
    }
    bool open = true;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    m_Visible = ImGui::Begin(title,&open,ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    m_Focused=m_Visible && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    const bool escape=ImGui::IsKeyPressed(ImGuiKey_Escape,false);
    const bool shortcut = m_Focused && !ImGui::GetIO().WantTextInput &&
        !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) && !ImGui::IsAnyItemActive();
    if (m_Runtime || (escape && shortcut && !RuleGesture() && GraphUI::OwnsCancel())) CancelRule();
    if (!editable || !m_Focused || !open || ImGui::GetIO().AppFocusLost || escape) CancelGesture();
    if (m_WaitForRelease || escape) {
        editable=false;
        m_WaitForRelease=ImGui::IsMouseDown(ImGuiMouseButton_Left);
    }
    if (m_Visible)
    {
        m_InspectReachNode = false;
        NormalizeScope();
        Ref<const MeshAsset> sceneMesh;
        if (inspected && scene->GetAssets() == m_Assets && !m_OwnerMesh.empty())
            sceneMesh = m_Assets->Mesh(m_OwnerMesh).Accepted;
        const Entity* rig = sceneMesh ? &inspected : nullptr;
        auto mesh = sceneMesh || m_Runtime || m_PinnedActor ? sceneMesh : IsolatedRig();
        if (m_PreviewEpoch != m_Assets->Epoch() || m_RootLabelMesh != mesh) m_OverrideActor = 0;
        RefreshCharacter(mesh);
        if (m_EditPending && m_EditWidget != ImGui::GetActiveID()) FinishEdit();
        if (!m_EditPending) { m_Baseline.State = m_SelectedState; m_Baseline.Edge = m_SelectedEdge; m_Baseline.Sample = m_SelectedSample; }
        const bool bound = rig && m_OwnerBinding == m_Reference;
        const uint64_t actor = rig ? m_OwnerActor : 0;
        auto* live = bound && m_Runtime ? ObservedPlay(*scene, actor, *mesh) : nullptr;
        Scene::CharacterMotion characterMotion;
        const Scene::CharacterMotion* motion = nullptr;
        if (live)
        {
            const auto parent = scene->GetRelationship(inspected).Parent;
            if (scene->GetCharacterMotion(inspected, characterMotion) ||
                (parent && scene->IsEntityValid(parent) && scene->GetCharacterMotion(scene->GetEntityByUUID(parent), characterMotion)))
                motion = &characterMotion;
        }
        // No retained playback pointer. Resolve again after transport actions in this pass.
        const auto evaluation = [&]() -> SkeletalGraphPlayback* {
            auto* preview = CurrentPreview();
            m_Source = live ? EvaluationSource::Play :
                preview && preview->HasEvaluated() ? EvaluationSource::Preview : EvaluationSource::None;
            m_Paused = live ? scene->IsPaused() || scene->SimulationPaused() :
                m_Source == EvaluationSource::Preview && !m_Playing;
            return live ? live : m_Source == EvaluationSource::Preview ? preview : nullptr;
        };
        evaluation();
        if (m_Mapping && (!m_Details || m_MappingActor != actor || !editable || escape || m_Tool != Tool::Selection ||
                          m_StateMachine || !m_Scope.empty() || m_EditingBlend || live))
            CancelFootMapping();
        m_MappingActor = actor;
        if (!live || m_OverrideActor != actor) m_OverrideActor = 0;
        if (m_Runtime && m_Tool == Tool::Preview) m_Tool = Tool::Inputs;
        if (shortcut && !HasRuleDraft() && !PointerGesture())
        {
            if (ImGui::GetIO().KeyAlt && ImGui::IsKeyPressed(ImGuiKey_LeftArrow,false)) GoBack();
            if (ImGui::IsKeyPressed(ImGuiKey_Enter,false) && !ImGui::GetCurrentContext()->NavId) OpenSelection();
        }
        const auto top=ImGui::GetCursorScreenPos();
        const auto room=ImGui::GetContentRegionAvail();
        const float unit=ImGui::GetFontSize(), s=unit/18;
        const bool narrow=room.x<690*s;
        auto& rail=narrow ? m_ShortRail : m_Sources;
        const float width=!rail ? 0.f : narrow ? room.x :
            std::clamp(m_RailWidth*s,195*s,std::min(room.x*.46f,430*s));
        const float left=narrow ? 0 : width;
        const float available=room.x-left;
        const float bar=35*s;
        const float gap=3*s;
        const bool compact=available<(narrow || !rail ? 548 : 480)*s;
        const bool tiny=available<330*s;
        bool changed=false;
        auto* bg=ImGui::GetWindowDrawList();
        bg->AddRectFilled(top,{top.x+room.x,top.y+bar},GraphUI::Panel);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{6*s,3*s});
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,3*s);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{6*s,3*s});
        ImGui::PushStyleColor(ImGuiCol_FrameBg,IM_COL32(23,25,27,255));
        ImGui::PushStyleColor(ImGuiCol_Button,IM_COL32(65,68,72,255));
        ImGui::PushStyleColor(ImGuiCol_Text,IM_COL32(226,228,230,255));
        ImGui::PushStyleColor(ImGuiCol_TextDisabled,IM_COL32(166,171,175,255));
        ImGui::PushStyleColor(ImGuiCol_ChildBg,GraphUI::Panel);
        const auto at=[&](float x,float y){ImGui::SetCursorScreenPos({top.x+x,top.y+y});};
        const auto openTool=[&](Tool tool){rail=true; m_Tool=tool; m_Details=true;};
        const auto& nodes=m_Draft.Poses->Root.Nodes;
        const bool hasFeet=std::any_of(nodes.begin(),nodes.end(),[](const auto& n){return n.Op==PoseOp::Feet;});
        const bool blank=m_Draft.States.empty() && nodes.size()==1 && mesh && !mesh->Geometry.Clips.empty();
        const bool bind=!bound && editable && rig && BindActor;
        const bool canBind=bind && !HasRuleDraft() && sceneMesh && m_Preview && m_PreviewRig==sceneMesh->Geometry.Skeleton &&
            m_ValidationDetail.empty() && !m_Dirty && !m_EditPending && m_AttemptedRig==sceneMesh &&
            m_AttemptedEpoch==m_Assets->Epoch() && m_AttemptedRevision==m_ContentRevision;
        const auto reveal=[&](){if (RevealAsset) RevealAsset(m_Assets->Root()/m_Reference);};
        using GraphUI::GraphButton;
        using GraphUI::GraphAction;
        const auto teal=IM_COL32(102,196,178,255);
        at(left+10*s,3*s);
        if (narrow || !rail)
        {
            if (GraphButton("Sidebar",GraphAction::Sidebar,rail?"Hide sidebar":"Graph Inputs and Details")) rail=!rail;
            ImGui::SameLine();
        }
        ImGui::BeginDisabled(HasRuleDraft() || (!m_StateMachine && !m_EditingBlend && m_Scope.empty()));
        if (GraphButton("Back",GraphAction::Back,"Back   Alt/Option + Left",GraphUI::Gold)) GoBack();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!editable || !Dirty() || HasRuleDraft());
        if (GraphButton("Save",GraphAction::Save,"Save changed graph, layout and markers",teal) && RequestSave) RequestSave();
        ImGui::EndDisabled();
        if (!compact)
        {
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button,0u);
            if (ImGui::Button("Show in Assets")) reveal();
            ImGui::PopStyleColor();
        }
        if (bind && available>=620*s)
        {
            ImGui::SameLine();
            ImGui::BeginDisabled(!canBind);
            if (ImGui::Button("Bind to actor")) BindActor(actor);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Save the graph, bind to %s, then save the scene.",Entity(*rig).GetName().c_str());
        }
        const bool play=m_Playing && (!m_ClipPreview || (m_Tool==Tool::Preview && m_Details));
        at(room.x-(tiny ? 74 : compact ? 171 : 257)*s,3*s);
        ImGui::BeginDisabled(m_EditingBlend);
        if (GraphButton("Frame",GraphAction::Frame,"Frame graph")) m_FrameGraph=true;
        ImGui::EndDisabled();
        if (!tiny)
        {
            ImGui::SameLine();
            ImGui::BeginDisabled(!actor && !m_PinnedActor);
            if (GraphButton(m_PinnedActor?"Unpin":"Pin",GraphAction::Pin,m_PinnedActor?"Unpin actor":"Pin actor",
                            m_PinnedActor?teal:IM_COL32(173,177,182,255))) m_PinnedActor=m_PinnedActor?0:actor;
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(m_Runtime || (!m_ClipPreview && !CurrentPreview()));
            if (GraphButton("Transport",play?GraphAction::Pause:GraphAction::Play,play?"Pause preview":"Play preview",teal))
            { openTool(Tool::Preview); m_Playing=!play; }
            ImGui::SameLine();
            if (GraphButton("Stop",GraphAction::Stop,"Stop and rewind preview"))
            {
                m_Playing=false;
                if (m_ClipPreview) m_ClipPreview->Seek(0);
                else if (m_Preview) SeekPreview(0);
            }
            ImGui::EndDisabled();
            if (!compact)
            {
                ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Button,0u);
                const auto* observed=evaluation();
                const bool invalid=!m_ValidationDetail.empty() || (bound && m_Runtime && !scene->AnimationGraphError(actor).empty());
                const char* label=invalid ? "Invalid" : m_Runtime ? (observed ? "Play" : "Offline") : m_ClipPreview ? "Clip" : "Preview";
                ImGui::PushStyleColor(ImGuiCol_Text,invalid ? GraphUI::Boolean : observed ? GraphUI::Flow : IM_COL32(189,193,197,255));
                if (ImGui::Button(label)) openTool(m_Runtime?Tool::Inputs:Tool::Preview);
                if (ImGui::IsItemHovered())
                {
                    if (invalid) ImGui::SetTooltip("%s",m_ValidationDetail.empty() ? scene->AnimationGraphError(actor).c_str() : m_ValidationDetail.c_str());
                    else if (live) ImGui::SetTooltip("Play · %s · %s",inspected.GetName().c_str(),m_Paused?"Paused":"Running");
                    else if (m_Runtime) ImGui::SetTooltip("No matching evaluation for this actor and saved graph.");
                    else if (m_ClipPreview) ImGui::SetTooltip("Isolated clip preview");
                    else ImGui::SetTooltip("Isolated preview · %s",!observed?"Stopped":m_Paused?"Paused":"Running");
                }
                ImGui::PopStyleColor(2);
            }
        }
        at(room.x-39*s,3*s);
        if (GraphButton("...",GraphAction::More,"Animation tools")) ImGui::OpenPopup("Animation tools");
        if (ImGui::BeginPopup("Animation tools"))
        {
            if (ImGui::MenuItem(rail?"Hide sidebar":"Show sidebar")) rail=!rail;
            if (compact && ImGui::MenuItem("Show in Assets")) reveal();
            if (bind && ImGui::MenuItem("Bind to actor",nullptr,false,canBind)) BindActor(actor);
            if (tiny && ImGui::MenuItem("Pin actor",nullptr,m_PinnedActor,actor||m_PinnedActor)) m_PinnedActor=m_PinnedActor?0:actor;
            ImGui::Separator();
            if (ImGui::MenuItem("Inputs")) openTool(Tool::Inputs);
            if (ImGui::MenuItem("Clips")) openTool(Tool::Clips);
            if (ImGui::MenuItem("Rig & sockets")) openTool(Tool::Rig);
            if (ImGui::MenuItem("Asset preview",nullptr,false,!m_Runtime)) openTool(Tool::Preview);
            ImGui::Separator();
            if (!m_EditingBlend && ImGui::MenuItem("Create node",nullptr,false,editable && !HasRuleDraft())) m_AddNode=true;
            if (!m_EditingBlend && ImGui::MenuItem("Arrange",nullptr,false,editable && !HasRuleDraft())) m_Arrange=true;
            if (m_StateMachine && ImGui::MenuItem("Create blend from clips",nullptr,false,editable && !HasRuleDraft()))
                RequestBlendCreation();
            if ((hasFeet || !m_Draft.States.empty()) && ImGui::MenuItem(hasFeet?"Show Foot Placement":"Add Foot Placement in Graph",
                    nullptr,false,!HasRuleDraft() && (editable || hasFeet)))
            {
                changed |= AddOrRevealFeet();
                openTool(Tool::Selection);
            }
            if (!m_ValidationDetail.empty() && ImGui::BeginMenu("Validation details"))
            { ImGui::TextWrapped("%s",m_ValidationDetail.c_str()); ImGui::EndMenu(); }
            ImGui::EndPopup();
        }
        if (m_StateMachine) changed |= DrawBlendCreation(mesh,editable && !HasRuleDraft());
        const float tabY=narrow?bar:0.f;
        const auto noScroll=ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoScrollbar;
        if (width>0)
        {
            bg->AddRectFilled({top.x,top.y+tabY},{top.x+width-gap,top.y+room.y},GraphUI::Panel);
            if (!narrow)
            {
                at(width-gap,0);
                ImGui::InvisibleButton("##graph-sidebar",{gap,std::max(1.f,room.y)});
                if (ImGui::IsItemActive() || ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                if (ImGui::IsItemActive()) m_RailWidth=(width+ImGui::GetIO().MouseDelta.x)/s;
            }
            at(0,tabY);
            const auto tab=[&](const char* name,bool active) {
                ImGui::PushStyleColor(ImGuiCol_Button,active?IM_COL32(57,60,63,255):0u);
                if (active) ImGui::PushFont(ImGui::GetIO().Fonts->Fonts[0]);
                const bool hit=ImGui::Button(name,{0,30*s});
                if (active) ImGui::PopFont();
                ImGui::PopStyleColor();
                return hit;
            };
            if (tab("Graph Inputs",!m_Details)) { m_Details=false; m_Tool=Tool::Selection; }
            ImGui::SameLine();
            if (tab("Details",m_Details)) openTool(Tool::Selection);
            const float pad=10*s;
            const bool rule=m_StateMachine && HasRule();
            const bool linear=m_EditingBlend && !m_Draft.States.empty() && m_Draft.States[StateIndex()].Blend;
            const float bottom=std::max(0.f,room.y-tabY-35*s);
            const float detail=m_Details?bottom:std::min(282*s,bottom*((rule || m_EditingBlend) ? .38f : .365f));
            if (!m_Details)
            {
                at(pad,tabY+38*s);
                if (ImGui::BeginChild("Sources",{width-gap-2*pad,std::max(1.f,bottom-detail-6*s)}))
                {
                    ImGui::TextUnformatted("Skeleton");
                    ImGui::SameLine();
                    ImGui::PushStyleColor(ImGuiCol_Button,IM_COL32(23,25,27,255));
                    if (ImGui::Button(rig?Entity(*rig).GetName().c_str():mesh?"Rig":"Select rig",{-1,0}))
                        openTool(Tool::Rig);
                    ImGui::PopStyleColor();
                    ImGui::Dummy({0,7*s});
                    DrawSources(mesh.get(),editable,evaluation());
                }
                ImGui::EndChild();
            }
            at(pad,room.y-detail);
            ImGui::BeginChild("Inspector",{width-gap-2*pad,std::max(1.f,detail-4*s)});
            ImGui::PushItemWidth(std::clamp(ImGui::GetContentRegionAvail().x*.48f,60.f,134.f));
            if (!sceneMesh && !m_Runtime && !m_PinnedActor &&
                AssetPicker("AnimationCharacter","Rig for this document",m_IsolatedRig,".hmesh",m_Assets,m_RigPicker))
            {
                m_Playing = false;
                m_Preview.reset();
                m_AttemptedRevision.reset();
                mesh = IsolatedRig();
                RefreshCharacter(mesh);
            }
            if (!m_Error.empty())
            {
                ImGui::TextWrapped("%s",m_Error.c_str());
                if (m_ValidationDetail.empty() && ImGui::SmallButton("Dismiss")) m_Error.clear();
            }
            if (bound && m_Runtime && !scene->AnimationGraphError(actor).empty())
                ImGui::TextWrapped("Graph reload failed. Live feedback unavailable.");
            if (rule && (!m_Details || m_Tool==Tool::Selection))
            {
                Section("TRANSITION");
                changed |= DrawRuleDetails(editable);
                if (live) DrawLiveSelection(*live,motion);
            }
            else if (linear && (!m_Details || m_Tool==Tool::Selection))
            {
                Section("SELECTED SAMPLE");
                changed |= DrawSampleDetails(mesh,editable);
            }
            else if (!m_Details && m_EditingBlend && !m_Draft.States.empty())
            {
                Section("SELECTED SAMPLE");
                ImGui::BeginDisabled(!editable);
                changed |= DrawBlendInspector(m_Draft,m_Draft.States[StateIndex()],m_SelectedSample,true);
                changed |= DrawSampleLibrary(mesh);
                ImGui::EndDisabled();
            }
            else if (!m_Details)
            {
                if (m_StateMachine && !m_Draft.States.empty())
                {
                    const bool entry=m_Draft.Entry==StateIndex();
                    Section(entry ? "ENTRY STATE" : "STATE");
                    const auto& state=m_Draft.States[StateIndex()];
                    if (ImGui::Selectable(state.Name.c_str())) openTool(Tool::Selection);
                    if (state.HasBlend() && ImGui::Button("Edit blend")) OpenBlend(StateIndex());
                }
                else if (!m_EditingBlend && !m_InspectNode.empty())
                {
                    const auto& body=m_Scope.empty()?m_Draft.Poses->Root:m_Draft.Poses->States.at(m_Scope);
                    for (const auto& node:body.Nodes)
                        if (node.ID==m_InspectNode && node.Op!=PoseOp::Linear && node.Op!=PoseOp::Directional && node.Op!=PoseOp::Machine)
                        {
                            Section("SELECTION");
                            if (ImGui::Selectable(PoseLabel(body,node).c_str())) openTool(Tool::Selection);
                        }
                }
            }
            else
            {
                changed |= DrawDetails(mesh,live,editable,motion,scene,rig);
            }
            ImGui::PopItemWidth();
            ImGui::EndChild();
        }
        auto* sample = changed ? nullptr : evaluation();
        if (!narrow || width==0)
        {
            const auto area=ImVec2{std::max(1.f,available),std::max(1.f,room.y-bar)};
            at(left,bar);
            ImGui::PushStyleColor(ImGuiCol_ChildBg,GraphUI::Background);
            if (m_EditingBlend && (m_Draft.States.empty() || !m_Draft.States[StateIndex()].HasBlend())) m_EditingBlend=false;
            MachineActivity activity;
            if (m_StateMachine && !m_Draft.States.empty())
            {
                if (sample) activity=InspectMachine(sample->Graph().Definition,sample->Inspect());
                const float split=HasRule()?std::min(m_RuleHeight*s,area.y*.64f):0.f;
                const float upper=std::max(1.f,area.y-(split ? split+5*s:0));
                ImGui::BeginChild("State surface",{area.x,upper},false,noScroll);
                changed |= DrawStateCanvas(activity,editable);
                ImGui::EndChild();
                if (split && HasRule() && m_StateMachine)
                {
                    at(left,bar+upper);
                    ImGui::InvisibleButton("##rule-divider",{area.x,5*s});
                    const bool hot=ImGui::IsItemActive() || ImGui::IsItemHovered();
                    if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                    if (ImGui::IsItemActive()) m_RuleHeight=std::clamp((split-ImGui::GetIO().MouseDelta.y)/s,108.f,std::max(108.f,area.y*.64f/s));
                    const auto a=ImGui::GetItemRectMin();
                    bg->AddRectFilled(a,ImGui::GetItemRectMax(),hot ? GraphUI::Gold : IM_COL32(17,18,20,255));
                    bg->AddLine({a.x+area.x*.5f-28*s,a.y+2*s},{a.x+area.x*.5f+28*s,a.y+2*s},IM_COL32(90,92,95,255),2*s);
                    at(left,bar+upper+5*s);
                    if (ImGui::BeginChild("Transition rule",{area.x,split},false,noScroll))
                        changed |= DrawRulePanel(changed ? nullptr : sample,editable);
                    ImGui::EndChild();
                }
            }
            else
            {
                ImGui::BeginChild("GraphCanvas",area,false,noScroll);
                if (m_EditingBlend) changed |= DrawBlendSpace(m_Draft.States[StateIndex()],sample,editable,scene,rig);
                else changed |= DrawPoseCanvas(sample,editable,mesh);
                ImGui::EndChild();
            }
            at(left,bar);
            DrawPath(editable && !HasRuleDraft(),activity);
            if (blank && mesh)
            {
                at(left+15*s,bar+50*s);
                ImGui::BeginChild("Start",{std::min(360*s,area.x-15*s),40*s},false,noScroll);
                ImGui::BeginDisabled(!editable);
                if (ImGui::Button("Create state machine")) changed |= StartMachine(*mesh);
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::TextDisabled("or drag a clip");
                ImGui::EndChild();
            }
            ImGui::PopStyleColor();
        }
        ImGui::PopStyleColor(5);
        ImGui::PopStyleVar(3);

        if (changed)
        {
            m_EditPending = true;
            if (!m_LayoutEdit) m_Dirty = true;
            m_EditWidget = ImGui::GetActiveID();
            if (!m_EditWidget || !ImGui::IsAnyItemActive()) FinishEdit();
        }
        if (editable && !m_Moving && m_DragSample < 0) ValidateRevision(mesh);
        evaluation();
        GraphUI::RememberNestedInput();
    }
    ImGui::End();
    if (!open && RequestClose) RequestClose();
}
}
