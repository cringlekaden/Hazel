// Modified in this fork from TheCherno/Hazel 1feb705.
#pragma once
#include "SceneDefaults.h"

#include "Hazel/Core/Timestep.h"
#include "Hazel/Core/UUID.h"
#include "Hazel/Renderer/Cameras/NavigationCamera.h"
#include "Hazel/Scripting/ScriptField.h"
#include "Hazel/UI/RuntimeUISnapshot.h"

#include "entt.hpp"
#include <unordered_set>
#include <vector>
#include <deque>
#include <map>
#include <thread>
#include <typeindex>
#include <optional>
#include "Components.h"

class b2World;

namespace Hazel {
    namespace Text { class Clipboard; }
    class AudioPlayback;
    class RuntimeUI;

	class Entity;
    enum class TransformPolicy { KeepWorld, KeepLocal };
    enum class DestroyPolicy { Subtree, KeepChildren };
    struct Relationship { UUID Parent{0}; uint32_t Order = 0; };
    enum class ParentingState { Pending, Applied, Rejected, Expired };
    struct ParentingResult { ParentingState State = ParentingState::Expired; std::string Reason; };

    class ImportedAssetAudit;
    struct ImportedAssetAuditStats;
    class SceneRenderView;
    struct GeometryData;
    struct SkinPose;
    class SkeletalPlayback;
    class SkeletalGraphPlayback;
    struct CompiledSkeletalGraph;
    enum class GraphParameterType;
    class SkeletalLocalPose;
    struct TwoBoneReach;
    struct ReachInputs;
    class Framebuffer;
    struct SceneCameraView;
    struct ViewSurface;
    struct SceneSubmission;
    struct RenderRevision;
    class Scene
	{
	public:
		Scene();
		~Scene();

		static Ref<Scene> Copy(Ref<Scene> other);
        // Editor transaction staging preserves the entity allocator/generations.
        static Ref<Scene> CopyForAuthoring(const Ref<Scene>& source);

		Entity CreateEntity(const std::string& name = std::string());
		Entity CreateEntityWithUUID(UUID uuid, const std::string& name = std::string());
		void DestroyEntity(Entity entity, DestroyPolicy policy = DestroyPolicy::Subtree,
                           TransformPolicy transform = TransformPolicy::KeepWorld);
        static constexpr size_t MaxEntities = 10000, MaxDepth = 256;
        Relationship GetRelationship(Entity entity) const;
        std::vector<UUID> GetChildren(UUID parent = UUID(0)) const;
        const std::vector<UUID>& GetChildrenView(UUID parent) const;
        void SetDisplayText(uint64_t entity,const std::string& source,const std::vector<Text::Span>& spans={});
        UIStyleValues GetUIPresentation(uint64_t entity);
        UIStyleSelection GetUIStyle(uint64_t entity);
        void SetUIStyle(uint64_t entity,const UIStyleSelection& selection,bool enabled=true);
        void ResetUIStyleOverrides(uint64_t entity,uint32_t groups);
        void UpdateUIInput(const GameUI::InputFrame& frame);
        bool ConsumeUIAction(uint64_t entity,GameUI::Action& action);
        bool ConsumeUICancel(uint64_t scope);
        bool RequestUIScreen(GameUI::ScreenOperation operation,uint64_t screen=0);
        void CommitUIScreens();
        bool IsUIScreenOpen(uint64_t screen) const;
        bool ConsumeUIEvent(uint64_t owner,GameUI::Action &event);
    bool IsUIChecked(uint64_t id);
    void SetUIChecked(uint64_t id,bool value);
    uint64_t GetUISelection(uint64_t group);
    void PreviewUITab(uint64_t group,uint64_t tab);
    void PreviewUITooltip(uint64_t source,bool open);
    bool RequestUIDropdown(uint64_t dropdown,bool open);
    bool IsUIDropdownOpen(uint64_t dropdown) const;
    void PreviewUIDropdown(uint64_t dropdown,bool open);
    void SetUISelection(uint64_t group,uint64_t member);
    GameUI::ScrollGeometry GetUIScroll(uint64_t id);
    void ScrollUITo(uint64_t id,glm::vec2 offset,bool normalized=false);
    bool EnsureUIVisible(uint64_t view,uint64_t target,bool focus=false);
    float GetUISliderValue(uint64_t id);
    void SetUISliderValue(uint64_t id,float value);
    bool IsUISliderEditing() const;
    float GetUIProgress(uint64_t id);
    void SetUIProgress(uint64_t id,float value);
    void ValidateUIControls(uint64_t target=0) const;
    bool GetUIControlVisual(uint64_t id,GameUI::Rect &bounds,bool &visible) const;
        bool FocusUI(uint64_t target);
        void SetUIPreviewTarget(uint64_t selected); // transient Edit-only screen isolation
        bool IsGameplayInputBlocked() const;
        bool IsGameplayPointerBlocked() const;
        bool IsUICapturingPointer() const;
        bool GetUIBounds(uint64_t entity,GameUI::Rect& pixels) const;
        void ResetUI();
        void RetireUI(uint64_t entity);
        void RetireUISubtree(uint64_t entity);
        std::string GetUITextEntry(uint64_t entity);
        void SetUITextEntry(uint64_t entity,const std::string& value);
        bool IsUITextEditing() const;
        bool IsUITextInputOwned() const;
        void SetUIClipboard(Ref<Text::Clipboard> clipboard);
        void CancelUIInput();
        void RenderUI(const Ref<Framebuffer>& sceneTarget = {});
        void SetUIFramebufferSize(glm::vec2 size);
        const GameUI::ResolvedSnapshot& GetUISnapshot() const;
        GameUI::RuntimeUIDiagnostics GetUIDiagnostics() const;
        Ref<const Text::Layout> GetUITextLayout(uint64_t entity) const; // last completed paint, never resolves
        bool GetUIImageVisual(uint64_t entity,GameUI::UIImageVisual &result) const;
        void SetUIImageFit(uint64_t entity,GameUI::ImageFit fit,glm::vec2 alignment={.5f,.5f});
        void RefreshUI();
        void SetUILayout(uint64_t entity, const GameUI::FlowLayout &layout);
        void SetUIGridCell(uint64_t entity,int row,int column,unsigned rowSpan=1,unsigned columnSpan=1);
        void SetUISizing(uint64_t entity, GameUI::Axis axis, GameUI::SizeMode mode,
                         float fixedSize, float minimum = 0, std::optional<float> maximum = {});
        void ValidateUI(bool resources=true, bool controls=true);
        void ValidateUILayoutDependencies(); // CPU-only, including hidden/zero-surface documents
        const std::string& GetUIError() const {return m_UIError;}

        std::vector<UUID> GetSubtree(Entity entity) const;
        glm::mat4 GetWorldTransform(Entity entity) const;
        // Display transform for a character hierarchy. Gameplay reads the resolved world transform.
        glm::mat4 GetRenderWorldTransform(Entity entity) const;
        bool BindJointAttachment(Entity entity, std::string_view joint);
        bool JointAttachmentPosition(Entity entity, glm::vec3& position) const;
        std::string JointAttachmentError(Entity entity) const;
        void SetLocalTransform(Entity entity, const TransformComponent& value);
        void SetWorldTransform(Entity entity, const glm::mat4& value);
        static TransformComponent ExactTRS(const glm::mat4& value);
        // Edit commands apply immediately. Runtime requests return a bounded result ID;
        // getters retain committed relationships until the next lifecycle boundary.
        uint64_t Reparent(Entity entity, Entity parent, TransformPolicy mode = TransformPolicy::KeepWorld);
        void MoveSibling(Entity entity, int direction); // Edit-only adjacent order, stable IDs
        ParentingResult GetParentingResult(uint64_t request) const;
        void ValidateHierarchy() const;
        void ValidateMeshes(bool includeRendering = false, ImportedAssetAuditStats* stats = nullptr) const;
        struct SkeletalTransport
        {
            double Time = 0;
            bool Playing = false, Loop = true;
            uint64_t Discontinuity = 0;
            double Duration = 0;
        };
        SkeletalTransport &AnimationTransport(Entity entity);
        enum class FootState : uint8_t
        {
            Unavailable, ZeroWeight, NoPhysics, NoController, Ungrounded, InvalidScale,
            NoHit, InvalidHit, Steep, NotCollider, Dynamic, Swing, Acquiring, Planted,
            Releasing, InvalidChain, SolveFailed
        };
        struct FootContact
        {
            UUID Support{0}, SampleSupport{0};
            glm::vec3 PreviousSurfaceAnkle{0};
            glm::vec3 Anchor{0}, Normal{0,1,0}, Target{0}, PreviousAnkle{0};
            glm::vec3 QueryStart{0}, QueryEnd{0};
            float Influence=0;
            std::array<glm::vec3,3> Solved{};
            float ContactError=0, LengthError=0;
            bool Planted=false, Sampled=false;

            // Last completed foot pass. A missing cast is distinct from a cast that missed.
            FootState State = FootState::Unavailable;
            UUID Hit{0};
            glm::vec3 Animated{0}; // World ankle before pelvis and leg corrections, valid when sampled.
            float AppliedWeight = 0;
            bool HasSolution() const { return AppliedWeight > 0; }
        };
        // Borrowed until the rig advances or its playback instance is retired.
        const SkeletalLocalPose* InspectCompletedPose(UUID rig) const;
        const std::array<FootContact,2>* InspectFeet(UUID rig, float& pelvis) const;
        // Borrow the evaluated instance only. Never resolve or replace playback for inspection.
        SkeletalGraphPlayback* ObservedAnimationGraph(UUID rig, const GeometryData& geometry,
                                                     const std::filesystem::path& reference) const;
        SkeletalGraphPlayback *AnimationGraph(Entity entity, const GeometryData &geometry);
        bool SetAnimationGraphParameter(Entity entity, const std::string& parameter, GraphParameterType type, double value);
        bool SetAnimationGraphTarget(Entity entity, const std::string& name, glm::vec3 position);
        bool SetModelReach(Entity rig, glm::vec3 target, glm::vec3 pole, bool clear);
        bool SetAnimationGraphFloat(Entity entity, const std::string &parameter, float value);
        const std::string &AnimationGraphError(UUID entity) const;
        ReachInputs ResolveReachInputs(Entity meshEntity, const TwoBoneReach& node,bool useEntityTarget = true);
        Ref<const SkinPose> PresentedSkin(Entity entity, const GeometryData &source);
        Ref<const GeometryData> PosedGeometry(Entity entity, const GeometryData &source);
        void ValidateRendering() const;
        void ValidateRectLights(bool prefab = false) const;
        const std::string &RenderError() const
        {
            return m_RenderError;
        }
        void CheckThread() const;
        void ValidateComponentPlacement(Entity entity, bool physics) const;
        Entity InstantiateEntity(Entity source, const TransformComponent& transform);
        static Ref<Scene> ExtractSubtree(Entity root);
        void ValidatePhysics(Entity entity, const TransformComponent& transform,
                             const Rigidbody2DComponent* body = nullptr,
                             const BoxCollider2DComponent* box = nullptr,
                             const CircleCollider2DComponent* circle = nullptr) const;
        bool IsEntityValid(UUID id) const;
        void CancelPendingLifecycle();

		bool PlayAudio(Entity entity);
        void StopAudio(Entity entity);
        void SetAudioMasterVolume(float volume);
        void OnRuntimeStart();
		void OnRuntimeStop();

		void OnSimulationStart();
		void OnSimulationStop();

        void OnUpdateRuntime(Timestep ts, SceneRenderView *view = nullptr,
                             const Ref<Framebuffer> &display = {}, const SceneCameraView* inspection = nullptr, bool reviewInput = false);
        void OnUpdateSimulation(Timestep ts, NavigationCamera &camera, SceneRenderView *view = nullptr,
                                const Ref<Framebuffer> &display = {});
        void OnUpdateEditor(Timestep ts, NavigationCamera &camera, SceneRenderView *view = nullptr,
                            const Ref<Framebuffer> &display = {});
        void OnViewportResize(uint32_t width, uint32_t height);
        glm::uvec2 ViewportSize() const { return {m_ViewportWidth, m_ViewportHeight}; }

		Entity DuplicateEntity(Entity entity);

		Entity FindEntityByName(std::string_view name);
		Entity GetEntityByUUID(UUID uuid);

		Entity GetPrimaryCameraEntity();
        Entity GetActiveCameraEntity();
        bool SwitchCamera(UUID target, float seconds = 0);
        enum class Framing { Scene, FitStill };
        SceneCameraView EvaluateShot(uint64_t pose, const ViewSurface& output, Framing framing = Framing::Scene);
        void ProjectEditorShot(const Ref<const RenderRevision>& published,
                               const SceneCameraView& camera, SceneRenderView& view,
                               const Ref<Framebuffer>& target, Timestep elapsed, RuntimeUI& overlay);
        SceneCameraView PreviewShot(uint64_t id, SceneRenderView&, const Ref<Framebuffer>&,
                                    Timestep, const NavigationCamera* pilot);
		void SetAssets(const Ref<ProjectAssets>& assets) {
            if (assets != m_Assets) InvalidateRenderScene();
            m_CompiledGraphs.clear();
            m_Assets = assets;
        }
        void InvalidateRenderScene() { m_RenderRevision.reset(); m_RenderEpoch = UUID(); }
        uint64_t RenderEpoch() const { return m_RenderEpoch; }
        uint64_t PickingEpoch() const { return m_NextAuthoringStructureVersion; }
        Ref<const RenderRevision> SealRenderScene(std::string *bindingErrors = nullptr, bool captureOnly = false, uint64_t extraSubject = 0);
        Ref<const RenderRevision> PublishedRenderScene() const { return m_RenderRevision; }
		const Ref<ProjectAssets>& GetAssets() const {return m_Assets;}
		void PrepareSprites(bool strict = false);
		void ValidateSprites();
		bool PlayAnimation(Entity entity,const AnimationReference& reference);
        bool SetSpriteGraphBool(Entity entity, const std::string& parameter, bool value);
		const ResolvedSprite* RenderedSprite(Entity entity) const;

		uint64_t GetIdentity() const { return m_Identity; }
        // Transient identity guard for authoring commands. A replaced component,
        // reparent or recreated UUID must not accept commands for its old lifetime.
        uint64_t GetAuthoringStructureVersion(UUID id) const;
        uint64_t GetAuthoringLifetime(UUID id) const;
        uint64_t GetAuthoringComponentVersion(UUID id, std::type_index type) const;
        // Transient simulation and preview controls. Never written by SceneSerializer.
        enum class DaylightView { Combined, Background, Direct, Sky };
        DaylightView InspectDaylight=DaylightView::Combined;
        void SetSolarTime(double hour);
        void SetDaylightPlaying(bool playing) { m_Solar.Playing=playing; }
        void SetDaylightRate(float rate);
        void SetDaylightHaze(float haze);
        void ResetDaylight() { m_Solar={}; }
        double SolarTime() const { return m_Solar.Hour.value_or(m_Presentation.Daylight.Time); }
        bool DaylightPlaying() const { return m_Solar.Playing.value_or(m_IsRunning && m_Presentation.Daylight.Run); }
        float DaylightRate() const { return m_Solar.Rate.value_or(m_Presentation.Daylight.Rate); }
        float DaylightHaze() const { return m_Solar.Haze.value_or(m_Presentation.Daylight.Haze); }
        const DaylightSample& PublishedDaylight() const { return m_PublishedDaylight; }
        std::string DaylightProblem() const;
        void AdvanceDaylight(double seconds);

        ScenePresentation& Presentation() { return m_Presentation; }
        const ScenePresentation& Presentation() const { return m_Presentation; }
        const std::string& GetName() const { return m_Name; }
        void SetName(std::string name) { m_Name=std::move(name); }
        bool IsStopping() const { return m_Stopping; }

		bool IsRunning() const { return m_IsRunning; }
        bool IsSimulating() const { return !m_IsRunning && bool(m_PhysicsWorld); }
		// Gameplay pause leaves script callbacks and UI routing active.
        bool SimulationPaused() const { return m_SimulationPaused; }
        void SetSimulationPaused(bool paused) { m_SimulationPaused = paused; }
		bool IsPaused() const { return m_IsPaused; }

		void SetPaused(bool paused) { m_IsPaused = paused; }

		void Step(int frames = 1);
        PhysicsWorld3D* GetPhysics3D() { return m_Physics3D.get(); }
        const PhysicsWorld3D* GetPhysics3D() const { return m_Physics3D.get(); }
        std::string GetPhysics3DDiagnostic(Entity entity) const;

        // The registered pair is distinct from the camera currently on screen.
        // A zero sweep tick means no measurement, even when there is no blocker.
        struct FollowObservation
        {
            UUID Actor{0}, Camera{0}, Blocker{0};
            uint64_t SweepTick = 0;
            bool PoseWritten = false;
        };
        FollowObservation GetCharacterFollow() const
        {
            return {m_FollowCharacter, m_FollowCamera, m_FollowBlocker, m_FollowSweepTick, m_FollowPoseWritten};
        }

        struct CharacterMotion
        {
            glm::vec3 Velocity{0}, Facing{0, 0, -1};
            CapsuleState3D::Support Ground = CapsuleState3D::Support::Airborne;
            uint64_t JumpTick = 0, LandTick = 0;
            glm::vec3 RequestedPlanar{0}, ResolvedPlanar{0}, SupportDisplacement{0};
            glm::vec3 RequestedSupport{0}, ExternalDisplacement{0}, SupportRelative{0};
            bool Obstructed = false;
            float RequestedYaw = 0, ResolvedYaw = 0;
            bool RootDriven = false, Blocked = false, LocomotionGrounded = true;
        };
        bool SetCharacterMove(Entity entity, glm::vec3 direction, float speed);
        bool SetCharacterFacing(Entity entity, glm::vec3 direction);
        bool RequestCharacterJump(Entity entity);
        bool SetCharacterRootMotion(Entity entity, bool enabled);
        bool RequestCharacterTurn(Entity entity, int direction);
        bool RequestCharacterTeleport(Entity entity, glm::vec3 feet, float yaw);
        bool RequestCharacterRestart(Entity entity);
        bool GetCharacterMotion(Entity entity, CharacterMotion& motion) const;
        void ClearCharacterCommands();

		template<typename... Components>
		auto GetAllEntitiesWith()
		{
			return m_Registry.view<Components...>();
		}
	private:
        // Only the document command can publish preflighted Edit state. Ordinary
        // native replacement must use the serializer's fresh document lifetimes.
        void PatchAuthoring(const Ref<Scene>& decoded,const std::vector<uint64_t>& affected);
        void PublishAuthoring(Scene& staged);
        friend class StructuralCommand;
        void ChangedAuthoringStructure(UUID id);
        void ChangedAuthoringStructure(UUID id, std::type_index type);
        std::unordered_map<UUID, uint64_t> m_AuthoringLifetimes;
        std::unordered_map<UUID, std::unordered_map<std::type_index,uint64_t>> m_AuthoringComponentVersions;
        std::unordered_map<UUID, uint64_t> m_AuthoringStructureVersions;
        uint64_t m_NextAuthoringStructureVersion = 0;
        friend struct RuntimeAudioChecks;
        friend class RuntimeSession;
        void ValidateUIImpl(bool resources, bool controls, bool configurationValidated);
        void ValidateUICapacity(bool includeDropdowns, const Scene* addition = nullptr) const;
        void ValidateSpawnCapacity(const Scene& fragment);
        void ValidateMeshBindings(const ScenePresentation* presentation, ImportedAssetAuditStats* stats) const;
        void ValidateRenderEnvironment() const;
        void ValidateRenderComponents(const ScenePresentation& presentation, ImportedAssetAudit* audit) const;
        void ValidateRectComponents(bool allowEnabled) const;
        Scope<AudioPlayback> RetireRuntime();
        Scope<AudioPlayback> m_Audio;
        float m_AudioMasterVolume=1; // Runtime session value, never authored/copied.
        Scope<RuntimeUI> m_UI;
        glm::vec2 m_UIFramebufferSize{};
        bool m_UIFramebufferExplicit = false;
        std::string m_UIError;
        bool m_UIScriptCallbacks=false;

        mutable bool m_HierarchyValidationDirty=true;
		template<typename T>
		void OnComponentAdded(Entity entity, T& component);
		template<typename T> void OnComponentRemoving(Entity entity);
		void DestroyNativeScript(Entity entity);
        void DestroyEntityNow(Entity entity);
        void FlushLifecycle();
		void DestroyPhysicsBody(Entity entity);
		void DestroyPhysicsFixture(Entity entity, bool circle);

        using Relationships = std::unordered_map<UUID, Relationship>;
        using Transforms = std::unordered_map<UUID, TransformComponent>;
        glm::mat4 World(UUID id, const Relationships& relations, const Transforms& overrides) const;
        void ValidateGraph(const Relationships& relations, const Transforms& overrides) const;
        void RebuildChildren();
        void ApplyReparent(UUID child, UUID parent, TransformPolicy mode);
        void CheckReparent(UUID child, UUID parent, TransformPolicy mode,
                           Relationships& relations, Transforms& transforms) const;
        void FlushParenting();
        void RemoveRelationship(UUID id);
        std::vector<UUID> OrderedForCleanup() const;
        void CheckEntity(Entity entity) const;
        Entity CloneSubtree(Entity source, const TransformComponent* placement,
                            bool preserveIDs, bool retainExternal, bool sibling);
		void OnPhysics2DStart();
		void OnPhysics2DStop();
		void SynchronizePhysics2D();
        void StartPhysics3D();
        void StopPhysics3D();
        void SynchronizePhysics3D();
        void AdvancePhysics3D(double seconds, bool reviewInput = false);
        void RemovePhysics3D(UUID entity, bool capsule);
        void DrawPhysics3D();
        void DrawPhysics3DHUD();
        void TickCharacters(uint64_t tick);
        bool UpdateCharacterCamera();
        void TraceCharacterView(const SceneSubmission& frame, glm::vec2 extent) const;
        bool UsesCharacterAnimationClock(Entity entity) const;
        const SkeletalGraphPlayback* CharacterGraphForDiagnostics(UUID character) const;
        SkeletalGraphPlayback* CharacterAnimation(Entity meshEntity);
        void ApplyFootPlacement(Entity rig, SkeletalGraphPlayback& graph);
        void AdvanceCharacterAnimation(Entity meshEntity, SkeletalGraphPlayback& graph, const CharacterMotion& motion,
                                       float speed, bool jumped, bool landed, bool rising, bool cut, bool rootTiming);

        void RenderScene(NavigationCamera &camera, SceneRenderView *view,
                         const Ref<Framebuffer> &display, Timestep ts);
        void DrawView(const SceneCameraView &camera, SceneRenderView *view,
                      const Ref<Framebuffer> &display, Timestep ts, std::string *bindingErrors = nullptr);
        void DrawWorld2D(const glm::mat4 &viewProjection, bool debug = true);
        void AdvanceAnimations(double timestep);
        void AdvanceSkeletalAnimations(double timestep);
        void TickSkeletalOutputs(uint64_t tick);
        void DispatchAnimationMarkers();
        void ClearAnimationMarkers();
        void ClearAnimationMarkers(UUID source);
	private:
        void UpdateJointAttachments();
        struct JointAttachmentFrame
        {
            UUID Parent{0};
            glm::mat4 Joint{1};
            std::string Error;
        };
        std::unordered_map<UUID, JointAttachmentFrame> m_JointAttachments;
        struct SkeletalInstance
        {
            const void *Asset = nullptr;
            Ref<SkeletalPlayback> Playback;
            double Time = -1;
            Ref<const SkinPose> Posed;
            bool CaptureJoints = false;
            std::vector<glm::mat4> PresentedJoints;
            Ref<SkeletalGraphPlayback> Graph;
            Ref<SkeletalLocalPose> PreviousPose, CurrentPose;
            bool PoseContinuous = false;
            bool RootHistoryCut = false;
            bool TickPending = false;
            std::array<FootContact,2> Feet{};
            float PelvisOffset=0;
            std::string ReachStatus;
            std::filesystem::path GraphReference;
            std::string GraphError;
            uint64_t GraphEpoch = 0;
            uint64_t GraphFrame = 0;
        };
        std::vector<std::weak_ptr<const SkinPose>> m_PresentedSkins;
        Ref<const SkinPose> ShareSkin(const GeometryData&,const std::vector<glm::mat4>&);
        struct PendingAnimationMarker
        {
            UUID Source, Receiver;
            uint64_t Tick, Epoch;
            std::weak_ptr<SkeletalGraphPlayback> Graph;
            unsigned State;
            size_t Marker;
        };
        struct PhysicsEvent { UUID Receiver, Other; uint64_t Tick; bool Entered, BodyContact; };
        std::vector<PhysicsEvent> m_PhysicsEvents;
        std::map<std::pair<std::filesystem::path,std::filesystem::path>, std::weak_ptr<const CompiledSkeletalGraph>> m_CompiledGraphs;
        uint64_t m_CompiledGraphEpoch = 0;
        std::vector<PendingAnimationMarker> m_AnimationMarkers;
        PhysicsClock3D m_StandaloneAnimationClock;
        uint64_t m_SkeletalFrame = 1;
        std::unordered_map<UUID, SkeletalTransport> m_SkeletalClocks;
        std::unordered_map<UUID, SkeletalInstance> m_SkeletalInstances;
        std::thread::id m_Thread=std::this_thread::get_id();
        Relationships m_Relationships;
        std::unordered_map<UUID, std::vector<UUID>> m_Children;
        struct ParentingCommand { uint64_t Request; UUID Child, Parent; TransformPolicy Mode; };
        std::deque<ParentingCommand> m_Parenting;
        std::map<uint64_t, ParentingResult> m_ParentingResults;
        uint64_t m_NextParenting = 0;
        std::vector<UUID> m_DestroyOrder;
		entt::registry m_Registry;
		Ref<ProjectAssets> m_Assets;
        Ref<const RenderRevision> m_RenderRevision;
        uint64_t m_RenderSerial = 0;
        UUID m_RenderEpoch, m_Identity;
		uint32_t m_ViewportWidth = 0, m_ViewportHeight = 0;
        std::string m_Name = "Untitled";
        ScenePresentation m_Presentation;
        struct SolarClock {
            std::optional<double> Hour;
            std::optional<float> Rate, Haze;
            std::optional<bool> Playing;
        } m_Solar;
        std::unique_ptr<DaylightProvider> m_Daylight;
        DaylightSample m_PublishedDaylight;
        std::string m_RenderError;
        struct CameraPlayback {
            uint64_t Target = 0, History = 0, Cut = 0;
            float Duration = 0, Elapsed = 0;
            glm::mat4 From{1}, Projection{1};
        } m_CameraPlayback;
        bool m_IsRunning = false;
        bool m_Stopping = false;
        std::vector<UUID> m_PendingStart;
        std::unordered_set<UUID> m_PendingDestroy, m_Destroying;
		bool m_IsPaused = false;
        bool m_SimulationPaused = false;
		int m_StepFrames = 0;

		Scope<b2World> m_PhysicsWorld;
        Scope<PhysicsWorld3D> m_Physics3D;
        bool m_Physics3DActive = false, m_Physics3DDirty = false;
        bool m_ProbeJumpHeld = false, m_ProbeRestartHeld = false, m_ProbeRestartPending = false;
        struct CharacterInstance
        {
            CharacterMotion Motion;
            glm::dvec3 PreviousFeet{0}, Feet{0};
            glm::vec3 HeldVelocity{0};
            struct Teleport { glm::vec3 Feet; float Yaw; };
            std::optional<Teleport> TeleportPending;
            int TurnPending = 0;
            unsigned GroundedTicks = 0, UnsupportedTicks = 0;
            float LastSupportY = 0;
            bool RootEnabled = true, PolicyChanged = false;
            bool PreviousJumped = false, PreviousLanded = false, PreviousRising = false;
            float SpawnYaw = 0, PreviousYaw = 0, Yaw = 0, WantedYaw = 0;
            bool JumpPending = false, RestartPending = false, HasTicked = false;
        };
        std::unordered_map<UUID, CharacterInstance> m_Characters;
        UUID m_FollowCharacter{0}, m_FollowCamera{0};
        UUID m_FollowBlocker{0};
        uint64_t m_FollowSweepTick = 0;
        bool m_FollowPoseWritten = false;
        float m_InitialFollowYaw = 0;
        glm::vec3 m_FollowOffset{0}, m_PreviousFollowPosition{0}, m_FollowPosition{0};
        float m_CharacterPresentationAlpha = 1;
        bool m_FollowCut = false;
        std::unordered_map<UUID, std::string> m_Physics3DErrors;
        std::vector<UUID> m_MovingBodyIDs;
        std::unordered_map<UUID, glm::mat4> m_Static3DTransforms;

		std::unordered_map<UUID, entt::entity> m_EntityMap;
		std::unordered_map<UUID, ScriptFieldMap> m_ScriptFields;

		friend class Entity;
		friend class ScriptEngine;
		friend class SceneSerializer;
		friend class SceneHierarchyPanel;
	};

}
