#include "SkeletalGraphPanel.h"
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
    if (file.Original().size() > 256*1024) throw std::runtime_error("Graph layout exceeds 256 KiB");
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
        throw std::runtime_error("Select a character with an accepted skeletal rig to create the locomotion graph");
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
    m_ParameterFilter.Clear();
    m_Tool = m_Draft.Parameters.empty() ? Tool::Clips : Tool::Inputs;
    m_OverrideActor = m_PinnedActor = 0;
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
    m_Revision = m_SavedRevision = m_NextRevision = m_ContentRevision = 0;
    m_LayoutEdit = false;
    m_Moving = false;
    m_DragSample = -1;
    m_BlendDragChanged = m_EditingBlend = false;
    m_Canvas.reset();
    m_Clipboard = {};
    m_ParallelInputs.clear();
    m_ParallelEdges.clear();
    m_CanvasIDs.clear();
    m_UsedCanvasIDs.clear();
    m_InspectorFocus = 0;
    m_Placed.clear();
    m_PreviewGrounded = true;
    m_PreviewRising = false;
    m_Playing = false;
    m_SelectedState.clear();
    m_SelectedEdge.clear();
    m_NewDestination = 0;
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
    m_Preview = BuildPreview(mesh);
    m_PreviewSeconds = 0;
    m_PreviewClock = {};
    m_PreviewRig = mesh.Geometry.Skeleton;
    m_View.Reset();
}
void SkeletalGraphPanel::Save(const Ref<const MeshAsset> &mesh)
{
    FinishEdit();
    if (m_MarkersDirty && !m_Dirty && !m_LayoutDirty)
    {
        SaveMarkers();
        return;
    }
    if (!mesh)
        throw std::runtime_error("Select a scene character to validate the graph against its rig");
    auto preview = BuildPreview(*mesh);
    m_File.Check();
    if (m_LayoutFile) m_LayoutFile->Check();
    else if (std::filesystem::exists(LayoutPath()))
        throw std::runtime_error("Another editor created the graph layout. Reopen before saving.");
    if (m_MarkersDirty) SaveMarkers();
    m_File.Save(WriteSkeletalGraph(m_Draft), Resources::Get().UserData / "recovery");
    m_Preview = std::move(preview);
    m_PreviewSeconds = 0;
    m_PreviewClock = {};
    m_PreviewRig = mesh->Geometry.Skeleton;
    m_View.Reset();
    if (m_LayoutDirty || m_Dirty)
    {
        const auto layout = LayoutPath();
        std::filesystem::create_directories(layout.parent_path());
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << 4 << '\n' << std::setprecision(std::numeric_limits<float>::max_digits10);
        for (const auto& [id,pos] : m_StatePositions)
            out << std::quoted(id) << ' ' << pos.x << ' ' << pos.y << '\n';
        if (m_LayoutFile) m_LayoutFile->Save(out.str(), Resources::Get().UserData / "recovery");
        else
        {
            FileSystem::WriteFileAtomically(layout, [&](auto& stream){ stream << out.str(); }, WriteMode::CreateNew);
            m_LayoutFile.emplace().Open(layout);
        }
        m_LayoutDirty = false;
    }
    m_Dirty = false;
    m_SavedRevision = m_Revision;
    m_Assets->Refresh();
}
SkeletalGraphPanel::Revision SkeletalGraphPanel::Snapshot() const
{
    return {m_Draft, m_StatePositions, m_SelectedState, m_SelectedEdge, m_Revision,m_ContentRevision};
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

void SkeletalGraphPanel::FinishEdit()
{
    if (!m_EditPending) return;
    m_Undo.push_back(std::move(m_Baseline));
    if (m_Undo.size() > 64) m_Undo.erase(m_Undo.begin());
    m_Redo.clear();
    m_Revision = ++m_NextRevision;
    if (!m_LayoutEdit) m_ContentRevision = m_Revision;
    m_LayoutEdit = false;
    RefreshTransitionLanes();
    m_Baseline = Snapshot();
    m_EditPending = false;
}
bool SkeletalGraphPanel::UndoRedo(bool redo)
{
    FinishEdit();
    auto &from = redo ? m_Redo : m_Undo;
    auto &to = redo ? m_Undo : m_Redo;
    if (from.empty()) return false;
    to.push_back(Snapshot());
    auto revision = std::move(from.back());
    m_Draft = std::move(revision.Graph);
    m_StatePositions = std::move(revision.Positions);
    m_SelectedState = std::move(revision.State);
    m_SelectedEdge = std::move(revision.Edge);
    m_Placed.clear();
    m_InspectorFocus = 0;
    m_Revision = revision.Number;
    m_ContentRevision = revision.Content;
    m_PosePlaced.clear();
    m_InspectNode.clear();
    m_LayoutDirty = m_Revision != m_SavedRevision;
    RefreshTransitionLanes();
    m_Baseline = Snapshot();
    from.pop_back();
    m_Dirty = m_Revision != m_SavedRevision;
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
void SkeletalGraphPanel::Tick(double timestep)
{
    if (!m_Playing || !m_Visible || m_Tool != Tool::Preview) return;
    timestep *= m_PlaybackRate;
    if (m_ClipPreview)
    {
        const double before = m_ClipPreview->Time();
        m_ClipPreview->Advance(timestep);
        if (m_ClipPreview->Time() < before) m_View.Reset();
    }
    else if (m_Preview)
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
    if (!sameOverrides || !sameAttachments || m_RenderedMesh != mesh || m_RenderedEpoch != m_Assets->Epoch() ||
        m_RenderedCamera != frame.Camera.ViewProjection || m_RenderedPose != pose)
    {
        HZ_PROFILE_SCOPE("Skeletal preview render");
        submitted.Posed = CreateRef<SkinPose>(CreateRef<SkinEnvelope>(mesh->Geometry),pose);
        ResolvePreviewMaterials(submitted,*m_Assets,binding);
        frame.Meshes.push_back(std::move(submitted));
        frame.Meshes.insert(frame.Meshes.end(),attachments.begin(),attachments.end());
        m_Target->Bind();
        try
        {
            m_Target->ClearEditor(frame.Presentation.Background);
            m_Target->ClearAttachment(1, -1);
            SceneRenderer::Render(frame, m_View, m_Target, [] {}, [] {});
        }
        catch (...)
        {
            m_Target->Unbind();
            throw;
        }
        m_Target->Unbind();
        m_Target->EncodeOutput(m_Output);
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
        m_Draft.Entry = unsigned(next-m_Draft.States.begin());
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
void SkeletalGraphPanel::AddTransition(unsigned from, unsigned to)
{
    if (from >= m_Draft.States.size() || to >= m_Draft.States.size() || from == to ||
        (m_Draft.Poses && (!m_Draft.Poses->States.count(m_Draft.States[from].ID) ||
                           !m_Draft.Poses->States.count(m_Draft.States[to].ID)))) return;
    unsigned priority = 0;
    for (const auto &existing : m_Draft.Transitions)
        if (existing.From == from) priority = std::max(priority, existing.Priority + 1);
    m_Draft.Transitions.push_back({from, to, priority, true, 1.f, .2});
    auto& edge = m_Draft.Transitions.back();
    edge.ID = "edge-" + std::to_string(uint64_t(UUID()));
    if (std::any_of(m_Draft.Parameters.begin(), m_Draft.Parameters.end(), [](const auto& p){
        return p.ID == "Speed" && p.Type == GraphParameterType::Float;
    })) edge.Conditions.push_back({"Speed", GraphComparison::AtLeast, 1});
    m_SelectedEdge = edge.ID;
}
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
    if (!meshChanged) return;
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

bool SkeletalGraphPanel::DrawFootInspector(const Ref<const MeshAsset>& mesh)
{
    if (!m_Draft.Feet || !mesh || !mesh->Geometry.Skeleton) return false;
    auto& cfg=*m_Draft.Feet;
    const auto keys=mesh->Geometry.Skeleton->NodeKeys();
    bool changed=false;
    const std::array<const char*,7> labels{"Pelvis","Left hip","Left knee","Left ankle","Right hip","Right knee","Right ankle"};
    const std::array<const char*,7> mixamo{"Hips","LeftUpLeg","LeftLeg","LeftFoot","RightUpLeg","RightLeg","RightFoot"};
    std::array<std::string*,7> fields{&cfg.Pelvis,&cfg.Legs[0].Joints[0],&cfg.Legs[0].Joints[1],
        &cfg.Legs[0].Joints[2],&cfg.Legs[1].Joints[0],&cfg.Legs[1].Joints[1],&cfg.Legs[1].Joints[2]};
    if (ImGui::Button("Map humanoid joints"))
    {
        for (size_t i=0;i<fields.size();++i)
            for (const auto& [key,label] : m_RootLabels)
                if (label==mixamo[i] || label==std::string("mixamorig:")+mixamo[i])
                {
                    *fields[i]=key;
                    changed=true;
                    break;
                }
    }
    for (size_t i=0;i<fields.size();++i)
    {
        if (!ImGui::BeginCombo(labels[i],fields[i]->empty() ? "Choose joint" : RootLabel(*fields[i]).c_str())) continue;
        for (auto key : keys)
        {
            const std::string id(key);
            if (ImGui::Selectable(RootLabel(id).c_str(),*fields[i]==id)) { *fields[i]=id; changed=true; }
        }
        ImGui::EndCombo();
    }
    ImGui::Checkbox("Show foot contacts in scene",&m_ShowFeet);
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
        auto* live = mesh ? scene.AnimationGraph(rig,mesh->Geometry) : nullptr;
        if (live && (m_Tool==Tool::Rig || m_InspectReachNode)) DrawReachOverlay(live->InspectReach(),viewProjection*scene.GetRenderWorldTransform(rig),origin,size);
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
            for (const auto& foot : *feet)
            {
                if (!foot.Sampled) continue;
                const auto color=foot.Planted ? IM_COL32(103,224,153,230) : IM_COL32(243,180,92,220);
                line(foot.QueryStart,foot.QueryEnd,color);
                if (foot.Influence<=0) continue;
                line(foot.Target,foot.Target+foot.Normal*.18f,color);
                line(foot.Solved[0],foot.Solved[1],color);
                line(foot.Solved[1],foot.Solved[2],color);
                line(foot.Solved[0],foot.Solved[0]-glm::vec3(0,pelvis,0),IM_COL32_WHITE);
            }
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

void SkeletalGraphPanel::SaveMarkers()
{
    if (!m_MarkersDirty) return;
    if (m_MarkerPath.empty() || !m_InspectedClip)
        throw std::runtime_error("The clip marker document has no resolved source");
    for (const auto& marker : m_ClipMarkers.at(m_MarkerClip))
        if (marker.Time > m_InspectedClip->Info().Duration)
            throw std::runtime_error("Move or remove markers beyond this clip's duration");
    const auto bytes = WriteClipMarkers(m_ClipMarkers);
    if (m_MarkerFile.Path().empty())
    {
        FileSystem::WriteFileAtomically(m_MarkerPath, [&](auto& out) { out << bytes; }, WriteMode::CreateNew);
        m_MarkerFile.Open(m_MarkerPath);
    }
    else
        m_MarkerFile.Save(bytes, Resources::Get().UserData / "recovery");
    m_MarkersDirty = false;
    m_Assets->Refresh();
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
            try { SaveMarkers(); m_Error.clear(); }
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
        if (ImGui::Selectable("Single clip", !state.HasBlend()))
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
            if (ImGui::Selectable(p.ID.c_str(), state.Blend && state.Blend->Parameter == p.ID))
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
    if (!state.Blend) return changed;
    auto& blend = *state.Blend;
    changed |= ImGui::InputDouble("Primary clip position", &blend.Position);
    for (size_t i = 0; i < blend.Points.size(); ++i)
    {
        auto& point = blend.Points[i];
        ImGui::PushID(int(i));
        ImGui::TextUnformatted(stateName(point.ClipState));
        changed |= ImGui::InputDouble("Position", &point.Position);
        const bool remove = ImGui::SmallButton("Remove sample");
        ImGui::PopID();
        if (remove)
        {
            blend.Points.erase(blend.Points.begin() + i);
            changed = true;
            break;
        }
    }
    if (blend.Points.size() < 16 && ImGui::BeginCombo("Add sample", "Select clip state"))
    {
        for (const auto& source : graph.States)
            if (!source.HasBlend() && ImGui::Selectable(source.Name.c_str()))
            {
                const double previous = blend.Points.empty() ? blend.Position : blend.Points.back().Position;
                blend.Points.push_back({previous + 1, source.ID});
                changed = true;
            }
        ImGui::EndCombo();
    }
    return changed;
}

bool SkeletalGraphPanel::PlaceBlendSample(const std::string& clip,const std::string& name,const std::filesystem::path& library,
                                         std::optional<glm::vec2> position,int hit)
{
    const auto owner = StateIndex();
    auto& states = m_Draft.States;
    const auto& selected = states[owner];
    if (!selected.HasBlend()) return false;
    if (hit==0)
    {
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
        if (hit>0) blend.Points[hit-1].ClipState = source;
        else
        {
            const double x = position ? position->x : blend.Points.empty() ? blend.Position+1 : blend.Points.back().Position+1;
            const auto at = std::lower_bound(blend.Points.begin(),blend.Points.end(),x,[](const auto& p,double value){return p.Position<value;});
            blend.Points.insert(at,{x,source});
        }
    }
    return true;
}

bool SkeletalGraphPanel::DrawSampleLibrary(const Ref<const MeshAsset>& mesh)
{
    const unsigned owner = StateIndex();
    const auto& motion = m_Draft.States[owner];
    if ((motion.Directional && motion.Directional->Points.size() >= 16) ||
        (motion.Blend && motion.Blend->Points.size() >= 16)) return false;
    if (!mesh || !ImGui::BeginCombo("Add clip","Choose a take")) return false;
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
        const int selection = EdgeIndex();
        if (selection>=0)
        {
            const auto& edge = m_Draft.Transitions[selection];
            ImGui::SeparatorText("Transition");
            ImGui::TextWrapped("%s to %s",m_Draft.States[edge.From].Name.c_str(),m_Draft.States[edge.To].Name.c_str());
            if (evaluated.Transitioning && evaluated.TransitionID==edge.ID) bar("Crossfade",evaluated.Weight);
            ImGui::Text("Fade   %.2f s",edge.Fade);
            ImGui::Text("Priority   %u",edge.Priority);
            if (edge.ExitTime) ImGui::Text("Exit phase   %.2f",*edge.ExitTime);
            if (!edge.Conditions.empty()) ImGui::SeparatorText("When");
            for (const auto& condition : edge.Conditions)
            {
                auto input = std::find_if(graph.Parameters.begin(),graph.Parameters.end(),[&](const auto& p){return p.ID==condition.Parameter;});
                if (input==graph.Parameters.end()) continue;
                const char* ops[] = {"=","!=","<",">="};
                if (input->Type == GraphParameterType::Trigger) ImGui::TextWrapped("%s fired",input->Label().c_str());
                else ImGui::TextWrapped("%s %s %.3g",input->Label().c_str(),ops[int(condition.Comparison)],condition.Value);
            }
        }
        else
        {
            ImGui::SeparatorText("State");
            ImGui::TextWrapped("%s",m_Draft.States[StateIndex()].Name.c_str());
            if (ImGui::Button("Open state pose"))
            { m_Scope = m_Draft.States[StateIndex()].ID; m_StateMachine = false; m_InspectNode.clear(); }
            ImGui::TextDisabled("Playing");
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
    if (node!=body.Nodes.end() && node->Op==PoseOp::Feet)
    {
        ImGui::SeparatorText("Foot Placement");
        bar("Influence",live.FootInfluence());
        ImGui::Checkbox("Show foot contacts in scene",&m_ShowFeet);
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

bool SkeletalGraphPanel::DrawTransition()
{
    bool changed = false;
    auto &edge = m_Draft.Transitions[EdgeIndex()];
    if (ImGui::BeginCombo("Add condition", "Select parameter"))
    {
        for (const auto& parameter : m_Draft.Parameters)
            if (parameter.Type != GraphParameterType::Target && ImGui::Selectable(parameter.Label().c_str()))
            {
                edge.Conditions.push_back({parameter.ID, GraphComparison::Equal,
                    parameter.Type == GraphParameterType::Trigger ? 1. : parameter.Default});
                changed = true;
            }
        ImGui::EndCombo();
    }
    for (size_t i = 0; i < edge.Conditions.size(); ++i)
    {
        ImGui::PushID(int(i));
        auto& c = edge.Conditions[i];
        const auto parameter = std::find_if(m_Draft.Parameters.begin(),m_Draft.Parameters.end(),
            [&](const auto& p){return p.ID == c.Parameter;});
        if (parameter == m_Draft.Parameters.end()) ImGui::TextColored({1,.56f,.35f,1},"Missing parameter %s",c.Parameter.c_str());
        else if (parameter->Type == GraphParameterType::Trigger) ImGui::Text("%s fired",c.Parameter.c_str());
        else
        {
            const bool boolean = parameter->Type == GraphParameterType::Boolean;
            const char* ops[] = {"Equal","Not equal","Less","At least"};
            int op = int(c.Comparison);
            if (ImGui::Combo(c.Parameter.c_str(), &op, ops, boolean ? 2 : 4))
            { c.Comparison = GraphComparison(op); changed = true; }
            if (boolean)
            {
                bool value = c.Value != 0;
                if (ImGui::Checkbox("Value",&value)) { c.Value = value; changed = true; }
            }
            else if (parameter->Type == GraphParameterType::Integer)
            {
                int32_t value = int32_t(c.Value);
                if (ImGui::InputScalar("Value",ImGuiDataType_S32,&value)) { c.Value = value; changed = true; }
            }
            else changed |= ImGui::InputDouble("Value", &c.Value);
        }
        const bool remove = ImGui::SmallButton("Remove condition");
        ImGui::PopID();
        if (remove)
        {
            edge.Conditions.erase(edge.Conditions.begin() + i);
            changed = true;
            break;
        }
    }
    if (m_Draft.Poses) changed |= ImGui::Checkbox("Match gait phase",&edge.MatchPhase);
    bool exit = edge.ExitTime.has_value();
    if (ImGui::Checkbox("Minimum exit phase", &exit))
    {
        edge.ExitTime = exit ? std::optional<double>(1) : std::nullopt;
        changed = true;
    }
    if (edge.ExitTime) changed |= ImGui::InputDouble("Normalized time", &*edge.ExitTime);
    int priority = int(edge.Priority);
    if (ImGui::DragInt("Priority", &priority, 1, 0, 100))
    { edge.Priority = unsigned(priority); changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Lower priorities are checked first.");
    float fade = float(edge.Fade);
    if (ImGui::DragFloat("Fade (s)", &fade, .01f, 0, 10))
    { edge.Fade = fade; changed = true; }
    if (ImGui::Button("Remove Transition"))
    {
        m_Draft.Transitions.erase(m_Draft.Transitions.begin() + EdgeIndex());
        m_SelectedEdge.clear();
        changed = true;
    }
    return changed;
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
            return n.ID == "output" || (n.ID == "motion" && n.Binding == player.ID && n.Defaults.empty()) ||
                   (n.Op == PoseOp::Input && (n.ID == "axis-X" || n.ID == "axis-Y"));
        }) && body.Wires.size()+1 == body.Nodes.size();
        if (simple && DrawBlendInspector(m_Draft,player,m_SelectedSample,m_EditingBlend))
        {
            if (m_Draft.Poses) m_Draft.Poses->States[player.ID] = MigratePoseGraph(m_Draft).States.at(player.ID);
            changed = true;
        }
        if (player.HasBlend() && !m_EditingBlend && ImGui::Button("Blend space")) m_EditingBlend = true;
        if (m_EditingBlend) return changed;
    }
    if (m_Draft.LocomotionRoles.empty() && ImGui::Checkbox("Terminal", &player.Terminal))
    {
        if (player.Terminal) player.Loop = false;
        changed = true;
    }
    if (m_Draft.LocomotionRoles.empty() || m_Draft.GroundRole(StateIndex()))
    {
        if (ImGui::Button("Set Entry")) { m_Draft.Entry = StateIndex(); changed = true; }
        m_NewDestination = std::min(m_NewDestination, unsigned(m_Draft.States.size() - 1));
        if (ImGui::BeginCombo("Transition to", m_Draft.States[m_NewDestination].Name.c_str()))
        {
            for (unsigned i = 0; i < m_Draft.States.size(); ++i)
                if ((!m_Draft.Poses || m_Draft.Poses->States.count(m_Draft.States[i].ID)) && (m_Draft.LocomotionRoles.empty() || m_Draft.GroundRole(i)) && ImGui::Selectable(m_Draft.States[i].Name.c_str(), m_NewDestination == i))
                    m_NewDestination = i;
            ImGui::EndCombo();
        }
        ImGui::BeginDisabled((m_Draft.Poses && !m_Draft.Poses->States.count(m_Draft.States[m_NewDestination].ID)) || StateIndex() == m_NewDestination || player.Terminal || m_Draft.Transitions.size() >= 512);
        if (ImGui::Button("Add Transition"))
        {
            AddTransition(StateIndex(), m_NewDestination);
            changed = true;
        }
        ImGui::EndDisabled();
    }
    else
    {
        const char* condition = StateIndex() == SkeletalGraph::Jump ? "Accepted jump" :
            StateIndex() == SkeletalGraph::Fall ? "Lost support or reached the apex" :
            StateIndex() == SkeletalGraph::Land ? "Ground contact, then exit at clip end" :
            "Grounded turn request, then exit at clip end";
        ImGui::TextWrapped("%s", condition);
    }
    if (ImGui::Button("Assign clip"))
    {
        m_Scope = player.ID;
        m_StateMachine = false;
        m_InspectNode = "motion";
        m_Tool = Tool::Selection;
    }

    if (!player.Terminal && (!m_Draft.HasAirborne() || StateIndex() != m_Draft.Role(SkeletalGraph::Land)))
        changed |= ImGui::Checkbox("Loop", &player.Loop);
    float rate = float(player.Rate), start = float(player.Start);
    if (ImGui::DragFloat("Rate", &rate, .05f, .05f, 16))
    { player.Rate = rate; changed = true; }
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
    ImGui::TextDisabled("%s", live ? "Instance inputs" : "Authored defaults");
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
        if (!m_ParameterFilter.PassFilter(param.Label().c_str())) continue;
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
        const bool replay = m_Tool == Tool::Preview && old && m_PreviewRig == mesh->Geometry.Skeleton;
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
void SkeletalGraphPanel::Render(const Ref<const MeshAsset>& sceneMesh, SkeletalGraphPlayback* live, bool editable,
                                const Scene::CharacterMotion* motion, Scene* scene, const Entity* rig)
{
    m_Focused = false;
    if (!HasDocument()) return;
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
    m_Visible = ImGui::Begin(title,&open,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    if (m_Visible)
    {
        m_InspectReachNode = false;
        if (!m_Scope.empty() && !m_Draft.Poses->States.count(m_Scope)) { m_Scope.clear(); m_EditingBlend = false; }
        if (!sceneMesh) AssetPicker("AnimationCharacter","Rig for this document",m_IsolatedRig,".hmesh",m_Assets,m_RigPicker);
        const auto mesh = sceneMesh ? sceneMesh : IsolatedRig();
        RefreshCharacter(mesh);
        if (m_EditPending && m_EditWidget != ImGui::GetActiveID()) FinishEdit();
        if (!m_EditPending) { m_Baseline.State = m_SelectedState; m_Baseline.Edge = m_SelectedEdge; }
        m_Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        const bool bound = rig && Entity(*rig).GetComponent<MeshRendererComponent>().SkeletalGraph == m_Reference;
        const uint64_t actor = rig ? uint64_t(Entity(*rig).GetUUID()) : 0;
        if (!live || m_OverrideActor != actor) m_OverrideActor = 0;
        if (live && m_Tool == Tool::Preview) m_Tool = Tool::Inputs;
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored({.64f,.85f,.88f,1},"%s%s",m_Reference.stem().u8string().c_str(),Dirty() ? " *" : "");
        ImGui::SameLine();
        ImGui::TextUnformatted(bound ? Entity(*rig).GetName().c_str() : "Unbound");
        if (!bound && editable && rig && BindActor)
        {
            ImGui::SameLine();
            ImGui::BeginDisabled(!m_Preview || !m_Error.empty() || m_Dirty);
            if (ImGui::SmallButton("Bind to actor")) BindActor(actor);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Assign the saved graph to %s",Entity(*rig).GetName().c_str());
        }
        if (live) { ImGui::SameLine(); ImGui::TextColored({.48f,.90f,.65f,1},"Live"); }
        if (bound || m_PinnedActor)
        {
            ImGui::SameLine();
            if (ImGui::SmallButton(m_PinnedActor ? "Unpin" : "Pin")) m_PinnedActor = m_PinnedActor ? 0 : actor;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!editable || !Dirty());
        if (ImGui::SmallButton("Save") && RequestSave) RequestSave();
        ImGui::EndDisabled();
        if (!editable && live && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Stop the scene to change the graph, save and play again.");
        if (m_Draft.States.empty() && m_Draft.Poses->Root.Nodes.size()==1)
            ImGui::TextDisabled("Drag a clip onto the canvas, then connect it to Output Pose.");
        else if (!m_Error.empty()) ImGui::TextWrapped("%s",m_Error.c_str());
        bool changed = false;
        if (ImGui::BeginTable("GraphWorkspace",2,ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV))
        {
            ImGui::TableSetupColumn("Canvas",ImGuiTableColumnFlags_WidthStretch,ImGui::GetWindowWidth()<720 ? 2.f : 3.4f);
            ImGui::TableSetupColumn("Inspector",ImGuiTableColumnFlags_WidthStretch,1.f);
            ImGui::TableNextColumn();
            if (ImGui::Button("Graph"))
            { m_Scope.clear(); m_StateMachine = m_EditingBlend = false; m_InspectNode.clear(); }
            if (m_StateMachine || !m_Scope.empty())
            {
                ImGui::SameLine();
                if (ImGui::Button("States")) { m_Scope.clear(); m_StateMachine = true; m_EditingBlend = false; }
            }
            if (!m_Scope.empty() || m_EditingBlend)
            {
                ImGui::SameLine(); ImGui::TextDisabled("%s",m_Draft.States[StateIndex()].Name.c_str());
            }
            if (!m_StateMachine && !m_EditingBlend)
            {
                ImGui::SameLine(); ImGui::BeginDisabled(!editable);
                if (ImGui::SmallButton("+ Node")) m_AddNode = true;
                ImGui::EndDisabled(); ImGui::SameLine();
                if (ImGui::SmallButton("Frame")) m_FrameGraph = true;
                if (editable) { ImGui::SameLine(); if (ImGui::SmallButton("Arrange")) m_Arrange = true; }
            }
            auto* sample = live ? live : (m_Tool == Tool::Preview && mesh && m_PreviewRig == mesh->Geometry.Skeleton ? m_Preview.get() : nullptr);
            if (m_EditingBlend && (m_Draft.States.empty() || !m_Draft.States[StateIndex()].HasBlend())) m_EditingBlend = false;
            if (m_EditingBlend) changed |= DrawBlendSpace(m_Draft.States[StateIndex()],sample,editable,scene,rig);
            else if (m_StateMachine && !m_Draft.States.empty()) changed |= DrawStateCanvas(sample,editable);
            else changed |= DrawPoseCanvas(sample,editable,mesh);
            ImGui::TableNextColumn();
            ImGui::BeginChild("Inspector",{0,0});
            auto tab = [&](const char* label,Tool tool) {
                const bool active = m_Tool == tool;
                if (active) ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
                if (ImGui::SmallButton(label)) m_Tool = tool;
                if (active) ImGui::PopStyleColor();
            };
            tab("Inputs",Tool::Inputs); ImGui::SameLine(0,3);
            tab("Clips",Tool::Clips); ImGui::SameLine(0,3);
            tab("Details",Tool::Selection); ImGui::SameLine(0,3);
            if (ImGui::SmallButton("...")) ImGui::OpenPopup("Animation tools");
            if (ImGui::BeginPopup("Animation tools"))
            {
                if (!m_Error.empty() && !m_ValidationDetail.empty() && ImGui::BeginMenu("Validation details"))
                {
                    ImGui::TextUnformatted(m_ValidationDetail.c_str());
                    ImGui::EndMenu();
                }
                if (ImGui::MenuItem("Rig & sockets")) m_Tool = Tool::Rig;
                if (ImGui::MenuItem("Asset preview",nullptr,false,!live)) m_Tool = Tool::Preview;
                ImGui::EndPopup();
            }
            ImGui::Separator();
            ImGui::PushItemWidth(std::clamp(ImGui::GetContentRegionAvail().x*.46f,60.f,134.f));
            if (m_Tool == Tool::Inputs) changed |= DrawInputs(live,scene,rig,editable);
            else if (m_Tool == Tool::Preview) DrawPreview(mesh,scene,rig,editable);
            else if (live && m_Tool!=Tool::Clips) DrawLiveSelection(*live,motion);
            else
            {
                ImGui::BeginDisabled(!editable);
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
                    if (EdgeIndex() >= 0)
                    {
                        const auto& t = m_Draft.Transitions[EdgeIndex()];
                        ImGui::TextWrapped("%s to %s",m_Draft.States[t.From].Name.c_str(),m_Draft.States[t.To].Name.c_str());
                        changed |= DrawTransition();
                    }
                    else
                    {
                        if (ImGui::Button("Open state pose"))
                        { m_Scope = m_SelectedState; m_StateMachine = false; m_InspectNode.clear(); }
                        changed |= DrawStateProperties();
                    }
                    if (m_Draft.LocomotionRoles.empty())
                    {
                        if (ImGui::SmallButton("Add clip state") && m_Draft.States.size()<128) { InsertState(false); changed = true; }
                        if (ImGui::BeginPopupContextItem("State actions"))
                        {
                            if (ImGui::MenuItem("Duplicate",nullptr,false,m_Draft.States.size()<128)) { InsertState(true); changed = true; }
                            if (ImGui::MenuItem("Delete state",nullptr,false,m_Draft.States.size()>1)) changed |= RemoveState();
                            ImGui::EndPopup();
                        }
                    }
                    else if (ImGui::CollapsingHeader("Controller")) changed |= DrawController();
                }
                else
                {
                    auto& scope = m_Scope.empty() ? m_Draft.Poses->Root : m_Draft.Poses->States.at(m_Scope);
                    auto node = std::find_if(scope.Nodes.begin(),scope.Nodes.end(),[&](const auto& n){return n.ID == m_InspectNode;});
                    if (node == scope.Nodes.end()) ImGui::TextDisabled("Select a node");
                    else
                    {
                        ImGui::TextUnformatted(PoseOpName(node->Op));
                        if (node->Op == PoseOp::Player && !m_Draft.States.empty()) changed |= DrawClips(mesh,rig);
                        if (node->Op == PoseOp::Reach) { m_InspectReachNode = true; changed |= DrawReachInspector(mesh,scene); }
                        if (node->Op == PoseOp::Feet) changed |= DrawFootInspector(mesh);
                        if (node->Op == PoseOp::Input) ImGui::TextUnformatted(node->Binding.c_str());
                    }
                }
                ImGui::EndDisabled();
            }
            ImGui::PopItemWidth();
            ImGui::EndChild();
            ImGui::EndTable();
        }
        if (changed)
        {
            m_EditPending = m_Dirty = true;
            m_EditWidget = ImGui::GetActiveID();
            if (!m_EditWidget || !ImGui::IsAnyItemActive()) FinishEdit();
        }
        if (editable && !m_Moving && m_DragSample < 0) ValidateRevision(mesh);
    }
    ImGui::End();
    if (!open && RequestClose) RequestClose();
}
}
