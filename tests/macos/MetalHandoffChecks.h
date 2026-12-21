#pragma once
#include "Platform/macOS/Metal/MetalRenderer2DFrame.h"
#include "Platform/macOS/Metal/MetalSpatialScaler.h"

// Device-thread probes only. Never pass invalid input to MetalFX and never
// manufacture a queue event or release a slot before its real feedback.
namespace Hazel {
struct TemporalPacketCheck {
    static void Spatial() {
        using Frame=MetalRenderer2DFrame;
        auto& device=*Backend().Device();
        auto make=[&](unsigned size,bool fitted) {
            FramebufferSpecification spec;
            spec.Width=spec.Height=size;
            spec.Attachments={FramebufferTextureFormat::RGBA32F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::DEPTH32F};
            auto input=Framebuffer::Create(spec);
            input->SetReconstruction(ReconstructionMode::MetalFX);
            input->SetOutputSize({75,77});
            input->Bind();
            input->Clear({.25f,.5f,.75f,1});
            std::shared_ptr<Frame> packet;
            if (fitted) {
                Ref<Framebuffer> output;
                input->BeginOutputComposition(output)->Unbind();
                packet=static_cast<MetalFramebuffer&>(*output).m_Frame;
            } else {
                input->Unbind();
                input->EncodeOutput();
                packet=std::move(device.m_PresentFrame);
            }
            Check(input->ReconstructionStatus()=="requested=metalfx active=metalfx","Inactive spatial control");
            return packet;
        };
        unsigned rejected=0;
        for (bool fitted:{false,true}) {
            for (unsigned fault=0;fault<6;++fault) {
                auto root=make(43,fitted), other=make(fault==0 || fault==3 ? 51 : 43,fitted);
                auto& src=fitted ? *root->SpatialSource : *root;
                auto& foreign=fitted ? *other->SpatialSource : *other;
                if (fault==2) src.Attachments=foreign.Attachments;
                else {
                    if (fault>=4) {
                        auto changed=std::make_shared<MetalFramebufferAttachments>(*src.Attachments);
                        if (fault==4) changed->Targets[0]=changed->Targets[1]; // same-sized signed ID
                        else {
                            auto desc=NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
                            desc->setWidth(43);
                            desc->setHeight(43);
                            desc->setPixelFormat(MTL::PixelFormatRGBA32Float);
                            desc->setMipmapLevelCount(2);
                            desc->setUsage(src.Attachments->Targets[0]->usage());
                            desc->setStorageMode(MTL::StorageModePrivate);
                            changed->Targets[0]=NS::TransferPtr(device.NativeDevice()->newTexture(desc.get()));
                            Check(bool(changed->Targets[0]),"Missing mip challenge texture");
                        }
                        src.Attachments=changed;
                    }
                    src.SpatialScaler=foreign.SpatialScaler;
                    auto& fx=src.SpatialScaler;
                    if (fault>=3) {
                        // Simulate corrupt acquisition metadata. Isolate native
                        // input compatibility from the packet identity checks.
                        fx->Producer=fitted ? root->SpatialSource : root;
                        fx->Source=src.Attachments.get();
                        fx->Color=fx->Source->Targets[0].get();
                        Check(!fx->Compatible(fx->Color),"Bad native input passed");
                    }
                    // Even a newly captured program agreeing with the foreign
                    // scaler and its real equal-sized output must be refused.
                    if (fitted) root->Scaling=std::make_unique<const Frame::Scale>(*root);
                    else root->Player=std::make_unique<const Frame::PlayerInputs>(Frame::PlayerInputs{
                        root->Presentation,src.Attachments.get(),src.SpatialScaler.get(),src.SpatialScaler->Output()});
                }
                bool accepted=fitted ? root->Scaling->Matches(*root) : root->Player->Matches(*root);
                if (!accepted) {
                    try { device.PrepareAndAdmit(root); }
                    catch (const std::invalid_argument& e) {
                        if (std::string(e.what())!=(fitted ? "Spatial packet identity" : "Player presentation identity")) throw;
                        ++rejected;
                    }
                }
                Check(!device.m_Serial && !src.ScaledRecording,"Rejected spatial call published");
                std::cout<<"Spatial fitted="<<fitted<<" fault="<<fault<<" accepted="<<accepted<<std::endl;
            }
        }
        Check(rejected==12,"Spatial consumer accepted substitution");
    }
    static auto Pending(Framebuffer& view) {
        return static_cast<MetalFramebuffer&>(view).m_EditorPendingReadbacks.back();
    }
    static void FinishBaseline() {
        auto& device=*Backend().Device();
        Check(device.WaitForProgress(Clock::now()+std::chrono::seconds(10)),"Baseline editor timeout");
        device.Poll();
    }
    static void HoldFeedback() {
        auto& device=*Backend().Device();
        auto deadline=Clock::now()+std::chrono::seconds(10);
        for (auto& slot:device.m_Frames) {
            Check(slot.Pending && device.m_Completed->waitUntilSignaledValue(slot.Serial,10000),"Editor event");
            while (!slot.Submission->Feedback) {
                Check(Clock::now()<deadline,"Editor feedback timeout");
                std::this_thread::yield();
            }
            Check(slot.Submission->Valid(device.m_Completed->signaledValue()),"Native editor failure");
        }
        // Reproduce delayed feedback deterministically on the device thread.
        // All driver callbacks have reported. No Poll has run since gate release.
        for (auto& slot:device.m_Frames) slot.Submission->Feedback=false;
    }
    struct RestoreFeedback {
        ~RestoreFeedback() {
            for (auto& slot:Backend().Device()->m_Frames)
                if (slot.Pending && !slot.Submission->Feedback) slot.Submission->Report(true);
        }
    };
    static bool Successful(unsigned index) {
        return Backend().Device()->m_Frames[index].Completion->GPU;
    }
    static void Finish(unsigned index,bool fail) {
        auto& device=*Backend().Device();
        auto& slot=device.m_Frames[(index+1)%device.m_Frames.size()];
        Check(slot.Pending && slot.Serial==index+2 && !slot.Submission->Feedback,"Unexpected slot publication");
        slot.Submission->Report(!fail);
        device.Poll();
        Check(!slot.Pending,"Editor slot did not retire");
    }
};
}

class SpatialDisplayProof final : public Layer {
    Ref<Framebuffer> View;
    Clock::time_point Start=Clock::now();
public:
    void OnAttach() override {
        TemporalPacketCheck::Spatial();
        FramebufferSpecification spec;
        spec.Width=spec.Height=43;
        spec.Attachments={FramebufferTextureFormat::RGBA32F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::DEPTH32F};
        View=Framebuffer::Create(spec);
        View->SetReconstruction(ReconstructionMode::MetalFX);
    }
    void OnUpdate(Timestep) override {
        Check(Clock::now()-Start<std::chrono::seconds(20),"Direct spatial timeout");
        auto count=Backend().Observe()->Snapshot().Submitted;
        const unsigned size=count==1 ? 103 : count==2 ? 51 : 43;
        View->Resize(size,size);
        View->SetOutputSize({75,77});
        View->Bind();
        View->Clear({.25f,.5f,.75f,.5f});
        View->Unbind();
        View->EncodeOutput();
        Check(View->ReconstructionStatus()==(count==1 ? "requested=metalfx active=basic fallback: downsampling" :
            "requested=metalfx active=metalfx"),"Direct spatial route changed");
        Backend().OverrideNextExtentForTesting(75,77);
        if (count>=4) Application::Get().Close();
    }
};

class EditorOverlapProof final : public Layer {
    Ref<Framebuffer> Views[2], Outputs[2];
    Ref<Texture2D> Shared;
    EditorTexture Prior[2];
    std::weak_ptr<const void> Held;
    Ref<const FramebufferReadback> Picks[3][2];
    std::shared_ptr<MetalEditorCapture> Captures[3];
    std::function<void()> Gate;
    bool Failure;
    unsigned Tick=0;
public:
    explicit EditorOverlapProof(bool failure) : Failure(failure) {}
    void Release() { if (Gate) Gate(); Gate={}; }
    void OnAttach() override {
        Backend().EnableEditorReadbackForTesting();
        TextureSpecification spec;
        spec.Width=spec.Height=16;
        spec.GenerateMips=true;
        spec.MinFilter=TextureFilter::NearestMipmapNearest;
        Shared=Texture2D::Create(spec);
        std::array<uint32_t,256> pixels;
        pixels.fill(0xff1188cc);
        Shared->SetData(pixels.data(),sizeof(pixels));
        FramebufferSpecification target;
        target.Width=151; target.Height=93;
        for (unsigned i=0;i<2;++i) {
            target.Attachments={FramebufferTextureFormat::RGBA16F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::DEPTH32F};
            Views[i]=Framebuffer::CreateEditor(target);
            target.Attachments={FramebufferTextureFormat::RGBA8};
            Outputs[i]=Framebuffer::CreateEditor(target);
        }
    }
    void OnUpdate(Timestep) override {
        if (!Tick && Backend().Observe()->Snapshot().Submitted) {
            TemporalPacketCheck::FinishBaseline();
            Check(Views[1]->ReadEditorEntity(75,46)==-81,"Missing prior coherent result");
            std::array<uint32_t,256> next;
            next.fill(0xff9933aa);
            Shared->SetData(next.data(),sizeof(next));
        }
        const auto before=Backend().Observe()->Snapshot();
        const bool baseline=!before.Submitted;
        Check(before.Submitted==Tick+!baseline && before.InFlight==Tick,"Expected committed, gated editor work");
        if (Tick==3) {
            // Drop client references while two later ImGui batches still
            // read the first export and the third also reads the second.
            Prior[0]={}; Prior[1]={};
            Outputs[0]->Resize(173,101);
            Views[0]->ResetEditorReadback();
            Release();
            TemporalPacketCheck::HoldFeedback();
            TemporalPacketCheck::RestoreFeedback restore;
            for (unsigned i=0;i<3;++i) {
                Check(!Held.expired() && !Captures[i]->Completed && !Picks[i][1]->Completed,
                    "Editor reader lost ownership or published early");
                TemporalPacketCheck::Finish(i,Failure && i==0);
                const auto& capture=*Captures[i];
                Check(capture.Serial==i+2 && capture.Failed==Failure && capture.Completed!=Failure &&
                    capture.Images.empty()==Failure,"Editor capture publication");
                for (unsigned v=0;v<2;++v) {
                    const auto& result=*Picks[i][v];
                    Check(result.Completed && result.Serial==i+2 && result.Error.empty()!=Failure &&
                        result.Entity.empty()==Failure && result.Depth.empty()==Failure,"Editor readback publication");
                }
                Check(bool(Outputs[1]->GetEditorTexture().Handle)!=Failure &&
                    Views[1]->ReadEditorEntity(75,46)==(Failure ? -81 : 101+int(i)*10) &&
                    Views[1]->ReadFocusDepth(75,46)==.5f &&
                    Views[0]->ReadEditorEntity(75,46)==-1,"Invalid pending export or pick");
                std::cout<<"Editor overlap retired="<<i+1<<" simulated="<<Failure
                    <<" pick="<<Views[1]->ReadEditorEntity(75,46)<<" capture_failed="<<capture.Failed<<" held="<<!Held.expired()<<std::endl;
                Check(Held.expired()==(i==2),"Export lifetime must follow final reader");
            }
            for (unsigned i=0;i<3;++i)
                Check(TemporalPacketCheck::Successful(i)!=Failure,"Failed batch counted as GPU success");
            throw Finished{};
        }
        if (!baseline && !Tick) Gate=Backend().GateQueueForTesting();
        if (!baseline) Captures[Tick]=Backend().CaptureEditorFrameForTesting();
        if (Tick) Prior[Tick-1]=Outputs[0]->GetEditorTexture();
        if (Tick==1) Held=Prior[0].Owner;
        for (unsigned i=0;i<2;++i) {
            auto& view=Views[i];
            view->Bind();
            view->ClearEditor({.2f,.3f,.4f,1});
            view->ClearAttachment(1,-1);
            Renderer2D::BeginScene(glm::mat4(1));
            Renderer2D::DrawQuad(glm::mat4(1),Shared,1,glm::vec4(1),baseline ? -80-int(i) : 100+int(i+10*Tick));
            Renderer2D::EndScene();
            view->Unbind();
            view->RequestFocusDepth(true);
            view->EncodeOutput(Outputs[i],true);
            if (!baseline) Picks[Tick][i]=TemporalPacketCheck::Pending(*view);
        }
        if (!baseline) ++Tick;
    }
    void OnImGuiRender() override {
        auto* draw=ImGui::GetBackgroundDrawList();
        float y=8;
        auto show=[&](const EditorTexture& image) {
            Check(image.Handle!=0,"Editor overlap image unavailable");
            draw->AddImage(ImGuiLayer::Texture(image),{8,y},{159,y+93});
            y+=95;
        };
        for (auto& output:Outputs) show(output->GetEditorTexture());
        for (auto& image:Prior) if (image.Handle) show(image);
    }
    struct Finished {};
};

static int HandoffChecks(const std::filesystem::path& output,const std::filesystem::path& resources,bool spatial) {
    Log::Init();
    auto spec=Specification(output);
    spec.EnableImGui=!spatial;
    spec.RendererMode=RendererInitialization::Drawing;
    spec.Resources.Root=resources;
    const bool failure=!spatial && std::getenv("HAZEL_TEST_FAILED_BATCH");
    std::shared_ptr<MetalProofObserver> proof;
    {
        Application app(spec);
        proof=Backend().Observe();
        if (spatial) {
            app.PushLayer(CreateScope<SpatialDisplayProof>());
            app.Run();
        } else {
            auto layer=CreateScope<EditorOverlapProof>(failure);
            auto* test=layer.get();
            app.PushLayer(std::move(layer));
            bool finished=false;
            try { app.Run(); }
            catch (const EditorOverlapProof::Finished&) { finished=true; }
            catch (...) { test->Release(); throw; }
            test->Release();
            Check(finished,"Editor overlap interrupted");
        }
    }
    auto s=proof->Snapshot();
    std::cout<<"Handoff submitted="<<s.Submitted<<" completed="<<s.Completed<<" presented="<<s.Presented
        <<" successful="<<s.CompletedPresented<<" failed_batch="<<failure<<std::endl;
    Check(!s.Errors && !s.InFlight && s.Submitted==s.Completed && s.Feedbacks==s.Completed &&
        s.ShutdownComplete && !s.ResourceBytes && !s.AttachmentGenerations && !s.ImGuiResourceBytes &&
        (spatial ? s.Submitted>=4 : s.Submitted==4 && s.PeakInFlight==3),"Handoff drain");
    Check(!failure || s.CompletedPresented<=1,"Failed batch counted as successful presentation");
    std::cout<<"PASS native handoff and retirement\n";
    return 0;
}
