#pragma once
#include "MetalRenderer2DFrame.h"
#include "MetalFramebuffer.h"
#include "Hazel/Renderer/Graph/RenderGraph.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

// Private SceneGPUSmoke adapter. One synchronous test scope on the recording
// thread, through Poll. No callback state, scheduling, waits or resource cache.
namespace Hazel::C1 {
struct Probe;
inline thread_local Probe* active = nullptr;

struct Probe {
    using Frame = MetalRenderer2DFrame;
    using Generation = MetalFramebufferAttachments;
    using U = unsigned long long;
    const char* label;
    const Frame* root;
    const Frame* atlas;
    const Generation* stale;
    bool discard;
    const GPU::Epoch* epoch = nullptr;
    const GPU::Receipt* receipt = nullptr;
    const MTL4::ArgumentTable* table = nullptr;
    uint64_t recording = 0;
    uint64_t dispatched = 0, mips = 0;
    bool mipBarrier = false;
    bool vertexBarrier = false;
    struct Binding {
        const MTL4::ArgumentTable* vertex;
        const MTL4::ArgumentTable* fragment;
        uint64_t vertices, descriptors;
    };
    Binding bindings[5]{};
    size_t bound = 0;
    unsigned draws = 0, tiles = 0, stores = 0, copies = 0;
    unsigned declared = 0, transfers = 0;
    bool fragmentBarrier = false, blitBarrier = false, sampled = false, retired = false;
    bool childPlan = false, consumerPlan = false, read = false;
    const char* failure = nullptr;

    template<class... Args> void Log(const char* event, const char* format, Args... args) const {
        char detail[512];
        std::snprintf(detail,sizeof detail,format,args...);
        std::fprintf(stderr,"C1 case=%s event=%s %s\n",label,event,detail);
    }
    void Require(bool ok,const char* why) {
        if (!ok && !failure) failure=why;
    }
    void Reject() const {
        if (failure) throw std::invalid_argument(failure);
    }
    Probe(const char* name,const Frame* target,uint64_t revision=0,
          const Generation* old=nullptr,bool fault=false)
        : label(name),root(target),atlas(target->ShadowSource.get()),stale(old),discard(fault) {
        if (!std::getenv("HAZEL_C1") || !std::getenv("HAZEL_C1_TRACE")) return;
        if (active || target->Draws.size()>4 || (atlas && atlas->Draws.size()!=4) || !target->Readback || target->EditorPicking || target->Trial || target->OpaqueDrawCount)
            throw std::logic_error("Unsupported C1 scope");
        active=this;
        Log("plan","view=%s revision=%llu draws=%zu width=%u height=%u borrowed=%d",
            atlas?"posed":"scene",U(revision),root->Draws.size(),root->Width,root->Height,
            int(root->ShadowInputs[0].Borrowed));
    }
    ~Probe() {
        if (active!=this) return;
        if (!receipt) Log("abandon","reason=%s",failure?failure:"no-commit");
        active=nullptr;
    }
    Probe(const Probe&)=delete;
    static U ID(const MTL::Texture* t) { return t ? t->gpuResourceID()._impl : 0; }
    void Plan(const Frame& f,const GPU::Plan* plan,const GPU::Epoch* device) {
        using namespace GPU;
        if (&f!=root && &f!=atlas) return;
        if (!epoch) epoch=device;
        Require(epoch==device && !epoch->Failed,"epoch");
        if (!plan && &f==root && root->Draws.empty() && std::getenv("HAZEL_C1_REQUIRE_EDGE")) {
            Require(false,"missing-R01-plan");
            Reject();
        }
        if (plan) {
            if (atlas) {
                if (f.Draws.empty() || !f.Draws.front().Textures[0] || !f.Draws.front().Textures[0]->Image ||
                    !f.Draws.front().Scene.Vertices) throw std::invalid_argument("C1 missing posed input");
                const auto& d=f.Draws.front();
                const auto& v=d.Scene.Vertices;
                const auto& mask=d.Textures[0]->Image;
                bool geometry=false, image=false;
                for (const auto& pass:plan->Passes) for (const auto& u:pass.Uses) {
                    const auto& r=plan->Resources[u.ResourceIndex];
                    if (u.Mode!=Access::Read) continue;
                    if (r.Storage==v->Storage && u.Pipeline==Stage::Vertex && u.Region.First==v->Offset &&
                        u.Region.Count==v->Bytes && v->Skin && r.Producer==v->Skin->Ready) geometry=true;
                    if (r.Storage==mask && u.Pipeline==Stage::Fragment && u.Region.First==0 &&
                        u.Region.Count==r.Extent && r.Producer==mask->LastWriter) image=true;
                }
                Require(geometry && image,"unplanned-input");
                if (geometry && image) {
                    auto* texture=d.Textures[0]->Texture.get();
                    Log("inputs","packet=%s poseWriter=%llu maskWriter=%llu scope=%llu slot=%llu generation=%llu content=%llu width=%llu height=%llu format=%llu levels=%llu",
                        &f==atlas?"S01":"R02",U(v->Skin->Ready?v->Skin->Ready->Serial:0),
                        U(mask->LastWriter?mask->LastWriter->Serial:0),U(mask->ID.Scope),U(mask->ID.Slot),
                        U(mask->ID.Generation),U(mask->ID.Content),U(texture->width()),U(texture->height()),
                        U(texture->pixelFormat()),U(texture->mipmapLevelCount()));
                }
            }
            for (const auto& pass:plan->Passes) for (const auto& use:pass.Uses) {
                const auto& r=plan->Resources[use.ResourceIndex];
                if (use.Intent!=Usage::Attachment || use.Begin!=Load::Clear || use.End!=Store::Store) continue;
                for (unsigned i=0;i<3;++i) {
                    auto* t=f.Attachments->Targets[i].get();
                    if (t && r.Storage->Backing==t && r.Storage->Physical==ID(t) &&
                        r.Format==t->pixelFormat() && r.Samples==1 && use.Region.First==0 &&
                        use.Region.Layer==0 && use.Region.Count==1 && use.Region.Layers==1 &&
                        r.Plane==(i==2?Aspect::Depth:Aspect::Color)) {
                        if (&f==atlas) childPlan=true;
                        else declared|=1u<<i;
                    }
                }
            }
            for (const auto& e:plan->Edges) {
                if (e.Type!=Hazard::RAW || e.Source!=Stage::Attachment) continue;
                const auto& r=plan->Resources[e.ResourceIndex];
                if (&f==root && e.Destination==Stage::Transfer)
                    for (unsigned i=0;i<3;++i) if (r.Storage->Backing==f.Attachments->Targets[i].get()) transfers|=1u<<i;
                if (&f==root && atlas && e.Destination==Stage::Fragment &&
                    r.Storage->Backing==atlas->Attachments->Targets[2].get() &&
                    plan->Passes[e.From].Name=="stored shadow depth" && plan->Passes[e.To].Name=="scene raster")
                    consumerPlan=true;
            }
        }
        Log("compiled","packet=%s passes=%zu clearStore=%u transferRAW=%u childStore=%d syntheticRAW=%d",
            &f==atlas?"S01":"root",plan?plan->Passes.size():0,declared,transfers,int(childPlan),int(consumerPlan));
    }
    // Observe the final descriptor before encoder creation, including actual subresource.
    void Begin(const Frame& f,MTL4::RenderPassDescriptor* pass,uint64_t rec) {
        if (&f!=root && &f!=atlas) return;
        if (recording) Require(recording==rec,"recording");
        recording=rec;
        mipBarrier=vertexBarrier=false;
        if (discard && &f==root) pass->depthAttachment()->setStoreAction(MTL::StoreActionDontCare);
        for (unsigned i=(&f==atlas?2:0);i<3;++i) {
            auto* a=i==2 ? static_cast<MTL::RenderPassAttachmentDescriptor*>(pass->depthAttachment())
                         : static_cast<MTL::RenderPassAttachmentDescriptor*>(pass->colorAttachments()->object(i));
            auto* t=a->texture();
            if (!t) { Require(false,"missing-plane"); return; }
            const MTL::PixelFormat formats[]{MTL::PixelFormatRGBA32Float,MTL::PixelFormatR32Sint,MTL::PixelFormatDepth32Float};
            Require(t->pixelFormat()==formats[i],"format");
            Log("attachment","packet=%s recording=%llu plane=%u id=%llu width=%llu height=%llu format=%llu samples=%llu mip=%llu layer=%llu load=%llu store=%llu",
                &f==atlas?"S01":"root",U(rec),i,ID(t),U(t->width()),U(t->height()),U(t->pixelFormat()),
                U(t->sampleCount()),U(a->level()),U(a->slice()),U(a->loadAction()),U(a->storeAction()));
            Require(t==f.Attachments->Targets[i].get() && !t->parentTexture() && !t->buffer() &&
                    !t->heap() && !a->level() && !a->slice() && !a->resolveTexture() &&
                    t->width()==f.Width && t->height()==f.Height && t->sampleCount()==1 &&
                    t->textureType()==MTL::TextureType2D && t->mipmapLevelCount()==1,"plane");
            Require(a->loadAction()==MTL::LoadActionClear,"missing-clear");
            Require(a->storeAction()==MTL::StoreActionStore && t->storageMode()!=MTL::StorageModeMemoryless,
                    i==2?"discarded-depth":"discarded-color");
        }
        Require(pass->depthAttachment()->clearDepth()==1,"depth-value");
        if (&f==root) {
            auto c=pass->colorAttachments()->object(0)->clearColor();
            auto id=pass->colorAttachments()->object(1)->clearColor().red;
            Require(c.red==f.Clear.r && c.green==f.Clear.g && c.blue==f.Clear.b && c.alpha==f.Clear.a &&
                    id==f.ClearEntity,"clear-value");
            Log("clear","rgba=%g,%g,%g,%g entity=%g depth=%g",c.red,c.green,c.blue,c.alpha,id,pass->depthAttachment()->clearDepth());
        }
        blitBarrier=false;
    }
    void End(const Frame& f) {
        if (&f==atlas) stores|=8;
        if (&f==root) stores|=7;
    }
    void Bind(const Frame& f,MTL4::ArgumentTable* fragment,MTL::Texture* actual,MTL::ResourceID id,unsigned slot) {
        table=fragment;
        const auto& input=f.ShadowInputs[0];
        auto* expected=input.Generation->Targets[2].get();
        Log("bind","slot=%u expected=%llu actual=%llu priorRecording=%llu legacyReady=%d",
            slot,ID(expected),U(id._impl),U(stale?stale->DepthRecording:0),int(f.ShadowsReady(0)));
        Require(childPlan && consumerPlan && input.Writer.get()==atlas && input.Generation==atlas->Attachments,"shadow-plan");
        Require(actual==expected && id._impl==ID(expected),"stale-atlas");
        Reject();
    }
    void Draw(const Frame& f,size_t i,glm::ivec4 viewport,glm::ivec4 clip,bool depthWrite) {
        if (&f!=atlas && &f!=root) return;
        if (&f==root) ++draws;
        if (!atlas) {
            Log("draw","packet=seed indices=%u",unsigned(f.Draws[i].Count));
            return;
        }
        const auto& draw=f.Draws[i];
        const auto& s=draw.Scene;
        const auto& mask=draw.Textures[0];
        if (!s.Vertices || !s.Vertices->Skin || !s.Descriptors || !mask || !mask->Image) {
            Require(false,"missing-input"); return;
        }
        const auto& imported=mask->Image->LastWriter;
        Require(imported ? imported->Device.get()==epoch : (mipBarrier && mips==recording),"mask-writer");
        const auto& skin=*s.Vertices->Skin;
        Require(vertexBarrier && (skin.Ready ? skin.Ready==s.Vertices->Storage->LastWriter &&
            skin.Ready->Device.get()==epoch : dispatched==recording && skin.Recording==recording),"pose-writer");
        bool found=false;
        for (size_t k=0;k<bound;++k) {
            const auto& b=bindings[k];
            if (b.vertex==f.Arguments[i*2].get() && b.fragment==f.Arguments[i*2+1].get() &&
                b.vertices==s.Vertices->Address() && b.descriptors==s.Descriptors->Address()) found=true;
        }
        Require(found,"argument-table");
        const auto slot=s.Slots[0]&255;
        if (size_t(slot)>=Renderer3DUniforms::CoveragePageSize || s.Descriptors->Bytes!=sizeof(MetalCoverageTable)) {
            Require(false,"mask-slot"); return;
        }
        MetalCoverageTable descriptors;
        std::memcpy(&descriptors,s.Descriptors->Data(),sizeof descriptors);
        const auto maskID=descriptors.Images[slot]._impl;
        Require(mask->Image && mask->Image->Device.get()==epoch && maskID==ID(mask->Texture.get()) &&
                s.Vertices==root->Draws.front().Scene.Vertices && mask->Image==root->Draws.front().Textures[0]->Image,"mask-pose");
        Log("draw","packet=%s viewport=%d,%d,%d,%d clip=%d,%d,%d,%d indices=%u depthWrite=%d pose=%llu page=%llu offset=%zu bytes=%zu mask=%llu physical=%llu maskID=%llu dispatchToVertex=%d blitToFragment=%d",
            &f==atlas?"S01":"R02",viewport.x,viewport.y,viewport.z,viewport.w,clip.x,clip.y,clip.z,clip.w,
            unsigned(draw.Count),int(depthWrite),U(s.Vertices->Version),U(s.Vertices->Storage->Physical),
            s.Vertices->Offset,s.Vertices->Bytes,U(mask->Image->ID.Content),U(mask->Image->Physical),U(maskID),int(vertexBarrier),int(mipBarrier));
        if (&f==atlas) {
            Require(i<4 && viewport==glm::ivec4(256*(i%2),256*(i/2),256,256) && depthWrite && draw.Count &&
                    clip.x<=viewport.x && clip.y<=viewport.y && clip.x+clip.z>=viewport.x+256 &&
                    clip.y+clip.w>=viewport.y+256,"tile");
            if (i<4) tiles|=1u<<i;
        } else {
            Require((stores&8) && tiles==15 && fragmentBarrier && f.ShadowsReady(recording) &&
                    table==f.Arguments[i*2+1].get(),"forward-reader");
            sampled=true;
        }
    }
    void Copy(const Frame& f,unsigned i,MTL::Texture* source,MTL::Buffer* dst,size_t offset,size_t row) {
        const bool child=&f==atlas;
        auto bit=child?8u:1u<<i;
        const size_t pixels=size_t(f.Width)*f.Height;
        const size_t start=child ? 0 : pixels*(i==0?0:i==1?16:20);
        Require((stores&bit) && blitBarrier && source==f.Attachments->Targets[i].get() &&
                dst==f.Buffers[0].get() && offset==start && row==f.Width*(i?4:16) &&
                offset+row*f.Height<=dst->length(),"readback");
        copies|=bit;
        Log("copy","source=%llu plane=%u mip=0 layer=0 width=%u height=%u buffer=%llu offset=%zu row=%zu allToBlit=%d",
            ID(source),i,f.Width,f.Height,U(dst->gpuAddress()),offset,row,int(blitBarrier));
    }
    void CheckRecording() {
        if (root->Draws.empty() && std::getenv("HAZEL_C1_REQUIRE_EDGE"))
            Require(declared==7 && transfers==7,"missing-R01-edges");
        Require(draws==root->Draws.size() && copies==(atlas?15u:7u) && (sampled || !atlas),"incomplete-recording");
        Log("encoded","draws=%u tileMask=%u allToFragment=%d stores=%u copies=%u",draws,tiles,int(fragmentBarrier),stores,copies);
        Reject();
    }
    void Submitted(const GPU::Receipt* r) {
        receipt=r;
        Require(epoch==r->Device.get(),"submission-epoch");
        Log("submitted","epochMatch=%d serial=%llu",int(epoch==r->Device.get()),U(r->Serial));
    }
    void Completed(const GPU::Receipt* r,uint64_t event) {
        Require(receipt==r && r->Valid(event) && root->Result->Completed && root->Result->Error.empty() &&
                root->Result->Serial==r->Serial,"completion");
        read=true;
        Log("cpu","serial=%llu eventValue=%llu feedback=%d valid=%d",U(r->Serial),U(event),int(r->Feedback.load()),int(r->Valid(event)));
    }
    void Finish() {
        if (active!=this) return;
        Require(read && retired,"retirement");
        Reject();
        Log("verified","slotRetired=%d",int(retired));
    }
};
}
