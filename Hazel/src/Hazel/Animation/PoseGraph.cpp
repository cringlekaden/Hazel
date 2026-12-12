#include "hzpch.h"
#include "PoseGraph.h"
#include "SkeletalGraph.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <stdexcept>

namespace Hazel
{
const char* PoseOpName(PoseOp op)
{
    constexpr const char* names[]{"Output Pose","Animation Player","Input","Constant","Blend Two Poses","Blend Space 1D",
                                  "Blend Space 2D","State Machine","Conditional Blend","Two-Bone IK","Foot Placement"};
    return names[static_cast<unsigned>(op)];
}

const char* PoseTypeName(PoseType type)
{
    constexpr const char* names[]{"Boolean","Float","Integer","Trigger","Target","Pose"};
    return names[static_cast<unsigned>(type)];
}

const std::vector<PosePort>& PoseInputs(PoseOp op)
{
    static const std::array<std::vector<PosePort>,11> schema{{
        {{"Pose",PoseType::Pose}},
        {{"Rate",PoseType::Float,1}},
        {}, {},
        {{"A",PoseType::Pose},{"B",PoseType::Pose},{"Weight",PoseType::Float,.5}},
        {{"X",PoseType::Float}},
        {{"X",PoseType::Float},{"Y",PoseType::Float}},
        {},
        {{"False",PoseType::Pose},{"True",PoseType::Pose},{"Condition",PoseType::Boolean}},
        {{"Pose",PoseType::Pose},{"Weight",PoseType::Float,1},{"Target",PoseType::Target},{"Pole",PoseType::Target}},
        {{"Pose",PoseType::Pose},{"Weight",PoseType::Float,1}}
    }};
    return schema.at(static_cast<size_t>(op));
}

PoseType PoseOutput(const PoseNode& node)
{
    return node.Op == PoseOp::Input || node.Op == PoseOp::Constant ? node.ValueType : PoseType::Pose;
}
PoseSubgraph EmptyPoseSubgraph()
{
    return {{{"output",PoseOp::Output,{},PoseType::Pose,{}}},{}};
}

PoseGraph MigratePoseGraph(const SkeletalGraph& graph)
{
    PoseGraph result;
    result.Root = EmptyPoseSubgraph();
    result.Root.Nodes.push_back({"machine",PoseOp::Machine,{},PoseType::Pose,{}});
    if (graph.Reach)
    {
        result.Root.Nodes.push_back({"reach",PoseOp::Reach,{},PoseType::Pose,{{"Weight",graph.Reach->Weight}}});
        result.Root.Wires.push_back({"machine-reach","machine","reach","Pose"});
    }
    result.Root.Wires.push_back({"final",graph.Reach ? "reach" : "machine","output","Pose"});
    for (const auto& state : graph.States)
    {
        auto& body = result.States[state.ID];
        body = EmptyPoseSubgraph();
        const auto op = state.Directional ? PoseOp::Directional : state.Blend ? PoseOp::Linear : PoseOp::Player;
        body.Nodes.push_back({"motion",op,state.ID,PoseType::Pose,{}});
        body.Wires.push_back({"final","motion","output","Pose"});
        auto axis = [&](const std::string& parameter, const char* port) {
            if (parameter.empty()) return;
            const std::string id = std::string("axis-")+port;
            body.Nodes.push_back({id,PoseOp::Input,parameter,PoseType::Float,{}});
            body.Wires.push_back({id,id,"motion",port});
        };
        if (state.Directional) { axis(state.Directional->ParameterX,"X"); axis(state.Directional->ParameterY,"Y"); }
        if (state.Blend) axis(state.Blend->Parameter,"X");
    }
    return result;
}

namespace
{
void Require(bool valid, const std::string& context, const std::string& message)
{
    if (!valid) throw std::runtime_error(context + ": " + message);
}
PoseProgram CompileScope(const SkeletalGraph& graph, const PoseSubgraph& scope, const std::string& context, bool root)
{
    Require(!scope.Nodes.empty() && scope.Nodes.size() <= 512 && scope.Wires.size() <= 2048, context,"Invalid node or wire count");
    std::map<std::string, unsigned> ids;
    int sink = -1;
    std::vector<PoseInstruction> draft;
    std::vector<std::vector<PosePort>> pins;
    for (unsigned i = 0; i < scope.Nodes.size(); ++i)
    {
        const auto& n = scope.Nodes[i];
        Require(!n.ID.empty() && ids.emplace(n.ID,i).second, context,"Duplicate or empty node " + n.ID);
        if (n.Op == PoseOp::Output)
        {
            Require(sink < 0,context,"Only one Output Pose is allowed");
            sink = int(i);
        }
        Require(root || (n.Op != PoseOp::Machine && !IsPostContact(n.Op)),context,"Nested machines and pre-contact IK are unsupported");
        auto& ins = draft.emplace_back();
        ins.Op = n.Op;
        ins.Node = i;
        auto& ports = pins.emplace_back(PoseInputs(n.Op));
        for (size_t j = 0; j < ports.size(); ++j) ins.Defaults[j] = ports[j].Default;
        for (const auto& item : n.Defaults)
        {
            const auto& key = item.first;
            const double value = item.second;
            const auto p = std::find_if(ports.begin(),ports.end(),[&](const auto& port){return key == port.Key;});
            Require(std::isfinite(value),context,"Nonfinite value on "+n.ID);
            if (n.Op == PoseOp::Constant && key == "Value")
            {
                Require(n.ValueType != PoseType::Boolean || value == 0 || value == 1,context,"Invalid Boolean constant");
                Require(n.ValueType != PoseType::Integer || (std::floor(value) == value && value >= INT32_MIN && value <= INT32_MAX),
                        context,"Invalid integer constant");
                ins.Defaults[0] = value;
                continue;
            }
            Require(p != ports.end() && p->Type != PoseType::Pose && p->Type != PoseType::Target,context,"Unknown inline value "+n.ID+" / "+key);
            Require(p->Type != PoseType::Boolean || value == 0 || value == 1,context,"Invalid Boolean default");
            ins.Defaults[size_t(p-ports.begin())] = value;
        }
        if (n.Op == PoseOp::Input)
        {
            auto p = std::find_if(graph.Parameters.begin(),graph.Parameters.end(),[&](const auto& item){return item.ID == n.Binding;});
            Require(p != graph.Parameters.end() && int(p->Type) == int(n.ValueType),context,"Unknown input or mismatched type: "+n.Binding);
            ins.Binding = int(p-graph.Parameters.begin());
        }
        if (n.Op == PoseOp::Constant)
            Require(n.ValueType == PoseType::Float || n.ValueType == PoseType::Boolean || n.ValueType == PoseType::Integer,context,"Unsupported constant type");
        if (n.Op == PoseOp::Player || n.Op == PoseOp::Linear || n.Op == PoseOp::Directional)
        {
            const auto s = std::find_if(graph.States.begin(),graph.States.end(),[&](const auto& item){return item.ID == n.Binding;});
            Require(s != graph.States.end(),context,"Missing motion on "+n.ID);
            Require((n.Op == PoseOp::Linear) == bool(s->Blend) && (n.Op == PoseOp::Directional) == bool(s->Directional),
                    context,"Motion and player type disagree on "+n.ID);
            ins.Motion = ins.Binding = int(s-graph.States.begin());
        }
        if (n.Op == PoseOp::Reach) Require(bool(graph.Reach),context,"Choose an IK chain");
    }
    Require(sink >= 0,context,"Missing Output Pose");
    std::set<std::string> wires;
    for (const auto& wire : scope.Wires)
    {
        Require(!wire.ID.empty() && wires.insert(wire.ID).second,context,"Duplicate or empty connection ID");
        const auto a = ids.find(wire.Source), b = ids.find(wire.Destination);
        Require(a != ids.end() && b != ids.end(),context,"Missing connection endpoint: "+wire.ID);
        const auto& from = scope.Nodes[a->second];
        const auto& ports = pins[b->second];
        auto p = std::find_if(ports.begin(),ports.end(),[&](const auto& port){return port.Key == wire.Port;});
        Require(from.Op != PoseOp::Output && p != ports.end() && p->Type == PoseOutput(from),context,"Incompatible connection "+wire.ID);
        Require(!IsPostContact(from.Op) || int(b->second) == sink || IsPostContact(scope.Nodes[b->second].Op),
                context,"Post-contact operations must form the final pose chain");
        auto& slot = draft[b->second].Sources[size_t(p-ports.begin())];
        Require(slot < 0,context,"Input already connected: "+wire.Port);
        slot = int(a->second);
    }
    PoseProgram program;
    std::vector<int> order(draft.size(),-1);
    std::vector<bool> visiting(draft.size());
    std::function<int(unsigned,bool)> visit = [&](unsigned i,bool reachable) {
        if (order[i] >= 0) return order[i];
        Require(!visiting[i],context,"Cycle at "+scope.Nodes[i].ID);
        visiting[i] = true;
        auto ins = draft[i];
        for (size_t j = 0; j < pins[i].size(); ++j)
        {
            if (ins.Sources[j] >= 0) ins.Sources[j] = visit(unsigned(ins.Sources[j]),reachable);
            else Require(!reachable || pins[i][j].Type != PoseType::Pose,context,"Connect "+scope.Nodes[i].ID+" / "+pins[i][j].Key);
        }
        visiting[i] = false;
        order[i] = int(program.Code.size());
        if (reachable) program.Code.push_back(ins);
        return order[i];
    };
    visit(unsigned(sink),true);
    for (unsigned i = 0; i < draft.size(); ++i) visit(i,false);
    for (auto op : {PoseOp::Feet, PoseOp::Reach})
        Require(std::count_if(program.Code.begin(),program.Code.end(),[op](const auto& i){return i.Op==op;}) <= 1,
                context,"One Foot Placement and one hand IK are supported per final chain");
    // Keep a producer alive through its final consumer, including fan-out. Value
    // nodes use scalars and the final post-contact IK forwards its incoming storage.
    std::vector<unsigned> lastUse(program.Code.size());
    for (unsigned i=0;i<program.Code.size();++i)
        for (int source : program.Code[i].Sources)
            if (source>=0) lastUse[unsigned(source)] = i;
    for (size_t i=program.Code.size();i-- > 0;)
        if (IsPostContact(program.Code[i].Op))
            lastUse[unsigned(program.Code[i].Sources[0])] = std::max(lastUse[unsigned(program.Code[i].Sources[0])],lastUse[i]);
    std::vector<unsigned> occupiedThrough;
    for (unsigned i=0;i<program.Code.size();++i)
    {
        auto& op = program.Code[i];
        if (IsPostContact(op.Op)) { op.Buffer = program.Code[size_t(op.Sources[0])].Buffer; continue; }
        if (op.Op==PoseOp::Output || op.Op==PoseOp::Constant || op.Op==PoseOp::Input) continue;
        auto slot = std::find_if(occupiedThrough.begin(),occupiedThrough.end(),[&](unsigned end){return end<i;});
        op.Buffer = int(slot-occupiedThrough.begin());
        if (slot==occupiedThrough.end()) occupiedThrough.push_back(lastUse[i]);
        else *slot=lastUse[i];
    }
    program.BufferCount = unsigned(occupiedThrough.size());
    return program;
}
}

CompiledPoseGraph CompilePoseTopology(const SkeletalGraph& graph)
{
    CompiledPoseGraph result;
    const auto& document = graph.Poses.value();
    result.Root = CompileScope(graph,document.Root,"Animation graph",true);
    const bool machine = std::any_of(result.Root.Code.begin(),result.Root.Code.end(),[](const auto& op){return op.Op == PoseOp::Machine;});
    if (machine) Require(std::count_if(result.Root.Code.begin(),result.Root.Code.end(),[](const auto& op){return op.Op == PoseOp::Machine;}) == 1,
                         "Animation graph","Each state table owns one running machine");
    std::set<std::string> stateIDs;
    for (const auto& state : graph.States)
    {
        stateIDs.insert(state.ID);
        const auto body = document.States.find(state.ID);

        result.States.push_back(body == document.States.end() ? PoseProgram{} : CompileScope(graph,body->second,state.Name,false));
    }
    if (machine)
    {
        Require(graph.Entry < graph.States.size() && document.States.count(graph.States[graph.Entry].ID),
                "State machine","Choose an entry state");
        for (const auto& t : graph.Transitions)
            Require(document.States.count(graph.States.at(t.From).ID) && document.States.count(graph.States.at(t.To).ID),
                    "State machine","Transition outside the machine: "+t.ID);
    }
    for (const auto& item : document.States) Require(stateIDs.count(item.first),"Animation graph","Unknown state subgraph "+item.first);
    return result;
}
}

namespace Hazel
{
double SkeletalGraphPlayback::Axis(unsigned state, unsigned axis) const
{
    const int parameter = m_Graph->AxisParameters[state][axis];
    return parameter < 0 ? m_NodeAxes[state][axis] : m_Values[size_t(parameter)];
}

bool SkeletalGraphPlayback::AdvanceScope(const PoseProgram& program, ScopeInstance& instance, double dt,
                                        bool rootTiming, bool markers, PlanarMotion& delta)
{
    if (program.Code.empty()) return false;
    auto& steps = instance.Steps;
    const auto input = [&](const PoseInstruction& op, unsigned pin) {
        return op.Sources[pin] < 0 ? op.Defaults[pin] : steps[size_t(op.Sources[pin])].Value;
    };
    for (size_t i = 0; i < steps.size(); ++i)
    {
        const auto& op = program.Code[i];
        auto& step = steps[i];
        step.Demand = 0;
        if (op.Op == PoseOp::Input)
        {
            step.Value = m_Values[size_t(op.Binding)];
            if (!m_LatchedTargets.empty()) step.Target = m_LatchedTargets[size_t(op.Binding)];
        }
        if (op.Op == PoseOp::Constant) step.Value = op.Defaults[0];
        if (op.Op == PoseOp::Blend || op.Op == PoseOp::Conditional)
            step.Mix = std::clamp(input(op,2),0.,1.);
    }
    steps.back().Demand = 1.;
    for (size_t i = steps.size(); i-- > 0;)
    {
        const auto& op = program.Code[i];
        for (unsigned pin = 0; pin < op.Sources.size(); ++pin)
        {
            if (op.Sources[pin] < 0) continue;
            double gain = 1.;
            if (op.Op == PoseOp::Blend || op.Op == PoseOp::Conditional)
                gain = pin == 0 ? 1.-steps[i].Mix : pin == 1 ? steps[i].Mix : 1.;
            auto& source = steps[size_t(op.Sources[pin])];
            source.Demand = std::min(1., source.Demand + steps[i].Demand * gain);
        }
    }
    size_t markerOwner = steps.size();
    double maxWeight = 0;
    for (size_t i = 0; i < steps.size(); ++i)
    {
        const auto op = program.Code[i].Op;
        if ((op == PoseOp::Machine || op == PoseOp::Player || op == PoseOp::Directional || op == PoseOp::Linear) &&
            steps[i].Demand > maxWeight) { maxWeight = steps[i].Demand; markerOwner = i; }
    }
    bool cut = false;
    for (size_t i = 0; i < steps.size(); ++i)
    {
        auto& step = steps[i];
        const bool wasActive = step.Active;
        step.Active = step.Demand > 0;
        if (!step.Active) continue;
        const auto& op = program.Code[i];
        switch (op.Op)
        {
            case PoseOp::Player: case PoseOp::Linear: case PoseOp::Directional:
            {
                const auto index = unsigned(op.Binding);
                m_SourceSlots[size_t(op.Motion)] = op.Binding;
                auto& clock = *m_Clocks[index];
                const auto& state = m_Graph->Definition.States[index];
                if (!wasActive) clock.Seek(state.Start);
                const bool emit = markers && markerOwner == i;
                if (!wasActive) step.EntryPending = true;
                if (dt > 0 && std::exchange(step.EntryPending,false) && emit)
                    EmitMarkers(index,state.Start-2e-10,state.Start);
                m_NodeRates[index] = op.Op == PoseOp::Player ? std::clamp(input(op,0),0.,16.) : 1.;
                if (op.Op != PoseOp::Player)
                    m_NodeAxes[index] = {{input(op,0),input(op,1)}};
                step.Root = dt > 0 ? AdvanceMotion(index,dt,rootTiming,emit) : PlanarMotion{};
                break;
            }
            case PoseOp::Machine:
            {
                const bool oldCapture = m_CaptureMarkers;
                m_CaptureMarkers = markers && markerOwner == i;
                if (dt > 0) cut |= AdvanceMachine(dt,rootTiming);
                else if (!m_Graph->Poses->States[m_Active].NativeState)
                {
                    PlanarMotion initial;
                    AdvanceScope(m_Graph->Poses->States[m_Active],m_StateScopes[m_Active],0,false,false,initial);
                }
                step.Root = m_RootDelta;
                m_CaptureMarkers = oldCapture;
                break;
            }
            case PoseOp::Blend: case PoseOp::Conditional:
            {
                const auto& a = steps[size_t(op.Sources[0])].Root;
                const auto& b = steps[size_t(op.Sources[1])].Root;
                step.Root = {glm::mix(a.Translation,b.Translation,step.Mix),glm::mix(a.Yaw,b.Yaw,step.Mix)};
                break;
            }
            case PoseOp::Feet:
                m_FeetWeight = float(std::clamp(input(op,1),0.,1.));
                step.Root = steps[size_t(op.Sources[0])].Root;
                break;
            case PoseOp::Reach:
                m_NodeReachWeight = std::clamp(input(op,1),0.,1.);
                if (op.Sources[2] >= 0) m_NodeTarget = steps[size_t(op.Sources[2])].Target;
                if (op.Sources[3] >= 0) m_NodePole = steps[size_t(op.Sources[3])].Target;
                [[fallthrough]];
            case PoseOp::Output: step.Root = steps[size_t(op.Sources[0])].Root; break;
            default: break;
        }
    }
    delta = steps.back().Root;
    return cut;
}

void SkeletalGraphPlayback::CaptureScope(const PoseProgram& program, ScopeInstance& instance,
                                         std::shared_ptr<SkeletalLocalPose>& result)
{
    auto& steps = instance.Steps;
    // Pass-through nodes keep their producer's buffer. A completed scene snapshot
    // owns separate storage since it can survive the next advance and capture.
    auto source = [&](const PoseInstruction& op,int pin) -> const SkeletalLocalPose& {
        return *instance.Buffers[size_t(program.Code[size_t(op.Sources[pin])].Buffer)];
    };
    for (size_t i = 0; i < steps.size(); ++i)
    {
        auto& step = steps[i];
        if (!step.Active) continue;
        const auto& op = program.Code[i];
        switch (op.Op)
        {
            case PoseOp::Player: case PoseOp::Linear: case PoseOp::Directional:
                CaptureMotion(unsigned(op.Binding),instance.Buffers[size_t(op.Buffer)]);
                break;
            case PoseOp::Machine: CaptureMachine(instance.Buffers[size_t(op.Buffer)]); break;
            case PoseOp::Blend: case PoseOp::Conditional:
                if (step.Mix == 0 || step.Mix == 1)
                    SkeletalPlayback::CopySnapshot(source(op,step.Mix == 0 ? 0 : 1),instance.Buffers[size_t(op.Buffer)]);
                else m_Clocks.front()->BlendSnapshots(source(op,0),source(op,1),float(step.Mix),instance.Buffers[size_t(op.Buffer)]);
                break;
            case PoseOp::Feet: case PoseOp::Reach: break;
            case PoseOp::Output: SkeletalPlayback::CopySnapshot(source(op,0),result); break;
            default: break;
        }
    }
}

std::optional<SkeletalGraphPlayback::NodeEvaluation> SkeletalGraphPlayback::InspectNode(const std::string& scope,
                                                                                        const std::string& id) const
{
    if (!m_Graph->Poses) return {};
    const auto& graph = *m_Graph->Definition.Poses;
    const PoseSubgraph* body = &graph.Root;
    const PoseProgram* program = &m_Graph->Poses->Root;
    const ScopeInstance* instance = &m_RootScope;
    size_t stateIndex = 0;
    if (!scope.empty())
    {
        const auto it = graph.States.find(scope);
        if (it == graph.States.end()) return {};
        body = &it->second;
        const auto& states = m_Graph->Definition.States;
        const auto state = std::find_if(states.begin(),states.end(),[&](const auto& s){return s.ID == scope;});
        stateIndex = size_t(state-states.begin());
        bool running = false;
        for (size_t i = 0; i < program->Code.size(); ++i)
            if (program->Code[i].Op == PoseOp::Machine && instance->Steps[i].Active) running = true;
        if (!running) return {};
        if (stateIndex != m_Active && (!m_Transition || stateIndex != m_Transition->To)) return {};
        program = &m_Graph->Poses->States[stateIndex];
        instance = &m_StateScopes[stateIndex];
    }
    for (size_t i = 0; i < program->Code.size(); ++i)
    {
        const auto& op = program->Code[i];
        if (body->Nodes[op.Node].ID != id) continue;
        if (program->NativeState)
            return NodeEvaluation{1.,op.Op == PoseOp::Input ? m_Values[size_t(op.Binding)] : 0.,m_Clocks[stateIndex]->Time(),
                                  m_Clocks[stateIndex]->Time()/m_Clocks[stateIndex]->Info().Duration,op.Motion>=0 ? int(stateIndex) : -1};
        const auto& s = instance->Steps[i];
        if (!s.Active) return {};
        const double time = op.Op == PoseOp::Machine ? m_Clocks[m_Active]->Time() :
            op.Op == PoseOp::Player || op.Op == PoseOp::Linear || op.Op == PoseOp::Directional ? m_Clocks[unsigned(op.Binding)]->Time() : 0.;
        const double phase = time > 0 ? time / m_Graph->Clips[op.Op == PoseOp::Machine ? m_Active : unsigned(op.Binding)]->Info().Duration : 0.;
        return NodeEvaluation{s.Demand,op.Op == PoseOp::Blend || op.Op == PoseOp::Conditional ? s.Mix : s.Value,time,phase,op.Motion>=0 ? op.Binding : -1};
    }
    return {};
}
}
