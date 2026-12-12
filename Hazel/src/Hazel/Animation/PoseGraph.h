#pragma once

#include <array>
#include <map>
#include <string>
#include <vector>
#include <cstdint>

namespace Hazel
{
struct SkeletalGraph;
enum class PoseOp { Output, Player, Input, Constant, Blend, Linear, Directional, Machine, Conditional, Reach, Feet };
inline bool IsPostContact(PoseOp op) { return op == PoseOp::Reach || op == PoseOp::Feet; }
enum class PoseType { Boolean, Float, Integer, Trigger, Target, Pose };

struct PosePort
{
    const char* Key;
    PoseType Type;
    double Default = 0;
};
struct PoseNode
{
    std::string ID;
    PoseOp Op = PoseOp::Output;
    // A clip/blend source or named input. State-machine membership is owned by its state table.
    std::string Binding;
    PoseType ValueType = PoseType::Float;
    std::map<std::string, double> Defaults;
};
struct PoseWire
{
    std::string ID, Source, Destination, Port;
};
struct PoseSubgraph
{
    std::vector<PoseNode> Nodes;
    std::vector<PoseWire> Wires;
};
struct PoseGraph
{
    PoseSubgraph Root;
    std::map<std::string, PoseSubgraph> States;
};
const char* PoseOpName(PoseOp op);
const char* PoseTypeName(PoseType type);
const std::vector<PosePort>& PoseInputs(PoseOp op);
PoseType PoseOutput(const PoseNode& node);
PoseSubgraph EmptyPoseSubgraph();
PoseGraph MigratePoseGraph(const SkeletalGraph& graph);

// An instruction indexes earlier producers. A negative operand selects the pin's inline value.
struct PoseInstruction
{
    PoseOp Op;
    unsigned Node;
    int Binding = -1;
    int Motion = -1;
    int Buffer = -1;
    std::array<int, 4> Sources{{-1,-1,-1,-1}};
    std::array<double, 4> Defaults{};
};
struct PoseProgram
{
    std::vector<PoseInstruction> Code;
    unsigned BufferCount = 0;
    bool NativeState = false;
};
struct CompiledPoseGraph
{
    PoseProgram Root;
    std::vector<PoseProgram> States;
};
CompiledPoseGraph CompilePoseTopology(const SkeletalGraph& graph);
}
