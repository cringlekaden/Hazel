#include "MetalDevice.h"
#include "MetalAcceleration.h"
#include "MetalMemoryAdmissionError.h"
#include "MetalFramebuffer.h"
#include "MetalRenderer2DFrame.h"
#include "MetalRendererAPI.h"
#include "MetalSurface.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "Hazel/ImGui/Backends/imgui_impl_metal4.h"
#include <imgui.h>
#include <GLFW/glfw3.h>
#import <Metal/Metal.h>
#include <stdexcept>
#include <algorithm>
#include <unordered_set>
#include <chrono>
#include <cstdio>
#include <utility>
#include <cmath>

#if !__has_feature(objc_arc)
#error Hazel Metal editor ownership requires Objective-C ARC
#endif

namespace Hazel {
namespace {
struct EditorSurface {
    GLFWwindow* Window = nullptr;
    std::shared_ptr<CA::MetalLayer> Layer;
    bool First = true;
    ~EditorSurface() { if (Layer) DetachMetalLayer(Window, Layer.get()); }
};
void CreateEditorWindow(ImGuiViewport* viewport) {
    auto& backend = static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    auto surface = std::make_unique<EditorSurface>();
    surface->Window = static_cast<GLFWwindow*>(viewport->PlatformHandle);
    surface->Layer = AttachMetalLayer(surface->Window, backend.Device()->NativeDevice());
    viewport->RendererUserData = surface.release();
}
void DestroyEditorWindow(ImGuiViewport* viewport) {
    delete static_cast<EditorSurface*>(viewport->RendererUserData);
    viewport->RendererUserData = nullptr;
}
void Check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
}
static void AbandonEditor(const std::vector<std::shared_ptr<MetalRenderer2DFrame>>& scenes)
{
    for (const auto& frame : scenes) {
        if (frame->Export) frame->Export->Abandoned=true;
        if (frame->DisplaySource && frame->DisplaySource->Result) {
            frame->DisplaySource->Result->Error="Not submitted";
            frame->DisplaySource->Result->Completed=true;
        }
    }
}
void MetalDevice::EnableEditorReadback() {
    Check(m_Editor && !m_Stopped && m_Serial == 0, "Configure diagnostic editor drawables before first submission");
    m_EditorReadbackEnabled = true;
}
std::shared_ptr<MetalEditorCapture> MetalDevice::CaptureEditorFrame() {
    Check(m_Editor && m_EditorReadbackEnabled && !m_Stopped && !m_EditorCapture, "Editor capture requires an initialized renderer and no pending request");
    m_EditorCapture = std::make_shared<MetalEditorCapture>(); return m_EditorCapture;
}
void MetalDevice::InitEditor() {
    Check(!m_Editor && !m_Stopped, "Metal editor initialization requires a live device");
    Check(ImGui_ImplMetal4_Init((__bridge id<MTLDevice>)m_Device.get(), (__bridge id<MTL4CommandQueue>)m_Queue.get(), int(m_Frames.size())), "Cannot initialize ImGui Metal 4 renderer");
    try { Check(ImGui_ImplMetal4_CreateDeviceObjects((__bridge id<MTLDevice>)m_Device.get()), "Cannot create ImGui Metal 4 device resources"); }
    catch (...) { ImGui_ImplMetal4_Shutdown(); throw; }
    if (!m_DrawableCaptureDirectory.empty()) m_EditorReadbackEnabled=true;
    if (m_Trace) {
        m_EditorTimestampFrequency = m_Device->queryTimestampFrequency();
        auto descriptor = NS::TransferPtr(MTL4::CounterHeapDescriptor::alloc()->init());
        descriptor->setType(MTL4::CounterHeapTypeTimestamp); descriptor->setCount(3);
        for (auto& frame : m_Frames) {
            NS::Error* error = nullptr;
            frame.EditorCounters = NS::TransferPtr(m_Device->newCounterHeap(descriptor.get(), &error));
            if (!frame.EditorCounters) m_EditorTimestampFrequency = 0;
        }
        if (!m_EditorTimestampFrequency) {
            for (auto& frame : m_Frames) frame.EditorCounters.reset();
            std::printf("M5_EDITOR_COUNTERS unavailable\n");
        }
    }
    auto& platform = ImGui::GetPlatformIO();
    platform.Renderer_CreateWindow = CreateEditorWindow;
    platform.Renderer_DestroyWindow = DestroyEditorWindow;
    m_Editor = true;
}
void MetalDevice::ShutdownEditor() {
    if (!m_Editor) return;
    if (m_EditorCapture) {
        m_EditorCapture->Fail();
        m_EditorCapture.reset();
    }
    AbandonEditor(m_EditorFrames);
    m_EditorFrames.clear(); m_EditorTextures.clear(); // discard unsubmitted packets only
    Drain(); // shutdown only: retire all consumers before fonts, surfaces and UI storage
    for (auto& frame : m_Frames) frame.EditorCounters.reset();
    ImGui::DestroyPlatformWindows();
    for (auto& sampler : m_EditorOutputSamplers) sampler.reset();
    ImGui_ImplMetal4_Shutdown();
    auto& platform = ImGui::GetPlatformIO();
    platform.Renderer_CreateWindow = nullptr;
    platform.Renderer_DestroyWindow = nullptr;
    m_EditorFrames.clear(); m_EditorTextures.clear(); m_EditorQueued = false; m_Editor = false;
    Account();
    if (m_Trace) {
        const auto state = m_Observer->Snapshot();
        std::printf("M5_IMGUI_FINAL bytes=%llu peak_bytes=%llu\n", (unsigned long long)state.ImGuiResourceBytes, (unsigned long long)state.PeakImGuiResourceBytes);
    }
}
void MetalDevice::QueueEditorTextures(std::vector<EditorTexture> textures) {
    Check(m_Editor && !m_EditorQueued, "Finish the prior Metal editor presentation before queuing another");
    m_EditorTextures = std::move(textures); m_EditorQueued = true;
}
// The same immutable version may appear in several scene packets and
// detached hosts. Admit one mip request per backing. Prior queue writers
// import their receipt, and an earlier encoder in this recording can satisfy
// the request before UI encoding without a second write.
static std::vector<MetalImageLease> EditorMipRequests(
    const std::vector<std::shared_ptr<const MetalTextureVersion>>& versions,
    const std::shared_ptr<GPU::Epoch>& device, uint64_t submitted, uint64_t recording,
    GPU::GraphInspection* inspection, uint64_t& packet)
{
    using namespace GPU;
    Graph graph;
    Pass generate{"editor mips",Operation::Transfer,{},{}};
    Pass sample{"editor samples",Operation::Graphics,{},{},true};
    std::unordered_set<const void*> seen;
    for (const auto& version : versions) {
        if (version->Texture->mipmapLevelCount()==1 || version->LevelsReady) continue;
        if (!seen.insert(version->Texture.get()).second) continue;
        version->DeclareImage(graph,generate,sample,Stage::Fragment);
    }
    if (sample.Uses.empty()) return {};
    if (!generate.Uses.empty()) graph.Passes.push_back(std::move(generate));
    graph.Passes.push_back(std::move(sample));
    const auto plan=std::move(graph).Compile(device,submitted);
    std::vector<MetalImageLease> requests;
    for (const auto& edge : plan.Edges) {
        const auto& resource=plan.Resources[edge.ResourceIndex];
        if (edge.Type!=Hazard::RAW || edge.Source!=Stage::Transfer || edge.Destination!=Stage::Fragment ||
            edge.Region.First!=1 || edge.Region.Count!=resource.Extent-1)
            throw std::invalid_argument("Invalid editor mip dependency");
        requests.push_back(std::static_pointer_cast<const Realization<Kind::Image,MetalImage>>(resource.Storage));
    }
    if (inspection) packet=inspection->Capture(plan,"ui-mips",submitted+1,recording);
    return requests;
}
void MetalDevice::PresentEditor(const std::shared_ptr<CA::MetalLayer>& mainLayer, bool visible) {
    const auto cpuStart = std::chrono::steady_clock::now();
    Poll(); // retire completed consumers even when the main editor is minimized
    const auto retired = std::chrono::steady_clock::now();
    if (!m_EditorQueued) return;
    m_EditorQueued = false;
    auto scenes = std::exchange(m_EditorFrames, {});
    struct Pending {
        std::vector<std::shared_ptr<MetalRenderer2DFrame>>& Scenes;
        Frame* Slot = nullptr;
        bool Submitted = false;
        ~Pending() {
            if (Submitted) return;
            AbandonEditor(Scenes);
            if (Slot && !Slot->Pending) {
                Slot->EditorFrames.clear(); Slot->EditorTextures.clear(); Slot->EditorDrawables.clear(); Slot->EditorLayers.clear();
                Slot->EditorResidency.reset();
                Slot->Renderer2DBuffers.clear();
            }
        }
    } pending{scenes};
    auto textures = std::move(m_EditorTextures);
    if (m_SkipDrawable) {
        m_SkipDrawable=false;
        std::lock_guard<std::mutex> lock(m_Observer->Mutex); ++m_Observer->Value.SkippedUnavailable;
        return;
    }
    auto& slot = m_Frames[m_Next];
    if (slot.Pending) return; // bounded nonblocking admission; no allocator or UI buffer reuse
    auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    struct View { uint32_t ID; ImDrawData* Draw; NS::SharedPtr<CA::MetalDrawable> Drawable; std::shared_ptr<CA::MetalLayer> Layer; };
    std::vector<View> views;
    uint64_t geometryBytes = 0;
    for (auto* viewport : ImGui::GetPlatformIO().Viewports) {
        if (!viewport->DrawData || viewport->DrawData->TotalVtxCount == 0) continue;
        geometryBytes += uint64_t(viewport->DrawData->TotalVtxCount) * sizeof(ImDrawVert) + uint64_t(viewport->DrawData->TotalIdxCount) * 4;
        Check(geometryBytes <= 64ULL * 1024 * 1024, "Editor geometry exceeds 64 MiB per frame");
        if (viewport == ImGui::GetMainViewport() && !visible && m_Serial) continue;
        auto layer = mainLayer;
        if (viewport != ImGui::GetMainViewport()) {
            auto* surface = static_cast<EditorSurface*>(viewport->RendererUserData);
            if (!surface) continue;
            const auto size = UpdateMetalLayer(surface->Window, surface->Layer.get());
            if (!size.Width || !size.Height || (!size.Visible && !surface->First)) continue;
            surface->First = false; layer = surface->Layer;
            layer->setDisplaySyncEnabled(mainLayer->displaySyncEnabled());
        }
        if (m_EditorReadbackEnabled && layer->framebufferOnly()) layer->setFramebufferOnly(false);
        const auto size = layer->drawableSize();
        if (size.width <= 0 || size.height <= 0) continue;
        auto drawable = NS::RetainPtr(layer->nextDrawable());
        if (!drawable) continue;
        // Cocoa may change the backing extent after ImGui built this frame.
        // Never encode stale viewport/scissor dimensions into the new drawable.
        // The next GLFW/ImGui frame rebuilds layout for the new native extent.
        const auto* draw = viewport->DrawData;
        const double expectedWidth = std::floor(double(draw->DisplaySize.x) * draw->FramebufferScale.x + .5);
        const double expectedHeight = std::floor(double(draw->DisplaySize.y) * draw->FramebufferScale.y + .5);
        if (expectedWidth != double(drawable->texture()->width()) || expectedHeight != double(drawable->texture()->height())) {
            if (m_Trace) std::printf("M5_EDITOR_EXTENT_SKIP viewport=%u expected=%.0fx%.0f actual=%lux%lu\n",viewport->ID,expectedWidth,expectedHeight,
                (unsigned long)drawable->texture()->width(),(unsigned long)drawable->texture()->height());
            std::lock_guard<std::mutex> lock(m_Observer->Mutex); ++m_Observer->Value.SkippedUnavailable;
            continue;
        }
        views.push_back({viewport->ID,viewport->DrawData, std::move(drawable), std::move(layer)});
    }
    if (views.empty()) return;
    const auto acquired = std::chrono::steady_clock::now();
    Check(views.size() <= 64 && scenes.size() <= 64, "Metal editor exceeds 64 visible hosts or producer passes");
    auto descriptor = NS::TransferPtr(MTL::ResidencySetDescriptor::alloc()->init());
    NS::Error* error = nullptr;
    auto residency = NS::TransferPtr(m_Device->newResidencySet(descriptor.get(), &error));
    Check(bool(residency), "Cannot allocate editor consumer residency");
    for (const auto& view : views) residency->addAllocation(view.Drawable->texture());
    std::vector<std::shared_ptr<const MetalTextureVersion>> uiVersions;
    std::vector<std::pair<uintptr_t,std::shared_ptr<EditorPresentation>>> observed;
    std::unordered_set<uintptr_t> declared;
    declared.insert(reinterpret_cast<uintptr_t>(ImGui::GetIO().Fonts->TexID));
    for (const auto& texture : textures) {
        auto* native = reinterpret_cast<MTL::Texture*>(texture.Handle);
        Check(native && native->device() == m_Device.get() && texture.Owner, "Editor texture requires an immutable native owner on this device");
        residency->addAllocation(native);
        if (texture.SamplerHandle) {
            // Nonzero sampler references are emitted only by MetalTexture2D;
            // Owner is its captured immutable MetalTextureVersion, not the wrapper.
            auto version=std::static_pointer_cast<const MetalTextureVersion>(texture.Owner);
            Check(version->Texture.get()==native && reinterpret_cast<uintptr_t>(version->Sampler.get())==texture.SamplerHandle, "Editor sampler and texture version differ");
            uiVersions.push_back(std::move(version));
        } else {
            // Encoded framebuffer owner. Pending images must be produced in
            // this command buffer. Older images need an ordered queue writer.
            const auto image=std::static_pointer_cast<const MetalEditorExport>(texture.Owner);
            const auto& writer=image->Submission;
            Check(!image->Abandoned && image->Target && image->Target->Targets[0].get()==native &&
                (writer ? writer->Device==m_Registry.Device() && image->HasWriter() && writer->Serial<=m_Serial :
                    std::any_of(scenes.begin(),scenes.end(),[&](const auto& scene) { return scene->Export==image; })),
                "Editor texture has no matching producer");
        }
        if (texture.Presentation) observed.emplace_back(texture.Handle,texture.Presentation);
        declared.insert(texture.Handle);
    }
    for (const auto& view : views)
        for (int i=0;i<view.Draw->CmdListsCount;++i)
            for (const auto& cmd : view.Draw->CmdLists[i]->CmdBuffer)
                if (cmd.ElemCount && !cmd.UserCallback)
                    Check(declared.count(reinterpret_cast<uintptr_t>(cmd.GetTexID())), "Undeclared editor texture");
    uint64_t mipPacket=0;
    const auto mipRequests=EditorMipRequests(uiVersions,m_Registry.Device(),m_Serial,m_Recording+1,
                                             m_Inspection.get(),mipPacket);
    pending.Slot = &slot;
    slot.Renderer2DCursor = 0;slot.LocalLightCursor=0;
    m_DirectionalRecording.reset();
    MetalRenderer2DFrame* consumer=nullptr;
    Ref<ViewportRayFrame> request;
    // Fitted draws share the UI batch's residency and need no mesh or
    // index allocations. Each underlying scene retains its own residency.
    for (const auto& scene : scenes) {
        Check(scene->DisplaySource && scene->Export, "Missing editor producer");
        scene->Residency=residency;
        if (auto frame=scene->Export->Rays) {
            Check(!request && frame->Request.Any() && !frame->Completed && !frame->Serial.load(),
                  "Duplicate or reused viewport ray request");
            request=frame;
            PrepareRenderer2DFrame(scene,&consumer);
            Check(!consumer || consumer->Trial->Editor==request,"Unrelated viewport ray producer");
        } else PrepareRenderer2DFrame(scene);
    }
    std::unique_ptr<DrawableCapture> capture;
    if (m_EditorCapture) {
        capture=std::make_unique<DrawableCapture>();
        capture->Request=m_EditorCapture;
    } else if (!m_DrawableCaptureDirectory.empty()) {
        bool requested=CapturePresentationFrame();
        // Offscreen work also consumes serials. A requested path witness
        // must follow a fresh path image, even on a cold project load.
        if (const auto* pathFrame=std::getenv("HAZEL_CAPTURE_PATH_FRAME")) {
            requested=false;
            for (const auto& scene:scenes) {
                auto path=scene->DisplaySource ? scene->DisplaySource->Path : nullptr;
                if (path && path->Samples==std::strtoul(pathFrame,nullptr,10)) requested=true;
            }
        }
        if (requested) {
            capture=std::make_unique<DrawableCapture>();
            capture->Request=std::make_shared<MetalEditorCapture>();
        }
    }
    if (capture) {
        // Retry an explicit request after an abandoned batch. Automatic path
        // witnesses must still match the actual sample on the next attempt.
        for (const auto& view : views) capture->Hosts.push_back({view.ID,view.Drawable});
        capture->Admit(*this,residency.get());
    }
    residency->commit();
    slot.Renderer2DBuffers.resize(slot.Renderer2DCursor);
    // Include every producer in admission accounting before encoding/commit.
    slot.EditorFrames = scenes; slot.EditorTextures = std::move(textures); slot.EditorResidency = residency;
    // Retain every consumer before commit. No vector growth may fail after GPU
    // work starts while the slot still appears unsubmitted.
    slot.EditorDrawables.reserve(views.size()); slot.EditorLayers.reserve(views.size());
    for (const auto& view : views) { slot.EditorDrawables.push_back(view.Drawable); slot.EditorLayers.push_back(view.Layer); }
    try { Account(nullptr, true); }
    catch (const MetalMemoryAdmissionError&) {
        if (!consumer) throw;
        DropDirectional(consumer);
        Account(nullptr,true);
    }
    slot.Allocator->reset();
    BeginCommands(slot);
    m_Commands->useResidencySet(residency.get());
    if (slot.EditorCounters) {
        slot.EditorCounters->invalidateCounterRange(NS::Range{0,3});
        m_Commands->writeTimestampIntoHeap(slot.EditorCounters.get(),0);
    }
    const auto prepared = std::chrono::steady_clock::now();
    for (const auto& scene : scenes) {
        if (m_Trace && scene->DisplaySource) {
            const auto& world = scene->DisplaySource->SpatialSource ? scene->DisplaySource->SpatialSource : scene->DisplaySource;
            auto* color = world->Attachments->Targets[0].get();
            auto* output = scene->Attachments->Targets[0].get();
            std::printf("F22_EDITOR scene=%lux%lu viewport=%lux%lu active=%u,%u,%u,%u\n",
                (unsigned long)color->width(), (unsigned long)color->height(), (unsigned long)output->width(),
                (unsigned long)output->height(), scene->Presentation.Origin.x, scene->Presentation.Origin.y,
                scene->Presentation.Extent.x, scene->Presentation.Extent.y);
        }
        EncodeRenderer2DFrame(scene);
        if (scene->StoredReceiver!=m_Recording) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Editor export missing");
        }
    }
    MTL4::ComputeCommandEncoder* compute=nullptr;
    if (m_Inspection && m_Inspection->Includes(m_Serial+1)) {
        m_Inspection->Encoding(mipPacket,m_Recording);
        for (const auto& view : views)
            for (int i=0;i<view.Draw->CmdListsCount;++i)
                for (const auto& cmd : view.Draw->CmdLists[i]->CmdBuffer)
                    if (cmd.ElemCount && !cmd.UserCallback)
                        m_Inspection->Consumer(m_Recording,view.ID,cmd.GetTexID());
    }
    for (const auto& image : mipRequests) {
        if (image->Native.Recording==m_Recording) continue;
        if (!compute) {
            compute=m_Commands->computeCommandEncoder();
            if (!compute) {
                m_Commands->endCommandBuffer();
                throw std::runtime_error("Cannot prepare editor texture mipmaps");
            }
            compute->barrierAfterQueueStages(MTL::StageAll,MTL::StageBlit,MTL4::VisibilityOptionDevice);
        }
        compute->generateMipmaps(image->Native.Texture.get());
        image->Native.Recording=m_Recording;
        ++m_GraphStats.MipWrites;
    }
    if (compute) {
        compute->barrierAfterStages(MTL::StageBlit,MTL::StageFragment,MTL4::VisibilityOptionDevice);
        compute->endEncoding();
    }
    const auto renderEncoded = std::chrono::steady_clock::now();
    if (slot.EditorCounters) m_Commands->writeTimestampIntoHeap(slot.EditorCounters.get(),1);
    auto format = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
    format->colorAttachments()->object(0)->setTexture(views.front().Drawable->texture());
    ImGui_ImplMetal4_NewFrame((__bridge MTL4RenderPassDescriptor*)format.get(), int(m_Next));
    for (const auto& version : uiVersions)
        ImGui_ImplMetal4_SetTextureSampler((__bridge id<MTLTexture>)version->Texture.get(),(__bridge id<MTLSamplerState>)version->Sampler.get());
    for (const auto& view : views) {
        auto pass = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
        auto* color = pass->colorAttachments()->object(0);
        color->setTexture(view.Drawable->texture()); color->setLoadAction(MTL::LoadActionClear); color->setStoreAction(MTL::StoreActionStore);
        auto* render = m_Commands->renderCommandEncoder(pass.get());
        if (!render) {
            m_Commands->endCommandBuffer();
            throw std::runtime_error("Cannot encode editor consumer");
        }
        render->barrierAfterQueueStages(MTL::StageAll, MTL::StageFragment, MTL4::VisibilityOptionDevice);
        try {
            ImGui_ImplMetal4_RenderDrawData(view.Draw, (__bridge id<MTL4CommandBuffer>)m_Commands.get(), (__bridge id<MTL4RenderCommandEncoder>)render);
        } catch (...) {
            // No commit occurred. Close native encoding before Pending releases
            // its resources so a later frame can reuse this command buffer.
            render->endEncoding();
            m_Commands->endCommandBuffer();
            throw;
        }
        render->endEncoding();
        if (capture) capture->Stored(*this,view.ID,view.Drawable.get(),color);
    }
    if (slot.EditorCounters) m_Commands->writeTimestampIntoHeap(slot.EditorCounters.get(),2);
    if (capture) capture->Encode(*this);
    m_Commands->endCommandBuffer();
    const auto uiEncoded = std::chrono::steady_clock::now();
    Account(nullptr, true); // includes official backend UI buffers before commit
    const auto serial = m_Serial + 1;
    auto observer = m_Observer;
    const bool trace = m_Trace;
    auto receipt = std::make_shared<Receipt>();
    for (size_t host=0; host<views.size(); ++host) {
        const auto viewport = views[host].ID;
        const bool primary = viewport == ImGui::GetMainViewport()->ID;
        using Ticket=MetalRenderer2DFrame::PathTicket;
        std::vector<std::shared_ptr<Ticket>> paths;
        for (const auto& scene:scenes) {
            if (!scene->DisplaySource || !scene->DisplaySource->Path) continue;
            const auto id=reinterpret_cast<uintptr_t>(scene->Attachments->Targets[0].get());
            const auto* draw=views[host].Draw;
            for (int i=0;i<draw->CmdListsCount;++i)
                for (const auto& cmd:draw->CmdLists[i]->CmdBuffer)
                    if (cmd.ElemCount && (uintptr_t)cmd.GetTexID()==id)
                        paths.push_back(scene->DisplaySource->Path);
        }
        const bool captured=bool(capture);
        // An offered image is not necessarily in this host's draw commands.
        // An unavailable or skipped host must never acknowledge a replacement.
        std::vector<std::shared_ptr<EditorPresentation>> images;
        for (const auto& [id, receipt] : observed) {
            const auto* draw=views[host].Draw;
            for (int i=0;i<draw->CmdListsCount;++i)
                for (const auto& cmd:draw->CmdLists[i]->CmdBuffer)
                    if (cmd.ElemCount && !cmd.UserCallback && (uintptr_t)cmd.GetTexID()==id)
                        images.push_back(receipt);
        }
        if (!primary && !trace && paths.empty() && images.empty() && !captured) continue;
        views[host].Drawable->addPresentedHandler(MTL::DrawablePresentedHandlerFunction([observer, receipt, serial, trace, viewport, primary, captured, paths=std::move(paths), images=std::move(images)](MTL::Drawable* drawable) {
            const auto time = drawable->presentedTime();
            if (time>0) for (const auto& image:images) image->Observe(serial);
            if (time>0) for (const auto& path:paths) path->Signal(Ticket::Visible);
            std::lock_guard<std::mutex> lock(observer->Mutex);
            if (time>0 && !paths.empty()) ++observer->Value.PathPresentations;
            if (captured || (!paths.empty() && std::getenv("HAZEL_PATH_TRACE")))
                std::printf("EDITOR_PRESENT serial=%llu viewport=%u path=%u capture=%u timestamp=%.9f\n",
                    (unsigned long long)serial,viewport,paths.empty() ? 0 : paths.front()->Samples,unsigned(captured),time);
            if (primary) {
                auto& state = observer->Value; ++state.PresentationCallbacks;
                if (time > 0) { ++state.Presented; state.LastPresentedTime = time; receipt->Presented = true; if (receipt->GPU) ++state.CompletedPresented; }
                else ++state.ZeroPresentationTime;
                if (trace) std::printf("M5_EDITOR_PRESENT frame=%llu timestamp=%.9f\n", (unsigned long long)serial,time);
            }
            if (trace) std::printf("M5_EDITOR_HOST_PRESENT frame=%llu viewport=%u timestamp=%.9f\n",(unsigned long long)serial,viewport,time);
        }));
    }
    auto options = NS::TransferPtr(MTL4::CommitOptions::alloc()->init());
    auto submission = slot.BeginSubmission(m_Registry.Device(), serial);
    options->addFeedbackHandler(MTL4::CommitFeedbackHandlerFunction([observer, serial, trace, submission](MTL4::CommitFeedback* feedback) {
        std::lock_guard<std::mutex> lock(observer->Mutex); ++observer->Value.Feedbacks;
        if (auto* error = feedback->error()) { ++observer->Value.Errors; observer->Value.Error = error->localizedDescription()->utf8String(); }
        submission->Report(!feedback->error());
        if (trace) std::printf("M5_EDITOR_GPU frame=%llu start=%.9f end=%.9f\n", (unsigned long long)serial, feedback->GPUStartTime(), feedback->GPUEndTime());
        observer->Changed.notify_all();
    }));
    if (capture) capture->Bind(*this,submission);
    slot.Completion = std::move(receipt);
    const auto submitStart = std::chrono::steady_clock::now();
    for (const auto& view : views) m_Queue->wait(view.Drawable.get());
    const MTL4::CommandBuffer* commands[] = {m_Commands.get()};
    m_Queue->commit(commands, 1, options.get());
    const auto committed = std::chrono::steady_clock::now();
    pending.Submitted = true; slot.Pending = true;
    if (auto work=m_DirectionalRecording.lock()) {
        slot.Rays=std::move(work);
        slot.Rays->Submitted(submission);
        m_RayState=slot.Rays->DirectionalState();
    }
    if (capture) {
        capture->Request->Serial=serial;
        slot.Capture=std::move(capture);
        m_EditorCapture.reset();
    }
    for (const auto& scene : scenes) {
        scene->Attachments->EditorSerial=serial;
        scene->Export->Submission=submission;
        scene->MarkMipmapsSubmitted(submission);
    }
    for (const auto& image : mipRequests) image->LastWriter=submission;
    for (const auto& view : views) {
        m_Queue->signalDrawable(view.Drawable.get()); view.Drawable->present();
    }
    // All producers and ALL secondary-window consumers precede this slot's event.
    m_Queue->signalEvent(m_Completed.get(), serial);
    for (const auto& scene : scenes) if (scene->DisplaySource && scene->DisplaySource->Result) scene->DisplaySource->Result->Serial = serial;
    { std::lock_guard<std::mutex> lock(observer->Mutex); auto& state = observer->Value;
      state.EditorHosts=uint32_t(views.size()); state.PeakEditorHosts=std::max(state.PeakEditorHosts,state.EditorHosts);
      ++state.Submitted; ++state.DrawableSubmissions; ++state.InFlight; state.PeakInFlight = std::max(state.PeakInFlight, state.InFlight); if (slot.Serial) ++state.SlotReuses; }
    if (m_Trace) {
        const auto milliseconds = [](auto start,auto end) { return std::chrono::duration<double,std::milli>(end-start).count(); };
        std::printf("M5_EDITOR_SUBMIT frame=%llu hosts=%zu producers=%zu geometry_bytes=%llu cpu_ms=%.6f acquire_ms=%.6f prepare_ms=%.6f render_encode_ms=%.6f imgui_encode_ms=%.6f submit_present_ms=%.6f queue_commit_ms=%.6f present_request_ms=%.6f retire_ms=%.6f\n",
            (unsigned long long)serial,views.size(),scenes.size(),(unsigned long long)geometryBytes,
            milliseconds(cpuStart,std::chrono::steady_clock::now()),milliseconds(retired,acquired),milliseconds(acquired,prepared),milliseconds(prepared,renderEncoded),milliseconds(renderEncoded,uiEncoded),milliseconds(uiEncoded,std::chrono::steady_clock::now()),milliseconds(submitStart,committed),milliseconds(committed,std::chrono::steady_clock::now()),milliseconds(cpuStart,retired));
        if (serial % 120 == 0) {
            const auto state = m_Observer->Snapshot();
            std::printf("M5_EDITOR_RESOURCES frame=%llu frame_bytes=%llu imgui_bytes=%llu attachment_bytes=%llu generations=%llu inflight=%llu pixels=%ux%u logical=%ux%u backing_scale=%.2f\n", (unsigned long long)serial,
                (unsigned long long)state.ResourceBytes,(unsigned long long)state.ImGuiResourceBytes,(unsigned long long)state.AttachmentBytes,(unsigned long long)state.AttachmentGenerations,(unsigned long long)state.InFlight,state.PixelWidth,state.PixelHeight,state.LogicalWidth,state.LogicalHeight,state.BackingScale);
        }
    }
    if (m_Inspection) m_Inspection->Commit(serial,m_Recording,"editor",m_GraphStats.Barriers);
    slot.Serial = serial; m_Serial = serial; m_Next = (m_Next + 1) % m_Frames.size();
}
}
