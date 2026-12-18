#pragma once
#include "Hazel/Renderer/Graph/RenderGraph.h"
#include "MetalM2A.h"
#include <iostream>

namespace Publication
{
inline void GraphChecks()
{
    using namespace Hazel::GPU;
    using MetalM2A::Check;
    DeviceRegistry registry;
    auto source = std::make_shared<int>(42);
    auto request = [&](uint64_t revision, uint64_t available, bool fail = false) {
        return registry.Acquire<int>(Identity<Kind::Buffer>{1,1,1},revision,0,source,
            [&] { return std::make_pair(uint64_t(64),available); },
            [&] {
                if (fail) throw std::runtime_error("allocation failure");
                return Candidate<int>{42,64,64,source.get()};
            });
    };
    auto a = request(1,64);
    unsigned rejected = 0;
    auto reject = [&](auto operation) {
        try { operation(); }
        catch (const std::exception&) { ++rejected; return; }
        throw std::runtime_error("Graph negative control was accepted at " + std::to_string(rejected));
    };
    registry.Validate(a,Identity<Kind::Buffer>{1,1,1},1);
    reject([&] { registry.Validate(a,Identity<Kind::Buffer>{1,1,2},1); });
    reject([&] { registry.Validate(a,Identity<Kind::Buffer>{1,1,1},2); });
    reject([&] { request(2,63); });
    reject([&] { request(2,64,true); });
    Check(!registry.Stats().Reserved && registry.Device()->LiveBytes == 64 && request(1,0) == a,
          "Failed candidate damaged prior resource");
    auto image = registry.Acquire<int>(Identity<Kind::Image>{1,2,1},1,0,source,
        [] { return std::make_pair(128ULL,128ULL); }, [&] { return Candidate<int>{12,128,64,&registry}; });
    auto compile = [&](Graph graph) { return std::move(graph).Compile(registry.Device(),3); };
    Graph graph;
    graph.Resources.push_back({a,Origin::Produced,64});
    auto use = [](Access access, uint64_t first, uint64_t count) {
        return Use{0,{first,count},access,Stage::Compute,Usage::Storage};
    };
    graph.Passes = {
        {"left",Operation::Compute,{use(Access::Write,0,32)}},
        {"right",Operation::Compute,{use(Access::Write,32,32)}},
        {"middle",Operation::Compute,{use(Access::Read,16,32)}},
        {"replace",Operation::Compute,{use(Access::Write,24,8)}}};
    graph.Outputs.push_back({0,{0,64}});
    const auto plan = compile(graph);
    Check(plan.Edges.size() == 4 && plan.Edges[0].Type == Hazard::RAW && plan.Edges[0].Region.Count == 16 &&
          plan.Edges[1].Type == Hazard::RAW && plan.Edges[2].Type == Hazard::WAW &&
          plan.Edges[3].Type == Hazard::WAR && plan.Lifetimes[0].Last == 4, "Incorrect split interval hazards");
    auto invalid = [&](auto change) { auto copy = graph; change(copy); reject([&] { compile(copy); }); };
    invalid([](Graph& g) { g.Passes[0].Uses[0].Mode = Access::ReadWrite; });
    invalid([](Graph& g) { g.Passes[0].Uses[0].ResourceIndex = 4; });
    invalid([](Graph& g) { g.Passes[1].Uses[0].Region.Count++; });
    invalid([](Graph& g) { g.Passes[0].After = {1}; g.Passes[1].After = {0}; });
    invalid([](Graph& g) { g.Passes[1].After = {9}; });
    invalid([&](Graph& g) { g.Resources.push_back({request(2,64),Origin::Host,64}); });
    invalid([](Graph& g) { g.Passes[0].Uses[0].Intent = Usage::Sample; });
    invalid([](Graph& g) { g.Resources[0].Ready = Origin::Missing; });
    invalid([&](Graph& g) {
        auto future = std::make_shared<Receipt>();
        future->Device = registry.Device();
        future->Serial = 4;
        g.Resources[0].Ready = Origin::Queue;
        g.Resources[0].Producer = future;
    });
    invalid([](Graph& g) { g.Resources[0].References = {1}; });
    invalid([](Graph& g) { g.Passes[1].Uses[0].Region.Count--; });
    const Range mip{0,1,0,1,Aspect::Color};
    graph.Resources = {{image,Origin::Produced,2,7,1,2,Aspect::Color}};
    graph.Passes = {{"color",Operation::Graphics,{{0,mip,Access::Write,Stage::Attachment,
                      Usage::Attachment,7,1,Load::Clear,Store::Store}}},
                    {"sample",Operation::Graphics,{{0,mip,Access::Read,Stage::Fragment,Usage::Sample,7}}}};
    graph.Outputs = {{0,mip}};
    Check(compile(graph).Edges.size() == 1,"Image producer lost");
    invalid([](Graph& g) { g.Passes.erase(g.Passes.begin()); });
    invalid([](Graph& g) { g.Passes[0].Uses[0].Begin = Load::Discard; });
    // A submitted serial on the right device is insufficient for a different backing.
    {
        Graph imported = graph;
        imported.Passes.erase(imported.Passes.begin());
        auto receipt = std::make_shared<Receipt>();
        receipt->Device = registry.Device();
        receipt->Serial = 2;
        auto& resource = imported.Resources[0];
        resource.Ready = Origin::Queue;
        resource.Producer = receipt;
        a->LastWriter = receipt;
        reject([&]{ compile(imported); });
        image->LastWriter = receipt;
        Check(compile(imported).Edges.empty(),"Exact pending queue import rejected");
        auto relabeled = imported;
        relabeled.Resources[0].Producer.reset();
        relabeled.Resources[0].Ready = Origin::Host;
        reject([&]{ compile(relabeled); });
        auto later = std::make_shared<Receipt>();
        later->Device = registry.Device();
        later->Serial = 3;
        image->LastWriter = later;
        reject([&]{ compile(imported); });
        resource.Producer = later;
        resource.Initialized = 1;
        imported.Passes[0].Uses[0].Region.Count = 2;
        reject([&]{ compile(imported); });
        image->LastWriter.reset();
        a->LastWriter.reset();
    }
    invalid([](Graph& g) { g.Passes[0].Uses[0].End = Store::Discard; });
    invalid([](Graph& g) { g.Passes[1].Uses[0].Region.Layer = 1; });
    invalid([](Graph& g) { g.Passes[1].Uses[0].Region.First = 1; });
    invalid([](Graph& g) { g.Passes[1].Uses[0].Format++; });
    invalid([](Graph& g) { g.Passes[0].Uses[0].Samples = 4; });
    invalid([](Graph& g) { g.Passes[0].Uses[0].Begin = Load::Load; });
    auto resolve = registry.Acquire<int>(Identity<Kind::Image>{1,3,1},1,0,source,
        [] { return std::make_pair(128ULL,128ULL); }, [&] { return Candidate<int>{13,128,0,&source}; });
    graph.Resources[0].Extent = 1;
    graph.Resources[0].Samples = 4;
    graph.Resources.push_back({resolve,Origin::Produced,1,7,1,2,Aspect::Color});
    auto& color = graph.Passes[0].Uses[0];
    color.Samples = 4;
    color.End = Store::Resolve;
    color.Resolve = 1;
    graph.Passes[1].Uses[0].ResourceIndex = graph.Outputs[0].ResourceIndex = 1;
    Check(compile(graph).Edges.size() == 1, "Stored resolve was not visible");
    invalid([](Graph& g) { g.Passes[0].Uses[0].Begin = Load::Discard; });
    invalid([](Graph& g) { g.Passes[1].Uses[0].ResourceIndex = 0; g.Passes[1].Uses[0].Samples = 4; });
    invalid([](Graph& g) { g.Resources[1].Format++; });
    auto sampler = std::make_shared<Allocation>();
    sampler->Device = registry.Device();
    sampler->ID = {Kind::Sampler,1,4,1,1,0};
    sampler->Backing = sampler.get();
    sampler->Physical = 4;
    graph.Resources.push_back({sampler,Origin::Host,1,0,1,1,Aspect::Sampler});
    graph.Passes[1].Uses.push_back({2,{0,1,0,1,Aspect::Sampler},Access::Read,Stage::Fragment,Usage::Sample});
    Check(compile(graph).Edges.size() == 1,"Immutable sampler introduced a barrier");
    invalid([](Graph& g) { g.Passes[1].Uses.back().Mode = Access::Write; });
    invalid([](Graph& g) { g.Resources.back().Ready = Origin::Produced; });
    invalid([](Graph& g) { g.Resources.back().Extent = 2; });
    auto acceleration = [&](unsigned slot) {
        return registry.Allocate<Kind::AccelerationStructure,int>(256,65536,[&] {
            return Candidate<int>{1,256,0,slot==1 ? static_cast<const void*>(&graph) : static_cast<const void*>(&plan)};
        });
    };
    int scratchToken;
    auto scratch = registry.Allocate<Kind::Buffer,int>(64,65536,[&] { return Candidate<int>{1,64,0,&scratchToken}; });
    const Range primitive{0,1,0,1,Aspect::PrimitiveAS}, instances{0,1,0,1,Aspect::InstanceAS};
    graph.Resources = {{a,Origin::Host,64},{scratch,Origin::Produced,64},
        {acceleration(1),Origin::Produced,1,0,1,1,Aspect::PrimitiveAS,{},0,{0}},
        {acceleration(2),Origin::Produced,1,0,1,1,Aspect::InstanceAS,{},0,{2}}};
    const Use input{0,{0,64},Access::Read,Stage::Acceleration,Usage::BuildInput};
    const Use temp{1,{0,64},Access::Write,Stage::Acceleration,Usage::Scratch};
    const Use records{0,{0,64},Access::Read,Stage::Acceleration,Usage::InstanceDescriptors};
    graph.Passes = {
        {"primitive",Operation::Build,{input,temp,{2,primitive,Access::Write,Stage::Acceleration,Usage::Acceleration}}},
        {"instance",Operation::Build,{input,temp,records,{2,primitive,Access::Read,Stage::Acceleration,Usage::Acceleration},
            {3,instances,Access::Write,Stage::Acceleration,Usage::Acceleration}}},
        {"query",Operation::Trace,{use(Access::Read,0,64),{2,primitive,Access::Read,Stage::Compute,Usage::Acceleration},
            {3,instances,Access::Read,Stage::Compute,Usage::Acceleration}}}};
    graph.Outputs.clear();
    Check(compile(graph).Edges.size()==4,"Missing AS scratch, build or traversal hazard");
    invalid([](Graph& g){ g.Passes[2].Uses[0].Region.Count=1; });
    invalid([](Graph& g){ g.Passes[0].Uses[0].Region.Count=63; });
    {
        auto slices=graph;
        slices.Resources[2].GeometryRanges={{16,32}};
        auto& range=slices.Passes[2].Uses[0].Region;
        range={16,32};
        compile(slices);
        ++range.First;
        reject([&]{ compile(slices); });
    }
    invalid([](Graph& g){ g.Passes.erase(g.Passes.begin()); });
    invalid([](Graph& g){ g.Passes.erase(g.Passes.begin()+1); });
    invalid([](Graph& g){ auto& u=g.Passes[1].Uses; u.erase(u.begin()+2); });
    invalid([](Graph& g){ auto& u=g.Passes[1].Uses; u.erase(u.begin()+3); });
    invalid([](Graph& g){ auto& u=g.Passes[2].Uses; u.erase(u.begin()+1); });
    invalid([](Graph& g){ auto& u=g.Passes[2].Uses; u.erase(u.begin()); });
    invalid([](Graph& g){ auto& u=g.Passes[0].Uses; u.erase(u.begin()+1); });
    invalid([](Graph& g){ g.Resources[2].Ready=Origin::Host; });
    invalid([](Graph& g){ g.Resources[3].Ready=Origin::Queue; });
    invalid([](Graph& g){ g.Passes.push_back(g.Passes[0]); });
    invalid([](Graph& g){ g.Passes[1].Op=Operation::Refit; }); // missing source
    int destination;
    auto output=registry.Allocate<Kind::AccelerationStructure,int>(256,65536,[&] {
        return Candidate<int>{1,256,0,&destination};
    });
    graph.Resources.push_back({output,Origin::Produced,1,0,1,1,Aspect::InstanceAS,{},0,{2}});
    auto refit=graph.Passes[1];
    refit.Op=Operation::Refit;
    refit.Uses.back().Mode=Access::Read;
    refit.Uses.push_back({4,instances,Access::Write,Stage::Acceleration,Usage::Acceleration});
    graph.Passes.insert(graph.Passes.begin()+2,refit);
    graph.Passes.back().Uses.back().ResourceIndex=4;
    Check(compile(graph).Edges.size()>4,"Refit producer edges");
    invalid([](Graph& g){ g.Passes[2].Uses.back().ResourceIndex=3; }); // in-place
    invalid([](Graph& g){ g.Passes[2].Op=Operation::Build; });
    // One immutable index stream, distinct current and prior vertex versions.
    int verticesToken,indicesToken;
    auto stream=[&](int& token) {
        return registry.Allocate<Kind::Buffer,int>(64,65536,[&]{ return Candidate<int>{1,64,0,&token}; });
    };
    graph.Resources.resize(3);
    graph.Resources[2].References={0,4};
    graph.Resources.push_back({stream(verticesToken),Origin::Produced,64});
    graph.Resources.push_back({stream(indicesToken),Origin::Host,64});
    graph.Resources.push_back({output,Origin::Produced,1,0,1,1,Aspect::PrimitiveAS,{},0,{3,4}});
    auto indices=input,vertices=input;
    indices.ResourceIndex=4;
    vertices.ResourceIndex=3;
    auto write=use(Access::Write,0,64);
    write.ResourceIndex=3;
    graph.Passes.resize(1);
    graph.Passes.front().Uses.push_back(indices);
    graph.Passes.push_back({"skin",Operation::Compute,{write}});
    graph.Passes.push_back({"refit",Operation::Refit,{input,vertices,indices,temp,
        {2,primitive,Access::Read,Stage::Acceleration,Usage::Acceleration},
        {5,primitive,Access::Write,Stage::Acceleration,Usage::Acceleration}}});
    Check(compile(graph).Edges.size()>=3,"Skin or refit dependency missing");
    invalid([](Graph& g){ g.Passes.erase(g.Passes.begin()+1); });
    invalid([](Graph& g){ g.Resources[5].References[1]=0; });
    invalid([](Graph& g){ g.Passes.back().Uses.back().ResourceIndex=1; });
    {
        auto shared = graph;
        shared.Resources[2].GeometryRanges = shared.Resources[5].GeometryRanges = {{0,64},{0,32}};
        compile(shared);
        shared.Resources[5].GeometryRanges[1].First = 32;
        reject([&]{ compile(shared); });
    }
    invalid([](Graph& g){ g.Passes.back().Uses.back().ResourceIndex=2; });
    invalid([](Graph& g){ g.Passes.back().Uses.pop_back(); });
    invalid([](Graph& g){ g.Passes.back().Uses.erase(g.Passes.back().Uses.begin()); });
    Receipt first{registry.Device(),1}, child{registry.Device(),2};
    Check(!first.Retired(1),"Event bypassed feedback");
    child.Report(true);
    Check(!child.Retired(1),"Feedback bypassed event");
    first.Report(false);
    Check(child.Retired(2) && !child.Valid(2),"Failed producer left a valid descendant");
    reject([&] { compile(graph); });
    std::cout << "PASS graph negatives=" << rejected << " split_edges=4 fault_invalidation=1\n";
}
}
