#pragma once
#include "GraphChecks.h"
#include "../fixtures/ScenePublication/Records.h"
#include "Platform/macOS/Metal/MetalDevice.h"
#include <chrono>
#include <thread>

namespace Publication
{
inline void GraphProof(Hazel::MetalDevice& owner, MTL::ComputePipelineState* producer,
                       MTL::ComputePipelineState* consumer)
{
    using namespace Hazel::GPU;
    using MetalM2A::Check;
    using Clock = std::chrono::steady_clock;
    using Native = NS::SharedPtr<MTL::Buffer>;
    using Buffer = Hazel::GPU::Handle<Kind::Buffer,Native>;
    GraphChecks();
    auto* device = owner.NativeDevice();
    auto& registry = owner.Registry();
    auto completed = NS::TransferPtr(device->newSharedEvent());
    NS::Error* error = nullptr;
    auto tables = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
    tables->setMaxBufferBindCount(4);
    tables->setInitializeBindings(true);
    auto sets = NS::TransferPtr(MTL::ResidencySetDescriptor::alloc()->init());
    struct Slot {
        NS::SharedPtr<MTL4::CommandAllocator> Allocator;
        NS::SharedPtr<MTL4::CommandBuffer> Commands;
        NS::SharedPtr<MTL4::ArgumentTable> Table;
        NS::SharedPtr<MTL::ResidencySet> Residency;
        NS::SharedPtr<MTL4::CommitOptions> Options;
        Plan Work;
        std::shared_ptr<Receipt> Completion;
    } slots[3];
    for (auto& s : slots) {
        s.Allocator = NS::TransferPtr(device->newCommandAllocator());
        s.Commands = NS::TransferPtr(device->newCommandBuffer());
        Check(completed && s.Allocator && s.Commands, "Missing graph command slot");
    }
    auto acquire = [&](Index slot, Index revision, size_t bytes, const void* data,
                       const std::shared_ptr<const void>& source, bool cpu = false) {
        return registry.Acquire<Native>(Identity<Kind::Buffer>{1,slot+1,1},revision,0,source,
            [&] { return std::make_pair(uint64_t(65536),owner.AvailableMemory()); },
            [&] {
                auto native = NS::TransferPtr(device->newBuffer(bytes, data || cpu ?
                    MTL::ResourceStorageModeShared : MTL::ResourceStorageModePrivate));
                Check(bool(native),"Graph allocation failure");
                if (data) std::memcpy(native->contents(),data,bytes);
                return Candidate<Native>{native,native->allocatedSize(),data ? bytes : 0,native.get()};
            });
    };
    auto common = std::make_shared<uint32_t>(123);
    double registration = 0, compilation = 0, encoding = 0;
    unsigned barriers = 0;
    auto encode = [&](Slot& s, Index rev, const std::shared_ptr<const uint32_t>& value) {
        Check(!s.Completion || s.Completion->Retired(completed->signaledValue()),"Pending slot reuse");
        const auto records = Records(rev);
        const auto fixed = acquire(0,1,4,common.get(),common);
        const auto payload = acquire(1,rev,4,value.get(),value);
        const uint64_t addresses[] = {fixed->Native->gpuAddress(),payload->Native->gpuAddress()};
        const Buffer buffers[] = {
            fixed,payload,acquire(2,rev,sizeof(addresses),addresses,value),
            acquire(3,rev,sizeof(Input),&records,value),acquire(4,rev,sizeof(Input),nullptr,value),
            acquire(5,rev,sizeof(Results),nullptr,value),acquire(6,rev,sizeof(Results),nullptr,value),
            acquire(7,rev,sizeof(Results),nullptr,value,true)};
        const auto start = Clock::now();
        Graph g;
        for (Index i = 0; i < 8; ++i)
            g.Resources.push_back({buffers[i],i < 4 ? Origin::Host : Origin::Produced,buffers[i]->Native->length()});
        g.Resources[2].References = {0,1};
        auto use = [&](Index i, Access access, Stage stage = Stage::Compute) {
            return Use{i,{0,g.Resources[i].Extent},access,stage,stage == Stage::Transfer ? Usage::Copy : Usage::Storage};
        };
        g.Passes = {
            {"upload",Operation::Transfer,{use(3,Access::Read,Stage::Transfer),use(4,Access::Write,Stage::Transfer)}},
            {"resolve",Operation::Compute,{use(4,Access::Read),use(5,Access::Write)}},
            {"consume",Operation::Compute,{use(5,Access::Read),use(2,Access::Read),use(0,Access::Read),
                                         use(1,Access::Read),use(6,Access::Write)}},
            {"readback",Operation::Readback,{use(6,Access::Read,Stage::Transfer),use(7,Access::Write,Stage::Transfer)},{},true}};
        g.Outputs = {{7,{0,sizeof(Results)}}};
        const auto registered = Clock::now();
        s.Work = std::move(g).Compile(registry.Device(),0);
        const auto compiled = Clock::now();
        Check(s.Work.Edges.size() == 3, "Incomplete publication dependencies");
        s.Completion = std::make_shared<Receipt>();
        s.Completion->Device = registry.Device();
        s.Options = NS::TransferPtr(MTL4::CommitOptions::alloc()->init());
        s.Options->addFeedbackHandler(MTL4::CommitFeedbackHandlerFunction([r = s.Completion](MTL4::CommitFeedback* f) {
            r->Report(!f->error());
        }));
        s.Table = NS::TransferPtr(device->newArgumentTable(tables.get(), &error));
        s.Residency = NS::TransferPtr(device->newResidencySet(sets.get(), &error));
        Check(s.Table && s.Residency,"Graph binding creation failed");
        for (const auto& r : s.Work.Resources)
            s.Residency->addAllocation(std::static_pointer_cast<const Realization<Kind::Buffer,Native>>(r.Storage)->Native.get());
        s.Residency->commit();
        Index binding = 0;
        for (auto index : {4,5,2,6}) s.Table->setAddress(buffers[index]->Native->gpuAddress(),binding++);
        s.Allocator->reset();
        s.Commands->beginCommandBuffer(s.Allocator.get());
        s.Commands->useResidencySet(s.Residency.get());
        auto* encoder = s.Commands->computeCommandEncoder();
        Check(encoder != nullptr,"Graph encoder missing");
        encoder->setArgumentTable(s.Table.get());
        auto stage = [](Stage pipeline) { return pipeline == Stage::Transfer ? MTL::StageBlit : MTL::StageDispatch; };
        for (Index i = 0; i < s.Work.Passes.size(); ++i) {
            for (const auto& edge : s.Work.Edges) if (edge.To == i) {
                encoder->barrierAfterEncoderStages(stage(edge.Source),stage(edge.Destination),MTL4::VisibilityOptionDevice);
                ++barriers;
            }
            const auto& pass = s.Work.Passes[i];
            if (pass.Op == Operation::Compute) {
                encoder->setComputePipelineState(i == 1 ? producer : consumer);
                encoder->dispatchThreads({4,1,1},{4,1,1});
            } else {
                const auto& src = pass.Uses[0];
                const auto& dst = pass.Uses[1];
                encoder->copyFromBuffer(buffers[src.ResourceIndex]->Native.get(),src.Region.First,
                    buffers[dst.ResourceIndex]->Native.get(),dst.Region.First,src.Region.Count);
            }
        }
        encoder->endEncoding();
        s.Commands->endCommandBuffer();
        registration += std::chrono::duration<double,std::micro>(registered-start).count();
        compilation += std::chrono::duration<double,std::micro>(compiled-registered).count();
        encoding += std::chrono::duration<double,std::micro>(Clock::now()-compiled).count();
    };
    auto submit = [&](Slot& s, Index serial) {
        const MTL4::CommandBuffer* batch[] = {s.Commands.get()};
        s.Completion->Serial = serial;
        owner.Queue()->commit(batch,1,s.Options.get());
        owner.Queue()->signalEvent(completed.get(),serial);
    };
    auto finish = [&](Slot& s) {
        const auto deadline = Clock::now()+std::chrono::seconds(10);
        while (!s.Completion->Retired(completed->signaledValue())) {
            if (Clock::now() >= deadline) std::abort();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        auto readback = std::static_pointer_cast<const Realization<Kind::Buffer,Native>>(s.Work.Resources[7].Storage);
        s.Work = {};
        s.Table.reset();
        s.Residency.reset();
        return readback;
    };
    for (Index i = 0; i < 3; ++i) encode(slots[i],i+1,std::make_shared<uint32_t>(1001+i));
    registry.Collect();
    auto fourth = std::make_shared<uint32_t>(1004);
    auto resume = owner.GateQueue();
    for (Index i = 0; i < 3; ++i) submit(slots[i],i+1);
    Buffer replacement;
    std::exception_ptr errorDuringEdit;
    try { replacement = acquire(1,4,4,fourth.get(),fourth); }
    catch (...) { errorDuringEdit = std::current_exception(); }
    const bool pending = completed->signaledValue() == 0;
    const auto overlap = registry.Device()->LiveBytes.load();
    resume();
    Buffer cpu[] = {finish(slots[0]),finish(slots[1]),finish(slots[2])};
    if (errorDuringEdit) std::rethrow_exception(errorDuringEdit);
    Check(pending && !registry.Device()->Failed,"Pending or feedback failure");
    encode(slots[0],4,fourth);
    submit(slots[0],4);
    auto last = finish(slots[0]);
    Check(slots[0].Completion->Valid(completed->signaledValue()),"Reused slot failed");
    for (Index i = 0; i < 3; ++i) Verify(cpu[i]->Native->contents(),i+1);
    Verify(last->Native->contents(),4);
    fourth.reset(); common.reset(); replacement.reset(); registry.Collect();
    const auto cpuBytes = registry.Device()->LiveBytes.load();
    Check(cpuBytes == last->Bytes + cpu[0]->Bytes + cpu[1]->Bytes + cpu[2]->Bytes,"Unexpected survivor");
    last.reset();
    for (auto& reader : cpu) reader.reset();
    const auto& stats = registry.Stats();
    Check(!registry.Device()->LiveBytes && !stats.Reserved,"Registry drain leaked");
    std::cout << "PASS graph rows=16 pending=3 reuse=1 passes=16 edges=12 barriers=" << barriers
              << " created=" << stats.Created << " hits=" << stats.Reused << " upload=" << stats.Uploaded
              << " peak=" << stats.PeakBytes << " pending_plus_edit=" << overlap << " cpu=" << cpuBytes
              << " drained=0 register_us=" << registration << " compile_us=" << compilation
              << " encode_us=" << encoding << '\n';
}
}
