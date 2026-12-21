#pragma once
#include "Hazel/Animation/SkeletalGraph.h"
#include "Hazel/Assets/AssetData.h"
#include "Hazel/Core/UUID.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace Hazel { struct MeshAsset; }
namespace Hazel::BlendAuthoring
{
// A proposal owns stable take references only. Nothing enters history until confirmation.
struct Review
{
    std::string Name = "Movement", Primary, Second, Input = "Speed";
    double Low = 1.35, High = 3.5;
    uint64_t Document = 0, Revision = 0, Epoch = 0;
    std::weak_ptr<const MeshAsset> Rig;
    std::optional<glm::vec2> Location;
};

inline const SkeletalLibraryClip* Find(const SkeletalClipLibrary& clips, const std::string& id)
{
    auto it = std::find_if(clips.begin(),clips.end(),[&](const auto& c){ return c.ID==id; });
    return it==clips.end() || !it->Animation ? nullptr : &*it;
}

inline std::string Unique(const SkeletalGraph& graph,const std::string& base)
{
    std::string name = base;
    for (unsigned i=2;std::any_of(graph.States.begin(),graph.States.end(),[&](const auto& s){ return s.Name==name; });++i)
        name = base+" "+std::to_string(i);
    return name;
}

inline const GraphParameter* Parameter(const SkeletalGraph& graph,const std::string& id)
{
    for (const auto& p : graph.Parameters) if (p.ID==id) return &p;
    return nullptr;
}

inline std::string Problem(const SkeletalGraph& graph,const Review& r,const SkeletalClipLibrary& clips,
                           const SkeletalAnimation& rig)
{
    if (!graph.Poses || !graph.Configurable() || !graph.LocomotionRoles.empty())
        return "Open an authored state machine.";
    if (graph.States.size()+2>128) return "This blend needs two free motion slots.";
    if (r.Name.find_first_not_of(' ')==std::string::npos) return "Name the state.";
    try { AssetName(r.Name); }
    catch (const std::exception& e) { return e.what(); }
    for (const auto& state : graph.States)
        if (state.Name==r.Name) return "That name is in use. Choose another state name.";
    auto* a = Find(clips,r.Primary);
    auto* b = Find(clips,r.Second);
    if (!a || !b || a==b) return "Choose two different available clips.";
    if (a->Animation->RigFingerprint()!=rig.RigFingerprint() || b->Animation->RigFingerprint()!=rig.RigFingerprint())
        return "Choose two clips imported for this rig.";
    if (!std::isfinite(r.Low) || !std::isfinite(r.High) || r.Low>=r.High)
        return "Enter increasing, finite sample positions.";
    if (auto* p=Parameter(graph,r.Input))
    {
        if (p->Type!=GraphParameterType::Float) return "This input already has another type. Choose a Float input.";
    }
    else if (r.Input!="Speed" || graph.Parameters.size()>=128) return "Choose an available Float input.";
    return {};
}

// Use a private supporting motion so a later edit to a pre-existing Walk/Run
// state cannot silently change the new blend. Only the blend has a state body.
inline std::string Apply(SkeletalGraph& graph,const Review& r,const SkeletalClipLibrary& clips,
                         const SkeletalAnimation& rig)
{
    if (auto reason=Problem(graph,r,clips,rig); !reason.empty()) throw std::runtime_error(reason);
    auto next = graph;
    if (!Parameter(next,r.Input)) next.Parameters.push_back({r.Input,GraphParameterType::Float});
    SkeletalGraphState primary, second;
    primary.ID = "state-"+std::to_string(uint64_t(UUID()));
    primary.Name = r.Name;
    primary.Clip = r.Primary;
    second.ID = "motion-"+std::to_string(uint64_t(UUID()));
    second.Clip = r.Second;
    primary.Blend = GraphBlend1D{r.Input,r.Low,{{r.High,second.ID}}};
    if (next.Poses->States.empty()) next.Entry = unsigned(next.States.size());
    next.States.push_back(primary);
    const auto& label = Find(clips,r.Second)->Animation->Info().Name;
    second.Name = Unique(next,label.empty() || label.size()>240 ? "Sample" : label);
    next.States.push_back(std::move(second));
    auto generated = MigratePoseGraph(next);
    next.Poses->States.emplace(primary.ID,std::move(generated.States.at(primary.ID)));
    next.Validate();
    graph = std::move(next);
    return primary.ID;
}

inline double Position(const GraphBlend1D& b,size_t i)
{
    return i ? b.Points.at(i-1).Position : b.Position;
}

// The first take owns phase and markers. Crossing a neighbour cannot reorder
// the clips or transfer that ownership.
inline bool Move(GraphBlend1D& b,size_t i,double x)
{
    if (!std::isfinite(x) || i>b.Points.size() || (i && x<=Position(b,i-1)) ||
        (i<b.Points.size() && x>=Position(b,i+1)) || x==Position(b,i)) return false;
    if (i) b.Points[i-1].Position=x;
    else b.Position=x;
    return true;
}
}
