#include "MetalDevice.h"
#include "Hazel/Renderer/Scene/Daylight.h"
#include "MetalAcceleration.h"
#include "MetalScene.h"
#include "MetalAmbientOcclusion.h"
#include "MetalExposureMeter.h"
#include "Hazel/Renderer/Scene/Bloom.h"
#include "Hazel/ImGui/Backends/imgui_impl_metal4.h"
#include "MetalRenderer2DFrame.h"
#include "MetalEdgeProbe.h"
#include "MetalShader.h"
#include "MetalFramebuffer.h"
#include "Hazel/Core/Log.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <set>
#include <map>
#include <fstream>
#include <QuartzCore/CABase.h>

namespace Hazel {
namespace {
MetalStartupFailure s_Failure=MetalStartupFailure::None;
constexpr size_t WordBytes=256, Side=8, RowBytes=256, ImageBytes=Side*RowBytes;
constexpr size_t TextureBase=2*WordBytes, ProofBytes=TextureBase+2*ImageBytes;
constexpr uint64_t AllocatorLimit=64*1024*1024;
NS::String* Label(const char* text) { return NS::String::string(text,NS::UTF8StringEncoding); }
uint32_t Pattern(uint64_t serial,unsigned version,size_t word) {
    return uint32_t(serial*2654435761ULL) ^ (0x9e3779b9u*(version+1)) ^ uint32_t(word*0x45d9f3bu);
}
void Require(bool value,const char* message) { if(!value) throw std::runtime_error(message); }
}
bool MetalDevice::CapturePresentationFrame() const {
    if (m_DrawableCaptureDirectory.empty()) return false;
    const auto frame=m_Observer->Snapshot().DrawableSubmissions;
    if (m_CaptureSequence && m_CaptureTemporalCycles) return frame >= 64 && frame < 192;
    return !m_DrawableCaptureDirectory.empty() && (frame == 39 ||
        (m_CaptureSequence && frame >= 15 && frame < 63));
}
void MetalDevice::FailNextStartup(MetalStartupFailure point) { s_Failure=point; }
void MetalDevice::CheckStartupFailure(MetalStartupFailure point) {
    if(s_Failure==point) { s_Failure=MetalStartupFailure::None; throw std::runtime_error("Injected Metal startup failure"); }
}
std::string MetalDevice::AvailabilityReason() {
#if defined(__arm64__) || defined(__aarch64__)
    if (__builtin_available(macOS 27.0, *)) {} else return "Requires macOS 27 or newer";
    auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    auto device = NS::TransferPtr(MTL::CreateSystemDefaultDevice());
    if (!device) return "No native Metal device found";
    if (!device->supportsFamily(MTL::GPUFamilyMetal4)) return "Device does not support Metal 4";
    return {};
#else
    return "Requires Apple Silicon";
#endif
}
MetalDevice::MetalDevice() {
    if (const char* directory=std::getenv("HAZEL_CAPTURE_DRAWABLE_DIR")) {
        m_DrawableCaptureDirectory = directory;
        std::filesystem::create_directories(m_DrawableCaptureDirectory);
        m_CaptureTemporalCycles = std::getenv("HAZEL_CAPTURE_TEMPORAL_CYCLES") != nullptr;
        m_CaptureSequence = std::getenv("HAZEL_CAPTURE_DRAWABLE_SEQUENCE") != nullptr;
    }
    m_Trace = std::getenv("HAZEL_METAL_TRACE") != nullptr;
    m_GraphTrace = std::getenv("HAZEL_GRAPH_TRACE") != nullptr;
    m_MemoryTrace = std::getenv("HAZEL_METAL_MEMORY_TRACE") != nullptr;
    auto pool=NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    m_Device=NS::TransferPtr(MTL::CreateSystemDefaultDevice());
    Require(bool(m_Device),"Metal device unavailable");
    Require(m_Device->supportsFamily(MTL::GPUFamilyMetal4),"Metal 4 is required; no classic Metal fallback");
    m_WorkingSet = m_Device->recommendedMaxWorkingSetSize();
    m_PhysicalMemory = NS::ProcessInfo::processInfo()->physicalMemory();
    constexpr uint64_t fallbackWorkingSet = 2ULL * 1024 * 1024 * 1024;
    const auto guidance = m_WorkingSet ? m_WorkingSet : fallbackWorkingSet;
    m_TrackedBudget = guidance - guidance / 4;
    m_NativeBudget = guidance - guidance / 8;
    if (m_Device->hasUnifiedMemory() && m_PhysicalMemory) {
        m_TrackedBudget = std::min(m_TrackedBudget, m_PhysicalMemory / 3);
        m_NativeBudget = std::min(m_NativeBudget, m_PhysicalMemory / 2);
    }
    auto& proof = m_Observer->Value;
    proof.TrackedBudget = m_TrackedBudget; proof.NativeBudget = m_NativeBudget;
    proof.RecommendedWorkingSet = m_WorkingSet; proof.PhysicalMemory = m_PhysicalMemory;
    CheckStartupFailure(MetalStartupFailure::AfterDevice);
    m_Queue=NS::TransferPtr(m_Device->newMTL4CommandQueue());
    Require(bool(m_Queue),"Cannot create Metal 4 command queue");
    CheckStartupFailure(MetalStartupFailure::AfterQueue);
    m_Commands=NS::TransferPtr(m_Device->newCommandBuffer());
    m_Completed=NS::TransferPtr(m_Device->newSharedEvent());
    auto descriptor=NS::TransferPtr(MTL::ResidencySetDescriptor::alloc()->init());
    descriptor->setLabel(Label("Hazel M1 owned allocations")); descriptor->setInitialCapacity(12);
    NS::Error* error=nullptr;
    m_Residency=NS::TransferPtr(m_Device->newResidencySet(descriptor.get(),&error));
    Require(bool(m_Commands)&&bool(m_Completed)&&bool(m_Residency),"Cannot create Metal 4 frame infrastructure");
    m_Queue->addResidencySet(m_Residency.get());
    auto args=NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
    args->setMaxBufferBindCount(2); args->setMaxTextureBindCount(1); args->setMaxSamplerStateBindCount(0);
    args->setInitializeBindings(true);
    if (std::getenv("HAZEL_PRESENTATION_TIMING")) m_PresentationFrequency=m_Device->queryTimestampFrequency();
    for(auto& frame:m_Frames) {
        if (m_PresentationFrequency) {
            auto counter = NS::TransferPtr(MTL4::CounterHeapDescriptor::alloc()->init());
            counter->setType(MTL4::CounterHeapTypeTimestamp);
            counter->setCount(128);
            frame.PresentationCounters=NS::TransferPtr(m_Device->newCounterHeap(counter.get(), &error));
            Require(bool(frame.PresentationCounters),"Cannot allocate display timing heap");
        }
        frame.Allocator=NS::TransferPtr(m_Device->newCommandAllocator());
        frame.Arguments=NS::TransferPtr(m_Device->newArgumentTable(args.get(),&error));
        Require(bool(frame.Allocator)&&bool(frame.Arguments),"Cannot allocate Metal 4 frame slot");
    }
    HZ_CORE_INFO("Metal 4 device: {}; one MTL4CommandQueue, three allocators",m_Device->name()->utf8String());
    m_MemoryPressureQueue = dispatch_queue_create("Hazel Metal memory pressure", DISPATCH_QUEUE_SERIAL);
    m_MemoryPressureSource = dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
        DISPATCH_MEMORYPRESSURE_NORMAL | DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL,
        m_MemoryPressureQueue);
    if (m_MemoryPressureSource) {
        dispatch_set_context(m_MemoryPressureSource, this);
        dispatch_source_set_event_handler_f(m_MemoryPressureSource, [](void* context) {
            auto& device = *static_cast<MetalDevice*>(context);
            device.m_MemoryPressure.store(dispatch_source_get_data(device.m_MemoryPressureSource));
        });
        dispatch_activate(m_MemoryPressureSource);
    }
}
MetalDevice::~MetalDevice() {
    if (m_MemoryPressureSource) {
        dispatch_source_cancel(m_MemoryPressureSource);
        dispatch_sync_f(m_MemoryPressureQueue, nullptr, [](void*) {});
        dispatch_release(m_MemoryPressureSource);
    }
    dispatch_release(m_MemoryPressureQueue);
    // Application drains while the surface and all resource owners are alive.
    // Also covers context-construction failures before Renderer::Init.
    Drain();
    m_Queue->removeResidencySet(m_Residency.get());
    m_Residency->removeAllAllocations(); m_Residency->commit();
    for(auto& f:m_Frames) { f=Frame{}; }
    m_DepthStates = {};
    m_Gate.reset(); m_Completed.reset(); m_Commands.reset(); m_Residency.reset(); m_Queue.reset(); m_Device.reset();
    std::lock_guard<std::mutex> lock(m_Observer->Mutex);
    m_Observer->Value.ResourceBytes=0; m_Observer->Value.AllocatorBytes=0;
    m_Observer->Value.ResidencyAllocations=0; m_Observer->Value.DeviceReleased=true;
}
void MetalDevice::SetClear(const glm::vec4& color) { m_Clear={color.r,color.g,color.b,color.a}; }
void MetalDevice::EnableTransferProof() {
    Require(!m_Serial&&!m_Transfers,"Enable transfer proof once before submitting frames");
    auto pool=NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    auto desc=NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
    desc->setTextureType(MTL::TextureType2D); desc->setPixelFormat(MTL::PixelFormatRGBA8Uint);
    desc->setWidth(Side); desc->setHeight(Side); desc->setStorageMode(MTL::StorageModePrivate);
    desc->setUsage(MTL::TextureUsageShaderRead); // blit access does not require shader-write usage
    for(auto& f:m_Frames) {
        f.Upload=NS::TransferPtr(m_Device->newBuffer(ProofBytes,MTL::ResourceStorageModeShared));
        f.Readback=NS::TransferPtr(m_Device->newBuffer(ProofBytes,MTL::ResourceStorageModeShared));
        f.Private=NS::TransferPtr(m_Device->newBuffer(WordBytes,MTL::ResourceStorageModePrivate));
        f.Texture=NS::TransferPtr(m_Device->newTexture(desc.get()));
        Require(bool(f.Upload)&&bool(f.Readback)&&bool(f.Private)&&bool(f.Texture),"M1 diagnostic allocation failed");
        f.Upload->setLabel(Label("M1 two immutable upload versions"));
        f.Private->setLabel(Label("M1 explicitly ordered private storage"));
        f.Readback->setLabel(Label("M1 completion-gated readback"));
        f.Texture->setLabel(Label("M1 frame-tagged offscreen texture"));
        for(auto* b:{f.Upload.get(),f.Private.get(),f.Readback.get()}) m_Residency->addAllocation(b);
        m_Residency->addAllocation(f.Texture.get());
        // Native Metal 4 namespaces: buffer 0 upload, buffer 1 readback, texture 0 diagnostic.
        // Per-slot table ownership; no global mutable table or classic encoder bindings.
        f.Arguments->setAddress(f.Upload->gpuAddress(),0);
        f.Arguments->setAddress(f.Readback->gpuAddress(),1);
        f.Arguments->setTexture(f.Texture->gpuResourceID(),0);
    }
    m_Residency->commit(); m_Transfers=true; Account();
}
void MetalDevice::CheckMemoryGrowth(const char* resource) const {
    if (m_MemoryPressure.load() & DISPATCH_MEMORYPRESSURE_CRITICAL)
        throw MetalMemoryAdmissionError(std::string("Metal deferred ") + resource + " allocation during critical system memory pressure");
}
void MetalDevice::ReportPresentationRejection(const MetalMemoryAdmissionError& error) {
    {
        std::lock_guard<std::mutex> lock(m_Observer->Mutex);
        ++m_Observer->Value.AbortedReservations;
    }
    if (m_LastMemoryRejectionSerial != m_Serial + 1) {
        HZ_CORE_WARN("Metal frame deferred: {}", error.what());
        m_LastMemoryRejectionSerial = m_Serial + 1;
    }
}
bool MetalDevice::TrimDirectionalStorage()
{
    bool freed = false;
    for (auto& set : m_DirectionalPool) {
        if (!set || set.use_count() != 1) continue;
        if (set->LastUse && !set->LastUse->Retired(m_Completed->signaledValue())) continue;
        set.reset();
        freed = true;
    }
    return freed;
}
void MetalDevice::Account(const MetalRenderer2DFrame* preparing, bool admit, const MetalRayWork* rays) {
    uint64_t resources=0,allocators=0,quadAllocations=0;
    std::set<const MTL::Allocation*> allocations;
    std::vector<const MetalRenderer2DFrame*> scenes;
    for(auto& f:m_Frames) {
        for(auto* buffer:{f.Upload.get(),f.Private.get(),f.Readback.get()}) if(buffer) allocations.insert(buffer);
        for(const auto& buffer:f.Renderer2DBuffers) if(buffer) allocations.insert(buffer.get());
        if(f.Texture) allocations.insert(f.Texture.get());
        if(f.Allocator) allocators+=f.Allocator->allocatedSize();
        for (const auto& drawable : f.EditorDrawables) if (drawable) allocations.insert(drawable->texture());
        for (const auto& image : f.EditorTextures) if (image.Handle) allocations.insert(reinterpret_cast<MTL::Texture*>(image.Handle));
        for (const auto& editor : f.EditorFrames) scenes.push_back(editor.get());
        if (f.Rays) f.Rays->CollectAllocations(allocations);
        if(f.Quad) { scenes.push_back(f.Quad.get()); quadAllocations+=f.Quad->Residency->allocationCount(); }
    }
    if(preparing) scenes.push_back(preparing);
    while(!scenes.empty()) {
        const auto* scene=scenes.back();scenes.pop_back();
        scene->CollectAllocations(allocations);
    }
    m_AOGenerations.erase(std::remove_if(m_AOGenerations.begin(),m_AOGenerations.end(),[](const auto& weak){return weak.expired();}),m_AOGenerations.end());
    for(const auto& weak:m_AOGenerations)if(auto r=weak.lock())
        for (auto* texture : r->Textures()) if (texture) allocations.insert(texture);
    for(const auto* allocation:allocations) resources+=allocation->allocatedSize();
    // Admission also includes idle view pools. Keep ResourceBytes' established
    // active-frame scope; AttachmentBytes below reports all live view storage.
    auto ownedAllocations=allocations;
    if (m_RayState) AccountAcceleration(ownedAllocations);
    for (const auto& set : m_DirectionalPool)
        if (set) {
            ownedAllocations.insert(set->Visibility.get());
            if (set->Buffers) for (const auto& b : set->Buffers->Backing)
                if (b) ownedAllocations.insert(b->Native.get());
        }
    if (m_Scene) m_Scene->AccountSkins(ownedAllocations);
    if (rays) rays->CollectAllocations(ownedAllocations);
    for(const auto& weak:m_AttachmentGenerations)if(auto generation=weak.lock())
        for(const auto& target:generation->Targets)if(target)ownedAllocations.insert(target.get());
    uint64_t ownedBytes=0;for(const auto* allocation:ownedAllocations)ownedBytes+=allocation->allocatedSize();
    const uint64_t uiBytes = m_Editor ? ImGui_ImplMetal4_ResourceBytes() : 0;
    const bool sampleNative = admit || m_MemoryTrace;
    const uint64_t nativeBytes = sampleNative ? m_Device->currentAllocatedSize() : 0;
    if (m_MemoryTrace) {
        std::map<const MTL::Allocation*, const char*> roles;
        for (const auto& weak : m_AttachmentGenerations)
            if (auto generation = weak.lock())
                for (const auto& target : generation->Targets)
                    if (target) roles.emplace(target.get(), generation->Role);
        for (const auto& weak : m_AOGenerations)
            if (auto ao = weak.lock())
                for (auto* texture : ao->Textures())
                    if (texture) roles.emplace(texture, "ao_compute");
        struct Totals { uint64_t Active=0, Other=0, Count=0; };
        std::map<std::string, Totals> totals;
        for (const auto* allocation : ownedAllocations) {
            const auto role = roles.find(allocation);
            auto& subtotal = totals[role == roles.end() ? "other_frame_resources" : role->second];
            (allocations.count(allocation) ? subtotal.Active : subtotal.Other) += allocation->allocatedSize();
            ++subtotal.Count;
        }
        std::printf("METAL_MEMORY serial=%llu tracked=%llu native=%llu recommended=%llu physical=%llu ui=%llu allocators=%llu\n",
            (unsigned long long)m_Serial, (unsigned long long)ownedBytes,
            (unsigned long long)nativeBytes, (unsigned long long)m_WorkingSet,
            (unsigned long long)m_PhysicalMemory, (unsigned long long)uiBytes, (unsigned long long)allocators);
        for (const auto& [role, total] : totals)
            std::printf("METAL_MEMORY_ROLE %s count=%llu active=%llu other=%llu\n", role.c_str(),
                (unsigned long long)total.Count, (unsigned long long)total.Active, (unsigned long long)total.Other);
    }
    if (admit && (ownedBytes + uiBytes > m_TrackedBudget || nativeBytes > m_NativeBudget || allocators > AllocatorLimit)) {
        // Idle optional backing must never starve the next conventional frame.
        if (TrimDirectionalStorage()) return Account(preparing, admit, rays);
        std::lock_guard<std::mutex> lock(m_Observer->Mutex);
        ++m_Observer->Value.MemoryRejections;
        throw MetalMemoryAdmissionError(fmt::format(
            "Metal resource admission exceeded: tracked {}/{}, native {}/{}, allocator {}/{} bytes (working-set guidance {})",
            ownedBytes + uiBytes, m_TrackedBudget, nativeBytes, m_NativeBudget, allocators, AllocatorLimit, m_WorkingSet));
    }
    uint64_t attachmentBytes = 0, generations = 0;
    for (const auto& weak : m_AttachmentGenerations) if (auto generation = weak.lock()) {
        ++generations;
        for (const auto& target : generation->Targets) if (target) attachmentBytes += target->allocatedSize();
    }
    std::lock_guard<std::mutex> lock(m_Observer->Mutex); auto& s=m_Observer->Value;
    s.ImGuiResourceBytes=uiBytes; s.PeakImGuiResourceBytes=std::max(s.PeakImGuiResourceBytes,uiBytes);
    s.AttachmentBytes=attachmentBytes; s.AttachmentGenerations=generations;
    s.PeakAttachmentBytes=std::max(s.PeakAttachmentBytes,attachmentBytes);
    s.ResourceBytes=resources; s.AllocatorBytes=allocators; s.ResidencyAllocations=m_Residency->allocationCount()+quadAllocations;
    s.TrackedBytes = ownedBytes + uiBytes;
    if (sampleNative) s.NativeBytes = nativeBytes;
    s.PeakTrackedBytes = std::max(s.PeakTrackedBytes, s.TrackedBytes);
    s.PeakNativeBytes = std::max(s.PeakNativeBytes, nativeBytes);
    s.PeakResourceBytes=std::max(s.PeakResourceBytes,resources); s.PeakAllocatorBytes=std::max(s.PeakAllocatorBytes,allocators);
}
void MetalDevice::EncodeTransfers(Frame& f,uint64_t serial) {
    auto* words=static_cast<uint32_t*>(f.Upload->contents());
    std::memset(words,0,ProofBytes); std::memset(f.Readback->contents(),0xcd,ProofBytes);
    auto* encoder=m_Commands->computeCommandEncoder();
    Require(encoder!=nullptr,"Metal 4 transfer encoder unavailable");
    encoder->setLabel(Label("M1 Metal 4 transfer: write / barrier / read, twice"));
    encoder->setArgumentTable(f.Arguments.get());
    for(unsigned version=0;version<2;++version) {
        // The second CPU update occurs after encoding consumption of the first.
        // Separate slices preserve both values until the GPU completes this frame.
        for(size_t i=0;i<WordBytes/4;++i) words[version*WordBytes/4+i]=Pattern(serial,version,i);
        auto texOffset=TextureBase+version*ImageBytes;
        for(size_t y=0;y<Side;++y) for(size_t x=0;x<Side;++x)
            words[(texOffset+y*RowBytes)/4+x]=Pattern(serial,version,100+y*Side+x);
        encoder->copyFromBuffer(f.Upload.get(),version*WordBytes,f.Private.get(),0,WordBytes);
        encoder->copyFromBuffer(f.Upload.get(),texOffset,RowBytes,0,MTL::Size{Side,Side,1},f.Texture.get(),0,0,MTL::Origin{0,0,0});
        encoder->barrierAfterEncoderStages(MTL::StageBlit,MTL::StageBlit,MTL4::VisibilityOptionDevice);
        encoder->copyFromBuffer(f.Private.get(),0,f.Readback.get(),version*WordBytes,WordBytes);
        encoder->copyFromTexture(f.Texture.get(),0,0,MTL::Origin{0,0,0},MTL::Size{Side,Side,1},f.Readback.get(),texOffset,RowBytes,0);
        // Also covers previous-version reads before overwriting the same private storage.
        encoder->barrierAfterEncoderStages(MTL::StageBlit,MTL::StageBlit,MTL4::VisibilityOptionDevice);
    }
    encoder->endEncoding();
}
void MetalDevice::Verify(Frame& f) {
    bool valid=true;
    if(m_Transfers) {
        const auto* words=static_cast<const uint32_t*>(f.Readback->contents());
        for(unsigned v=0;v<2;++v) {
            for(size_t i=0;i<WordBytes/4;++i) valid &= words[v*WordBytes/4+i]==Pattern(f.Serial,v,i);
            for(size_t y=0;y<Side;++y) for(size_t x=0;x<Side;++x)
                valid &= words[(TextureBase+v*ImageBytes+y*RowBytes)/4+x]==Pattern(f.Serial,v,100+y*Side+x);
        }
    }
    std::lock_guard<std::mutex> lock(m_Observer->Mutex); auto& s=m_Observer->Value;
    ++s.Completed; --s.InFlight;
    if(m_Transfers&&valid) ++s.Verified;
    if(!valid) { ++s.Errors; s.Error="Frame-tagged Metal 4 transfer mismatch at frame "+std::to_string(f.Serial); }
    f.Completion->GPU=true; if(f.Completion->Presented) ++s.CompletedPresented;
    if(m_Transfers) std::printf("M1_GPU frame=%llu verified=%d\n",static_cast<unsigned long long>(f.Serial),int(valid));
}
bool MetalDevice::WaitForProgress(std::chrono::steady_clock::time_point deadline) {
    // Poll retires in queue order. Only the device thread rotates slots.
    for (size_t i=0;i<m_Frames.size();++i) {
        const auto& slot=m_Frames[(m_Next+i)%m_Frames.size()];
        if (!slot.Pending) continue;
        std::unique_lock<std::mutex> lock(m_Observer->Mutex);
        if (!m_Observer->Changed.wait_until(lock,deadline,[&] { return slot.Submission->Feedback.load(); }))
            return false;
        lock.unlock();
        // Feedback can precede the queue event. Never spin on a reported receipt.
        if (m_Completed->signaledValue()>=slot.Serial) return true;
        const auto left=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now());
        return left.count()>0 && m_Completed->waitUntilSignaledValue(slot.Serial,uint64_t(left.count()));
    }
    return false;
}

void MetalDevice::Poll() {
    // Queue signalEvent is ordered AFTER all work in the corresponding commit.
    // Neither feedback delivery nor drawable acquisition alone permits CPU access.
    const uint64_t completed=m_Completed->signaledValue();
    if (m_Scene) m_Scene->Collect();
    m_Registry.Collect();
    // Retire in submission order even if feedback callbacks arrive out of
    // order. A later readback cannot escape before its producer is known good.
    for (size_t i = 0; i < m_Frames.size(); ++i) {
        auto& f = m_Frames[(m_Next + i) % m_Frames.size()];
        if (!f.Pending) continue;
        if (!f.Submission->Retired(completed)) break;
        if (!f.Submission->Valid(completed)) {
            if (f.Quad && f.Quad->FeedbackError->empty()) *f.Quad->FeedbackError = "Metal device epoch failed";
            for (const auto& scene : f.EditorFrames)
                if (scene->DisplaySource) *scene->DisplaySource->FeedbackError = "Metal device epoch failed";
        }
        if (f.Submission->Valid(completed)) {
            auto retire=[](const auto& frame) {
                if (!frame) return;
                const auto& display=frame->SpatialSource ? frame->SpatialSource : frame;
                if (display->Path) display->Path->Signal(MetalRenderer2DFrame::PathTicket::Retired);
            };
            retire(f.Quad);
            for (const auto& editor:f.EditorFrames) retire(editor->DisplaySource);
        }
        if (f.EditorResidency && f.EditorCounters && m_EditorTimestampFrequency) {
            auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
            // The slot completion event precedes all CPU counter access. Metal's
            // boundary timestamps may include later overlapping work; these are
            // completion intervals, never exclusive pass costs.
            auto counters = NS::RetainPtr(f.EditorCounters->resolveCounterRange(NS::Range{0,3}));
            if (counters && counters->length() == 3*sizeof(MTL4::TimestampHeapEntry)) {
                MTL4::TimestampHeapEntry entries[3]; std::memcpy(entries,counters->bytes(),sizeof(entries));
                std::printf("M5_EDITOR_GPU_PHASE frame=%llu frequency=%llu start=%llu scene_complete=%llu imgui_complete=%llu\n",
                    (unsigned long long)f.Serial,(unsigned long long)m_EditorTimestampFrequency,(unsigned long long)entries[0].timestamp,
                    (unsigned long long)entries[1].timestamp,(unsigned long long)entries[2].timestamp);
            }
        }
        if (f.PresentationCounters && !f.TimedRasterPasses.empty()) {
            const auto count=2*f.TimedRasterPasses.size();
            auto values=NS::RetainPtr(f.PresentationCounters->resolveCounterRange(NS::Range{2,count}));
            if (values && values->length()==count*sizeof(MTL4::TimestampHeapEntry)) {
                const auto* entries=static_cast<const MTL4::TimestampHeapEntry*>(values->bytes());
                for (size_t i=0;i<f.TimedRasterPasses.size();++i)
                    std::printf("F22_RASTER frame=%llu role=%s gpu_ms=%.6f\n",(unsigned long long)f.Serial,
                        f.TimedRasterPasses[i],1000.*(entries[2*i+1].timestamp-entries[2*i].timestamp)/m_PresentationFrequency);
            }
            f.TimedRasterPasses.clear();
        }
        // The directional dispatch and raster draw share one completion.
        const bool standalone = f.Rays && !f.Quad;
        if (f.Rays) {
            f.Rays->Complete(f.Submission->Valid(completed));
            f.Rays.reset();
        }
        if (standalone) {
            std::lock_guard<std::mutex> lock(m_Observer->Mutex);
            ++m_Observer->Value.Completed;
            --m_Observer->Value.InFlight;
        } else if(f.Quad) {
            if (f.PresentationCounters && f.Quad->OutputShader) {
                auto values = NS::RetainPtr(f.PresentationCounters->resolveCounterRange(NS::Range{0,2}));
                if (values && values->length()==2*sizeof(MTL4::TimestampHeapEntry)) {
                    MTL4::TimestampHeapEntry entry[2]; std::memcpy(entry, values->bytes(), sizeof(entry));
                    if (entry[1].timestamp >= entry[0].timestamp)
                        std::printf("F22_DISPLAY frame=%llu gpu_ms=%.6f\n",(unsigned long long)f.Serial,
                            1000.*(entry[1].timestamp-entry[0].timestamp)/m_PresentationFrequency);
                }
            }
            f.Quad->Complete();
            if (C1::active && C1::active->root==f.Quad.get())
                C1::active->Completed(f.Submission.get(),completed);
            if (f.PresentationCounters) {
                const auto& view=f.Quad->SpatialSource ? f.Quad->SpatialSource : f.Quad;
                const auto emit=[&](const char* name,double ms) {
                    std::printf("F22_EFFECT frame=%llu role=%s gpu_ms=%.6f\n",(unsigned long long)f.Serial,name,ms);
                };
                if(view->ExposureMeter && view->ExposureMeter->Timing) emit("exposure",view->ExposureMeter->Timing->Milliseconds);
                if(view->Defocus && view->Defocus->Timing) {
                    const char* names[]={"focus_tiles","focus_dilate","focus_prefilter","focus_gather"};
                    for(unsigned i=0;i<4;++i)emit(names[i],view->Defocus->Timing->Milliseconds[i]);
                }
                if(view->Shutter && view->Shutter->Timing) {
                    const char* names[]={"shutter_tiles","shutter_dilate","shutter_filter"};
                    for(unsigned i=0;i<3;++i)emit(names[i],view->Shutter->Timing->Milliseconds[i]);
                }
                if(view->BloomMetrics && view->BloomMetrics->Valid) {
                    const char* names[]={"bloom_extract","bloom_down","bloom_up","world_presentation"};
                    for(unsigned i=0;i<4;++i)emit(names[i],view->BloomMetrics->Milliseconds[i]);
                }
                if(view->Lens && view->Lens->Timing) emit("flare",view->Lens->Timing->Milliseconds);
            }
            if (m_Trace) std::printf("M2C_GPU frame=%llu completed=1\n", (unsigned long long)f.Serial);
            f.Quad.reset(); // Only completed work releases shaders, versions and frame allocations.
            std::lock_guard<std::mutex> lock(m_Observer->Mutex);
            ++m_Observer->Value.Completed; --m_Observer->Value.InFlight;
            if (f.Completion) { f.Completion->GPU = true; if (f.Completion->Presented) ++m_Observer->Value.CompletedPresented; }
        } else Verify(f);
        for (const auto& editor : f.EditorFrames) editor->ResolveAmbientOcclusionTimings();
        for (const auto& editor : f.EditorFrames) if (editor->DisplaySource) editor->DisplaySource->Complete();
        if (f.EditorCapture) {
            for (size_t image = 0; image < f.EditorCapture->Images.size(); ++image) {
                auto& result = f.EditorCapture->Images[image];
                const size_t row = (size_t(result.Width)*4+255)&~size_t(255);
                const auto* bytes = static_cast<const uint8_t*>(f.EditorCaptureBuffers[image]->contents());
                for (size_t y=0; y<result.Height; ++y) std::memcpy(result.BGRA.data()+y*result.Width*4,bytes+y*row,size_t(result.Width)*4);
            }
            if (!m_DrawableCaptureDirectory.empty()) {
                for (const auto& image : f.EditorCapture->Images) {
                    const auto filename=std::to_string(f.Serial)+"-"+std::to_string(image.Viewport)+"-"+
                        std::to_string(image.Width)+"x"+std::to_string(image.Height)+".bgra";
                    std::ofstream file(m_DrawableCaptureDirectory/filename,std::ios::binary);
                    file.write(reinterpret_cast<const char*>(image.BGRA.data()), image.BGRA.size());
                    Require(bool(file),"Cannot write diagnostic drawable capture");
                }
            }
            f.EditorCapture->Completed = true;
        }
        f.EditorCapture.reset(); f.EditorCaptureBuffers.clear();
        f.EditorFrames.clear(); f.EditorTextures.clear(); f.EditorDrawables.clear(); f.EditorLayers.clear(); f.EditorResidency.reset(); f.DrawableResidency.reset();
        f.Pending=false;
        if (C1::active && C1::active->receipt==f.Submission.get())
            C1::active->retired=!f.Quad;
    }
    // Keep a short toggle window without aging out spare slots during play.
    for (auto& set : m_DirectionalPool)
        if (set && set.use_count() == 1 && (TrimIdleMemory() || m_Serial >= set->LastRequest + 32) &&
            (!set->LastUse || set->LastUse->Retired(completed))) set.reset();
    Account();
}
void MetalDevice::Present(const std::shared_ptr<CA::MetalLayer>& layer,uint32_t w,uint32_t h,uint32_t lw,uint32_t lh,double scale,bool visible,bool limitTo30FPS) {
    if(m_Stopped) return;
    if (m_Editor) {
        if (m_Override) { w=m_Width; h=m_Height; m_Override=false; layer->setDrawableSize(CGSize{double(w),double(h)}); }
        {
            std::lock_guard<std::mutex> lock(m_Observer->Mutex); auto& state=m_Observer->Value;
            state.PixelWidth=w; state.PixelHeight=h; state.LogicalWidth=lw; state.LogicalHeight=lh; state.BackingScale=scale; state.VSync=layer->displaySyncEnabled();
            if (!visible && m_Serial) ++state.SkippedHidden;
            if (state.Errors) throw std::runtime_error(state.Error);
        }
        try { PresentEditor(layer, visible); }
        catch (const MetalMemoryAdmissionError& error) { ReportPresentationRejection(error); }
        return;
    }
    const auto cpuStart=std::chrono::steady_clock::now();
    const bool audit = m_Trace && std::getenv("HAZEL_PAVILION_AUDIT");
    const double mediaStart = audit ? CACurrentMediaTime() : 0;
    auto pool=NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    Poll();
    const auto polled=std::chrono::steady_clock::now();
    auto scene = std::move(m_PresentFrame);
    if(m_Override) { w=m_Width; h=m_Height; m_Override=false; layer->setDrawableSize(CGSize{double(w),double(h)}); }
    {
        std::lock_guard<std::mutex> lock(m_Observer->Mutex); auto& s=m_Observer->Value;
        s.PixelWidth=w; s.PixelHeight=h; s.LogicalWidth=lw; s.LogicalHeight=lh; s.BackingScale=scale;
        s.VSync=layer->displaySyncEnabled();
        if(s.Errors) throw std::runtime_error(s.Error);
        if(!w||!h) { ++s.SkippedZero; return; }
        if(!visible && m_Serial) { ++s.SkippedHidden; return; } // Submit the first frame before relying on Cocoa occlusion.
        if(m_Frames[m_Next].Pending) { ++s.SkippedBusy; return; } // no global CPU wait in normal frames
        ++s.Reservations;
    }
    if (!m_DrawableCaptureDirectory.empty() && layer->framebufferOnly()) layer->setFramebufferOnly(false);
    auto drawable=NS::RetainPtr(m_SkipDrawable?nullptr:layer->nextDrawable()); m_SkipDrawable=false;
    const auto acquired=std::chrono::steady_clock::now();
    if(!drawable) { std::lock_guard<std::mutex> lock(m_Observer->Mutex); ++m_Observer->Value.SkippedUnavailable; ++m_Observer->Value.AbortedReservations; return; }
    Require(drawable->texture()->width()==w&&drawable->texture()->height()==h,"CAMetalLayer drawable extent differs from framebuffer pixels");
    if (scene && (scene->Presentation.Allocation != glm::uvec2(w, h))) {
        std::lock_guard<std::mutex> lock(m_Observer->Mutex); ++m_Observer->Value.AbortedReservations; return;
    }
    if (scene && m_Trace) {
        const auto& world = scene->SpatialSource ? scene->SpatialSource : scene;
        auto* color = world->Attachments->Targets[0].get();
        const auto& targets=world->Attachments->Targets;
        std::printf("F22_ATTACH id=%lux%lu depth=%lux%lu scene_triplet_bytes=%llu drawable_bytes=%llu\n",
            (unsigned long)targets[1]->width(), (unsigned long)targets[1]->height(),
            (unsigned long)targets[2]->width(), (unsigned long)targets[2]->height(),
            (unsigned long long)(color->allocatedSize()+targets[1]->allocatedSize()+targets[2]->allocatedSize()),
            (unsigned long long)drawable->texture()->allocatedSize());
        std::printf("F22_PLAYER scene=%lux%lu output=%lux%lu active=%u,%u,%u,%u\n",
            (unsigned long)color->width(), (unsigned long)color->height(),
            (unsigned long)drawable->texture()->width(), (unsigned long)drawable->texture()->height(),
            scene->Presentation.Origin.x, scene->Presentation.Origin.y, scene->Presentation.Extent.x, scene->Presentation.Extent.y);
    }
    if (scene) {
        auto& slot=m_Frames[m_Next];
        slot.Renderer2DCursor=0;slot.LocalLightCursor=0;
        try { PrepareAndAdmit(scene); }
        catch (const MetalMemoryAdmissionError& error) {
            slot.Renderer2DBuffers.clear(); ReportPresentationRejection(error); return;
        }
        catch (...) { slot.Renderer2DBuffers.clear(); Account(); throw; }
    }
    auto& f=m_Frames[m_Next];
    if (scene && CapturePresentationFrame()) {
        const size_t row=(size_t(w)*4+255)&~size_t(255);
        auto buffer=AcquireRenderer2DBuffer(row*h);
        scene->Residency->addAllocation(buffer.get()); scene->Residency->commit();
        f.EditorCaptureBuffers.push_back(std::move(buffer));
        f.EditorCapture=std::make_shared<MetalEditorCapture>();
        f.EditorCapture->Images.push_back({0,w,h,std::vector<uint8_t>(size_t(w)*h*4)});
    }
    auto desc=NS::TransferPtr(MTL::ResidencySetDescriptor::alloc()->init());
    NS::Error* error=nullptr;
    auto resident=NS::TransferPtr(m_Device->newResidencySet(desc.get(),&error));
    Require(bool(resident),"Cannot allocate drawable residency");
    resident->addAllocation(drawable->texture());
    resident->commit();
    f.Allocator->reset(); // Poll proved the previous submission no longer uses this allocator/storage.
    const auto serial=m_Serial+1;
    const auto prepared=std::chrono::steady_clock::now();
    m_DirectionalRecording.reset();
    ++m_Recording;
    m_Commands->beginCommandBuffer(f.Allocator.get());
    m_Commands->useResidencySet(resident.get());
    const auto label="Hazel Metal 4 frame "+std::to_string(serial);
    m_Commands->setLabel(Label(label.c_str()));
    if(m_Transfers) EncodeTransfers(f,serial);
    if (scene) {
        m_Commands->useResidencySet(scene->Residency.get());
        EncodeRenderer2DFrame(scene);
    }
    auto pass=NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
    auto* color=pass->colorAttachments()->object(0);
    color->setTexture(drawable->texture()); color->setLoadAction(MTL::LoadActionClear);
    color->setStoreAction(MTL::StoreActionStore);
    color->setClearColor(scene && scene->Presentation.Extent != scene->Presentation.Allocation ? MTL::ClearColor(0,0,0,1) : m_Clear);
    if (color->texture()!=drawable->texture() || color->loadAction()!=MTL::LoadActionClear ||
        color->storeAction()!=MTL::StoreActionStore || color->level() || color->slice() ||
        (scene && (!scene->Player || !scene->Player->Matches(*scene) || scene->StoredReceiver!=m_Recording ||
                   (scene->Player->Scaler && scene->ScaledRecording!=m_Recording)))) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Player drawable handoff");
    }
    auto* render=m_Commands->renderCommandEncoder(pass.get());
    Require(render!=nullptr,"Metal 4 presentation encoder unavailable");
    render->setLabel(Label(scene ? "Hazel DisplayOutput to BGRA8 drawable" : "M1 native CAMetalLayer clear/present"));
    if (scene) {
        render->barrierAfterQueueStages(MTL::StageAll, MTL::StageFragment, MTL4::VisibilityOptionDevice);
        render->setRenderPipelineState(scene->OutputShader->Pipeline());
        const auto& output = scene->Player->Fit;
        render->setViewport({double(output.Origin.x), double(output.Origin.y), double(output.Extent.x), double(output.Extent.y), 0, 1});
        render->setCullMode(MTL::CullModeNone);
        render->setArgumentTable(scene->OutputArguments.get(), MTL::RenderStageFragment);
        if (f.PresentationCounters) {
            f.PresentationCounters->invalidateCounterRange(NS::Range{0,2});
            render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, f.PresentationCounters.get(), 0);
        }
        render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
        if (f.PresentationCounters)
            render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, f.PresentationCounters.get(), 1);
    }
    render->endEncoding();
    if (f.EditorCapture) {
        auto* copy=m_Commands->computeCommandEncoder();
        Require(copy!=nullptr,"Cannot encode diagnostic drawable capture");
        copy->barrierAfterQueueStages(MTL::StageAll,MTL::StageBlit,MTL4::VisibilityOptionDevice);
        copy->copyFromTexture(drawable->texture(),0,0,{0,0,0},{w,h,1},f.EditorCaptureBuffers[0].get(),0,(size_t(w)*4+255)&~size_t(255),0);
        copy->endEncoding();
    }
    m_Commands->endCommandBuffer();
    const auto encoded=std::chrono::steady_clock::now();
    auto observer=m_Observer; auto receipt=std::make_shared<Receipt>();
    const bool proof=m_Transfers || m_Trace;
    const auto path=scene ? (scene->SpatialSource ? scene->SpatialSource : scene)->Path : nullptr;
    drawable->addPresentedHandler(MTL::DrawablePresentedHandlerFunction([observer,receipt,serial,proof,path](MTL::Drawable* d) {
        const double time=d->presentedTime();
        if (time>0 && path) {
            path->Signal(MetalRenderer2DFrame::PathTicket::Visible);
            if (std::getenv("HAZEL_PATH_TRACE"))
                std::printf("PATH_PRESENT frame=%u timestamp=%.9f\n",path->Samples,time);
        }
        std::lock_guard<std::mutex> lock(observer->Mutex); auto& s=observer->Value;
        ++s.PresentationCallbacks;
        if (time>0 && path) ++s.PathPresentations;
        if(time>0) { ++s.Presented; s.LastPresentedTime=time; receipt->Presented=true; if(receipt->GPU) ++s.CompletedPresented; }
        else ++s.ZeroPresentationTime;
        if(proof) std::printf("M1_PRESENT frame=%llu timestamp=%.9f\n",static_cast<unsigned long long>(serial),time);
    }));
    auto options=NS::TransferPtr(MTL4::CommitOptions::alloc()->init());
    auto submission = f.BeginSubmission(m_Registry.Device(), serial);
    options->addFeedbackHandler(MTL4::CommitFeedbackHandlerFunction([observer,serial,proof,submission](MTL4::CommitFeedback* feedback) {
        std::lock_guard<std::mutex> lock(observer->Mutex); ++observer->Value.Feedbacks;
        if(auto* error=feedback->error()) { ++observer->Value.Errors; observer->Value.Error=error->localizedDescription()->utf8String(); }
        submission->Report(!feedback->error());
        if(proof) std::printf("M1_FEEDBACK frame=%llu gpu_start=%.9f gpu_end=%.9f\n",static_cast<unsigned long long>(serial),feedback->GPUStartTime(),feedback->GPUEndTime());
        observer->Changed.notify_all();
    }));
    f.DrawableResidency=std::move(resident);
    m_Queue->wait(drawable.get());
    const MTL4::CommandBuffer* buffers[]={m_Commands.get()};
    const auto commitStart=std::chrono::steady_clock::now();
    f.Quad=scene;
    m_Queue->commit(buffers,1,options.get());
    const auto committed=std::chrono::steady_clock::now();
    if (auto work = m_DirectionalRecording.lock()) {
        f.Rays = std::move(work);
        f.Rays->Submitted(submission);
        m_RayState=f.Rays->DirectionalState();
    }
    if (scene) scene->MarkMipmapsSubmitted(submission);
    m_Queue->signalDrawable(drawable.get());
    const char* minimumPresentation = audit ? std::getenv("HAZEL_PAVILION_PRESENT_MIN_SECONDS") : nullptr;
    if (limitTo30FPS) drawable->presentAfterMinimumDuration(1.0 / 30.0);
    else if (minimumPresentation) {
        const double duration = std::strtod(minimumPresentation,nullptr);
        if (duration > 0 && duration <= .2) drawable->presentAfterMinimumDuration(duration);
        else drawable->present();
    } else drawable->present();
    m_Queue->signalEvent(m_Completed.get(),serial);
    f.Completion=std::move(receipt); f.Pending=true;
    {
        std::lock_guard<std::mutex> lock(m_Observer->Mutex); auto& s=m_Observer->Value;
        ++s.Submitted; ++s.DrawableSubmissions; ++s.InFlight; s.PeakInFlight=std::max(s.PeakInFlight,s.InFlight);
        if(f.Serial) ++s.SlotReuses;
    }
    f.Serial=serial; m_Serial=serial; m_Next=(m_Next+1)%m_Frames.size(); Account();
    // Offline motion evidence uses consecutive simulation samples even when the
    // GPU would otherwise skip a busy slot. Normal presentation stays asynchronous.
    if (m_CaptureSequence) Require(m_Completed->waitUntilSignaledValue(serial,10000),
        "Timed out capturing a deterministic presentation sequence");
    if (audit) {
        auto seconds=[&](auto point) { return mediaStart + std::chrono::duration<double>(point-cpuStart).count(); };
        if (DaylightTraceEnabled())
            std::printf("DAYLIGHT_CLOCK serial=%llu steady=%.9f media=%.9f\n",(unsigned long long)serial,
                std::chrono::duration<double>(cpuStart.time_since_epoch()).count(),mediaStart);
        std::printf("PAV_SCHEDULE serial=%llu start=%.9f poll_end=%.9f drawable_end=%.9f prepare_end=%.9f encode_end=%.9f commit_start=%.9f commit_end=%.9f end=%.9f depth=%llu\n",
            (unsigned long long)serial,seconds(cpuStart),seconds(polled),seconds(acquired),seconds(prepared),seconds(encoded),
            seconds(commitStart),seconds(committed),seconds(std::chrono::steady_clock::now()),
            (unsigned long long)m_Observer->Snapshot().InFlight);
    }
    if(proof) std::printf("M1_SUBMIT frame=%llu pixels=%ux%u cpu_ms=%.6f\n",static_cast<unsigned long long>(serial),w,h,
        std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-cpuStart).count());
    if(m_Trace && serial%120==0) {
        const auto state=m_Observer->Snapshot();
        std::printf("M3_RESOURCES frame=%llu frame_bytes=%llu attachment_bytes=%llu generations=%llu attachment_allocations=%llu attachment_reuses=%llu buffer_allocations=%llu buffer_reuses=%llu allocator_bytes=%llu inflight=%llu\n",
            (unsigned long long)serial,(unsigned long long)state.ResourceBytes,(unsigned long long)state.AttachmentBytes,
            (unsigned long long)state.AttachmentGenerations,(unsigned long long)state.AttachmentAllocations,
            (unsigned long long)state.AttachmentReuses,(unsigned long long)state.BufferAllocations,
            (unsigned long long)state.BufferReuses,(unsigned long long)state.AllocatorBytes,(unsigned long long)state.InFlight);
    }
}
void MetalDevice::Drain() {
    if(m_Stopped) return;
    auto pool=NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    { std::lock_guard<std::mutex> lock(m_Observer->Mutex); m_Observer->Value.PendingAtShutdown=m_Observer->Value.InFlight; }
    // A global drain is restricted to shutdown. Timeouts never authorize reuse.
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    if(m_Serial) while(!m_Completed->waitUntilSignaledValue(m_Serial,10)) {
        if(std::chrono::steady_clock::now()>=deadline) {
            HZ_CORE_CRITICAL("Metal 4 shutdown did not reach GPU completion; refusing to release in-use resources");
            std::abort();
        }
    }
    Poll(); StopCapture(); m_PresentFrame.reset(); m_OutputShader.reset(); m_OutlineShader.reset(); m_SpatialShader.reset(); m_Stopped=true;
    std::unique_lock<std::mutex> lock(m_Observer->Mutex);
    if(!m_Observer->Changed.wait_for(lock,std::chrono::seconds(5),[&] { return m_Observer->Value.Feedbacks==m_Observer->Value.Submitted; })) {
        ++m_Observer->Value.Errors; m_Observer->Value.Error="Metal 4 commit feedback did not retire during shutdown";
    }
    lock.unlock(); Poll();
    m_RayState.reset();
    m_DirectionalPool = {};
    m_Scene.reset();
    m_Registry.Close();
    for(auto& frame:m_Frames) {frame.Renderer2DBuffers.clear();frame.LocalLightCounters.clear();frame.LocalLightCursor=0;}
    Account(); lock.lock();
    m_Observer->Value.ShutdownComplete=true;
    if (m_Trace) {
        const auto& s = m_Observer->Value;
        if (m_GraphStats.SkinDispatches)
            std::printf("METAL_SKIN dispatches=%llu writes=%llu palettes=%llu peak_tracked=%llu peak_native=%llu\n",
                (unsigned long long)m_GraphStats.SkinDispatches,(unsigned long long)m_GraphStats.SkinBytes,
                (unsigned long long)m_GraphStats.PaletteBytes,(unsigned long long)s.PeakTrackedBytes,
                (unsigned long long)s.PeakNativeBytes);
        std::printf("METAL_FINAL submitted=%llu completed=%llu presented=%llu completed_presented=%llu errors=%llu peak_frame_bytes=%llu peak_attachment_bytes=%llu peak_allocator_bytes=%llu live_attachment_generations=%llu pending_bytes=%llu\n",
            (unsigned long long)s.Submitted, (unsigned long long)s.Completed, (unsigned long long)s.Presented,
            (unsigned long long)s.CompletedPresented, (unsigned long long)s.Errors, (unsigned long long)s.PeakResourceBytes,
            (unsigned long long)s.PeakAttachmentBytes, (unsigned long long)s.PeakAllocatorBytes,
            (unsigned long long)s.AttachmentGenerations, (unsigned long long)s.ResourceBytes);
    }
}
std::function<void()> MetalDevice::GateQueue() {
    Require(!m_Gate,"M1 queue gate is single-use");
    auto pool=NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    m_Gate=NS::TransferPtr(m_Device->newSharedEvent()); Require(bool(m_Gate),"Cannot allocate diagnostic queue gate");
    m_Queue->wait(m_Gate.get(),1);
    auto gate=m_Gate; return [gate] { gate->setSignaledValue(1); };
}
void MetalDevice::StartCapture(const std::filesystem::path& path) {
    auto pool=NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    auto* manager=MTL::CaptureManager::sharedCaptureManager();
    Require(manager->supportsDestination(MTL::CaptureDestinationGPUTraceDocument),"GPU trace capture unsupported; set MTL_CAPTURE_ENABLED=1 before launch");
    auto desc=NS::TransferPtr(MTL::CaptureDescriptor::alloc()->init());
    desc->setCaptureObject(m_Queue.get()); desc->setDestination(MTL::CaptureDestinationGPUTraceDocument);
    desc->setOutputURL(NS::URL::fileURLWithPath(Label(path.c_str())));
    NS::Error* error=nullptr;
    if(!manager->startCapture(desc.get(),&error)) throw std::runtime_error(error?error->localizedDescription()->utf8String():"Cannot start GPU capture");
    m_Capturing=true;
}
void MetalDevice::StopCapture() { if(m_Capturing) { MTL::CaptureManager::sharedCaptureManager()->stopCapture(); m_Capturing=false; } }
}
