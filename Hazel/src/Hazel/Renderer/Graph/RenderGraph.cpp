#include "hzpch.h"
#include "RenderGraph.h"
#include <algorithm>
#include <map>
#include <unordered_set>
#include <unordered_map>

namespace Hazel::GPU
{
namespace
{
struct Touch { Index PassIndex; Stage Pipeline; };
struct State
{
    bool Initialized = false;
    Touch Writer{Invalid, Stage::External};
    std::vector<Touch> Readers;
};
using Intervals = std::map<uint64_t, State>;
auto Split(Intervals& segments, uint64_t at)
{
    auto it = segments.lower_bound(at);
    if (it != segments.end() && it->first == at) return it;
    return segments.emplace_hint(it, at, std::prev(it)->second);
}

void CheckUse(const Pass& pass, const Use& use, const Resource& resource)
{
    const bool structure = resource.Plane == Aspect::PrimitiveAS || resource.Plane == Aspect::InstanceAS;
    const bool image = resource.Plane != Aspect::Buffer && !structure;
    const bool build = pass.Op == Operation::Build || pass.Op == Operation::Refit;
    const bool trace = pass.Op == Operation::Trace;
    const bool properties = pass.Op == Operation::ASProperties;
    const bool input = use.Intent == Usage::BuildInput || use.Intent == Usage::InstanceDescriptors;
    if (structure != (use.Intent == Usage::Acceleration) ||
        (structure && !(build || ((trace || properties) && use.Mode == Access::Read))) ||
        (structure && use.Mode != Access::Read && (resource.Ready != Origin::Produced || use.Mode != Access::Write)) ||
        ((build || properties) != (use.Pipeline == Stage::Acceleration)) ||
        (build && !structure && use.Intent != Usage::Scratch && !input) ||
        (properties && !structure && use.Intent != Usage::BuildInput && use.Intent != Usage::CompactedSize) ||
        (use.Intent == Usage::CompactedSize && (!properties || resource.Plane != Aspect::Buffer ||
            use.Mode != Access::Write || use.Region.First%8 || use.Region.Count%8)) ||
        (trace && use.Pipeline != Stage::Compute) ||
        (use.Intent == Usage::Scratch && (!build || resource.Plane != Aspect::Buffer || use.Mode != Access::Write)) ||
        (input && (!(build || properties) || resource.Plane != Aspect::Buffer || use.Mode != Access::Read)))
        throw std::invalid_argument(pass.Name + " invalid acceleration access");
    if (resource.Plane == Aspect::Sampler && (use.Intent != Usage::Sample || use.Mode != Access::Read))
        throw std::invalid_argument(pass.Name + " sampler must be read-only");
    if (use.Format != resource.Format || use.Samples != resource.Samples)
        throw std::invalid_argument(pass.Name + " incompatible format or samples");
    if (use.Intent == Usage::Attachment) {
        if (!image || pass.Op != Operation::Graphics || use.Pipeline != Stage::Attachment ||
            use.Begin == Load::None || use.End == Store::None || use.Region.Count != 1 ||
            // No draw-count or scissor proves complete coverage of a discarded attachment.
            (use.Begin == Load::Discard && use.End != Store::Discard) ||
            use.Mode != (use.Begin == Load::Load ? Access::ReadWrite : Access::Write) ||
            (use.Resolve != Invalid) != (use.End == Store::Resolve || use.End == Store::StoreResolve))
            throw std::invalid_argument(pass.Name + " invalid attachment");
    } else if (use.Begin != Load::None || use.End != Store::None || use.Resolve != Invalid)
        throw std::invalid_argument(pass.Name + " attachment actions on non-attachment");
    if ((use.Intent == Usage::Sample && (!image || use.Mode != Access::Read ||
            (use.Pipeline != Stage::Fragment && use.Pipeline != Stage::Compute && use.Pipeline != Stage::Vertex))) ||
        (use.Intent == Usage::Storage && use.Pipeline != Stage::Compute &&
            use.Pipeline != Stage::Fragment && use.Pipeline != Stage::Vertex) ||
        (use.Intent == Usage::Resolve && (pass.Op != Operation::Graphics ||
            use.Pipeline != Stage::Attachment || !image || use.Mode != Access::Write || use.Samples != 1)) ||
        (use.Intent == Usage::Copy && use.Pipeline != Stage::Transfer) ||
        ((use.Intent == Usage::Vertex || use.Intent == Usage::Index) && (image || use.Mode != Access::Read || use.Pipeline != Stage::Vertex)) ||
        (pass.Op == Operation::Compute && use.Pipeline != Stage::Compute) ||
        ((pass.Op == Operation::Readback || pass.Op == Operation::Transfer) && use.Pipeline != Stage::Transfer))
        throw std::invalid_argument(pass.Name + " incompatible access stage or usage");
}
}

Plan Graph::Compile(const std::shared_ptr<Epoch>& device, uint64_t submitted) &&
{
    if (!device || device->Failed) throw std::invalid_argument("Inactive graph device");
    Plan plan{std::move(Resources), std::move(Passes), std::move(Outputs), {}, {}};
    plan.Lifetimes.resize(plan.Resources.size());
    std::vector<Intervals> states(plan.Resources.size());
    std::unordered_set<const void*> physical;
    for (Index i = 0; i < plan.Resources.size(); ++i) {
        const auto& r = plan.Resources[i];
        if (!r.Storage || r.Storage->Device != device || !r.Storage->Physical ||
            !r.Storage->Backing || !physical.insert(r.Storage->Backing).second)
            throw std::invalid_argument("Missing, foreign or overlapping physical allocation " + std::to_string(i));
        const bool buffer = r.Plane == Aspect::Buffer;
        const bool sampler = r.Plane == Aspect::Sampler;
        const bool structure = r.Plane == Aspect::PrimitiveAS || r.Plane == Aspect::InstanceAS;
        if (structure) {
            if (r.Storage->ID.Type != Kind::AccelerationStructure || r.Extent != 1 || r.Layers != 1 ||
                r.Format || r.Samples != 1 || r.Ready == Origin::Host || r.References.empty())
                throw std::invalid_argument("Invalid acceleration structure");
            for (Index ref : r.References)
                if (ref >= plan.Resources.size() || plan.Resources[ref].Plane !=
                    (r.Plane == Aspect::InstanceAS ? Aspect::PrimitiveAS : Aspect::Buffer))
                    throw std::invalid_argument("Invalid acceleration dependency");
        }
        if (sampler && (r.Storage->ID.Type != Kind::Sampler || r.Ready != Origin::Host ||
                        r.Extent != 1 || r.Samples != 1 || r.Layers != 1 || r.Format))
            throw std::invalid_argument("Invalid sampler import");
        if (!r.Extent || !r.Layers || r.Extent > UINT64_MAX / r.Layers ||
            (!structure && !sampler && r.Storage->ID.Type != (buffer ? Kind::Buffer : Kind::Image)) ||
            (buffer && (r.Format || r.Samples != 1 || r.Layers != 1 || r.Extent > r.Storage->Bytes)) ||
            (!buffer && !sampler && !structure && (!r.Format || !r.Samples || (r.Samples & (r.Samples - 1)) ||
                         (r.Samples > 1 && r.Extent != 1))))
            throw std::invalid_argument("Invalid resource shape " + std::to_string(i));
        if (r.Ready == Origin::Missing || (r.Ready == Origin::Host && r.Storage->LastWriter) ||
            (r.Ready == Origin::Queue &&
            (!r.Producer || r.Storage->LastWriter != r.Producer ||
             r.Producer->Device != device || !r.Producer->Serial || r.Producer->Serial > submitted)) ||
            (r.Ready != Origin::Queue && r.Producer) || r.Initialized > r.Extent ||
            (r.Ready == Origin::Produced && r.Initialized))
            throw std::invalid_argument("Missing import readiness " + std::to_string(i));
        if (!r.GeometryRanges.empty() &&
            (r.Plane != Aspect::PrimitiveAS || r.GeometryRanges.size() != r.References.size()))
            throw std::invalid_argument("Incomplete geometry ranges");
        auto& intervals = states[i];
        intervals[0].Initialized = r.Ready != Origin::Produced;
        if (r.Initialized && r.Initialized < r.Extent)
            for (Index layer = 0; layer < r.Layers; ++layer) {
                intervals[layer * r.Extent].Initialized = true;
                intervals[layer * r.Extent + r.Initialized].Initialized = false;
            }
    }
    auto visit = [&](Index id, Range region, auto action) {
        if (id >= plan.Resources.size()) throw std::invalid_argument("Unknown resource " + std::to_string(id));
        const auto& r = plan.Resources[id];
        if (!region.Count || region.First >= r.Extent || region.Count > r.Extent - region.First ||
            region.Plane != r.Plane || !region.Layers || region.Layer >= r.Layers ||
            region.Layers > r.Layers - region.Layer)
            throw std::invalid_argument("Invalid subresource " + std::to_string(id));
        auto& intervals = states[id];
        for (Index l = region.Layer; l < region.Layer + region.Layers; ++l) {
            const auto base = l * r.Extent;
            const auto first = Split(intervals, base + region.First);
            const auto end = Split(intervals, base + region.First + region.Count);
            for (auto it = first; it != end; ++it)
                action(it->second, Range{it->first - base, std::next(it)->first - it->first, l, 1, r.Plane});
        }
    };
    for (Index p = 0; p < plan.Passes.size(); ++p) {
        const auto& pass = plan.Passes[p];
        // A forward edge (including a self-edge) violates explicit order.
        // Every possible cycle contains at least one such edge.
        for (Index before : pass.After) {
            if (before >= p) throw std::invalid_argument(pass.Name + " cyclic or unsatisfied dependency");
            plan.Edges.push_back({before,p,Invalid,Hazard::Explicit,Stage::External,Stage::External,{}});
        }
        std::unordered_set<Index> reads;
        std::unordered_multimap<Index, Range> geometry;
        for (const auto& use : pass.Uses) if (use.Mode != Access::Write) {
            reads.insert(use.ResourceIndex);
            if (use.Intent == Usage::BuildInput || (pass.Op == Operation::Trace && use.Intent == Usage::Storage))
                geometry.emplace(use.ResourceIndex, use.Region);
        }
        if (pass.Op == Operation::ASProperties) {
            uint64_t bytes = 0, structures = 0;
            for (const auto& use : pass.Uses) {
                if (use.Intent == Usage::CompactedSize) bytes += use.Region.Count;
                if (use.Intent == Usage::Acceleration) ++structures;
            }
            if (!structures || bytes != 8*structures) throw std::invalid_argument("Invalid compacted size query");
        }
        if (pass.Op == Operation::Build || pass.Op == Operation::Refit || pass.Op == Operation::Trace) {
            unsigned children = 0, targets = 0, inputs = 0, scratch = 0, roots = 0, descriptors = 0;
            bool instance = false;
            Index source=Invalid, target=Invalid;
            for (const auto& use : pass.Uses) {
                if (use.ResourceIndex >= plan.Resources.size()) throw std::invalid_argument("Missing AS resource");
                const auto& r = plan.Resources[use.ResourceIndex];
                if (use.Intent == Usage::BuildInput) ++inputs;
                if (use.Intent == Usage::Scratch) ++scratch;
                if (use.Intent == Usage::InstanceDescriptors) ++descriptors;
                if (r.Plane == Aspect::PrimitiveAS) {
                    if (use.Mode == Access::Write) target=use.ResourceIndex;
                    if (use.Mode == Access::Read) ++children;
                }
                if (r.Plane == Aspect::InstanceAS) {
                    if (use.Mode == Access::Write) { instance=true; target=use.ResourceIndex; }
                    if (use.Mode == Access::Read) source=use.ResourceIndex;
                }
                if (use.Intent == Usage::Acceleration && use.Mode == Access::Write) ++targets;
                if (r.Plane == Aspect::InstanceAS && use.Mode == Access::Read) ++roots;
            }
            const bool refit=pass.Op==Operation::Refit;
            if (refit && !instance) {
                for (const auto& use:pass.Uses)
                    if (plan.Resources[use.ResourceIndex].Plane==Aspect::PrimitiveAS && use.Mode==Access::Read)
                        source=use.ResourceIndex;
                if (targets!=1 || children!=1 || target==Invalid || source==target || roots ||
                    plan.Resources[source].References.size()!=2 || plan.Resources[target].References.size()!=2 ||
                    plan.Resources[source].References[1]!=plan.Resources[target].References[1])
                    throw std::invalid_argument(pass.Name + " incompatible BLAS refit");
                // The same page may contain distinct immutable index streams.
                auto indices = [&](Index id) {
                    const auto& r = plan.Resources[id];
                    return r.GeometryRanges.empty() ? Range{0,plan.Resources[r.References[1]].Extent}
                                                    : r.GeometryRanges[1];
                };
                const auto prior = indices(source), next = indices(target);
                if (prior.First != next.First || prior.Count != next.Count)
                    throw std::invalid_argument(pass.Name + " changed BLAS index range");
            } else if (refit && (roots!=1 || source==target ||
                plan.Resources[source].References!=plan.Resources[target].References))
                throw std::invalid_argument(pass.Name + " incompatible TLAS refit");
            if (pass.Op == Operation::Trace ? !roots :
                (targets != 1 || !inputs || scratch != 1 || roots!=unsigned(refit && instance) ||
                 (!instance && children!=unsigned(refit)) || descriptors != unsigned(instance)))
                throw std::invalid_argument(pass.Name + " incomplete acceleration pass");
        }
        auto apply = [&](const Use& use) {
            const Index id = use.ResourceIndex;
            if (id >= plan.Resources.size()) throw std::invalid_argument(pass.Name + " missing resource");
            const auto& r = plan.Resources[id];
            CheckUse(pass, use, r);
            auto& life = plan.Lifetimes[id];
            life.First = std::min(life.First, p);
            life.Last = p;
            if (use.Mode != Access::Write || use.Intent == Usage::Acceleration)
                for (Index ref : r.References)
                    if (!reads.count(ref)) throw std::invalid_argument(pass.Name + " undeclared indirect target");
            if (r.Plane == Aspect::PrimitiveAS) {
                for (size_t i = 0; i < r.References.size(); ++i) {
                    const auto ref = r.References[i];
                    const auto needed = r.GeometryRanges.empty() ? Range{0,plan.Resources[ref].Extent} : r.GeometryRanges[i];
                    const auto [first,last] = geometry.equal_range(ref);
                    if (needed.Plane != Aspect::Buffer || needed.Layer || needed.Layers != 1 || !needed.Count ||
                        std::none_of(first,last,[&](const auto& entry) {
                            const auto& read = entry.second;
                            return read.First <= needed.First && read.Count >= needed.Count &&
                                   needed.First - read.First <= read.Count - needed.Count;
                        }))
                        throw std::invalid_argument(pass.Name + " incomplete indirect geometry input");
                }
            }
            visit(id, use.Region, [&](State& state, Range overlap) {
                auto edge = [&](Touch prior, Hazard hazard) {
                    if (prior.PassIndex == Invalid) return;
                    if (prior.PassIndex == p)
                        throw std::invalid_argument(pass.Name + " overlapping uses require one read-write declaration");
                    plan.Edges.push_back({prior.PassIndex,p,id,hazard,prior.Pipeline,use.Pipeline,overlap});
                };
                const Touch now{p,use.Pipeline};
                if (use.Intent == Usage::Acceleration && use.Mode == Access::Write && state.Initialized)
                    throw std::invalid_argument(pass.Name + " in-place AS replacement");
                if (use.Mode != Access::Write) {
                    if (!state.Initialized)
                        throw std::invalid_argument(pass.Name + " uninitialized or discarded resource " +
                            std::to_string(id) + " content " + std::to_string(r.Storage->ID.Content));
                    edge(state.Writer, Hazard::RAW);
                }
                if (use.Mode == Access::Read) state.Readers.push_back(now);
                else {
                    edge(state.Writer, Hazard::WAW);
                    for (auto reader : state.Readers) edge(reader, Hazard::WAR);
                    state.Readers.clear();
                    state.Writer = now;
                    state.Initialized = use.End != Store::Discard && use.End != Store::Resolve;
                }
            });
        };
        for (const auto& use : pass.Uses) {
            if (use.Intent == Usage::Resolve) throw std::invalid_argument(pass.Name + " orphan resolve");
            apply(use);
            if (use.Resolve != Invalid) {
                if (use.Samples <= 1) throw std::invalid_argument(pass.Name + " single sample resolve");
                apply({use.Resolve,use.Region,Access::Write,Stage::Attachment,Usage::Resolve,use.Format,1});
            }
        }
    }
    for (auto output : plan.Outputs) {
        visit(output.ResourceIndex,output.Region,[](State& state, Range) {
            if (!state.Initialized) throw std::invalid_argument("Required output not stored");
        });
        plan.Lifetimes[output.ResourceIndex].Last = Index(plan.Passes.size());
    }
    return plan;
}
}
