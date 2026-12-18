#pragma once
#include "MetalM2A.h"
#include "MetalGraphPublication.h"
#include "../fixtures/ScenePublication/Records.h"
#include "Platform/macOS/Metal/MetalDevice.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace Publication {
inline void MetalProof(Hazel::MetalDevice& owner, const char* path, bool graph)
{
    using MetalM2A::Check;
    auto* device = owner.NativeDevice();
    auto* queue = owner.Queue();
    NS::Error* error = nullptr;
    auto check = [&](bool valid, const char* operation) {
        if (!valid) throw std::runtime_error(std::string(operation) + ": " +
            (error ? error->localizedDescription()->utf8String() : "unavailable"));
    };
    auto url = NS::URL::fileURLWithPath(NS::String::string(path, NS::UTF8StringEncoding));
    auto library = NS::TransferPtr(device->newLibrary(url, &error));
    check(bool(library), "Load publication metallib");
    auto spec = NS::TransferPtr(MTL4::CompilerDescriptor::alloc()->init());
    auto compiler = NS::TransferPtr(device->newCompiler(spec.get(), &error));
    check(bool(compiler), "Create Metal 4 compiler");
    auto pipeline = [&](const char* name) {
        auto fn = NS::TransferPtr(MTL4::LibraryFunctionDescriptor::alloc()->init());
        fn->setLibrary(library.get());
        fn->setName(NS::String::string(name, NS::UTF8StringEncoding));
        auto desc = NS::TransferPtr(MTL4::ComputePipelineDescriptor::alloc()->init());
        desc->setComputeFunctionDescriptor(fn.get());
        auto state = NS::TransferPtr(compiler->newComputePipelineState(desc.get(), nullptr, &error));
        check(bool(state), name);
        return state;
    };
    auto producer = pipeline("resolveBindings");
    auto consumer = pipeline("consumeBindings");
    if (graph) return GraphProof(owner, producer.get(), consumer.get());
    auto completed = NS::TransferPtr(device->newSharedEvent());
    Check(bool(completed), "No publication completion event");
    auto buffer = [&](size_t bytes, MTL::ResourceOptions options = MTL::ResourceStorageModeShared) {
        auto value = NS::TransferPtr(device->newBuffer(bytes, options));
        Check(bool(value), "Publication buffer allocation failed");
        return value;
    };
    auto unchanged = buffer(sizeof(uint32_t));
    auto replacement = buffer(sizeof(uint32_t));
    *static_cast<uint32_t*>(unchanged->contents()) = 123;

    struct Slot {
        NS::SharedPtr<MTL::Buffer> upload, input, work, payload, page, output, readback;
        NS::SharedPtr<MTL4::ArgumentTable> table;
        NS::SharedPtr<MTL::ResidencySet> residency;
        NS::SharedPtr<MTL4::CommandAllocator> allocator;
        NS::SharedPtr<MTL4::CommandBuffer> commands;
        NS::SharedPtr<MTL4::CommitOptions> options;
        std::atomic<int> feedback{0};
    };
    Slot slots[3];
    auto tables = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
    tables->setMaxBufferBindCount(4);
    tables->setInitializeBindings(true);
    auto sets = NS::TransferPtr(MTL::ResidencySetDescriptor::alloc()->init());
    for (auto& s : slots) {
        s.upload = buffer(sizeof(Input));
        s.input = buffer(sizeof(Input), MTL::ResourceStorageModePrivate);
        s.work = buffer(sizeof(Results), MTL::ResourceStorageModePrivate);
        s.payload = buffer(sizeof(uint32_t));
        s.page = buffer(2 * sizeof(uint64_t));
        s.output = buffer(sizeof(Results), MTL::ResourceStorageModePrivate);
        s.readback = buffer(sizeof(Results));
        s.table = NS::TransferPtr(device->newArgumentTable(tables.get(), &error));
        check(bool(s.table), "Argument table");
        s.residency = NS::TransferPtr(device->newResidencySet(sets.get(), &error));
        check(bool(s.residency), "Residency");
        s.allocator = NS::TransferPtr(device->newCommandAllocator());
        s.commands = NS::TransferPtr(device->newCommandBuffer());
        Check(s.allocator && s.commands, "Missing publication slot resources");
    }
    auto encode = [&](Slot& s, const Input& records) {
        // Commit feedback is per submission, including after allocator reuse.
        s.options = NS::TransferPtr(MTL4::CommitOptions::alloc()->init());
        Check(bool(s.options), "Missing publication commit options");
        s.options->addFeedbackHandler(MTL4::CommitFeedbackHandlerFunction([result = &s.feedback](MTL4::CommitFeedback* f) {
            result->store(f->error() ? -1 : 1);
        }));
        std::memcpy(s.upload->contents(), &records, sizeof(records));
        const uint64_t addresses[] = {unchanged->gpuAddress(), s.payload->gpuAddress()};
        std::memcpy(s.page->contents(), addresses, sizeof(addresses));
        s.residency->removeAllAllocations();
        for (auto* b : {s.upload.get(), s.input.get(), s.work.get(), unchanged.get(),
                        s.payload.get(), s.page.get(), s.output.get(), s.readback.get()})
            s.residency->addAllocation(b);
        s.residency->commit();
        s.table->setAddress(s.input->gpuAddress(), 0);
        s.table->setAddress(s.work->gpuAddress(), 1);
        s.table->setAddress(s.page->gpuAddress(), 2);
        s.table->setAddress(s.output->gpuAddress(), 3);
        s.commands->beginCommandBuffer(s.allocator.get());
        s.commands->useResidencySet(s.residency.get());
        auto* e = s.commands->computeCommandEncoder();
        Check(e != nullptr, "Missing publication encoder");
        e->setArgumentTable(s.table.get());
        e->copyFromBuffer(s.upload.get(), 0, s.input.get(), 0, sizeof(Input));
        e->barrierAfterEncoderStages(MTL::StageBlit, MTL::StageDispatch, MTL4::VisibilityOptionDevice);
        e->setComputePipelineState(producer.get());
        e->dispatchThreads({4,1,1}, {4,1,1});
        e->barrierAfterEncoderStages(MTL::StageDispatch, MTL::StageDispatch, MTL4::VisibilityOptionDevice);
        e->setComputePipelineState(consumer.get());
        e->dispatchThreads({4,1,1}, {4,1,1});
        e->barrierAfterEncoderStages(MTL::StageDispatch, MTL::StageBlit, MTL4::VisibilityOptionDevice);
        e->copyFromBuffer(s.output.get(), 0, s.readback.get(), 0, sizeof(Results));
        e->endEncoding();
        s.commands->endCommandBuffer();
    };
    auto submit = [&](Slot& s, uint64_t serial) {
        s.feedback.store(0);
        const MTL4::CommandBuffer* batch[] = {s.commands.get()};
        queue->commit(batch, 1, s.options.get());
        queue->signalEvent(completed.get(), serial);
    };
    auto wait = [&](Slot& s, uint64_t serial) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (completed->signaledValue() < serial || !s.feedback.load()) {
            if (std::chrono::steady_clock::now() >= deadline) {
                std::cerr << "Publication timeout at " << serial << " completed=" << completed->signaledValue()
                          << " feedback=" << s.feedback.load() << " refusing to free pending resources\n";
                std::abort();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };

    for (uint32_t i = 0; i < 3; ++i) {
        *static_cast<uint32_t*>(slots[i].payload->contents()) = 1001 + i;
        encode(slots[i], Records(i + 1));
    }
    auto resume = owner.GateQueue();
    for (uint32_t i = 0; i < 3; ++i) submit(slots[i], i + 1);
    // Prepare the edit in independent storage. No throwing checks until all readers retire.
    const auto next = Records(4);
    *static_cast<uint32_t*>(replacement->contents()) = 1004;
    const bool pending = completed->signaledValue() == 0;
    resume();
    for (uint32_t i = 0; i < 3; ++i) wait(slots[i], i + 1);
    Check(pending, "Queue gate failed");
    for (uint32_t i = 0; i < 3; ++i) {
        Check(slots[i].feedback.load() == 1, "Publication feedback error");
        Verify(slots[i].readback->contents(), i + 1);
    }
    auto& reused = slots[0];
    reused.allocator->reset();
    reused.payload = std::move(replacement);
    encode(reused, next);
    submit(reused, 4);
    wait(reused, 4);
    Check(reused.feedback.load() == 1, "Reused slot feedback error");
    Verify(reused.readback->contents(), 4);
    std::cout << "PASS Metal 4 publication device=" << device->name()->utf8String()
              << " pending=3 revisions=4 rows=16 reuse=1 feedback_errors=0\n";
}
}
