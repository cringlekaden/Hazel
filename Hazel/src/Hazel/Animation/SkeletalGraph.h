#pragma once

#include "SkeletalAnimation.h"
#include "PoseGraph.h"
#include "Hazel/Assets/AssetData.h"
#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>

namespace Hazel
{
struct ClipMarker
{
    std::string Name;
    double Time = 0;
};
using ClipMarkerLibrary = std::map<std::string, std::vector<ClipMarker>>;
inline constexpr size_t ClipMarkerLimit = 128;
std::filesystem::path ClipMarkerPath(std::filesystem::path source);
ClipMarkerLibrary ReadClipMarkers(const std::filesystem::path& path);
std::string WriteClipMarkers(const ClipMarkerLibrary& library);

enum class GraphParameterType { Boolean, Float, Integer, Trigger, Target };
struct GraphParameter
{
    std::string ID;
    GraphParameterType Type;
    double Default = 0;
    std::string Name{};
    glm::vec3 Target{};
    const std::string& Label() const { return Name.empty() ? ID : Name; }
};
enum class GraphComparison { Equal, NotEqual, Less, AtLeast };
struct GraphCondition
{
    std::string Parameter;
    GraphComparison Comparison;
    double Value;
};

// The primary clip supplies phase and markers. Additional clip states sample the same normalized phase.
struct GraphBlendPoint { double Position; std::string ClipState; };
struct GraphBlend1D
{
    std::string Parameter;
    double Position = 0;
    std::vector<GraphBlendPoint> Points;
};
struct DirectionalSample
{
    std::string ID, ClipState;
    glm::vec2 Position;
};
struct GraphBlend2D
{
    std::string ParameterX, ParameterY;
    std::vector<DirectionalSample> Points;
};
struct SkeletalGraphState
{
    std::string Name;
    std::string Clip;
    double Rate = 1;
    double Start = 0;
    bool Loop = true;
    std::filesystem::path ClipMesh;
    ClipRootMotion Root;
    std::string ID{};
    bool Terminal = false;
    std::optional<GraphBlend1D> Blend{};
    std::optional<GraphBlend2D> Directional{};
    bool HasBlend() const { return Blend || Directional; }
};

struct SkeletalGraphTransition
{
    unsigned From = 0, To = 1;
    unsigned Priority = 0;
    bool AtLeast = true;
    float Threshold = 0;
    double Fade = .2;
    std::string ID{};
    std::vector<GraphCondition> Conditions{};
    std::optional<double> ExitTime{};
    bool MatchPhase = false;
};

struct SkeletalGraph
{
    std::string ID;
    std::vector<GraphParameter> Parameters;
    bool Configurable() const { return !ID.empty(); }
    unsigned Entry = 0;
    float DefaultSpeed = 0;
    enum StateIndex : unsigned { Idle, Walk, Run, Jump, Fall, Land, TurnLeft, TurnRight, StateCount };
    std::vector<SkeletalGraphState> States{
        {"Idle", {}, 1, 0, true, {}, {}}, {"Walk", {}, 1, 0, true, {}, {}}, {"Run", {}, 1, 0, true, {}, {}}
    };
    double AirFade = .07;
    // Compatibility transport for old courses. Entries bind semantic roles to state indices.
    std::vector<unsigned> LocomotionRoles;
    unsigned Role(StateIndex role) const { return Configurable() ? LocomotionRoles.at(role) : unsigned(role); }
    bool HasAirborne() const { return (Configurable() ? LocomotionRoles.size() : States.size()) >= TurnLeft; }
    bool GroundRole(unsigned state) const;
    bool HasTurns() const { return (Configurable() ? LocomotionRoles.size() : States.size()) == StateCount; }
    void EnableAirborne();
    void Migrate(std::string graphID);
    std::vector<SkeletalGraphTransition> Transitions;
    std::optional<TwoBoneReach> Reach;
    struct FootSettings
    {
        std::string Pelvis;
        std::array<TwoBoneReach,2> Legs;
        std::array<glm::vec3,2> ProbeOffsets{{glm::vec3(0),glm::vec3(0)}};
        float Sole = .085f, CastHeight = .35f, PelvisLimit = .14f;
        float PlantHeight = .035f, ReleaseHeight = .065f;
        float AcquireSeconds = .067f, ReleaseSeconds = .048f;
        float MinKneeAngle = 2.f, MaxKneeAngle = 178.f;
    };
    std::optional<FootSettings> Feet;
    std::optional<PoseGraph> Poses;
    // Provenance of the loaded file, never written or used for evaluation.
    ContentDigest SourceDigest{};
    void Validate() const;
};

struct CompiledFootPlacement
{
    unsigned Pelvis;
    std::array<std::array<unsigned,3>,2> Legs;
};

struct CompiledGraphCondition
{
    size_t Parameter;
    GraphComparison Comparison;
    double Value;
    bool Trigger;
};
struct CompiledSkeletalGraph
{
    SkeletalGraph Definition;
    std::vector<std::shared_ptr<const SkeletalAnimation>> Clips;
    std::vector<std::vector<ClipMarker>> Markers;
    std::optional<std::array<unsigned, 3>> ReachChain;
    std::vector<std::vector<CompiledGraphCondition>> Conditions{};
    std::vector<std::vector<size_t>> Outgoing{};
    std::map<std::string, size_t, std::less<>> ParameterIndices{};
    bool ExtractsRoot = false, FixedPose = false;
    std::optional<CompiledPoseGraph> Poses{};
    std::vector<std::array<int,2>> AxisParameters{};
    std::optional<CompiledFootPlacement> Feet{};
    std::vector<PoseOp> PostContact{};
};

SkeletalGraph ReadSkeletalGraph(const std::filesystem::path &path, const std::filesystem::path& assetReference = {});
SkeletalGraph ReadAnimationPoseGraph(const std::filesystem::path& path, const std::filesystem::path& reference = {});
std::string WriteSkeletalGraph(const SkeletalGraph &graph);
using SkeletalLibraryResolver = std::function<SkeletalClipLibrary(const std::filesystem::path &)>;
using SkeletalMarkerResolver = std::function<ClipMarkerLibrary(const std::filesystem::path&)>;
CompiledSkeletalGraph CompileSkeletalGraph(SkeletalGraph graph, const SkeletalClipLibrary &library,
    const SkeletalLibraryResolver &resolve = {}, const SkeletalMarkerResolver& markers = {});

class SkeletalGraphPlayback
{
public:
    explicit SkeletalGraphPlayback(CompiledSkeletalGraph graph);
    explicit SkeletalGraphPlayback(std::shared_ptr<const CompiledSkeletalGraph> graph);
    void Reset();
    bool SetFloat(std::string_view parameter, float value, bool managed = false);
    bool SetBool(std::string_view parameter, bool value);
    bool SetInteger(std::string_view parameter, int32_t value);
    bool SetTrigger(std::string_view parameter);
    bool SetTarget(std::string_view parameter, glm::vec3 value);
    glm::vec3 TargetValue(std::string_view parameter) const;
    void SetCharacterMotion(float speed, float resolvedSpeed, bool grounded, bool rising, bool jumped, bool landed);
    // Reports a cut when a zero-duration transition enters a new clip.
    bool Advance(double timestep, bool rootTiming = false, bool captureMarkers = false);
    bool HasEvaluated() const { return m_Evaluated; }
    struct MarkerHit { unsigned State; size_t Marker; };
    const std::vector<MarkerHit>& MarkerHits() const { return m_MarkerHits; }
    bool MarkerOverflow() const { return m_MarkerOverflow; }
    struct DeliveredMarker { MarkerHit Hit; uint64_t Source, Tick; };
    void RecordDelivery(MarkerHit hit, uint64_t source, uint64_t tick) { m_LastDelivery = DeliveredMarker{hit, source, tick}; }
    const std::optional<DeliveredMarker>& LastDelivery() const { return m_LastDelivery; }
    float FootInfluence() const { return m_FeetWeight; }
    SkeletalPlayback& PoseSolver() { return *m_Clocks[m_Active]; }
    bool NeedsFixedPose() const;
    bool SetModelReach(glm::vec3 target, glm::vec3 pole);
    void ClearModelReach() { m_ModelReach.reset(); }
    void SolveReach(SkeletalLocalPose& pose, const ReachInputs& inputs);
    bool UsesSceneReachTarget() const { return !m_NodeTarget && !m_ModelReach; }
    const ReachDiagnostics& InspectReach() const { return m_ReachDiagnostics; }
    bool ExtractsRootMotion() const;
    void RequestTurn(int direction) { m_Turn = direction; }
    bool IsTurning() const;
    PlanarMotion ConsumeRootMotion();
    const PlanarMotion& RootDelta() const { return m_RootDelta; }
    const std::vector<glm::mat4> &Sample();
    struct NodeEvaluation { double Weight, Value, Time, Phase; int Motion = -1; };
    std::optional<NodeEvaluation> InspectNode(const std::string& scope, const std::string& id) const;
    enum class InputSource { Default, Gameplay, ActorTest };
    struct LatchedInput { double Value; glm::vec3 Target; InputSource Source; };
    LatchedInput InspectInput(size_t index) const;
    void MarkActorTest(std::string_view id);
    double ParameterValue(std::string_view id) const;
    void CaptureLocalPose(std::shared_ptr<SkeletalLocalPose>& snapshot);
    const std::vector<glm::mat4>& SampleLocalPose(const SkeletalLocalPose& current,
                                                const SkeletalLocalPose* previous, float alpha);
    struct Evaluation
    {
        unsigned Active = 0;
        unsigned Destination = 0;
        bool Transitioning = false;
        double SourceTime = 0, DestinationTime = 0;
        float Speed = 0, Weight = 0;
        std::string_view TransitionID{};
        bool Managed = false, CharacterDriven = false, Grounded = true;
        bool MachineActive = false;
    };
    Evaluation Inspect() const;
    // Last ordinary machine decision, indexed in the compiled (priority-sorted)
    // graph. No speculative tests during fades or controller recovery.
    struct RuleObservation
    {
        enum Result { Unknown, Inactive, Exit, Rejected, Chosen, Preempted } State = Unknown;
        size_t Condition = 0;
        std::string_view Winner{};
    };
    RuleObservation InspectRule(size_t compiledEdge) const;
    struct DirectionalEvaluation
    {
        std::string_view SampleA, SampleB;
        double Neutral, WeightA, WeightB, Phase;
        glm::vec2 Input, Clamped;
    };
    std::optional<DirectionalEvaluation> InspectDirectional(unsigned state) const;
    std::optional<DirectionalEvaluation> InspectDirectional(const NodeEvaluation& node) const;
    // Zero is the primary clip. Outer sample indices are one-based.
    struct LinearEvaluation { size_t Lower = 0, Upper = 0; float UpperWeight = 0; };
    LinearEvaluation InspectLinear(unsigned state) const;
    const CompiledSkeletalGraph &Graph() const { return *m_Graph; }
private:
    struct Step
    {
        glm::vec3 Target{};
        double Value = 0, Demand = 0, Mix = 0;
        bool Active = false, EntryPending = false;
        PlanarMotion Root;
    };
    struct ScopeInstance
    {
        std::vector<Step> Steps;
        std::vector<std::shared_ptr<SkeletalLocalPose>> Buffers;
    };
    ScopeInstance m_RootScope;
    std::vector<ScopeInstance> m_StateScopes;
    std::vector<std::array<double,2>> m_NodeAxes;
    std::vector<double> m_NodeRates;
    std::vector<int> m_SourceSlots;
    float m_FeetWeight = 0;
    double m_NodeReachWeight = 1;
    std::optional<glm::vec3> m_NodeTarget, m_NodePole;
    std::vector<glm::vec3> m_Targets, m_LatchedTargets;
    bool AdvanceMachine(double timestep, bool rootTiming);
    bool AdvanceScope(const PoseProgram& program, ScopeInstance& instance, double dt, bool rootTiming,
                      bool markers, PlanarMotion& delta);
    void CaptureScope(const PoseProgram& program, ScopeInstance& instance, std::shared_ptr<SkeletalLocalPose>& result);
    void CaptureMachine(std::shared_ptr<SkeletalLocalPose>& result);
    void CaptureMotion(unsigned state, std::shared_ptr<SkeletalLocalPose>& result);
    std::optional<unsigned> EvaluatedMotion(unsigned authored) const;
    double Axis(unsigned state, unsigned axis) const;
    PlanarMotion AdvanceMotion(unsigned index, double timestep, bool rootTiming, bool marks);
    void Enter(unsigned state, std::optional<double> synchronizedTime = {});
    struct BlendClock { double Position; std::unique_ptr<SkeletalPlayback> Clock; };
    std::vector<std::vector<BlendClock>> m_BlendClocks;
    std::array<std::shared_ptr<SkeletalLocalPose>, 3> m_BlendPoses;
    struct Sector { size_t A, B; double WeightA, WeightB; };
    Sector DirectionalSector(unsigned state) const;
    void SeekSector(unsigned state, const Sector& sector, double primaryTime);
    std::shared_ptr<SkeletalLocalPose> m_OuterPose, m_CenterPose;
    struct BlendPair { SkeletalPlayback* Lower; SkeletalPlayback* Upper; float Weight; };
    BlendPair SamplePair(unsigned state, double primaryTime);
    void CaptureState(unsigned state, std::shared_ptr<SkeletalLocalPose>& pose);
    void EmitMarkers(unsigned state, double after, double through);
    bool BeginTransition(unsigned destination, double fade, bool matchPhase);
    void AdvanceClips(double timestep, bool rootTiming, bool entered);
    struct Decision
    {
        std::optional<unsigned> Source;
        std::optional<size_t> Winner;
        // One byte per edge, allocated on reset. Only visited entries for
        // Source, up to and excluding Winner, have meaning on this step.
        std::vector<uint8_t> Rejection;
    } m_Decision;
    std::optional<size_t> SelectTransition(unsigned state, Decision* trace = nullptr) const;
    unsigned GroundedRecovery() const;
    std::shared_ptr<const CompiledSkeletalGraph> m_Graph;
    std::vector<std::unique_ptr<SkeletalPlayback>> m_Clocks;
    bool SetParameter(std::string_view id, GraphParameterType type, double value);
    std::vector<double> m_Values, m_Inputs;
    std::vector<InputSource> m_PendingSources,m_LatchedSources;
    bool m_InputsDirty = false;
    double m_StateSeconds = 0;
    unsigned m_Active = 0;
    struct Transition { unsigned To; double Fade; std::string_view ID{}; };
    std::optional<Transition> m_Transition;
    double m_Elapsed = 0;
    float m_Speed = 0, m_ResolvedSpeed = 0;
    PlanarMotion m_RootDelta;
    ReachDiagnostics m_ReachDiagnostics;
    std::optional<float> m_ReachWeight;
    std::optional<ReachInputs> m_ModelReach;
    std::vector<MarkerHit> m_MarkerHits;
    std::optional<DeliveredMarker> m_LastDelivery;
    bool m_EntryPending = true, m_CaptureMarkers = false, m_MarkerOverflow = false;
    bool m_Evaluated = false;
    int m_Turn = 0;
    bool m_Managed = false;
    bool m_CharacterDriven = false, m_Grounded = true, m_Rising = false, m_Jumped = false, m_Landed = false;
};
}
