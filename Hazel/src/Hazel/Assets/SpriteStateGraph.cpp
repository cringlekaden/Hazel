#include "hzpch.h"
#include "SpriteStateGraph.h"
#include "Hazel/Core/DocumentSchema.h"
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Core/UUID.h"
#include "Hazel/Project/Project.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace Hazel
{
namespace
{
bool NameValid(const std::string& name)
{
    return !name.empty() && name.size() <= 80 && name.find_first_not_of(' ') != std::string::npos &&
           std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

SpriteID ReadID(const YAML::Node& node)
{
    return node.IsNull() ? 0 : ParseSpriteID(node.as<std::string>());
}

void WriteID(YAML::Emitter& out, SpriteID id)
{
    if (id) out << YAML::DoubleQuoted << SpriteIDText(id);
    else out << YAML::Null;
}

glm::vec2 Point(const YAML::Node& node)
{
    if (!node.IsSequence() || node.size() != 2)
        throw std::runtime_error("Graph layout point needs two coordinates");
    const glm::vec2 point{node[0].as<float>(), node[1].as<float>()};
    if (!std::isfinite(point.x) || !std::isfinite(point.y) ||
        std::abs(point.x) > 100000 || std::abs(point.y) > 100000)
        throw std::runtime_error("Graph layout coordinates are outside the canvas");
    return point;
}

void WritePoint(YAML::Emitter& out, glm::vec2 point)
{
    out << YAML::Flow << YAML::BeginSeq << point.x << point.y << YAML::EndSeq;
}
}

std::filesystem::path SpriteGraphReference(const std::filesystem::path& input)
{
    const auto path = Project::NormalizeAssetPath(input);
    const auto text = path.generic_u8string();
    if (path.has_root_path() || path.extension() != ".hsgraph" ||
        text.find_first_of(":\r\n") != std::string::npos || text.find('\0') != std::string::npos)
        throw std::runtime_error("Use a project-relative .hsgraph asset path");
    for (const auto& part : path)
        if (part == "..") throw std::runtime_error("Graph reference escapes the asset root");
    return path.lexically_normal();
}

const SpriteGraphState* SpriteStateGraph::Find(SpriteID id) const
{
    for (const auto& state : States)
        if (state.ID == id && id) return &state;
    return nullptr;
}

std::vector<SpriteGraphIssue> SpriteStateGraph::Diagnose() const
{
    std::vector<SpriteGraphIssue> issues;
    if (!NameValid(Parameter)) issues.push_back({EntryNode, "Give the Boolean parameter a name (1–80 bytes)."});
    if (!Find(Entry)) issues.push_back({EntryNode, "Connect Entry to a clip state."});
    if (States.size() > 2) issues.push_back({EntryNode, "Delete extra states. This graph supports two clip states."});
    std::set<SpriteID> ids;
    std::set<SpriteID> outgoing;
    for (const auto& state : States)
    {
        if (!state.ID || !ids.insert(state.ID).second)
            issues.push_back({state.ID, "Duplicate or reserved state ID. Replace this state."});
        if (!NameValid(state.Name)) issues.push_back({state.ID, "Give this state a name (1–80 bytes)."});
        if (!state.Clip.Clip) issues.push_back({state.ID, "Choose a sprite clip for this state."});
    }
    for (const auto& edge : Transitions)
    {
        if (!edge.ID || !ids.insert(edge.ID).second)
            issues.push_back({edge.ID, "Duplicate or reserved transition ID. Replace this transition."});
        if (!Find(edge.From) || !Find(edge.To) || edge.From == edge.To)
            issues.push_back({edge.ID, "Delete this link and connect two distinct clip states."});
        if (!outgoing.insert(edge.From).second)
            issues.push_back({edge.ID, "Ambiguous transition. Delete the extra outgoing link."});
        if (edge.From != Entry)
            issues.push_back({edge.ID, "Connect the transition from the Entry clip state."});
    }
    if (Transitions.size() > 1)
        issues.push_back({Transitions.back().ID, "Delete extra transitions. This graph supports one Boolean link."});
    return issues;
}

void SpriteStateGraph::Validate() const
{
    const auto issues = Diagnose();
    if (!issues.empty()) throw std::runtime_error(issues.front().Message);
}

SpriteID SpriteStateGraph::NewID() const
{
    SpriteID id;
    do { id = UUID(); }
    while (!id || Find(id) || std::any_of(Transitions.begin(), Transitions.end(),
                                         [id](const auto& edge) { return edge.ID == id; }));
    return id;
}

SpriteStateGraph ReadSpriteGraphText(const std::string& text, SpriteGraphLayout* layout)
{
    const auto doc = YAML::Load(text);
    const auto version = doc["SpriteStateGraph"].as<unsigned>();
    if (version != SpriteStateGraph::Version)
        throw UnsupportedSpriteGraph("Sprite graph version " + std::to_string(version) +
                                     " requires a compatible editor. Save a recovery copy to preserve the original.");
    DocumentSchema::Structure(doc);
    DocumentSchema::Keys(doc, {"SpriteStateGraph", "Evaluation", "Layout"}, "Sprite graph");
    const auto evaluation = doc["Evaluation"];
    DocumentSchema::Keys(evaluation, {"Entry", "Boolean", "States", "Transitions"}, "Evaluation");
    const auto states = evaluation["States"];
    const auto transitions = evaluation["Transitions"];
    if (!states.IsSequence() || !transitions.IsSequence() || states.size() > 32 || transitions.size() > 32)
        throw std::runtime_error("Graph states and transitions must be bounded lists");

    SpriteStateGraph graph;
    graph.Entry = ReadID(evaluation["Entry"]);
    graph.Parameter = evaluation["Boolean"].as<std::string>();
    for (auto state : states)
    {
        DocumentSchema::Keys(state, {"ID", "Name", "Clip"}, "Clip state");
        graph.States.push_back({ReadID(state["ID"]), state["Name"].as<std::string>(),
                                ReadAnimationReference(state["Clip"])});
    }
    for (auto link : transitions)
    {
        DocumentSchema::Keys(link, {"ID", "From", "To", "Equals"}, "Transition");
        graph.Transitions.push_back({ReadID(link["ID"]), ReadID(link["From"]), ReadID(link["To"]),
                                     link["Equals"].as<bool>()});
    }
    if (layout)
    {
        SpriteGraphLayout result;
        if (const auto authored = doc["Layout"])
        {
            DocumentSchema::Keys(authored, {"Pan", "Zoom", "Positions"}, "Graph layout");
            result.Pan = Point(authored["Pan"]);
            result.Zoom = authored["Zoom"].as<float>();
            if (!std::isfinite(result.Zoom) || result.Zoom < .25f || result.Zoom > 2)
                throw std::runtime_error("Graph zoom must be between 0.25 and 2");
            const auto positions = authored["Positions"];
            if (!positions.IsSequence() || positions.size() > 33)
                throw std::runtime_error("Graph layout positions must be a bounded list");
            std::set<SpriteID> seen;
            for (auto entry : positions)
            {
                DocumentSchema::Keys(entry, {"ID", "At"}, "Node position");
                const auto id = ReadID(entry["ID"]);
                if (!seen.insert(id).second) throw std::runtime_error("Duplicate graph node position");
                if (!id || graph.Find(id)) result.Positions[id] = Point(entry["At"]);
            }
        }
        *layout = std::move(result);
    }
    return graph;
}

SpriteStateGraph ReadSpriteGraph(const std::filesystem::path& root, const std::filesystem::path& reference)
{
    return ReadSpriteGraphText(FileDocument::Read(Project::ResolveOwnedAsset(root, SpriteGraphReference(reference))));
}

std::string WriteSpriteGraphText(const SpriteStateGraph& graph, const SpriteGraphLayout& layout)
{
    YAML::Emitter out;
    out << YAML::BeginMap << YAML::Key << "SpriteStateGraph" << YAML::Value << SpriteStateGraph::Version
        << YAML::Key << "Evaluation" << YAML::Value << YAML::BeginMap << YAML::Key << "Entry" << YAML::Value;
    WriteID(out, graph.Entry);
    out << YAML::Key << "Boolean" << YAML::Value << graph.Parameter
        << YAML::Key << "States" << YAML::Value << YAML::BeginSeq;
    for (const auto& state : graph.States)
    {
        out << YAML::BeginMap << YAML::Key << "ID" << YAML::Value;
        WriteID(out, state.ID);
        out << YAML::Key << "Name" << YAML::Value << state.Name << YAML::Key << "Clip" << YAML::Value;
        if (state.Clip.Clip) WriteAnimationReference(out, state.Clip);
        else out << YAML::Null;
        out << YAML::EndMap;
    }
    out << YAML::EndSeq << YAML::Key << "Transitions" << YAML::Value << YAML::BeginSeq;
    for (const auto& edge : graph.Transitions)
    {
        out << YAML::BeginMap << YAML::Key << "ID" << YAML::Value;
        WriteID(out, edge.ID);
        out << YAML::Key << "From" << YAML::Value;
        WriteID(out, edge.From);
        out << YAML::Key << "To" << YAML::Value;
        WriteID(out, edge.To);
        out << YAML::Key << "Equals" << YAML::Value << edge.Equals << YAML::EndMap;
    }
    out << YAML::EndSeq << YAML::EndMap << YAML::Key << "Layout" << YAML::Value << YAML::BeginMap
        << YAML::Key << "Pan" << YAML::Value;
    WritePoint(out, layout.Pan);
    out << YAML::Key << "Zoom" << YAML::Value << layout.Zoom << YAML::Key << "Positions" << YAML::Value << YAML::BeginSeq;
    for (const auto& [id, position] : layout.Positions)
    {
        out << YAML::BeginMap << YAML::Key << "ID" << YAML::Value;
        WriteID(out, id);
        out << YAML::Key << "At" << YAML::Value;
        WritePoint(out, position);
        out << YAML::EndMap;
    }
    out << YAML::EndSeq << YAML::EndMap << YAML::EndMap;
    if (!out.good()) throw std::runtime_error(out.GetLastError());
    FileDocument::Admit(out.size() + 1); // Includes the final newline.
    return std::string(out.c_str()) + '\n';
}

void SpriteGraphInstance::Reset(const SpriteStateGraph& graph, SpritePlayback& playback, bool run)
{
    Active = graph.Entry;
    Value = false;
    Running = run;
    playback.Reset(run);
}

bool SpriteGraphInstance::SetBool(const SpriteStateGraph& graph, const std::string& parameter, bool value)
{
    if (parameter != graph.Parameter) return false;
    Value = value;
    return true;
}

bool SpriteGraphInstance::Advance(const SpriteStateGraph& graph, const SpriteClip& clip,
                                  SpritePlayback& playback, double timestep, double speed)
{
    if (!Running) return false;
    for (const auto& edge : graph.Transitions)
        if (edge.From == Active && edge.Equals == Value)
        {
            Active = edge.To;
            playback.Reset(true);
            return true;
        }
    playback.Advance(clip, timestep, speed);
    return false;
}
}
