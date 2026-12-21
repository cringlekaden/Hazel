#pragma once
#include "Platform/macOS/Metal/MetalAmbientOcclusion.h"
#include "Hazel/Assets/Environment.h"
#include <fstream>

// XeGTAOQualification's perspective contact and constant IBL, offscreen.
static int AmbientGraphChecks(const std::filesystem::path& out)
{
    auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    auto root=FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT").parent_path()/"Assets";
    SceneSubmission frame;
    frame.Assets=CreateRef<ProjectAssets>(root);
    auto mesh=frame.Assets->Mesh("Native/Direct_v1/UnitCube.hmesh");
    Check(bool(mesh.Accepted),"Missing contact mesh");
    auto material=CreateRef<MaterialDefinition>();
    material->BaseColor={.5f,.5f,.5f,1};
    SubmittedMesh floor;
    floor.Geometry=mesh.Accepted; floor.Materials={material}; floor.Picking=-2000000003;
    floor.SetWorld(glm::scale(glm::mat4(1),{10,10,.1f}));
    auto box=floor;
    box.Picking=123456789;
    box.SetWorld(glm::scale(glm::translate(glm::mat4(1),{0,0,.2f}),{.5f,.5f,.3f}));
    frame.Meshes={floor,box};
    frame.Environment=CreateRef<PreparedEnvironment>(ReadPreparedEnvironment(root,"Reference/IBL_v1/Constant.henv"));
    frame.Light.reset();
    frame.Debug=SurfaceView::Shaded;
    frame.Presentation.SceneReferred=false;
    auto& ao=frame.Presentation.AmbientOcclusion;
    ao.Enabled=true;
    SceneRenderView view;
    auto target=SceneTarget();
    auto resize=[&](unsigned w,unsigned h) {
        target->Resize(w,h);
        auto& c=frame.Camera;
        c.Position={0,0,4}; c.ToCamera={0,0,1}; c.Orthographic=false;
        c.Projection=glm::perspective(glm::radians(45.f),float(w)/h,.1f,20.f);
        c.View=glm::lookAt(c.Position,glm::vec3(0),glm::vec3(0,1,0));
        c.ViewProjection=c.Projection*c.View;
    };
    resize(320,180);
    auto record=[&] {
        RenderCommand::StateScope state;
        Begin(target);
        SceneRenderer::Render(frame,view,target,[]{},[]{});
        target->Unbind();
        auto packet=ShadowPacketCheck::Recorded(target);
        Check(bool(packet->AO)==ao.Enabled,"AO packet selection");
        if (packet->AO)
            Check(bool(packet->AO->Resources->Upsampled)==(view.ProfileHalfRateAO &&
                !(packet->Width%2 || packet->Height%2) && frame.AmbientOcclusionView<=1),"AO rate");
        return packet;
    };
    using Image=Ref<const FramebufferReadback>;
    auto retire=[&](Image image) {
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        Check(bool(image),"AO busy");
        while (!image->Completed && std::chrono::steady_clock::now()<until) target->Poll();
        Check(image->Completed && image->Error.empty() &&
              image->Color.size()==size_t(image->Width)*image->Height,"AO completion");
        return image;
    };
    auto draw=[&] { record(); return retire(target->Submit()); };
    auto save=[&](std::string name,const Image& image) {
        if (!std::getenv("HAZEL_C2_EXPORT")) return;
        std::ofstream file(out/(name+".pixels"),std::ios::binary);
        auto write=[&](const auto& v) { file.write(reinterpret_cast<const char*>(v.data()),v.size()*sizeof(v[0])); };
        write(image->Color); write(image->Entity); write(image->Depth);
        file.close(); Check(bool(file),"AO export");
        std::cout<<"IMAGE "<<name<<" serial="<<image->Serial<<" "<<image->Width<<"x"<<image->Height<<std::endl;
    };
    auto compare=[&](std::string name) {
        ao.Enabled=true;
        frame.AmbientOcclusionView=1;
        auto vis=draw(); save(name+"-vis",vis);
        frame.AmbientOcclusionView=0;
        auto lit=draw(); save(name+"-lit",lit);
        ao.Enabled=false;
        auto off=draw(); save(name+"-off",off);
        ao.Enabled=true;
        Check(lit->Depth==off->Depth && lit->Entity==off->Entity && lit->Depth==vis->Depth &&
              lit->Entity==vis->Entity,"AO geometry changed");
        size_t at=0,darker=0;
        float minimum=1;
        for (size_t i=0;i<lit->Color.size();++i) {
            const float v=vis->Color[i].r;
            Check(v>=0 && v<=1.001f,"Invalid visibility");
            if (lit->Entity[i]!=floor.Picking) continue;
            Check(lit->Color[i].r<=off->Color[i].r+1e-6f,"AO added energy");
            if (off->Color[i].r-lit->Color[i].r>1e-4f) {
                ++darker;
                if (v<minimum) { minimum=v; at=i; }
            }
        }
        Check(minimum<.9f && darker>=10,"No lit contact");
        std::cout<<"CONTACT "<<name<<" count="<<darker<<" x="<<at%lit->Width<<" y="<<at/lit->Width
                 <<" vis="<<minimum<<" on="<<lit->Color[at].r<<" off="<<off->Color[at].r<<std::endl;
        return lit;
    };
    if (std::getenv("HAZEL_C2_SPATIAL")) {
        resize(321,181);
        frame.Presentation.SceneReferred=true;
        view.SpatialReconstruction=view.HalfResolutionSpatialAO=true;
        auto spatial=[&](bool enable) {
            RenderCommand::StateScope state;
            ao.Enabled=enable;
            Begin(target);
            SceneRenderer::Render(frame,view,target,[]{},[]{});
            target->Unbind();
            auto rootPacket=ShadowPacketCheck::Recorded(target);
            auto lighting=rootPacket->World ? rootPacket->World->TemporalSource : nullptr;
            Check(lighting && lighting->Width==642 && lighting->Height==362 &&
                  bool(lighting->AO)==enable,"Missing spatial lighting view");
            if (enable) {
                const auto& r=*lighting->AO->Resources;
                Check(r.Width==321 && r.Height==181 && r.Upsampled &&
                      r.Upsampled->width()==642 && r.Upsampled->height()==362,"Spatial AO extent");
            }
            return retire(target->Submit());
        };
        auto lit=spatial(true),off=spatial(false);
        Check(lit->Depth==off->Depth && lit->Entity==off->Entity && lit->Color!=off->Color,
              "Spatial contact lost");
        save("spatial-lit",lit); save("spatial-off",off);
        std::cout<<"PASS spatial 321x181 viewport, 642x362 lighting, 321x181 AO"<<std::endl;
        return 0;
    }
    ao.Quality=2;
    auto initial=compare("full");
    ao.Quality=1;
    auto medium=compare("medium");
    Check(initial->Color!=medium->Color && initial->Depth==medium->Depth &&
          initial->Entity==medium->Entity,"AO preset variation");
    ao.Quality=2;
    auto packet=record();
    auto old=packet->AO->Resources;
    auto control=retire(target->Submit());
    Check(control->Color==initial->Color,"AO re-enable drift");
    packet.reset();
    for (unsigned debug=2;debug<=4;++debug) {
        frame.AmbientOcclusionView=debug;
        save("debug"+std::to_string(debug),draw());
    }
    frame.AmbientOcclusionView=0;
    // Use a second view's same-size allocation for the negative control.
    view.AmbientDepth.reset();
    auto retry=[&] {
        auto next=record();
        Check(old!=next->AO->Resources && old->Width==next->Width && old->Height==next->Height,"Distinct scratch");
        auto image=retire(target->Submit());
        Check(image->Color==initial->Color,"AO retry drift");
        return next->AO->Resources;
    };
    auto current=retry();
    {
        for (unsigned fault=0;fault<4;++fault) {
            auto next=record();
            auto attempt=next->AO;
            auto saved=current->DepthMips.at(2);
            if (fault==0) next->AO->Output=old->Visibility.get();
            if (fault==1) current->DepthMips[2]=current->DepthMips[1];
            if (fault==2) { next->AO.reset(); next->AOSource.reset(); }
            if (fault==3) next->AOSource->Draws.clear();
            const auto submitted=api.Observe()->Snapshot().Submitted;
            std::string reason;
            try { target->Submit(); } catch (const std::invalid_argument& e) { reason=e.what(); }
            current->DepthMips[2]=saved;
            const char* expected[]{"AO packet identity","AO mip view","Missing AO producer","AO packet identity"};
            std::cout<<"NEGATIVE "<<fault<<" reason="<<reason<<" serial="<<attempt->Serial
                     <<" submitted="<<submitted<<" after="<<api.Observe()->Snapshot().Submitted<<std::endl;
            Check(reason==expected[fault] && !attempt->Serial && !attempt->Recording &&
                  submitted==api.Observe()->Snapshot().Submitted,"AO fault reached encoding");
            Check(current==retry(),"AO recovery");
        }
    }
    Check(current==retry(),"AO scratch reuse");
    std::cout<<"PASS same-size fresh generation and valid reuse"<<std::endl;
    current.reset(); old.reset();
    view.ProfileHalfRateAO=true;
    resize(322,182); ao.Quality=1;
    compare("half");
    ao.Quality=2;
    compare("half-high");
    resize(321,181); ao.Quality=2;
    auto solid=compare("odd");
    material=CreateRef<MaterialDefinition>(*material);
    frame.Meshes[1].Materials={material};
    material->Alpha=MaterialAlpha::Mask;
    material->Textures[0].Image="Reference/Direct_v1/Surfaces/AsymmetricMask.tga";
    auto masked=compare("mask");
    const auto covered=std::count(masked->Entity.begin(),masked->Entity.end(),box.Picking);
    Check(covered>0 && covered<std::count(solid->Entity.begin(),solid->Entity.end(),box.Picking),"No mask holes");
    std::cout<<"MASK box pixels="<<covered<<std::endl;
    frame.Meshes[1]=box;
    material->Alpha=MaterialAlpha::Opaque;
    material->Textures[0].Image.clear();
    view.ProfileHalfRateAO=false;
    resize(320,180);
    auto resume=api.GateQueueForTesting();
    std::weak_ptr<MetalAOResources> pending;
    std::weak_ptr<const MetalFramebufferAttachments> planes;
    Image first,second;
    try {
        auto a=record();
        pending=a->AO->Resources; planes=a->AOSource->Attachments;
        first=target->Submit();
        a.reset();
        frame.Meshes.resize(1);
        auto b=record();
        Check(pending.lock()==b->AO->Resources && planes.lock()==b->AOSource->Attachments,"Expected queue reuse");
        second=target->Submit();
        b.reset();
        resize(322,182);
        view.AmbientDepth.reset();
        Check(first && second && !first->Completed && !second->Completed && !pending.expired() &&
              !planes.expired(),"Lost gated reader");
    } catch (...) { resume(); throw; }
    resume();
    retire(first); retire(second);
    Check(first->Color==initial->Color && second->Color!=first->Color && pending.expired() &&
          planes.expired(),"Reader retirement");
    frame.Meshes.push_back(box);
    save("resumed",draw());
    resize(12,8); // Four depth levels. The dispatch count must follow the views.
    save("small",draw());
    std::cout<<"PASS gated AO reuse, resize, retirement and retry"<<std::endl;
    return 0;
}
