#include "hzpch.h"
#include "Hazel/Core/FileDocument.h"
#include "SkeletalGraph.h"
#include "Hazel/Assets/AssetData.h"
#include "Hazel/Core/DocumentSchema.h"
#include "Hazel/Core/UUID.h"
#include <yaml-cpp/yaml.h>
#include <cmath>
#include <bitset>
#include <set>

namespace Hazel
{
namespace
{
void Check(bool condition, const std::string &diagnostic)
{
    if (!condition)
        throw std::runtime_error(diagnostic);
}
}

namespace
{
double ReadParameterValue(const YAML::Node& node, GraphParameterType type)
{
    if (type == GraphParameterType::Boolean || type == GraphParameterType::Trigger)
    {
        if (node.Scalar() == "true") return 1;
        if (node.Scalar() == "false") return 0;
    }
    return node.as<double>();
}

bool ValidValue(GraphParameterType type, double value)
{
    if (!std::isfinite(value)) return false;
    if (type == GraphParameterType::Float) return std::abs(value) <= std::numeric_limits<float>::max();
    if (type == GraphParameterType::Integer)
        return value == std::trunc(value) && value >= INT32_MIN && value <= INT32_MAX;
    return value == 0 || value == 1;
}

constexpr std::array<const char*, SkeletalGraph::StateCount> RoleNames{
    "Idle", "Walk", "Run", "Jump", "Fall", "Land", "TurnLeft", "TurnRight"
};
constexpr std::array<const char*, 5> ParameterNames{"Bool", "Float", "Integer", "Trigger", "Target"};
constexpr std::array<const char*, 4> ComparisonNames{"Equal", "NotEqual", "Less", "AtLeast"};

template<typename T, size_t N>
T ReadEnum(const YAML::Node& node, const std::array<const char*, N>& names)
{
    const auto name = node.as<std::string>();
    const auto it = std::find(names.begin(), names.end(), name);
    Check(it != names.end(), "Unknown graph enum: " + name);
    return static_cast<T>(it - names.begin());
}

void ValidateMarkers(const ClipMarkerLibrary& library)
{
    Check(library.size() <= 64, "Too many marked clips in the library");
    for (const auto& [id, markers] : library)
    {
        ReadDigest(id);
        Check(markers.size() <= ClipMarkerLimit, "Too many markers on a clip");
        for (const auto& marker : markers)
        {
            AssetName(marker.Name);
            Check(marker.Name.size() <= 64 && std::isfinite(marker.Time) && marker.Time >= 0,
                  "Clip markers require a name up to 64 bytes and a finite nonnegative time");
        }
    }
}
}

std::filesystem::path ClipMarkerPath(std::filesystem::path source)
{
    source += ".hmarkers";
    return source;
}

ClipMarkerLibrary ReadClipMarkers(const std::filesystem::path& path)
{
    if (!std::filesystem::exists(path)) return {};
    const auto document = YAML::Load(ReadAssetBytes(path, 1024 * 1024));
    DocumentSchema::Structure(document);
    DocumentSchema::Keys(document, {"Version", "Clips"}, "Clip markers");
    Check(document["Version"].as<unsigned>() == 1, "Unsupported clip marker version");
    const auto clips = document["Clips"];
    Check(clips.IsMap() && clips.size() <= 64, "Invalid marker clip library");
    ClipMarkerLibrary result;
    for (const auto& item : clips)
    {
        const auto rows = item.second;
        Check(rows.IsSequence() && rows.size() <= ClipMarkerLimit, "Invalid clip marker sequence");
        auto& markers = result[item.first.as<std::string>()];
        for (const auto& row : rows)
        {
            DocumentSchema::Keys(row, {"Name", "Time"}, "Clip marker");
            markers.push_back({row["Name"].as<std::string>(), row["Time"].as<double>()});
        }
    }
    ValidateMarkers(result);
    return result;
}

std::string WriteClipMarkers(const ClipMarkerLibrary& library)
{
    ValidateMarkers(library);
    YAML::Emitter out;
    out << YAML::BeginMap << YAML::Key << "Version" << YAML::Value << 1
        << YAML::Key << "Clips" << YAML::Value << YAML::BeginMap;
    for (const auto& [id, markers] : library)
    {
        if (markers.empty()) continue;
        out << YAML::Key << id << YAML::Value << YAML::BeginSeq;
        for (const auto& marker : markers)
            out << YAML::BeginMap << YAML::Key << "Name" << YAML::Value << marker.Name
                << YAML::Key << "Time" << YAML::Value << marker.Time << YAML::EndMap;
        out << YAML::EndSeq;
    }
    out << YAML::EndMap << YAML::EndMap;
    Check(out.good(), "Could not serialize clip markers");
    FileDocument::Admit(out.size(), 1024 * 1024);
    return out.c_str();
}

void SkeletalGraph::EnableAirborne()
{
    if (HasAirborne()) return;
    const auto fallback = States.at(Entry);
    for (const auto* name : {"Jump", "Fall", "Land"})
    {
        auto state = fallback;
        state.Name = name;
        state.Loop = state.Name == "Fall";
        state.Root.Policy = RootPolicy::InPlace;
        if (Configurable())
        {
            state.ID = "state-" + std::to_string(uint64_t(UUID()));
            LocomotionRoles.push_back(unsigned(States.size()));
        }
        States.push_back(std::move(state));
    }
}

bool SkeletalGraph::GroundRole(unsigned state) const
{
    if (!Configurable()) return state < Jump;
    return LocomotionRoles.size() >= Jump &&
        std::find(LocomotionRoles.begin(), LocomotionRoles.begin() + Jump, state) != LocomotionRoles.begin() + Jump;
}

void SkeletalGraph::Migrate(std::string graphID)
{
    if (Configurable()) return;
    Validate();
    ID = std::move(graphID);
    Parameters.push_back({"Speed", GraphParameterType::Float, DefaultSpeed});
    for (unsigned i = 0; i < States.size(); ++i)
    {
        States[i].ID = "state-" + std::to_string(i);
        LocomotionRoles.push_back(i);
    }
    for (auto& edge : Transitions)
    {
        edge.ID = "edge-" + std::to_string(edge.From) + "-" + std::to_string(edge.Priority);
        edge.Conditions.push_back({"Speed", edge.AtLeast ? GraphComparison::AtLeast : GraphComparison::Less, edge.Threshold});
    }
}

namespace
{
double Cross(glm::dvec2 a, glm::dvec2 b)
{
    return a.x * b.y - a.y * b.x;
}

void SortDirections(GraphBlend2D& blend)
{
    std::sort(blend.Points.begin(), blend.Points.end(), [](const auto& a, const auto& b) {
        return std::atan2(double(a.Position.y), double(a.Position.x)) < std::atan2(double(b.Position.y), double(b.Position.x));
    });
}
}
void SkeletalGraph::Validate() const
{
    Check((!States.empty() || Poses) && States.size() <= 128, "Expected 1 to 128 states");
    std::set<std::string> ids;
    std::map<std::string, GraphParameterType> types;
    if (Configurable())
    {
        AssetName(ID);
        Check(LocomotionRoles.empty() || LocomotionRoles.size() == Jump || LocomotionRoles.size() == TurnLeft ||
              LocomotionRoles.size() == StateCount, "Invalid locomotion role count");
        std::set<unsigned> roles;
        for (auto index : LocomotionRoles)
            Check(index < States.size() && roles.insert(index).second, "Duplicate or missing locomotion role");
        Check(LocomotionRoles.empty() || GroundRole(Entry), "Locomotion entry must bind a ground role");
        Check(Parameters.size() <= 128, "Too many graph parameters");
        for (const auto& parameter : Parameters)
        {
            AssetName(parameter.ID);
            if (!parameter.Name.empty()) AssetName(parameter.Name);
            Check(parameter.ID.size() <= 80, "Parameter ID exceeds 80 bytes: " + parameter.ID);
            Check(size_t(parameter.Type) < ParameterNames.size(), "Unknown type: " + parameter.ID);
            Check(!Reach || parameter.ID != "ReachWeight", "ReachWeight is reserved by two-bone reach");
            Check(types.emplace(parameter.ID, parameter.Type).second, "Duplicate parameter: " + parameter.ID);
            if (parameter.Type == GraphParameterType::Target)
                Check(Poses && std::isfinite(parameter.Target.x) && std::isfinite(parameter.Target.y) && std::isfinite(parameter.Target.z),
                      "Target input requires a finite model-space position");
            Check(ValidValue(parameter.Type, parameter.Default) &&
                  (parameter.Type != GraphParameterType::Trigger || parameter.Default == 0),
                  "Invalid default: " + parameter.ID);
        }
        for (const auto& state : States)
        {
            AssetName(state.ID);
            Check(ids.insert(state.ID).second, "Duplicate state ID: " + state.ID);
            if (state.Directional)
            {
                auto blend = *state.Directional;
                Check(!state.Blend && ((Poses && blend.ParameterX.empty()) || blend.ParameterX != blend.ParameterY), "Conflicting blend bindings: " + state.ID);
                for (const auto& axis : {blend.ParameterX, blend.ParameterY})
                    Check((Poses && axis.empty()) || (types.count(axis) && types.at(axis) == GraphParameterType::Float), "Directional axis requires Float: " + axis);
                Check(blend.Points.size() >= 3 && blend.Points.size() <= 16, "Expected 3 to 16 directional samples");
                std::set<std::string> samples;
                for (const auto& pt : blend.Points)
                {
                    AssetName(pt.ID);
                    Check(samples.insert(pt.ID).second, "Duplicate directional sample: " + pt.ID);
                    Check(std::isfinite(pt.Position.x) && std::isfinite(pt.Position.y) && pt.Position != glm::vec2(0),
                          "Directional sample needs a finite nonzero position: " + pt.ID);
                    Check(std::any_of(States.begin(), States.end(), [&](const auto& v){return v.ID == pt.ClipState && !v.HasBlend();}),
                          "Directional sample requires a clip state: " + pt.ClipState);
                }
                SortDirections(blend);
                for (size_t i = 0; i < blend.Points.size(); ++i)
                {
                    const glm::dvec2 a = blend.Points[i].Position, b = blend.Points[(i + 1) % blend.Points.size()].Position;
                    Check(Cross(a,b) > 1e-6 * glm::length(a) * glm::length(b), "Degenerate directional sector: " + blend.Points[i].ID);
                }
            }
            if (state.Blend)
            {
                const auto& blend = *state.Blend;
                const auto parameter = types.find(blend.Parameter);
                Check((Poses && blend.Parameter.empty()) || (parameter != types.end() && parameter->second == GraphParameterType::Float), "Blend requires a Float: " + state.ID);
                Check(std::isfinite(blend.Position) && !blend.Points.empty() && blend.Points.size() <= 16, "Invalid blend points: " + state.ID);
                double previous = blend.Position;
                for (const auto& point : blend.Points)
                {
                    const auto found = std::find_if(States.begin(), States.end(), [&](const auto& v){ return v.ID == point.ClipState && !v.HasBlend(); });
                    Check(found != States.end(), "Blend sample requires a clip state: " + point.ClipState);
                    Check(std::isfinite(point.Position) && point.Position > previous, "Unordered blend points: " + state.ID);
                    previous = point.Position;
                }
            }
            Check(!state.Terminal || !state.Loop, "Terminal state must hold its endpoint: " + state.Name);
        }
    }
    Check(Configurable() || States.size() == Jump || States.size() == TurnLeft || HasTurns(), "Expected three grounded clips or grounded and airborne clips");
    Check(!HasAirborne() || (!States[Role(Land)].Loop && std::isfinite(AirFade) && AirFade >= 0 && AirFade <= 1),
          "Landing must be a one-shot and airborne fade must be within 0 to 1 seconds");
    Check(!HasTurns() || (!States[Role(TurnLeft)].Loop && !States[Role(TurnRight)].Loop &&
          States[Role(TurnLeft)].Root.Policy == RootPolicy::Extract && States[Role(TurnRight)].Root.Policy == RootPolicy::Extract),
          "Turn clip players require one-shot trajectories");
    Check(((Poses && States.empty() && Entry == 0) || Entry < (Configurable() ? States.size() : size_t(Jump))) && std::isfinite(DefaultSpeed) && DefaultSpeed >= 0,
        "Invalid animation graph entry or default Speed");
    std::set<std::string> names;
    for (const auto &state : States)
    {
        AssetName(state.Name);
        Check(names.insert(state.Name).second, "Duplicate animation graph state: " + state.Name);
        ReadDigest(state.Clip);
        Check(std::isfinite(state.Root.RigToActorYaw) && std::abs(state.Root.RigToActorYaw) <= 6.284 &&
              (state.Root.Policy == RootPolicy::InPlace || !state.Root.Node.empty()),
              "Invalid locomotion root settings on " + state.Name);
        AssetPath(state.ClipMesh, nullptr, true);
        Check(state.ClipMesh.empty() || state.ClipMesh.extension() == ".hmesh" ||
            state.ClipMesh.extension() == ".hclips", "Clip source must be a mesh or standalone clip library");
        Check(std::isfinite(state.Rate) && state.Rate > 0 && state.Rate <= 16 &&
            std::isfinite(state.Start) && state.Start >= 0, "Invalid clip transport for " + state.Name);
    }
    if (Reach)
    {
        for (const auto& joint : Reach->Joints)
        {
            Check(!joint.empty(),"Choose the root, middle and end joints for Two-Bone IK");
            AssetName(joint);
        }
        const auto finite = [](glm::vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
        Check(finite(Reach->Target) && finite(Reach->Pole) &&
              std::isfinite(Reach->Weight) && Reach->Weight >= 0 && Reach->Weight <= 1 &&
              std::isfinite(Reach->MinAngle) && std::isfinite(Reach->MaxAngle) &&
              Reach->MinAngle >= 0 && Reach->MaxAngle <= 180 && Reach->MinAngle <= Reach->MaxAngle,
              "Two-bone reach requires finite positions, 0 to 1 weight and ordered 0 to 180 degree limits");
        Check(Reach->Space == ReachSpace::World || (Reach->Space == ReachSpace::Model && !Reach->TargetEntity),
              "Two-bone reach entity targets require world space");
    }
    Check(Transitions.size() <= (Configurable() ? 512u : 12u), "Too many transitions for the graph version");
    ids.clear();
    std::set<std::pair<unsigned, unsigned>> priorities;
    for (const auto &edge : Transitions)
    {
        const auto limit = Configurable() ? States.size() : size_t(Jump);
        Check(edge.From < limit && edge.To < limit && edge.From != edge.To,
            "A transition needs two distinct state ports");
        if (Configurable())
        {
            AssetName(edge.ID);
            Check(LocomotionRoles.empty() || (GroundRole(edge.From) && GroundRole(edge.To)),
                  "Locomotion compatibility transitions require ground roles");
            Check(!edge.MatchPhase || Poses.has_value(),"Phase matching requires V6");
            Check(edge.Conditions.size() <= 128, "Too many transition predicates");
            Check(ids.insert(edge.ID).second, "Duplicate transition: " + edge.ID);
            Check(!States[edge.From].Terminal, "Outgoing transition on terminal state: " + edge.ID);
            Check(!edge.ExitTime || (std::isfinite(*edge.ExitTime) && *edge.ExitTime >= 0 && *edge.ExitTime <= 1),
                  "ExitTime outside [0,1]: " + edge.ID);
            for (const auto& condition : edge.Conditions)
            {
                Check(size_t(condition.Comparison) < ComparisonNames.size(), "Invalid predicate: " + edge.ID);
                const auto type = types.find(condition.Parameter);
                Check(type != types.end(), "Unknown parameter: " + condition.Parameter);
                Check(type->second != GraphParameterType::Target,"A target cannot be a transition predicate");
                Check(ValidValue(type->second, condition.Value), "Invalid condition value: " + edge.ID);
                if (type->second == GraphParameterType::Trigger)
                    Check(condition.Comparison == GraphComparison::Equal && condition.Value == 1, "Trigger must test true: " + edge.ID);
                if (type->second == GraphParameterType::Boolean)
                    Check(condition.Comparison == GraphComparison::Equal || condition.Comparison == GraphComparison::NotEqual,
                          "Boolean condition requires equality: " + edge.ID);
            }
        }
        Check(priorities.emplace(edge.From, edge.Priority).second,
            "Duplicate transition priority on " + States[edge.From].Name);
        Check(std::isfinite(edge.Threshold) && edge.Threshold >= 0 && std::isfinite(edge.Fade) &&
            edge.Fade >= 0 && edge.Fade <= 10, "Invalid transition condition or fade on " + States[edge.From].Name);
    }
}

namespace
{
PoseSubgraph ReadPoseScope(const YAML::Node& scope)
{
    DocumentSchema::Keys(scope, {"Nodes","Connections"}, "Pose subgraph");
    const auto nodes = scope["Nodes"], wires = scope["Connections"];
    Check(nodes.IsSequence() && nodes.size() <= 512 && wires.IsSequence() && wires.size() <= 2048,"Invalid pose graph size");
    PoseSubgraph result;
    for (const auto& row : nodes)
    {
        DocumentSchema::Keys(row, {"ID","Operation","Binding","Type","Defaults"}, "Pose node");
        auto& n = result.Nodes.emplace_back();
        n.ID = row["ID"].as<std::string>();
        AssetName(n.ID);
        const auto operation = row["Operation"].as<std::string>();
        unsigned op = 0;
        while (op <= unsigned(PoseOp::Feet) && operation != PoseOpName(PoseOp(op))) ++op;
        Check(op <= unsigned(PoseOp::Feet),"Unknown pose operation: "+operation);
        n.Op = PoseOp(op);
        n.Binding = row["Binding"].as<std::string>("");
        const auto type = row["Type"].as<std::string>("Float");
        unsigned t = 0;
        while (t <= unsigned(PoseType::Pose) && type != PoseTypeName(PoseType(t))) ++t;
        Check(t <= unsigned(PoseType::Pose),"Unknown pose type: "+type);
        n.ValueType = PoseType(t);
        if (const auto defaults = row["Defaults"])
        {
            Check(defaults.IsMap() && defaults.size() <= 4,"Invalid inline values");
            for (const auto& v : defaults)
                Check(n.Defaults.emplace(v.first.as<std::string>(),v.second.as<double>()).second,"Duplicate inline value");
        }
    }
    for (const auto& w : wires)
    {
        DocumentSchema::Keys(w,{"ID","From","To","Port"},"Pose connection");
        result.Wires.push_back({w["ID"].as<std::string>(),w["From"].as<std::string>(),w["To"].as<std::string>(),w["Port"].as<std::string>()});
    }
    return result;
}
void WritePoseScope(YAML::Emitter& out, const PoseSubgraph& scope)
{
    out << YAML::BeginMap << YAML::Key << "Nodes" << YAML::Value << YAML::BeginSeq;
    for (const auto& n : scope.Nodes)
    {
        out << YAML::BeginMap << YAML::Key << "ID" << YAML::Value << n.ID
            << YAML::Key << "Operation" << YAML::Value << PoseOpName(n.Op);
        if (!n.Binding.empty()) out << YAML::Key << "Binding" << YAML::Value << n.Binding;
        if (n.Op == PoseOp::Constant || n.Op == PoseOp::Input)
            out << YAML::Key << "Type" << YAML::Value << PoseTypeName(n.ValueType);
        if (!n.Defaults.empty())
        {
            out << YAML::Key << "Defaults" << YAML::Value << YAML::BeginMap;
            for (const auto& [key,value] : n.Defaults) out << YAML::Key << key << YAML::Value << value;
            out << YAML::EndMap;
        }
        out << YAML::EndMap;
    }
    out << YAML::EndSeq << YAML::Key << "Connections" << YAML::Value << YAML::BeginSeq;
    for (const auto& w : scope.Wires)
        out << YAML::Flow << YAML::BeginMap << YAML::Key << "ID" << YAML::Value << w.ID
            << YAML::Key << "From" << YAML::Value << w.Source << YAML::Key << "To" << YAML::Value << w.Destination
            << YAML::Key << "Port" << YAML::Value << w.Port << YAML::EndMap;
    out << YAML::EndSeq << YAML::EndMap;
}
}

SkeletalGraph ReadSkeletalGraph(const std::filesystem::path &path, const std::filesystem::path& assetReference)
{
    const auto bytes = ReadAssetBytes(path, 1024 * 1024);
    const auto node = YAML::Load(bytes);
    DocumentSchema::Structure(node);
    const auto version = node["Version"].as<unsigned>();
    if (version == 6)
        DocumentSchema::Keys(node, {"Version","ID","Entry","Motions","Transitions","Parameters","Reach","LocomotionRoles","AirFade","RootGraph","StateGraphs","FootPlacement"}, "Pose graph");
    else if (version >= 5)
        DocumentSchema::Keys(node, {"Version","ID","Entry","States","Transitions","Parameters","Reach","LocomotionRoles","AirFade"}, "Configurable graph");
    else DocumentSchema::Keys(node, {"Version", "Entry", "Speed", "States", "Transitions", "AirFade", "Reach"}, "Skeletal graph");
    Check(version >= 1 && version <= 6, "Unsupported skeletal graph version");
    SkeletalGraph graph;
    graph.SourceDigest = AssetSHA256(bytes.data(), bytes.size());
    if (version >= 5)
    {
        graph.ID = node["ID"].as<std::string>();
        Check(!graph.ID.empty(), "Graph ID is empty");
        const auto params = node["Parameters"];
        Check(params.IsSequence() && params.size() <= 128, "Invalid parameter table");
        for (const auto& row : params)
        {
            if (version == 6) DocumentSchema::Keys(row, {"ID","Name","Type","Default"}, "Graph input");
            else DocumentSchema::Keys(row, {"ID", "Type", "Default"}, "Graph parameter");
            const auto type = ReadEnum<GraphParameterType>(row["Type"], ParameterNames);
            GraphParameter parameter{row["ID"].as<std::string>(),type,0,row["Name"].as<std::string>("")};
            if (type == GraphParameterType::Target)
            {
                const auto value = row["Default"];
                Check(version == 6 && value.IsSequence() && value.size() == 3,"Target needs three coordinates");
                parameter.Target = {value[0].as<float>(),value[1].as<float>(),value[2].as<float>()};
            }
            else parameter.Default = ReadParameterValue(row["Default"],type);
            graph.Parameters.push_back(std::move(parameter));
        }
    }
    else
    {
        graph.Entry = node["Entry"].as<unsigned>();
        graph.DefaultSpeed = node["Speed"].as<float>();
    }
    const auto states = node[version == 6 ? "Motions" : "States"];
    if (version >= 5)
    {
        Check(states.IsSequence() && (version == 6 || states.size() > 0) && states.size() <= 128, "Invalid state table");
        graph.States.resize(states.size());
    }
    else if (version == 2 || (version >= 3 && states.size() >= SkeletalGraph::TurnLeft))
    {
        graph.EnableAirborne();
        graph.AirFade = node["AirFade"].as<double>(.07);
    }
    if (version < 5 && version >= 3 && states.size() == SkeletalGraph::StateCount)
        graph.States.resize(SkeletalGraph::StateCount);
    Check(states.IsSequence() && states.size() == graph.States.size(), "Invalid clip count for skeletal graph version");
    for (size_t i = 0; i < graph.States.size(); ++i)
    {
        const auto state = states[i];
        if (version >= 5)
            DocumentSchema::Keys(state, {"ID","Terminal","Name","Clip","Rate","Start","Loop","ClipMesh","Root","Blend1D","Blend2D"}, "Graph state");
        else if (version >= 3)
            DocumentSchema::Keys(state, {"Name", "Clip", "Rate", "Start", "Loop", "ClipMesh", "Root"}, "Clip player");
        else
            DocumentSchema::Keys(state, {"Name", "Clip", "Rate", "Start", "Loop", "ClipMesh"}, "Clip player");
        graph.States[i] = {state["Name"].as<std::string>(), state["Clip"].as<std::string>(),
            state["Rate"].as<double>(), state["Start"].as<double>(), state["Loop"].as<bool>(),
            state["ClipMesh"] ? std::filesystem::u8path(state["ClipMesh"].as<std::string>()) : std::filesystem::path{}, {}};
        if (version >= 5)
        {
            graph.States[i].ID = state["ID"].as<std::string>();
            if (const auto row = state["Blend1D"])
            {
                DocumentSchema::Keys(row, {"Parameter","Position","Points"}, "Blend1D");
                auto& blend = graph.States[i].Blend.emplace();
                blend.Parameter = row["Parameter"].as<std::string>();
                blend.Position = row["Position"].as<double>();
                const auto points = row["Points"];
                Check(points.IsSequence() && points.size() <= 16, "Invalid Blend1D samples");
                for (const auto& pt : points)
                {
                    DocumentSchema::Keys(pt, {"Position","ClipState"}, "Blend sample");
                    blend.Points.push_back({pt["Position"].as<double>(), pt["ClipState"].as<std::string>()});
                }
            }
            if (const auto row = state["Blend2D"])
            {
                DocumentSchema::Keys(row, {"Version","ParameterX","ParameterY","Points"}, "Blend2D");
                Check(row["Version"].as<unsigned>() == 1, "Unsupported Blend2D version");
                auto& blend = graph.States[i].Directional.emplace();
                blend.ParameterX = row["ParameterX"].as<std::string>();
                blend.ParameterY = row["ParameterY"].as<std::string>();
                const auto points = row["Points"];
                Check(points.IsSequence() && points.size() <= 16, "Invalid directional samples");
                for (const auto& pt : points)
                {
                    DocumentSchema::Keys(pt, {"ID","ClipState","X","Y"}, "Directional sample");
                    blend.Points.push_back({pt["ID"].as<std::string>(), pt["ClipState"].as<std::string>(),
                                            {pt["X"].as<float>(), pt["Y"].as<float>()}});
                }
            }
            graph.States[i].Terminal = state["Terminal"].as<bool>(false);
        }
        if (const auto root = state["Root"])
        {
            DocumentSchema::Keys(root, {"Node", "Mode", "RigToActorYaw"}, "Locomotion root");
            const auto mode = root["Mode"].as<std::string>();
            Check(mode == "InPlace" || mode == "Extract" || mode == "KeepInPose", "Unknown locomotion root mode");
            graph.States[i].Root = {root["Node"].as<std::string>(),
                mode == "Extract" ? RootPolicy::Extract :
                    mode == "KeepInPose" ? RootPolicy::KeepInPose : RootPolicy::InPlace,
                root["RigToActorYaw"].as<double>(0)};
        }
    }
    const auto resolveState = [&](const YAML::Node& ref) {
        const auto id = ref.as<std::string>();
        const auto found = std::find_if(graph.States.begin(), graph.States.end(), [&](const auto& state){ return state.ID == id; });
        Check(found != graph.States.end(), "Unknown state: " + id);
        return unsigned(found - graph.States.begin());
    };
    if (version >= 5)
    {
        if (!graph.States.empty() && (version < 6 || node["Entry"])) graph.Entry = resolveState(node["Entry"]);
        if (const auto roles = node["LocomotionRoles"])
        {
            Check(roles.IsMap() && (roles.size() == SkeletalGraph::Jump || roles.size() == SkeletalGraph::TurnLeft ||
                  roles.size() == SkeletalGraph::StateCount), "Invalid locomotion role map");
            for (size_t i = 0; i < roles.size(); ++i)
            {
                const auto bound = roles[RoleNames[i]];
                Check(bound.IsScalar(), std::string("Missing locomotion role: ") + RoleNames[i]);
                graph.LocomotionRoles.push_back(resolveState(bound));
            }
            graph.AirFade = node["AirFade"].as<double>(.07);
        }
    }
    const auto transitions = node["Transitions"];
    Check(transitions.IsSequence() && transitions.size() <= (version >= 5 ? 512u : 12u), "Invalid transition sequence");
    for (const auto &edge : transitions)
    {
        if (version >= 5)
        {
            DocumentSchema::Keys(edge, {"ID","From","To","Priority","Fade","ExitTime","MatchPhase","Conditions"}, "Graph transition");
            auto& value = graph.Transitions.emplace_back();
            value.ID = edge["ID"].as<std::string>();
            value.From = resolveState(edge["From"]);
            value.To = resolveState(edge["To"]);
            value.Priority = edge["Priority"].as<unsigned>();
            value.Fade = edge["Fade"].as<double>();
            value.MatchPhase=edge["MatchPhase"].as<bool>(false);
            if (edge["ExitTime"]) value.ExitTime = edge["ExitTime"].as<double>();
            const auto conditions = edge["Conditions"];
            Check(conditions.IsSequence() && conditions.size() <= 128, "Invalid condition list: " + value.ID);
            for (const auto& row : conditions)
            {
                DocumentSchema::Keys(row, {"Parameter","Op","Value"}, "Transition condition");
                const auto id = row["Parameter"].as<std::string>();
                const auto parameter = std::find_if(graph.Parameters.begin(), graph.Parameters.end(), [&](const auto& p){ return p.ID == id; });
                Check(parameter != graph.Parameters.end(), "Unknown parameter: " + id);
                value.Conditions.push_back({id, ReadEnum<GraphComparison>(row["Op"], ComparisonNames), ReadParameterValue(row["Value"], parameter->Type)});
            }
            continue;
        }
        DocumentSchema::Keys(edge, {"From", "To", "Priority", "AtLeast", "Threshold", "Fade"}, "Grounded transition");
        graph.Transitions.push_back({edge["From"].as<unsigned>(), edge["To"].as<unsigned>(),
            edge["Priority"].as<unsigned>(), edge["AtLeast"].as<bool>(),
            edge["Threshold"].as<float>(), edge["Fade"].as<double>()});
    }
    if (const auto reach = node["Reach"])
    {
        Check(version >= 4, "Two-bone reach requires graph version 4");
        DocumentSchema::Keys(reach, {"Joints", "Space", "TargetEntity", "Target", "Pole", "Weight",
                                     "MinAngle", "MaxAngle"}, "Two-bone reach");
        auto& value = graph.Reach.emplace();
        const auto joints = reach["Joints"];
        Check(joints.IsSequence() && joints.size() == 3, "Two-bone reach requires shoulder, elbow and wrist");
        for (size_t i = 0; i < value.Joints.size(); ++i) value.Joints[i] = joints[i].as<std::string>();
        const auto space = reach["Space"].as<std::string>();
        Check(space == "World" || space == "Model", "Unknown two-bone reach space");
        value.Space = space == "World" ? ReachSpace::World : ReachSpace::Model;
        value.TargetEntity = reach["TargetEntity"].as<uint64_t>(0);
        const auto point = [](const YAML::Node& xyz) {
            Check(xyz.IsSequence() && xyz.size() == 3, "Expected a three-component reach position");
            return glm::vec3(xyz[0].as<float>(), xyz[1].as<float>(), xyz[2].as<float>());
        };
        value.Target = point(reach["Target"]);
        value.Pole = point(reach["Pole"]);
        value.Weight = reach["Weight"].as<float>();
        value.MinAngle = reach["MinAngle"].as<float>(0);
        value.MaxAngle = reach["MaxAngle"].as<float>(180);
    }
    if (const auto feet = node["FootPlacement"])
    {
        DocumentSchema::Keys(feet, {"Pelvis","Left","Right","LeftOffset","RightOffset","Sole","CastHeight","PelvisLimit","PlantHeight","ReleaseHeight","AcquireSeconds","ReleaseSeconds","MinKneeAngle","MaxKneeAngle"}, "Foot Placement");
        auto& cfg = graph.Feet.emplace();
        cfg.Pelvis = feet["Pelvis"].as<std::string>();
        for (size_t i=0;i<2;++i)
        {
            if (const auto offset=feet[i ? "RightOffset" : "LeftOffset"])
            {
                Check(offset.IsSequence() && offset.size()==3,"Foot probe offset requires three components");
                for (int axis=0;axis<3;++axis) cfg.ProbeOffsets[i][axis]=offset[axis].as<float>();
            }
            const auto joints = feet[i ? "Right" : "Left"];
            Check(joints.IsSequence() && joints.size()==3,"Choose hip, knee and ankle joints");
            for (size_t j=0;j<3;++j) cfg.Legs[i].Joints[j]=joints[j].as<std::string>();
        }
        cfg.Sole = feet["Sole"].as<float>(cfg.Sole);
        cfg.CastHeight = feet["CastHeight"].as<float>(cfg.CastHeight);
        cfg.PelvisLimit = feet["PelvisLimit"].as<float>(cfg.PelvisLimit);
        cfg.PlantHeight = feet["PlantHeight"].as<float>(cfg.PlantHeight);
        cfg.ReleaseHeight = feet["ReleaseHeight"].as<float>(cfg.ReleaseHeight);
        cfg.AcquireSeconds = feet["AcquireSeconds"].as<float>(cfg.AcquireSeconds);
        cfg.ReleaseSeconds = feet["ReleaseSeconds"].as<float>(cfg.ReleaseSeconds);
        cfg.MinKneeAngle = feet["MinKneeAngle"].as<float>(cfg.MinKneeAngle);
        cfg.MaxKneeAngle = feet["MaxKneeAngle"].as<float>(cfg.MaxKneeAngle);
    }
    if (version < 5)
    {
        const auto identity = assetReference.empty() ? path.filename() : assetReference.lexically_normal();
        graph.Migrate("legacy-" + AssetHash(identity.generic_u8string()));
    }
    if (version == 6)
    {
        auto& poses = graph.Poses.emplace();
        poses.Root = ReadPoseScope(node["RootGraph"]);
        const auto bodies = node["StateGraphs"];
        Check(bodies.IsMap() && bodies.size() <= 128,"Invalid state pose table");
        for (const auto& body : bodies)
            Check(poses.States.emplace(body.first.as<std::string>(),ReadPoseScope(body.second)).second,"Duplicate state subgraph");
    }
    graph.Validate();
    return graph;
}

SkeletalGraph ReadAnimationPoseGraph(const std::filesystem::path& path, const std::filesystem::path& reference)
{
    auto graph = ReadSkeletalGraph(path,reference);
    if (!graph.Poses) graph.Poses = MigratePoseGraph(graph);
    return graph;
}

std::string WriteSkeletalGraph(const SkeletalGraph &graph)
{
    graph.Validate();
    YAML::Emitter out;
    const bool hasRoot = std::any_of(graph.States.begin(), graph.States.end(), [](const auto& state) {
        return !state.Root.Node.empty();
    });
    out << YAML::BeginMap << YAML::Key << "Version" << YAML::Value
        << (graph.Poses ? 6 : graph.Configurable() ? 5 : graph.Reach ? 4 : hasRoot ? 3 : graph.HasAirborne() ? 2 : 1);
    if (!graph.LocomotionRoles.empty())
    {
        out << YAML::Key << "LocomotionRoles" << YAML::Value << YAML::BeginMap;
        for (size_t i = 0; i < graph.LocomotionRoles.size(); ++i)
            out << YAML::Key << RoleNames[i] << YAML::Value << graph.States[graph.LocomotionRoles[i]].ID;
        out << YAML::EndMap;
    }
    if (graph.HasAirborne()) out << YAML::Key << "AirFade" << YAML::Value << graph.AirFade;
    if (graph.Configurable())
    {
        out << YAML::Key << "ID" << YAML::Value << graph.ID
            << YAML::Key << "Parameters" << YAML::Value << YAML::BeginSeq;
        for (const auto& p : graph.Parameters)
        {
            out << YAML::BeginMap << YAML::Key << "ID" << YAML::Value << p.ID
                << YAML::Key << "Type" << YAML::Value << ParameterNames[size_t(p.Type)]
                << YAML::Key << "Default" << YAML::Value;
            if (p.Type == GraphParameterType::Target)
                out << YAML::Flow << YAML::BeginSeq << p.Target.x << p.Target.y << p.Target.z << YAML::EndSeq;
            else out << p.Default;
            if (graph.Poses && !p.Name.empty()) out << YAML::Key << "Name" << YAML::Value << p.Name;
            out << YAML::EndMap;
        }
        out << YAML::EndSeq;
        if (!graph.States.empty() && (!graph.Poses || !graph.Poses->States.empty())) out << YAML::Key << "Entry" << YAML::Value << graph.States[graph.Entry].ID;
    }
    else out << YAML::Key << "Entry" << YAML::Value << graph.Entry
        << YAML::Key << "Speed" << YAML::Value << graph.DefaultSpeed;
    out << YAML::Key << (graph.Poses ? "Motions" : "States") << YAML::Value << YAML::BeginSeq;
    for (const auto &state : graph.States)
    {
        out << YAML::BeginMap << YAML::Key << "Name" << YAML::Value << state.Name
            << YAML::Key << "Clip" << YAML::Value << state.Clip
            << YAML::Key << "Rate" << YAML::Value << state.Rate
            << YAML::Key << "Start" << YAML::Value << state.Start
            << YAML::Key << "Loop" << YAML::Value << state.Loop;
        if (graph.Configurable()) out << YAML::Key << "ID" << YAML::Value << state.ID << YAML::Key << "Terminal" << YAML::Value << state.Terminal;
        if (state.Blend)
        {
            const auto& blend = *state.Blend;
            out << YAML::Key << "Blend1D" << YAML::Value << YAML::BeginMap
                << YAML::Key << "Parameter" << YAML::Value << blend.Parameter
                << YAML::Key << "Position" << YAML::Value << blend.Position << YAML::Key << "Points" << YAML::Value << YAML::BeginSeq;
            for (const auto& pt : blend.Points)
                out << YAML::BeginMap << YAML::Key << "Position" << YAML::Value << pt.Position
                    << YAML::Key << "ClipState" << YAML::Value << pt.ClipState << YAML::EndMap;
            out << YAML::EndSeq << YAML::EndMap;
        }
        if (state.Directional)
        {
            const auto& blend = *state.Directional;
            out << YAML::Key << "Blend2D" << YAML::Value << YAML::BeginMap
                << YAML::Key << "Version" << YAML::Value << 1
                << YAML::Key << "ParameterX" << YAML::Value << blend.ParameterX
                << YAML::Key << "ParameterY" << YAML::Value << blend.ParameterY
                << YAML::Key << "Points" << YAML::Value << YAML::BeginSeq;
            for (const auto& pt : blend.Points)
                out << YAML::BeginMap << YAML::Key << "ID" << YAML::Value << pt.ID
                    << YAML::Key << "ClipState" << YAML::Value << pt.ClipState
                    << YAML::Key << "X" << YAML::Value << pt.Position.x
                    << YAML::Key << "Y" << YAML::Value << pt.Position.y << YAML::EndMap;
            out << YAML::EndSeq << YAML::EndMap;
        }
        if (!state.ClipMesh.empty()) out << YAML::Key << "ClipMesh" << YAML::Value << state.ClipMesh.generic_u8string();
        if (!state.Root.Node.empty())
        {
            const char* mode = state.Root.Policy == RootPolicy::Extract ? "Extract" :
                state.Root.Policy == RootPolicy::KeepInPose ? "KeepInPose" : "InPlace";
            out << YAML::Key << "Root" << YAML::Value << YAML::BeginMap
                << YAML::Key << "Node" << YAML::Value << state.Root.Node
                << YAML::Key << "Mode" << YAML::Value << mode
                << YAML::Key << "RigToActorYaw" << YAML::Value << state.Root.RigToActorYaw << YAML::EndMap;
        }
        out << YAML::EndMap;
    }
    out << YAML::EndSeq << YAML::Key << "Transitions" << YAML::Value << YAML::BeginSeq;
    for (const auto &edge : graph.Transitions)
    {
        if (graph.Configurable())
        {
            out << YAML::BeginMap << YAML::Key << "ID" << YAML::Value << edge.ID
                << YAML::Key << "From" << YAML::Value << graph.States[edge.From].ID
                << YAML::Key << "To" << YAML::Value << graph.States[edge.To].ID
                << YAML::Key << "Priority" << YAML::Value << edge.Priority << YAML::Key << "Fade" << YAML::Value << edge.Fade;
            if (edge.MatchPhase) out << YAML::Key << "MatchPhase" << YAML::Value << true;
            if (edge.ExitTime) out << YAML::Key << "ExitTime" << YAML::Value << *edge.ExitTime;
            out << YAML::Key << "Conditions" << YAML::Value << YAML::BeginSeq;
            for (const auto& c : edge.Conditions)
                out << YAML::BeginMap << YAML::Key << "Parameter" << YAML::Value << c.Parameter
                    << YAML::Key << "Op" << YAML::Value << ComparisonNames[size_t(c.Comparison)]
                    << YAML::Key << "Value" << YAML::Value << c.Value << YAML::EndMap;
            out << YAML::EndSeq << YAML::EndMap;
            continue;
        }
        out << YAML::BeginMap << YAML::Key << "From" << YAML::Value << edge.From
            << YAML::Key << "To" << YAML::Value << edge.To
            << YAML::Key << "Priority" << YAML::Value << edge.Priority
            << YAML::Key << "AtLeast" << YAML::Value << edge.AtLeast
            << YAML::Key << "Threshold" << YAML::Value << edge.Threshold
            << YAML::Key << "Fade" << YAML::Value << edge.Fade << YAML::EndMap;
    }
    out << YAML::EndSeq;
    if (graph.Reach)
    {
        const auto& reach = *graph.Reach;
        const auto writePoint = [&](const char* name, glm::vec3 point) {
            out << YAML::Key << name << YAML::Value << YAML::Flow << YAML::BeginSeq
                << point.x << point.y << point.z << YAML::EndSeq;
        };
        out << YAML::Key << "Reach" << YAML::Value << YAML::BeginMap
            << YAML::Key << "Joints" << YAML::Value << YAML::Flow << YAML::BeginSeq
            << reach.Joints[0] << reach.Joints[1] << reach.Joints[2] << YAML::EndSeq
            << YAML::Key << "Space" << YAML::Value << (reach.Space == ReachSpace::World ? "World" : "Model")
            << YAML::Key << "TargetEntity" << YAML::Value << reach.TargetEntity
            << YAML::Key << "Weight" << YAML::Value << reach.Weight
            << YAML::Key << "MinAngle" << YAML::Value << reach.MinAngle
            << YAML::Key << "MaxAngle" << YAML::Value << reach.MaxAngle;
        writePoint("Target", reach.Target);
        writePoint("Pole", reach.Pole);
        out << YAML::EndMap;
    }
    if (graph.Feet)
    {
        const auto& cfg=*graph.Feet;
        out << YAML::Key << "FootPlacement" << YAML::Value << YAML::BeginMap
            << YAML::Key << "Pelvis" << YAML::Value << cfg.Pelvis;
        for (size_t i=0;i<2;++i)
        {
            out << YAML::Key << (i ? "Right" : "Left") << YAML::Value << YAML::Flow << YAML::BeginSeq;
            for (const auto& joint : cfg.Legs[i].Joints) out << joint;
            const auto offset=cfg.ProbeOffsets[i];
            out << YAML::EndSeq << YAML::Key << (i ? "RightOffset" : "LeftOffset") << YAML::Value
                << YAML::Flow << YAML::BeginSeq << offset.x << offset.y << offset.z << YAML::EndSeq;
        }
        out << YAML::Key << "Sole" << YAML::Value << cfg.Sole << YAML::Key << "CastHeight" << YAML::Value << cfg.CastHeight
            << YAML::Key << "PelvisLimit" << YAML::Value << cfg.PelvisLimit
            << YAML::Key << "PlantHeight" << YAML::Value << cfg.PlantHeight
            << YAML::Key << "ReleaseHeight" << YAML::Value << cfg.ReleaseHeight
            << YAML::Key << "AcquireSeconds" << YAML::Value << cfg.AcquireSeconds
            << YAML::Key << "ReleaseSeconds" << YAML::Value << cfg.ReleaseSeconds
            << YAML::Key << "MinKneeAngle" << YAML::Value << cfg.MinKneeAngle
            << YAML::Key << "MaxKneeAngle" << YAML::Value << cfg.MaxKneeAngle << YAML::EndMap;
    }
    if (graph.Poses)
    {
        out << YAML::Key << "RootGraph" << YAML::Value;
        WritePoseScope(out,graph.Poses->Root);
        out << YAML::Key << "StateGraphs" << YAML::Value << YAML::BeginMap;
        for (const auto& [id,body] : graph.Poses->States)
        {
            out << YAML::Key << id << YAML::Value;
            WritePoseScope(out,body);
        }
        out << YAML::EndMap;
    }
    out << YAML::EndMap;
    Check(out.good(), "Could not serialize skeletal graph");
    FileDocument::Admit(out.size(), 1024 * 1024);
    return out.c_str();
}

CompiledSkeletalGraph CompileSkeletalGraph(SkeletalGraph graph, const SkeletalClipLibrary &library,
    const SkeletalLibraryResolver &resolve, const SkeletalMarkerResolver& markers)
{
    if (!graph.Configurable()) graph.Migrate("legacy-" + AssetHash(WriteSkeletalGraph(graph)));
    graph.Validate();
    Check(!library.empty(), "Skeletal graph requires a rig on the bound mesh");
    CompiledSkeletalGraph result{std::move(graph), {}, {}, {}};
    if (result.Definition.Reach)
        result.ReachChain = library.front().Animation->ResolveReachChain(*result.Definition.Reach);
    std::map<std::filesystem::path, ClipMarkerLibrary> markerLibraries;
    std::map<std::filesystem::path, SkeletalClipLibrary> clipLibraries;
    result.FixedPose = result.Definition.LocomotionRoles.empty() || bool(result.Definition.Reach);
    result.Clips.reserve(result.Definition.States.size());
    for (size_t i = 0; i < result.Definition.States.size(); ++i)
    {
        const auto &state = result.Definition.States[i];
        Check(state.ClipMesh.empty() || bool(resolve), "Clip Player " + state.Name + ": external clip source unavailable");
        if (!state.ClipMesh.empty() && !clipLibraries.count(state.ClipMesh))
            clipLibraries.emplace(state.ClipMesh, resolve(state.ClipMesh));
        const auto& available = state.ClipMesh.empty() ? library : clipLibraries.at(state.ClipMesh);
        result.ExtractsRoot |= state.Root.Policy == RootPolicy::Extract;
        const auto clip = std::find_if(available.begin(), available.end(), [&](const auto &entry) {
            return entry.ID == state.Clip;
        });
        Check(clip != available.end(), "Clip Player " + state.Name + ": clip missing or belongs to another rig");
        Check(state.Start <= clip->Animation->Info().Duration, "Clip Player " + state.Name + ": start exceeds clip duration");
        Check(clip->Animation->RigFingerprint() == library.front().Animation->RigFingerprint(),
                "Clip Player " + state.Name + ": incompatible rig topology or rest transforms");
        if (!state.Root.Node.empty())
        {
            const auto names = clip->Animation->NodeKeys();
            Check(std::find(names.begin(), names.end(), state.Root.Node) != names.end(),
                  "Clip Player " + state.Name + ": locomotion root is absent from this rig");
        }
        result.Clips.push_back(clip->Animation);
        auto& track = result.Markers.emplace_back();
        if (markers)
        {
            auto [source, inserted] = markerLibraries.try_emplace(state.ClipMesh);
            if (inserted) source->second = markers(state.ClipMesh);
            const auto entry = source->second.find(state.Clip);
            if (entry != source->second.end()) track = entry->second;
            // A shortened/replaced clip keeps its authored metadata on disk.
            track.erase(std::remove_if(track.begin(), track.end(), [&](const auto& marker) {
                return marker.Time > clip->Animation->Info().Duration;
            }), track.end());
            result.FixedPose |= !track.empty();
            std::stable_sort(track.begin(), track.end(), [](const auto& a, const auto& b) { return a.Time < b.Time; });
        }
    }
    for (auto& state : result.Definition.States)
        if (state.Directional)
        {
            SortDirections(*state.Directional);
            result.FixedPose = true;
        }
    auto &edges = result.Definition.Transitions;
    std::sort(edges.begin(), edges.end(), [](const auto &a, const auto &b) {
        return std::tie(a.From, a.Priority) < std::tie(b.From, b.Priority);
    });
    const auto& params = result.Definition.Parameters;
    for (size_t i = 0; i < params.size(); ++i) result.ParameterIndices.emplace(params[i].ID, i);
    result.Outgoing.resize(result.Definition.States.size());
    for (size_t i = 0; i < edges.size(); ++i)
    {
        result.Outgoing[edges[i].From].push_back(i);
        auto& predicates = result.Conditions.emplace_back();
        for (const auto& condition : edges[i].Conditions)
        {
            const auto index = result.ParameterIndices.at(condition.Parameter);
            const auto type = params[index].Type;
            predicates.push_back({index, condition.Comparison,
                type == GraphParameterType::Float ? double(float(condition.Value)) : condition.Value,
                type == GraphParameterType::Trigger});
        }
    }
    for (const auto& motion : result.Definition.States)
    {
        std::array<int,2> axes{{-1,-1}};
        const auto index = [&](const std::string& id){ return id.empty() ? -1 : int(result.ParameterIndices.at(id)); };
        if (motion.Blend) axes[0] = index(motion.Blend->Parameter);
        if (motion.Directional) axes = {{index(motion.Directional->ParameterX),
                                         index(motion.Directional->ParameterY)}};
        result.AxisParameters.push_back(axes);
    }
    if (result.Definition.Poses)
    {
        auto& poses = result.Poses.emplace(CompilePoseTopology(result.Definition));
        Check(!result.Clips.empty(),"Connect a rig-compatible animation to Output Pose");
        const auto ownsStateClock = [&](size_t i, const PoseProgram& program) {
            const auto& code = program.Code;
            if (code.size() < 2) return false;
            const auto& leaf = code[code.size()-2];
            if (code.back().Sources[0] != int(code.size()-2) || leaf.Binding != int(i)) return false;
            const auto& state = result.Definition.States[i];
            if (leaf.Op == PoseOp::Player) return leaf.Sources[0] < 0 && leaf.Defaults[0] == 1.;
            if (leaf.Op != PoseOp::Linear && leaf.Op != PoseOp::Directional) return false;
            for (unsigned axis = 0; axis < (state.Directional ? 2u : 1u); ++axis)
                if (leaf.Sources[axis] < 0 || code[leaf.Sources[axis]].Op != PoseOp::Input ||
                    code[leaf.Sources[axis]].Binding != result.AxisParameters[i][axis]) return false;
            return true;
        };
        // Distinct player nodes referencing the same asset have independent clocks. Fan-out
        // from one node keeps its one instruction and clock. Authored indices stay unchanged.
        const auto allocate = [&](PoseProgram& scope) {
            for (auto& op : scope.Code)
                if (op.Op == PoseOp::Player || op.Op == PoseOp::Linear || op.Op == PoseOp::Directional)
                {
                    Check(result.Clips.size() < 2048,"Too many reachable pose clocks");
                    const auto source = unsigned(op.Binding);
                    op.Binding = int(result.Clips.size());
                    auto state = result.Definition.States[source];
                    result.Definition.States.push_back(std::move(state));
                    result.Clips.push_back(result.Clips[source]);
                    result.Markers.push_back(result.Markers[source]);
                    result.AxisParameters.push_back({{-1,-1}});
                }
        };
        for (size_t i = 0; i < poses.States.size(); ++i)
        {
            poses.States[i].NativeState = ownsStateClock(i,poses.States[i]);
            if (!poses.States[i].NativeState) allocate(poses.States[i]);
        }
        for (const auto& edge : result.Definition.Transitions)
            if (edge.MatchPhase)
                Check(poses.States[edge.From].NativeState && poses.States[edge.To].NativeState &&
                      result.Definition.States[edge.From].Loop && result.Definition.States[edge.To].Loop,
                      "Match phase requires two looping clip or blend-space states");
        allocate(poses.Root);
        for (const auto& op : poses.Root.Code)
        {
            if (IsPostContact(op.Op)) result.PostContact.push_back(op.Op);
            if (op.Op != PoseOp::Feet) continue;
            Check(bool(result.Definition.Feet),"Configure Foot Placement joints");
            const auto& cfg = *result.Definition.Feet;
            Check(cfg.Sole>=0 && cfg.Sole<=.5f && cfg.CastHeight>.01f && cfg.CastHeight<=1 &&
                  cfg.PelvisLimit>=0 && cfg.PelvisLimit<=.5f,"Invalid Foot Placement distances");
            Check(cfg.PlantHeight>=0 && cfg.ReleaseHeight>=cfg.PlantHeight && cfg.ReleaseHeight<=.5f &&
                  cfg.AcquireSeconds>0 && cfg.AcquireSeconds<=1 && cfg.ReleaseSeconds>0 && cfg.ReleaseSeconds<=1 &&
                  cfg.MinKneeAngle>=0 && cfg.MinKneeAngle<cfg.MaxKneeAngle && cfg.MaxKneeAngle<=180,
                  "Invalid Foot Placement contact or knee limits");
            const auto& skeleton=*library.front().Animation;
            auto keys=skeleton.NodeKeys();
            auto pelvis=std::find(keys.begin(),keys.end(),cfg.Pelvis);
            Check(pelvis!=keys.end(),"Choose a valid pelvis joint");
            auto& feet=result.Feet.emplace();
            feet.Pelvis=unsigned(pelvis-keys.begin());
            for (size_t side=0;side<2;++side)
            {
                Check(glm::length(cfg.ProbeOffsets[side])<=.5f,"Foot probe offset exceeds half a metre");
                auto& leg=result.Definition.Feet->Legs[side];
                leg.MinAngle=cfg.MinKneeAngle;
                leg.MaxAngle=cfg.MaxKneeAngle;
                auto chain=skeleton.ResolveReachChain(leg);
                Check(bool(chain),"Foot Placement requires two direct hip/knee/ankle chains");
                feet.Legs[side]=*chain;
                int parent=skeleton.ParentTrack((*chain)[0]);
                while (parent>=0 && unsigned(parent)!=feet.Pelvis) parent=skeleton.ParentTrack(unsigned(parent));
                Check(parent>=0,"Leg must descend from pelvis");
            }
            Check(feet.Legs[0][0]!=feet.Legs[1][0],"Choose distinct left and right legs");
        }
        const bool usesIK = std::any_of(poses.Root.Code.begin(),poses.Root.Code.end(),[](const auto& op){return op.Op == PoseOp::Reach;});
        if (usesIK) Check(result.ReachChain.has_value(),"Two-Bone IK needs a direct chain on the bound rig");
        else { result.ReachChain.reset(); result.Definition.Reach.reset(); }
        const bool machineRoot = std::any_of(poses.Root.Code.begin(),poses.Root.Code.end(),[](const auto& op){return op.Op == PoseOp::Machine;});
        const bool nativeMachine = machineRoot && poses.Root.Code.size() == (usesIK ? 3u : 2u) &&
            std::all_of(poses.States.begin(),poses.States.end(),[](const auto& s){return s.NativeState;});
        if (!nativeMachine) result.FixedPose = true;
        if (!machineRoot)
        {
            result.ExtractsRoot = false;
            for (const auto& op : poses.Root.Code)
                if (op.Op == PoseOp::Player || op.Op == PoseOp::Linear || op.Op == PoseOp::Directional)
                {
                    const auto& state = result.Definition.States[unsigned(op.Binding)];
                    result.ExtractsRoot |= state.Root.Policy == RootPolicy::Extract;
                    const auto extracts = [&](const auto& sample) {
                        auto found = std::find_if(result.Definition.States.begin(),result.Definition.States.end(),[&](const auto& s){return s.ID == sample.ClipState;});
                        return found != result.Definition.States.end() && found->Root.Policy == RootPolicy::Extract;
                    };
                    if (state.Blend) result.ExtractsRoot |= std::any_of(state.Blend->Points.begin(),state.Blend->Points.end(),extracts);
                    if (state.Directional) result.ExtractsRoot |= std::any_of(state.Directional->Points.begin(),state.Directional->Points.end(),extracts);
                }
        }
    }
    return result;
}

SkeletalGraphPlayback::SkeletalGraphPlayback(CompiledSkeletalGraph graph)
    : SkeletalGraphPlayback(std::make_shared<const CompiledSkeletalGraph>(std::move(graph))) {}

SkeletalGraphPlayback::SkeletalGraphPlayback(std::shared_ptr<const CompiledSkeletalGraph> graph) : m_Graph(std::move(graph))
{
    Check(bool(m_Graph), "Missing compiled animation graph");
    m_BlendClocks.resize(m_Graph->Definition.States.size());
    m_Clocks.resize(m_Graph->Definition.States.size());
    for (size_t i = 0; i < m_Graph->Definition.States.size(); ++i)
    {
        m_Clocks[i] = std::make_unique<SkeletalPlayback>(m_Graph->Clips[i]);
        const auto& state = m_Graph->Definition.States[i];
        m_Clocks[i]->SetLoop(state.Loop);
        auto root = state.Root;
        if (!m_Graph->Definition.LocomotionRoles.empty() && root.Policy == RootPolicy::KeepInPose) root.Policy = RootPolicy::InPlace;
        m_Clocks[i]->SetRootMotion(root);
        const auto addSample = [&](double position, const std::string& id) {
            const auto& states = m_Graph->Definition.States;
            const auto source = std::find_if(states.begin(), states.end(), [&](const auto& sample){ return sample.ID == id; });
            auto clock = std::make_unique<SkeletalPlayback>(m_Graph->Clips[size_t(source - states.begin())]);
            clock->SetLoop(state.Loop);
            clock->SetRootMotion(source->Root);
            m_BlendClocks[i].push_back({position, std::move(clock)});
        };
        if (state.Blend)
            for (const auto& pt : state.Blend->Points) addSample(pt.Position, pt.ClipState);
        if (state.Directional)
            for (const auto& pt : state.Directional->Points) addSample(0, pt.ClipState);
    }
    Reset();
}
void SkeletalGraphPlayback::Enter(unsigned state,std::optional<double> synchronizedTime)
{
    const double start = synchronizedTime.value_or(m_Graph->Definition.States[state].Start);
    m_StateSeconds = start;
    m_Clocks[state]->Seek(start);
    if (m_Graph->Poses && !m_Graph->Poses->States[state].NativeState)
        for (auto& step : m_StateScopes[state].Steps) step.Active = false;
    else EmitMarkers(state, start - 2e-10, start);
}
void SkeletalGraphPlayback::Reset()
{
    m_Evaluated = false;
    m_Decision.Source.reset();
    m_Decision.Rejection.resize(m_Graph->Definition.Transitions.size());
    m_Active = m_Graph->Definition.Entry;
    m_Transition.reset();
    m_Elapsed = 0;
    m_Speed = m_Graph->Definition.DefaultSpeed;
    m_Values.clear();
    for (const auto& p : m_Graph->Definition.Parameters)
        m_Values.push_back(p.Type == GraphParameterType::Float ? double(float(p.Default)) : p.Default);
    m_Inputs = m_Values;
    m_PendingSources.assign(m_Inputs.size(),InputSource::Default);
    m_LatchedSources = m_PendingSources;
    m_Targets.clear();
    if (std::any_of(m_Graph->Definition.Parameters.begin(),m_Graph->Definition.Parameters.end(),
                    [](const auto& p){return p.Type == GraphParameterType::Target;}))
        for (const auto& p : m_Graph->Definition.Parameters) m_Targets.push_back(p.Target);
    m_LatchedTargets = m_Targets;
    m_NodeTarget.reset();
    m_NodePole.reset();
    m_InputsDirty = false;
    m_Speed = float(ParameterValue("Speed"));
    m_ResolvedSpeed = 0;
    m_Managed = m_CharacterDriven = m_Rising = m_Jumped = m_Landed = false;
    m_Grounded = true;
    m_Turn = 0;
    m_RootDelta = {};
    m_EntryPending = true;
    m_CaptureMarkers = m_MarkerOverflow = false;
    m_MarkerHits.clear();
    m_ReachWeight.reset();
    m_ModelReach.reset();
    m_LastDelivery.reset();
    m_ReachDiagnostics = {};
    m_NodeAxes.assign(m_Clocks.size(), {});
    m_NodeRates.assign(m_Clocks.size(), 1.);
    m_SourceSlots.assign(m_Clocks.size(),-1);
    if (m_Graph->Poses)
    {
        auto prepare = [](ScopeInstance& storage,const PoseProgram& program) {
            storage.Steps.assign(program.Code.size(),{});
            storage.Buffers.resize(program.NativeState ? 0 : program.BufferCount);
        };
        prepare(m_RootScope,m_Graph->Poses->Root);
        m_StateScopes.resize(m_Graph->Poses->States.size());
        for (size_t i = 0; i < m_StateScopes.size(); ++i)
            prepare(m_StateScopes[i],m_Graph->Poses->States[i]);
        m_NodeReachWeight = m_Graph->Definition.Reach ? m_Graph->Definition.Reach->Weight : 1.;
    }
    Enter(m_Active);
    if (m_Graph->Poses)
    {
        PlanarMotion initial;
        AdvanceScope(m_Graph->Poses->Root,m_RootScope,0,false,false,initial);
    }
}
bool SkeletalGraphPlayback::SetFloat(std::string_view parameter, float value, bool managed)
{
    if (parameter == "Speed" && !m_Graph->Definition.LocomotionRoles.empty() && value < 0) return false;
    if (SetParameter(parameter, GraphParameterType::Float, value))
    {
        if (parameter == "Speed") { m_Speed = value; m_Managed = managed; }
        return true;
    }
    if (!std::isfinite(value) || value < 0)
        return false;
    if (parameter == "ReachWeight" && m_Graph->Definition.Reach && value <= 1)
    {
        m_ReachWeight = value;
        return true;
    }
    return false;
}
bool SkeletalGraphPlayback::SetParameter(std::string_view id, GraphParameterType type, double value)
{
    const auto it = m_Graph->ParameterIndices.find(id);
    if (it == m_Graph->ParameterIndices.end() || m_Graph->Definition.Parameters[it->second].Type != type || !ValidValue(type, value))
        return false;
    m_InputsDirty |= m_Inputs[it->second] != value || m_PendingSources[it->second] != InputSource::Gameplay;
    m_PendingSources[it->second] = InputSource::Gameplay;
    m_Inputs[it->second] = value;
    return true;
}

bool SkeletalGraphPlayback::SetBool(std::string_view id, bool value) { return SetParameter(id, GraphParameterType::Boolean, value); }
bool SkeletalGraphPlayback::SetInteger(std::string_view id, int32_t value) { return SetParameter(id, GraphParameterType::Integer, value); }
bool SkeletalGraphPlayback::SetTrigger(std::string_view id) { return SetParameter(id, GraphParameterType::Trigger, 1); }
bool SkeletalGraphPlayback::SetTarget(std::string_view name, glm::vec3 value)
{
    auto it = m_Graph->ParameterIndices.find(name);
    if (it == m_Graph->ParameterIndices.end() || m_Graph->Definition.Parameters[it->second].Type != GraphParameterType::Target ||
        !std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) return false;
    m_InputsDirty |= m_Targets[it->second] != value || m_PendingSources[it->second] != InputSource::Gameplay;
    m_PendingSources[it->second] = InputSource::Gameplay;
    m_Targets[it->second] = value;
    return true;
}
glm::vec3 SkeletalGraphPlayback::TargetValue(std::string_view name) const
{
    auto it = m_Graph->ParameterIndices.find(name);
    return it != m_Graph->ParameterIndices.end() && m_Graph->Definition.Parameters[it->second].Type == GraphParameterType::Target ?
        m_Targets[it->second] : glm::vec3(0);
}
PlanarMotion SkeletalGraphPlayback::ConsumeRootMotion() { return std::exchange(m_RootDelta, PlanarMotion{}); }

void SkeletalGraphPlayback::SetCharacterMotion(float speed, float resolvedSpeed, bool grounded, bool rising, bool jumped, bool landed)
{
    SetFloat("Speed", speed);
    if (m_Graph->Definition.LocomotionRoles.empty())
    {
        SetInteger("Turn", m_Turn);
        SetFloat("ResolvedSpeed", resolvedSpeed);
        SetBool("Grounded", grounded);
        SetBool("Rising", rising);
        if (jumped) SetTrigger("Jumped");
        if (landed) SetTrigger("Landed");
    }
    m_ResolvedSpeed = resolvedSpeed;
    m_CharacterDriven = true;
    m_Grounded = grounded;
    m_Rising = rising;
    m_Jumped |= jumped;
    m_Landed |= landed;
}

bool SkeletalGraphPlayback::BeginTransition(unsigned destination, double fade, bool matchPhase)
{
    if (m_Transition && m_Elapsed >= m_Transition->Fade * .5)
        m_Active = m_Transition->To;
    m_Transition.reset();
    m_Elapsed = 0;
    if (m_Active == destination) return false;
    std::optional<double> synchronizedTime;
    if (matchPhase)
    {
        const auto& states=m_Graph->Definition.States;
        const auto phase=(m_Clocks[m_Active]->Time()-states[m_Active].Start)/m_Clocks[m_Active]->Info().Duration;
        const double duration=m_Clocks[destination]->Info().Duration;
        const double seconds=states[destination].Start+phase*duration;
        synchronizedTime=seconds-std::floor(seconds/duration)*duration;
    }
    Enter(destination,synchronizedTime);
    if (fade > 0)
        m_Transition = Transition{destination, fade};
    else
        m_Active = destination;
    return fade == 0;
}

bool SkeletalGraphPlayback::ExtractsRootMotion() const
{
    return m_Graph->ExtractsRoot;
}

bool SkeletalGraphPlayback::IsTurning() const
{
    const auto& graph = m_Graph->Definition;
    if (!graph.HasTurns()) return false;
    const auto turn = [&](unsigned i) { return i == graph.Role(SkeletalGraph::TurnLeft) || i == graph.Role(SkeletalGraph::TurnRight); };
    return turn(m_Active) || (m_Transition && turn(m_Transition->To));
}

SkeletalGraphPlayback::RuleObservation SkeletalGraphPlayback::InspectRule(size_t index) const
{
    const auto& edges = m_Graph->Definition.Transitions;
    if (!m_Decision.Source || index >= edges.size()) return {};
    if (edges[index].From != *m_Decision.Source) return {RuleObservation::Inactive};
    if (m_Decision.Winner && index >= *m_Decision.Winner)
        return {index == *m_Decision.Winner ? RuleObservation::Chosen : RuleObservation::Preempted,
                0, edges[*m_Decision.Winner].ID};
    const auto code = m_Decision.Rejection[index];
    return code ? RuleObservation{RuleObservation::Rejected, size_t(code - 1)}
                : RuleObservation{RuleObservation::Exit};
}

std::optional<size_t> SkeletalGraphPlayback::SelectTransition(unsigned state, Decision* trace) const
{
    if (trace) trace->Source = state;
    for (auto index : m_Graph->Outgoing[state])
    {
        const auto& edge = m_Graph->Definition.Transitions[index];
        if (edge.ExitTime && m_StateSeconds < *edge.ExitTime * m_Graph->Clips[state]->Info().Duration)
        {
            if (trace) trace->Rejection[index] = 0;
            continue;
        }
        const auto matches = [&](const CompiledGraphCondition& c) {
            const auto value = m_Values[c.Parameter];
            switch (c.Comparison)
            {
                case GraphComparison::Equal: return value == c.Value;
                case GraphComparison::NotEqual: return value != c.Value;
                case GraphComparison::Less: return value < c.Value;
                case GraphComparison::AtLeast: return value >= c.Value;
            }
            return false;
        };
        const auto& predicates = m_Graph->Conditions[index];
        const auto failed = std::find_if_not(predicates.begin(), predicates.end(), matches);
        if (failed == predicates.end()) return index;
        if (trace) trace->Rejection[index] = uint8_t(1 + (failed - predicates.begin()));
    }
    return {};
}

unsigned SkeletalGraphPlayback::GroundedRecovery() const
{
    unsigned state = m_Graph->Definition.Entry;
    std::bitset<128> visited;
    visited.set(state);
    while (const auto index = SelectTransition(state))
    {
        const auto next = m_Graph->Definition.Transitions[*index].To;
        if (visited.test(next)) break;
        state = next;
        visited.set(state);
    }
    return state;
}

bool SkeletalGraphPlayback::Advance(double timestep, bool rootTiming, bool captureMarkers)
{
    m_RootDelta = {};
    m_MarkerHits.clear();
    m_MarkerOverflow = false;
    m_CaptureMarkers = captureMarkers;
    if (!(std::isfinite(timestep) && timestep > 0))
        return false;
    m_Evaluated = true;
    m_Decision.Source.reset();
    if (std::exchange(m_InputsDirty, false)) { m_Values = m_Inputs; m_LatchedTargets = m_Targets; m_LatchedSources = m_PendingSources; }
    if (m_Graph->Poses)
    {
        std::fill(m_SourceSlots.begin(),m_SourceSlots.end(),-1);
        PlanarMotion delta;
        const bool cut = AdvanceScope(m_Graph->Poses->Root,m_RootScope,timestep,rootTiming,captureMarkers,delta);
        m_RootDelta = delta;
        return cut;
    }
    return AdvanceMachine(timestep,rootTiming);
}
bool SkeletalGraphPlayback::AdvanceMachine(double timestep, bool rootTiming)
{
    if (std::exchange(m_EntryPending, false))
    {
        const auto start = m_Clocks[m_Active]->Time();
        if (!m_Graph->Poses || m_Graph->Poses->States[m_Active].NativeState) EmitMarkers(m_Active, start - 2e-10, start);
    }
    const auto &definition = m_Graph->Definition;
    const auto enter = [this, timestep, rootTiming, &definition](unsigned state, double fade, bool matchPhase=false) {
        const bool cut = BeginTransition(state, fade, matchPhase);
        if (definition.LocomotionRoles.empty())
            AdvanceClips(timestep, rootTiming, false);
        else if (rootTiming && !cut)
            AdvanceClips(timestep, true, bool(m_Transition));
        return cut;
    };
    const unsigned phase = m_Transition ? m_Transition->To : m_Active;
    const int turn = std::exchange(m_Turn, 0);
    if (definition.HasAirborne() && m_CharacterDriven)
    {
        const bool jumped = std::exchange(m_Jumped, false);
        const bool landed = std::exchange(m_Landed, false);
        if (jumped && phase != definition.Role(SkeletalGraph::Jump))
            return enter(definition.Role(SkeletalGraph::Jump), definition.AirFade);
        if (!m_Grounded && phase != definition.Role(SkeletalGraph::Fall) && (phase != definition.Role(SkeletalGraph::Jump) || !m_Rising))
            return enter(definition.Role(SkeletalGraph::Fall), definition.AirFade);
        constexpr float movingLandingSpeed = .25f;
        if (landed && m_Grounded)
            return enter(m_ResolvedSpeed >= movingLandingSpeed ? GroundedRecovery() : definition.Role(SkeletalGraph::Land),
                         definition.AirFade);
        if (m_Grounded && (phase == definition.Role(SkeletalGraph::Jump) || phase == definition.Role(SkeletalGraph::Fall)))
            return enter(GroundedRecovery(), definition.AirFade);
        if (phase == definition.Role(SkeletalGraph::Land) && (m_Speed >= movingLandingSpeed ||
            (!m_Transition && m_Clocks[phase]->Time() >= m_Graph->Clips[phase]->Info().Duration)))
            return enter(GroundedRecovery(), definition.AirFade);
        if (IsTurning() && !m_Transition &&
            m_Clocks[phase]->Time() >= m_Graph->Clips[phase]->Info().Duration)
            return enter(definition.Entry, definition.AirFade);
    }
    if (definition.HasTurns() && turn && m_Grounded && !IsTurning() && definition.GroundRole(phase))
        return enter(turn > 0 ? definition.Role(SkeletalGraph::TurnLeft) : definition.Role(SkeletalGraph::TurnRight), definition.AirFade);
    if (!m_Transition)
    {
        m_Decision.Winner = SelectTransition(m_Active, &m_Decision);
        if (const auto index = m_Decision.Winner)
        {
            const auto& edge = definition.Transitions[*index];
            for (const auto& c : m_Graph->Conditions[*index])
                if (c.Trigger) m_Inputs[c.Parameter] = m_Values[c.Parameter] = 0;
            const bool cut = enter(edge.To, edge.Fade, edge.MatchPhase);
            if (m_Transition) m_Transition->ID = edge.ID;
            return cut;
        }
    }
    AdvanceClips(timestep, rootTiming, false);
    return false;
}

void SkeletalGraphPlayback::EmitMarkers(unsigned state, double after, double through)
{
    if (!m_CaptureMarkers || m_MarkerOverflow) return;
    constexpr double epsilon = 1e-10;
    const auto& track = m_Graph->Markers[state];
    for (size_t i = 0; i < track.size(); ++i)
        if (track[i].Time > after + epsilon && track[i].Time <= through + epsilon)
        {
            if (m_MarkerHits.size() == 512)
            {
                m_MarkerOverflow = true;
                return;
            }
            m_MarkerHits.push_back({state, i});
        }
}

bool SkeletalGraphPlayback::NeedsFixedPose() const
{
    return m_Graph->FixedPose;
}

bool SkeletalGraphPlayback::SetModelReach(glm::vec3 target, glm::vec3 pole)
{
    const auto finite = [](glm::vec3 v){return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);};
    if (!m_Graph->ReachChain || !finite(target) || !finite(pole)) return false;
    m_ModelReach = ReachInputs{target,pole,1,{}};
    return true;
}

void SkeletalGraphPlayback::SolveReach(SkeletalLocalPose& pose, const ReachInputs& inputs)
{
    if (!m_Graph->Definition.Reach) return;
    if (!m_Graph->ReachChain)
    {
        m_ReachDiagnostics = {};
        m_ReachDiagnostics.Status = "Reach joints are missing or do not form a direct root/middle/end chain";
        return;
    }
    const auto& node = *m_Graph->Definition.Reach;
    auto resolved = inputs;
    // A wired model target bypasses entity lookup. A world-space fallback pole
    // still requires a valid world-to-rig transform.
    if (m_NodeTarget && m_NodePole) resolved = {*m_NodeTarget,*m_NodePole,1,{}};
    else if (m_NodeTarget) resolved.Target = *m_NodeTarget;
    if (m_NodePole) resolved.Pole = *m_NodePole;
    m_ReachDiagnostics = m_Clocks[m_Active]->ApplyReach(pose, node, m_ReachWeight.value_or(m_Graph->Poses ? float(m_NodeReachWeight) : node.Weight),
                                                       *m_Graph->ReachChain, m_ModelReach ? *m_ModelReach : resolved);
}

SkeletalGraphPlayback::LatchedInput SkeletalGraphPlayback::InspectInput(size_t index) const
{
    return {m_Values.at(index),m_LatchedTargets.empty() ? glm::vec3(0) : m_LatchedTargets[index],m_LatchedSources[index]};
}
void SkeletalGraphPlayback::MarkActorTest(std::string_view id)
{
    const auto it = m_Graph->ParameterIndices.find(id);
    if (it == m_Graph->ParameterIndices.end()) return;
    m_PendingSources[it->second] = InputSource::ActorTest;
    m_InputsDirty = true;
}
double SkeletalGraphPlayback::ParameterValue(std::string_view id) const
{
    const auto it = m_Graph->ParameterIndices.find(id);
    return it == m_Graph->ParameterIndices.end() ? 0 : m_Inputs[it->second];
}

SkeletalGraphPlayback::LinearEvaluation SkeletalGraphPlayback::InspectLinear(unsigned state) const
{
    LinearEvaluation result;
    const auto& blend = m_Graph->Definition.States.at(state).Blend;
    if (!blend) return result;
    const double value = Axis(state,0);
    double position = blend->Position;
    for (size_t i = 0; i < blend->Points.size(); ++i)
    {
        if (value <= position) break;
        const auto next = m_BlendClocks[state][i].Position;
        if (value < next)
        {
            result.Upper = i + 1;
            result.UpperWeight = float((value - position) / (next - position));
            break;
        }
        result.Lower = i + 1;
        position = next;
    }
    return result;
}

SkeletalGraphPlayback::BlendPair SkeletalGraphPlayback::SamplePair(unsigned state, double primaryTime)
{
    auto* primary = m_Clocks[state].get();
    const auto weights = InspectLinear(state);
    BlendPair pair{weights.Lower ? m_BlendClocks[state][weights.Lower-1].Clock.get() : primary,
        weights.Upper ? m_BlendClocks[state][weights.Upper-1].Clock.get() : nullptr, weights.UpperWeight};
    const double phase = primaryTime / primary->Info().Duration;
    if (pair.Lower != primary) pair.Lower->Seek(phase * pair.Lower->Info().Duration);
    if (pair.Upper) pair.Upper->Seek(phase * pair.Upper->Info().Duration);
    return pair;
}

SkeletalGraphPlayback::Sector SkeletalGraphPlayback::DirectionalSector(unsigned state) const
{
    const auto& blend = *m_Graph->Definition.States[state].Directional;
    const glm::dvec2 query(Axis(state,0),
                           Axis(state,1));
    for (size_t i = 0; i < blend.Points.size(); ++i)
    {
        const auto j = (i + 1) % blend.Points.size();
        const glm::dvec2 a = blend.Points[i].Position, b = blend.Points[j].Position;
        const double u = Cross(query, b), v = Cross(a, query);
        if (u < 0 || v < 0) continue;
        const double divisor = std::max(Cross(a,b), u + v);
        return {i, j, u / divisor, v / divisor};
    }
    throw std::logic_error("Validated directional fan has no enclosing sector");
}

std::optional<unsigned> SkeletalGraphPlayback::EvaluatedMotion(unsigned state) const
{
    if (state >= m_Clocks.size()) return {};
    if (m_Graph->Poses && m_SourceSlots[state] >= 0) return unsigned(m_SourceSlots[state]);
    if (state == m_Active || (m_Transition && state == m_Transition->To))
    {
        if (!m_Graph->Poses) return state;
        for (size_t i = 0; i < m_Graph->Poses->Root.Code.size(); ++i)
            if (m_Graph->Poses->Root.Code[i].Op == PoseOp::Machine && m_RootScope.Steps[i].Active) return state;
    }
    return {};
}

std::optional<SkeletalGraphPlayback::DirectionalEvaluation> SkeletalGraphPlayback::InspectDirectional(unsigned state) const
{
    const auto slot = EvaluatedMotion(state);
    if (!slot) return {};
    return InspectDirectional(NodeEvaluation{0,0,0,0,int(*slot)});
}
std::optional<SkeletalGraphPlayback::DirectionalEvaluation> SkeletalGraphPlayback::InspectDirectional(const NodeEvaluation& node) const
{
    if (node.Motion<0 || size_t(node.Motion)>=m_Clocks.size()) return {};
    const unsigned state = unsigned(node.Motion);
    const auto& blend = m_Graph->Definition.States[state].Directional;
    if (!blend) return {};
    const auto sector = DirectionalSector(state);
    const auto& a = blend->Points[sector.A];
    const auto& b = blend->Points[sector.B];
    return DirectionalEvaluation{a.ID, b.ID, std::max(0., 1. - sector.WeightA - sector.WeightB),
        sector.WeightA, sector.WeightB, m_Clocks[state]->Time() / m_Clocks[state]->Info().Duration,
        {float(Axis(state,0)),
         float(Axis(state,1))},
        a.Position * float(sector.WeightA) + b.Position * float(sector.WeightB)};
}

void SkeletalGraphPlayback::SeekSector(unsigned state, const Sector& sector, double primaryTime)
{
    const double phase = primaryTime / m_Clocks[state]->Info().Duration;
    for (size_t i : {sector.A, sector.B})
    {
        auto& clock = m_BlendClocks[state][i].Clock;
        clock->Seek(phase * clock->Info().Duration);
    }
}

PlanarMotion SkeletalGraphPlayback::AdvanceMotion(unsigned index, double timestep, bool rootTiming, bool marks)
{
    const auto& state = m_Graph->Definition.States[index];
    const double seconds = timestep * state.Rate * m_NodeRates[index];
    const double before = m_Clocks[index]->Time(), through = before + seconds;
    const double duration = m_Graph->Clips[index]->Info().Duration;
    if (m_CaptureMarkers && marks && std::isfinite(through) && !m_Graph->Markers[index].empty())
    {
        EmitMarkers(index, before, std::min(through, duration));
        if (state.Loop && through >= duration)
        {
            double remaining = through - duration;
            while (!m_MarkerOverflow)
            {
                EmitMarkers(index, -2e-10, std::min(remaining, duration));
                if (remaining < duration) break;
                remaining -= duration;
            }
        }
    }
    if (rootTiming && state.Directional)
    {
        const auto sector = DirectionalSector(index);
        SeekSector(index, sector, before);
        const auto center = m_Clocks[index]->AdvanceRoot(seconds);
        const double phase = m_Clocks[index]->Time() / duration;
        const double wraps = state.Loop ? std::floor(through / duration) : 0.;
        const auto outer = [&](size_t i) {
            auto& clock = m_BlendClocks[index][i].Clock;
            return clock->AdvanceRootTo(phase * clock->Info().Duration, wraps);
        };
        const auto a = outer(sector.A), b = outer(sector.B);
        const double neutral = std::max(0., 1. - sector.WeightA - sector.WeightB);
        return {neutral * center.Translation + sector.WeightA * a.Translation + sector.WeightB * b.Translation,
                neutral * center.Yaw + sector.WeightA * a.Yaw + sector.WeightB * b.Yaw};
    }
    if (rootTiming && state.Blend)
    {
        const auto pair = SamplePair(index, before);
        const auto move = [&](SkeletalPlayback* clock) {
            return clock->AdvanceRoot(seconds * clock->Info().Duration / duration);
        };
        auto delta = move(pair.Lower);
        if (pair.Upper)
        {
            const auto upper = move(pair.Upper);
            delta.Translation = glm::mix(delta.Translation, upper.Translation, double(pair.Weight));
            delta.Yaw = glm::mix(delta.Yaw, upper.Yaw, double(pair.Weight));
        }
        if (pair.Lower != m_Clocks[index].get()) m_Clocks[index]->Advance(seconds);
        return delta;
    }
    if (rootTiming) return m_Clocks[index]->AdvanceRoot(seconds);
    m_Clocks[index]->Advance(seconds);
    return {};
}

void SkeletalGraphPlayback::AdvanceClips(double timestep, bool rootTiming, bool entered)
{
    const unsigned owner = m_Transition ? m_Transition->To : m_Active;
    if (!entered) m_StateSeconds += timestep * m_Graph->Definition.States[owner].Rate;
    const auto advance = [&](unsigned index) -> PlanarMotion {
        if (m_Graph->Poses && !m_Graph->Poses->States[index].NativeState)
        {
            PlanarMotion delta;
            AdvanceScope(m_Graph->Poses->States[index],m_StateScopes[index],timestep,rootTiming,index == owner,delta);
            m_Clocks[index]->Advance(timestep * m_Graph->Definition.States[index].Rate);
            return delta;
        }
        return AdvanceMotion(index,timestep,rootTiming,index == owner);
    };
    m_RootDelta = advance(m_Active);
    if (m_Transition && !entered)
    {
        const auto edge = *m_Transition;
        const auto destination = advance(edge.To);
        m_Elapsed += timestep;
        const auto weight = std::min(1., m_Elapsed / edge.Fade);
        m_RootDelta = {glm::mix(m_RootDelta.Translation, destination.Translation, weight),
                       glm::mix(m_RootDelta.Yaw, destination.Yaw, weight)};
        if (weight >= 1)
        {
            m_Active = edge.To;
            m_Transition.reset();
        }
    }
}

SkeletalGraphPlayback::Evaluation SkeletalGraphPlayback::Inspect() const
{
    Evaluation value;
    value.Active = m_Active;
    value.SourceTime = m_Clocks[m_Active]->Time();
    value.Speed = m_Speed;
    value.Managed = m_Managed;
    value.CharacterDriven = m_CharacterDriven;
    value.Grounded = m_Grounded;
    if (m_Graph->Poses)
    {
        const auto& code = m_Graph->Poses->Root.Code;
        double greatest = 0;
        bool machine = false;
        for (size_t i = 0; i < code.size(); ++i)
        {
            const auto& op = code[i];
            const double gain = m_RootScope.Steps[i].Demand;
            if (op.Op == PoseOp::Machine && gain > 0) { machine = true; break; }
            if (gain > greatest && (op.Op == PoseOp::Player || op.Op == PoseOp::Linear || op.Op == PoseOp::Directional))
            {
                greatest = gain;
                value.Active = unsigned(op.Binding);
                value.SourceTime = m_Clocks[value.Active]->Time();
            }
        }
        if (!machine) return value;
        value.Active = m_Active;
        value.SourceTime = m_Clocks[m_Active]->Time();
    }
    value.MachineActive = m_Evaluated;
    if (m_Transition)
    {
        const auto edge = *m_Transition;
        value.Transitioning = true;
        value.TransitionID = edge.ID;
        value.Destination = edge.To;
        value.DestinationTime = m_Clocks[edge.To]->Time();
        value.Weight = float(m_Elapsed / edge.Fade);
    }
    return value;
}
const std::vector<glm::mat4> &SkeletalGraphPlayback::Sample()
{
    const auto value = Inspect();
    if (m_Graph->Poses || m_Graph->Definition.States[m_Active].HasBlend() || (value.Transitioning && m_Graph->Definition.States[value.Destination].HasBlend()))
    {
        CaptureLocalPose(m_BlendPoses[2]);
        return SampleLocalPose(*m_BlendPoses[2], nullptr, 1);
    }
    return value.Transitioning ? m_Clocks[m_Active]->SampleBlend(*m_Clocks[value.Destination], value.Weight) :
        m_Clocks[m_Active]->Sample();
}
void SkeletalGraphPlayback::CaptureLocalPose(std::shared_ptr<SkeletalLocalPose>& snapshot)
{
    if (m_Graph->Poses) return CaptureScope(m_Graph->Poses->Root,m_RootScope,snapshot);
    CaptureMachine(snapshot);
}
void SkeletalGraphPlayback::CaptureMachine(std::shared_ptr<SkeletalLocalPose>& snapshot)
{
    const auto value = Inspect();
    const bool composed = m_Graph->Poses && (!m_Graph->Poses->States[m_Active].NativeState ||
        (value.Transitioning && !m_Graph->Poses->States[value.Destination].NativeState));
    if (composed || m_Graph->Definition.States[m_Active].HasBlend() || (value.Transitioning && m_Graph->Definition.States[value.Destination].HasBlend()))
    {
        if (!value.Transitioning) return CaptureState(m_Active, snapshot);
        CaptureState(m_Active, m_BlendPoses[0]);
        CaptureState(value.Destination, m_BlendPoses[1]);
        m_Clocks[m_Active]->BlendSnapshots(*m_BlendPoses[0], *m_BlendPoses[1], value.Weight, snapshot);
        return;
    }
    auto* destination = value.Transitioning ? m_Clocks[value.Destination].get() : nullptr;
    m_Clocks[m_Active]->CaptureLocalPose(snapshot, destination, value.Weight);
}

void SkeletalGraphPlayback::CaptureState(unsigned state, std::shared_ptr<SkeletalLocalPose>& pose)
{
    if (m_Graph->Poses && !m_Graph->Poses->States[state].NativeState)
        return CaptureScope(m_Graph->Poses->States[state],m_StateScopes[state],pose);
    CaptureMotion(state,pose);
}
void SkeletalGraphPlayback::CaptureMotion(unsigned state, std::shared_ptr<SkeletalLocalPose>& pose)
{
    if (m_Graph->Definition.States[state].Directional)
    {
        const auto sector = DirectionalSector(state);
        const double radial = sector.WeightA + sector.WeightB;
        if (radial == 0) return m_Clocks[state]->CaptureLocalPose(pose, nullptr, 0);
        SeekSector(state, sector, m_Clocks[state]->Time());
        auto& a = m_BlendClocks[state][sector.A].Clock;
        auto& b = m_BlendClocks[state][sector.B].Clock;
        if (radial >= 1) return a->CaptureLocalPose(pose, b.get(), float(sector.WeightB / radial));
        a->CaptureLocalPose(m_OuterPose, b.get(), float(sector.WeightB / radial));
        m_Clocks[state]->CaptureLocalPose(m_CenterPose, nullptr, 0);
        m_Clocks[state]->BlendSnapshots(*m_CenterPose, *m_OuterPose, float(radial), pose);
        return;
    }
    const auto pair = SamplePair(state, m_Clocks[state]->Time());
    pair.Lower->CaptureLocalPose(pose, pair.Upper, pair.Weight);
}

const std::vector<glm::mat4>& SkeletalGraphPlayback::SampleLocalPose(const SkeletalLocalPose& current,
                                                                    const SkeletalLocalPose* previous, float alpha)
{
    return m_Clocks[m_Active]->SampleLocalPose(current, previous, alpha);
}

}
