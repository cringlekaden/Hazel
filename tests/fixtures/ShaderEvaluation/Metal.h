#pragma once
#include <Metal/MTL4AccelerationStructure.hpp>
#include "Scene.h"
#include "Platform/macOS/Metal/MetalDevice.h"
#include "Platform/macOS/Metal/MetalTexture.h"
#include <chrono>
#include <thread>
#include <fstream>

namespace ShaderEval {
using namespace Hazel::GPU;
using Clock = std::chrono::steady_clock;
inline double Elapsed(Clock::time_point start) {
    return std::chrono::duration<double,std::micro>(Clock::now()-start).count();
}
template<class T> auto New() { return NS::TransferPtr(T::alloc()->init()); }
inline auto Text(const std::string& s) { return NS::String::string(s.c_str(),NS::UTF8StringEncoding); }
constexpr MTL::PixelFormat Formats[] = {MTL::PixelFormatRGBA32Float, MTL::PixelFormatR32Sint};
using NativeBuffer = NS::SharedPtr<MTL::Buffer>;
using NativeImage = NS::SharedPtr<MTL::Texture>;
using Image = GPU::Handle<Kind::Image,std::shared_ptr<const MetalTextureVersion>>;
using BufferLease = GPU::Handle<Kind::Buffer,NativeBuffer>;
struct Pipelines {
    NS::SharedPtr<MTL::RenderPipelineState> Raster;
    NS::SharedPtr<MTL::ComputePipelineState> Consume, Trace, PageTest;
    unsigned TextureBase;
    Pipelines(MTL::Device* device,const fs::path& folder) : TextureBase(folder.filename()=="slang" ? 0 : 4) {
        NS::Error* error=nullptr;
        auto check=[&](bool good,std::string stage) {
            if(!good) throw std::runtime_error(stage+" "+(error ? error->localizedDescription()->utf8String() : "unavailable"));
        };
        auto compiler=NS::TransferPtr(device->newCompiler(New<MTL4::CompilerDescriptor>().get(),&error));
        check(bool(compiler),"compiler");
        auto function=[&](std::string entry) {
            auto url=NS::URL::fileURLWithPath(Text((folder/(entry+".metallib")).string()));
            auto library=NS::TransferPtr(device->newLibrary(url,&error));
            check(bool(library),entry);
            auto fn=New<MTL4::LibraryFunctionDescriptor>();
            fn->setLibrary(library.get());
            fn->setName(Text(entry));
            return fn;
        };
        auto desc=New<MTL4::RenderPipelineDescriptor>();
        auto opts=New<MTL4::PipelineOptions>();
        opts->setShaderReflection(MTL4::ShaderReflectionBindingInfo|MTL4::ShaderReflectionBufferTypeInfo);
        desc->setOptions(opts.get());
        desc->setVertexFunctionDescriptor(function("drawVS").get());
        desc->setFragmentFunctionDescriptor(function("drawFS").get());
        for(int i=0;i<2;++i) desc->colorAttachments()->object(i)->setPixelFormat(Formats[i]);
        Raster=NS::TransferPtr(compiler->newRenderPipelineState(desc.get(),nullptr,&error));
        check(bool(Raster),"raster");
        check(Raster->reflection()!=nullptr,"raster reflection");
        auto bindings=Raster->reflection()->fragmentBindings();
        bool maps=false;
        for(unsigned i=0;i<bindings->count();++i) {
            auto b=bindings->object<MTL::Binding>(i);
            if(b->type()!=MTL::BindingTypeBuffer || b->index()!=0) continue;
            auto buffer=static_cast<MTL::BufferBinding*>(b);
            check(buffer->bufferStructType()!=nullptr,"argument buffer struct");
            auto members=buffer->bufferStructType()->members();
            maps=buffer->bufferDataSize()==32 && members->count()==2 &&
                members->object<MTL::StructMember>(0)->offset()==0 && members->object<MTL::StructMember>(1)->offset()==16;
        }
        Require(maps,"drawFS Metal buffer 0 expected two image IDs then two sampler IDs");
        auto compute=[&](const char* name) {
            auto spec=New<MTL4::ComputePipelineDescriptor>();
            spec->setComputeFunctionDescriptor(function(name).get());
            auto state=NS::TransferPtr(compiler->newComputePipelineState(spec.get(),nullptr,&error));
            check(bool(state),name);
            return state;
        };
        Consume=compute("consumeCS");
        Trace=compute("traceCS");
        PageTest=compute("pagesCS");
    }
};

// Private to the test. AS is outside V2.3 graph resource kinds, ordered explicitly.
struct Triangles {
    NS::SharedPtr<MTL4::PrimitiveAccelerationStructureDescriptor> Bottom=New<MTL4::PrimitiveAccelerationStructureDescriptor>();
    NS::SharedPtr<MTL4::InstanceAccelerationStructureDescriptor> Top=New<MTL4::InstanceAccelerationStructureDescriptor>();
    NS::SharedPtr<MTL::AccelerationStructure> Geometry, SceneAS;
    NativeBuffer Instances,Scratch;
    static MTL4::BufferRange RangeOf(MTL::Buffer* b) { return {b->gpuAddress(),b->length()}; }
    void Prepare(MTL::Device* device,MTL::ResidencySet* residency,MTL::Buffer* rows,const Root& root) {
        auto tri=New<MTL4::AccelerationStructureTriangleGeometryDescriptor>();
        tri->setVertexBuffer(RangeOf(rows));
        tri->setVertexFormat(MTL::AttributeFormatFloat3);
        tri->setVertexStride(sizeof(Record));
        tri->setTriangleCount(1);
        tri->setOpaque(false);
        Bottom->setGeometryDescriptors(NS::Array::array(tri.get()));
        auto low=device->accelerationStructureSizes(Bottom.get());
        Geometry=NS::TransferPtr(device->newAccelerationStructure(low.accelerationStructureSize));
        Require(bool(Geometry),"BLAS allocation");
        MTL::IndirectAccelerationStructureInstanceDescriptor desc[2]{};
        for(int i=0;i<2;++i) {
            auto& d=desc[i];
            auto& world=Draw(root,i).World;
            for(int c=0;c<4;++c)
                d.transformationMatrix[c]={world[c].x,world[c].y,world[c].z};
            d.accelerationStructureID=Geometry->gpuResourceID();
            d.mask=1u<<i;
            d.userID=101+i;
            d.options=i ? MTL::AccelerationStructureInstanceOptionTriangleFrontFacingWindingCounterClockwise : MTL::AccelerationStructureInstanceOptionNone;
        }
        Instances=NS::TransferPtr(device->newBuffer(desc,sizeof(desc),MTL::ResourceStorageModeShared));
        Require(bool(Instances),"Instance descriptor allocation");
        Top->setInstanceCount(2);
        Top->setInstanceDescriptorType(MTL::AccelerationStructureInstanceDescriptorTypeIndirect);
        Top->setInstanceDescriptorStride(sizeof(desc[0]));
        Top->setInstanceDescriptorBuffer(RangeOf(Instances.get()));
        auto high=device->accelerationStructureSizes(Top.get());
        SceneAS=NS::TransferPtr(device->newAccelerationStructure(high.accelerationStructureSize));
        Scratch=NS::TransferPtr(device->newBuffer(std::max(low.buildScratchBufferSize,high.buildScratchBufferSize),MTL::ResourceStorageModePrivate));
        Require(SceneAS && Scratch,"TLAS or scratch allocation");
        residency->addAllocation(Geometry.get());
        residency->addAllocation(SceneAS.get());
        residency->addAllocation(Scratch.get());
        residency->addAllocation(Instances.get());
    }
    void Build(MTL4::ComputeCommandEncoder* enc) {
        enc->buildAccelerationStructure(Geometry.get(),Bottom.get(),RangeOf(Scratch.get()));
        enc->barrierAfterEncoderStages(MTL::StageAccelerationStructure,MTL::StageAccelerationStructure,MTL4::VisibilityOptionDevice);
        enc->buildAccelerationStructure(SceneAS.get(),Top.get(),RangeOf(Scratch.get()));
        enc->barrierAfterEncoderStages(MTL::StageAccelerationStructure,MTL::StageDispatch,MTL4::VisibilityOptionDevice);
    }
};

struct Slot {
    NS::SharedPtr<MTL4::CounterHeap> Counters;
    NS::SharedPtr<MTL4::CommandAllocator> Allocator;
    NS::SharedPtr<MTL4::CommandBuffer> Commands;
    NS::SharedPtr<MTL::ResidencySet> Resident;
    NS::SharedPtr<MTL4::ArgumentTable> Table[4];
    NS::SharedPtr<MTL4::CommitOptions> Options;
    NS::SharedPtr<MTL::SharedEvent> Done;
    std::shared_ptr<GPU::Receipt> Receipt;
    std::shared_ptr<int> Token=std::make_shared<int>(0);
    Plan Work;
    Triangles AS;
    Image Maps[2];
    GPU::Handle<Kind::Image,NativeImage> Targets[2];
    BufferLease Records, Output, Pages[3], Directory, Flat;
    double GPUTime=0, BindTime=0, UploadTime=0;
    static constexpr size_t ResultSize=472*sizeof(glm::vec4);

    Slot()=default;
    Slot(const Slot&)=delete;
    Slot& operator=(const Slot&)=delete;

    void Prepare(const Ref<MetalDevice>& owner,const Pipelines& pipe,const Root& root,const Rows& rows,unsigned serial,const Slot* prior=nullptr) {
        auto device=owner->NativeDevice();
        auto& registry=owner->Registry();
        NS::Error* error=nullptr;
        Allocator=NS::TransferPtr(device->newCommandAllocator());
        Commands=NS::TransferPtr(device->newCommandBuffer());
        Resident=NS::TransferPtr(device->newResidencySet(New<MTL::ResidencySetDescriptor>().get(),&error));
        Done=NS::TransferPtr(device->newSharedEvent());
        Require(Allocator && Commands && Resident && Done,"Metal command slot creation");
        auto budget=[&]{ return std::make_pair(uint64_t(65536),owner->AvailableMemory()); };
        auto buffer=[&](unsigned index,const void* bytes,size_t size) {
            return registry.Acquire<NativeBuffer>(Identity<Kind::Buffer>{24,index,1},serial,0,Token,budget,[&] {
                auto b=NS::TransferPtr(device->newBuffer(size,MTL::ResourceStorageModeShared));
                Require(bool(b),"Buffer allocation");
                if(bytes) std::memcpy(b->contents(),bytes,size);
                return Candidate<NativeBuffer>{b,b->allocatedSize(),bytes ? size : 0,b.get()};
            });
        };
        Records=buffer(1,rows.data(),sizeof(rows));
        Output=buffer(2,nullptr,ResultSize);
        auto start=Clock::now();
        for(int i=0;i<2;++i) {
            auto& map=Draw(root,i).Materials.at(0)->Textures[0];
            auto image=root->Images.at(map.Image).Value;
            Identity<Kind::Image> id{image->Scope,image->Slot,1};
            using VersionPtr=std::shared_ptr<const MetalTextureVersion>;
            Maps[i]=registry.Acquire<VersionPtr>(id,image->Version,0,image,budget,[&] {
                auto data=Texture2D::ReadImage(image->Snapshot,ImageFormat::RGBA8);
                auto spec=MaterialTextureSpecification(MaterialTexture::BaseColor,map);
                spec.Width=data.Width;
                spec.Height=data.Height;
                MetalTexture2D texture(owner,spec);
                texture.SetData(data.Pixels.data(),uint32_t(data.Pixels.size()));
                auto v=texture.Snapshot();
                return Candidate<VersionPtr>{v,v->Texture->allocatedSize(),data.Pixels.size(),v->Texture.get()};
            });
            registry.Validate(Maps[i],id,image->Version);
        }
        UploadTime=Elapsed(start);
        for(unsigned i=0;i<2;++i) {
            Targets[i]=registry.Acquire<NativeImage>(Identity<Kind::Image>{UINT64_MAX,i+1,1},serial,0,Token,budget,[&]{
                auto d=New<MTL::TextureDescriptor>();
                d->setWidth(16); d->setHeight(8);
                d->setPixelFormat(Formats[i]);
                d->setStorageMode(MTL::StorageModePrivate);
                d->setUsage(MTL::TextureUsageShaderRead|MTL::TextureUsageRenderTarget);
                auto t=NS::TransferPtr(device->newTexture(d.get()));
                Require(bool(t),"Target creation");
                return Candidate<NativeImage>{t,t->allocatedSize(),0,t.get()};
            });
            Resident->addAllocation(Targets[i]->Native.get());
            Resident->addAllocation(Maps[i]->Native->Texture.get());
        }
        Resident->addAllocation(Records->Native.get());
        Resident->addAllocation(Output->Native.get());
        AS.Prepare(device,Resident.get(),Records->Native.get(),root);
        start=Clock::now();
        auto spec=New<MTL4::ArgumentTableDescriptor>();
        spec->setMaxBufferBindCount(4);
        spec->setMaxTextureBindCount(6);
        spec->setInitializeBindings(true);
        for(int k=0;k<3;++k) {
            // Indexed closure and two immutable per-draw controls with duplicated slots.
            MTL::ResourceID ids[4];
            for(int i=0;i<2;++i) {
                auto& v=Maps[k ? k-1 : i]->Native;
                ids[i]=v->Texture->gpuResourceID();
                ids[3-i]=v->Sampler->gpuResourceID();
            }
            if(k && prior && Maps[k-1]==prior->Maps[k-1])
                Pages[k]=prior->Pages[k];
            else Pages[k]=buffer(3+k,ids,sizeof(ids));
            Resident->addAllocation(Pages[k]->Native.get());
            Table[k]=NS::TransferPtr(device->newArgumentTable(spec.get(),&error));
            Require(bool(Table[k]),"Argument table creation");
            Table[k]->setAddress(Pages[k]->Native->gpuAddress(),0);
            Table[k]->setAddress(Records->Native->gpuAddress(),1);
            Table[k]->setAddress(Output->Native->gpuAddress(),2);
            Table[k]->setResource(AS.SceneAS->gpuResourceID(),3);
            for(int i=0;i<2;++i) Table[k]->setTexture(Targets[i]->Native->gpuResourceID(),pipe.TextureBase+i);
        }
        BindTime=Elapsed(start);
        const uint64_t addresses[]={Pages[1]->Native->gpuAddress(),Pages[2]->Native->gpuAddress()};
        Directory=buffer(6,addresses,sizeof(addresses));
        MTL::ResourceID flat[258];
        for(int i=0;i<256;++i) flat[i]=Maps[i==255]->Native->Texture->gpuResourceID();
        for(int i=0;i<2;++i) flat[256+i]=Maps[1-i]->Native->Sampler->gpuResourceID();
        Flat=buffer(7,flat,sizeof(flat));
        Resident->addAllocation(Directory->Native.get());
        Resident->addAllocation(Flat->Native.get());
        Table[3]=NS::TransferPtr(device->newArgumentTable(spec.get(),&error));
        Require(bool(Table[3]),"Page probe argument table");
        Table[3]->setAddress(Directory->Native->gpuAddress(),0);
        Table[3]->setAddress(Flat->Native->gpuAddress(),1);
        Table[3]->setAddress(Output->Native->gpuAddress()+408*16,2);
        Resident->commit();
        Graph g;
        for(auto& m:Maps) {
            auto* t=m->Native->Texture.get();
            g.Resources.push_back({m,Origin::Host,5,Index(t->pixelFormat()),1,1,Aspect::Color,{},1});
        }
        for(auto& t:Targets)
            g.Resources.push_back({t,Origin::Produced,1,Index(t->Native->pixelFormat()),1,1,Aspect::Color});
        g.Resources.push_back({Records,Origin::Host,sizeof(rows)});
        g.Resources.push_back({Output,Origin::Produced,ResultSize});
        for(auto& b:Pages) {
            g.Resources.push_back({b,Origin::Host,32});
            g.Resources.back().References={0,1};
        }
        g.Resources.push_back({Directory,Origin::Host,sizeof(addresses)});
        g.Resources.back().References={7,8};
        g.Resources.push_back({Flat,Origin::Host,sizeof(flat)});
        g.Resources.back().References={0,1};
        auto read=[&](Index i,Stage stage) {
            const auto& r=g.Resources[i];
            return Use{i,{0,r.Extent,0,1,r.Plane},Access::Read,stage,i<4 ? Usage::Sample : Usage::Storage,r.Format};
        };
        Pass mip{"mips",Operation::Transfer,{}}, draw{"mask",Operation::Graphics,{}},
             consume{"samples and hits",Operation::Compute,{}};
        for(Index i=0;i<2;++i) {
            auto f=g.Resources[i].Format;
            mip.Uses.push_back({i,{0,1,0,1,Aspect::Color},Access::Read,Stage::Transfer,Usage::Copy,f});
            mip.Uses.push_back({i,{1,4,0,1,Aspect::Color},Access::Write,Stage::Transfer,Usage::Copy,f});
            draw.Uses.push_back(read(i,Stage::Fragment));
            draw.Uses.push_back({i+2,{0,1,0,1,Aspect::Color},Access::Write,Stage::Attachment,Usage::Attachment,
                                  g.Resources[i+2].Format,1,Load::Clear,Store::Store});
            consume.Uses.push_back(read(i,Stage::Compute));
            consume.Uses.push_back(read(i+2,Stage::Compute));
        }
        draw.Uses.push_back(read(4,Stage::Vertex));
        for(Index i:{4,6,7,8}) draw.Uses.push_back(read(i,Stage::Fragment));
        for(Index i:{4,6,7,8,9,10}) consume.Uses.push_back(read(i,Stage::Compute));
        consume.Uses.push_back({5,{0,ResultSize},Access::Write,Stage::Compute,Usage::Storage});
        g.Passes={mip,draw,consume};
        g.Outputs={{5,{0,ResultSize}}};
        Work=std::move(g).Compile(registry.Device(),0);
        Require(Work.Edges.size()==6,"Expected two mip to mask, two mip and two attachment to compute dependencies");
    }

    // After the first completed submission retain the actual mip producer.
    // Subsequent samples measure only graphics, compute and traversal.
    void Reuse(MetalDevice& owner) {
        Require(Receipt->Valid(Done->signaledValue()),"Unretired warm graph");
        Graph g{Work.Resources,{Work.Passes[1],Work.Passes[2]},Work.Outputs};
        for(int i=0;i<2;++i) {
            auto& image=g.Resources[i];
            image.Ready=Origin::Queue;
            image.Producer=Receipt;
            image.Initialized=0;
        }
        Work=std::move(g).Compile(owner.Registry().Device(),Receipt->Serial);
        Require(Work.Edges.size()==2,"Warm graph attachment dependencies");
    }

    double Submit(MetalDevice& owner,const Pipelines& pipe,unsigned serial,bool bundles) {
        Require(!Receipt || Receipt->Valid(Done->signaledValue()),"Slot still pending");
        std::memset(Output->Native->contents(),0xcd,ResultSize);
        auto start=Clock::now();
        Allocator->reset();
        Commands->beginCommandBuffer(Allocator.get());
        Commands->useResidencySet(Resident.get());
        const Index graphics=Work.Passes.front().Op==Operation::Transfer ? 1 : 0;
        if(graphics) {
            auto* prep=Commands->computeCommandEncoder();
            // Even identical mip writes from different pending slots must be ordered.
            prep->barrierAfterQueueStages(MTL::StageAll,MTL::StageBlit|MTL::StageAccelerationStructure,MTL4::VisibilityOptionDevice);
            for(auto& m:Maps) prep->generateMipmaps(m->Native->Texture.get());
            AS.Build(prep);
            prep->endEncoding();
        }
        auto pass=New<MTL4::RenderPassDescriptor>();
        for(int i=0;i<2;++i) {
            auto* a=pass->colorAttachments()->object(i);
            a->setTexture(Targets[i]->Native.get());
            a->setLoadAction(MTL::LoadActionClear); a->setStoreAction(MTL::StoreActionStore);
            a->setClearColor({i ? -1. : 0.,0,0,0});
        }
        auto* draw=Commands->renderCommandEncoder(pass.get());
        auto barrier=[&](MTL4::CommandEncoder* e,Index to,MTL::Stages extra) {
            auto src=extra;
            for(auto& edge:Work.Edges) if(edge.To==to)
                src|=edge.Source==Stage::Transfer ? MTL::StageBlit : MTL::StageFragment;
            e->barrierAfterQueueStages(src,to==graphics ? MTL::StageFragment : MTL::StageDispatch,MTL4::VisibilityOptionDevice);
        };
        barrier(draw,graphics,MTL::StageBlit);
        draw->setRenderPipelineState(pipe.Raster.get());
        draw->setViewport({0,0,16,8,0,1});
        if(Counters) draw->writeTimestamp(MTL4::TimestampGranularityPrecise,MTL::RenderStageFragment,Counters.get(),0);
        for(int i=0;i<(bundles?2:1);++i) {
            draw->setArgumentTable(Table[bundles ? 1+i : 0].get(),MTL::RenderStageVertex|MTL::RenderStageFragment);
            draw->drawPrimitives(MTL::PrimitiveTypeTriangle,i*3,bundles ? 3 : 6);
        }
        if(Counters) draw->writeTimestamp(MTL4::TimestampGranularityPrecise,MTL::RenderStageFragment,Counters.get(),1);
        draw->endEncoding();
        auto* enc=Commands->computeCommandEncoder();
        barrier(enc,graphics+1,MTL::StageAccelerationStructure|MTL::StageBlit);
        enc->setArgumentTable(Table[0].get());
        enc->setComputePipelineState(pipe.Consume.get());
        if(Counters) enc->writeTimestamp(MTL4::TimestampGranularityPrecise,Counters.get(),2);
        enc->dispatchThreads({128,1,1},{32,1,1});
        if(Counters) enc->writeTimestamp(MTL4::TimestampGranularityPrecise,Counters.get(),3);
        enc->setComputePipelineState(pipe.Trace.get());
        enc->dispatchThreads({8,1,1},{8,1,1});
        if(Counters) enc->writeTimestamp(MTL4::TimestampGranularityPrecise,Counters.get(),4);
        enc->setArgumentTable(Table[3].get());
        enc->setComputePipelineState(pipe.PageTest.get());
        enc->dispatchThreads({32,1,1},{32,1,1});
        enc->endEncoding();
        Commands->endCommandBuffer();
        Receipt=std::make_shared<GPU::Receipt>();
        Receipt->Device=owner.Registry().Device();
        Receipt->Serial=serial;
        Options=New<MTL4::CommitOptions>();
        Options->addFeedbackHandler(MTL4::CommitFeedbackHandlerFunction([this](MTL4::CommitFeedback* f){
            GPUTime=1e6*(f->GPUEndTime()-f->GPUStartTime());
            if(f->error()) std::cerr << f->error()->localizedDescription()->utf8String() << std::endl;
            Receipt->Report(!f->error());
        }));
        const MTL4::CommandBuffer* batch[]={Commands.get()};
        owner.Queue()->commit(batch,1,Options.get());
        if (graphics) for (auto& map:Maps) map->LastWriter=Receipt;
        owner.Queue()->signalEvent(Done.get(),serial);
        return Elapsed(start);
    }

    void Wait() {
        auto deadline=Clock::now()+std::chrono::seconds(10);
        while(!Receipt->Retired(Done->signaledValue())) {
            if(Clock::now()>deadline) std::abort();
            std::this_thread::yield();
        }
    }
};

// Independent analytic controls for the authored right triangle, linear sRGB
// decode and aligned 2x2 mip boxes. Never use a candidate as the oracle.
inline float Red(int i,bool edit) {
    return !i ? 1.f : edit ? 0.f : float(std::pow((128./255+.055)/1.055,2.4));
}
inline float Blue(int i,bool edit,double u) {
    int x=int((!i ? u : edit ? 1-u : .999)*8);
    return x==2 || x==7 ? 1 : 0;
}
inline void Verify(const Slot& s,const Root& root,bool edit) {
    Require(s.Receipt->Valid(s.Done->signaledValue()),"GPU feedback failure");
    auto* p=static_cast<const glm::vec4*>(s.Output->Native->contents());
    auto compare=[&](int n,glm::vec4 expected,float tol) {
        for(int c=0;c<4;++c) if(!(std::abs(p[n][c]-expected[c])<=tol))
            throw std::runtime_error("row "+std::to_string(n)+" channel "+std::to_string(c)+
                " expected "+std::to_string(expected[c])+" got "+std::to_string(p[n][c]));
    };
    for(int i=0;i<64;++i) compare(408+i,p[3*((i/2)%2)+2],0);
    int seen[2]{};
    for(int n=0;n<128;++n) {
        int i=(n/8)%2;
        double u=(n%8+.5)/8, v=1-(n/16+.5)/8;
        if(i) u=1-u;
        int32_t pick;
        std::memcpy(&pick,&p[n*3+1],4);
        const bool covered=(i ? u+v<=1 : u+v<1) && (i || u>=.5);
        if(covered) {
            ++seen[i];
            Require(pick==(i ? Draw(root,i).Picking : -123456789),"Wrong signed entity "+std::to_string(n)+" got "+std::to_string(pick));
            compare(n*3,{2+i+Red(i,edit)+.25f*Blue(i,edit,u),.5,i ? -.25 : .125,i ? 1 : -1},.004f);
        } else {
            Require(pick==-1,"Expected signed clear at "+std::to_string(n));
            compare(n*3,glm::vec4(0),0);
        }
        compare(n*3+2,n%2 ? glm::vec4(Red(1,edit),1,edit?0:1,1) : glm::vec4(1,0,0,0),.001f);
    }
    Require(seen[0] && seen[1],"No covered pixels");
    for(int lane=0;lane<8;++lane) {
        int n=384+lane*3;
        double x=lane==2 ? 2 : (lane==1 || lane==4 ? .375 : -.375);
        glm::vec4 hit(-1,-1,0,0),sample(0);
        bool rejected=false;
        for(int i=0;i<2;++i) {
            if((i && (lane==3 || lane==5)) || (lane==6 && i) || (lane==7 && !i)) continue;
            // Solve in world space with independent signed-area barycentrics.
            const auto& d=Draw(root,i);
            auto vertex=[&](int k) {
                const auto& g=d.GeometryForDraw();
                return glm::dvec3(d.World*glm::vec4(g.Vertices.at(g.Indices.at(k)).Position,1));
            };
            auto a=vertex(0),e=vertex(1)-a,f=vertex(2)-a;
            auto h=glm::dvec3(x,-.75,a.z)-a;
            auto det=glm::cross(e,f).z;
            double u=glm::cross(h,f).z/det,v=glm::cross(e,h).z/det;
            if(u<0 || v<0 || u+v>1) continue;
            if(!i && u<.5) { rejected=true; continue; }
            hit={i,0,u,v};
            sample={Red(i,edit),.5,Blue(i,edit,u),1};
            break;
        }
        compare(n,hit,1e-6f);
        compare(n+1,sample,.004f);
        compare(n+2,{rejected?1:0,lane==0?1:0,0,0},0);
    }
}

inline void Stats(const char* name,std::vector<double> values) {
    std::sort(values.begin(),values.end());
    std::cout << " " << name << "_us_p50_p95=" << values[values.size()/2] << "/" << values[values.size()*95/100];
}

inline int Run(fs::path folder,fs::path native,fs::path temp) {
    auto pool=New<NS::AutoreleasePool>();
    auto owner=CreateRef<MetalDevice>();
    auto* device=owner->NativeDevice();
    Require(device->supportsRaytracing() && device->argumentBuffersSupport()==MTL::ArgumentBuffersTier2,"Need RT and tier 2");
    std::cout << folder.filename() << " samplers=" << device->maxArgumentBufferSamplerCount();
    std::vector<double> pipeline;
    auto clock=Clock::now();
    Pipelines pipe(device,folder);
    std::cout << " first_pipeline_us=" << Elapsed(clock);
    for(int i=0;i<11;++i) {
        clock=Clock::now();
        Pipelines warm(device,folder);
        pipeline.push_back(Elapsed(clock));
    }
    Stats("pipeline",pipeline);
    auto& registry=owner->Registry();
    {
        Fixture f(temp,native);
        auto old=f.SceneData->SealRenderScene();
        auto before=Project(old,f.Previous);
        Slot slots[4];
        for(unsigned i=0;i<3;++i) slots[i].Prepare(owner,pipe,old,before,i+1);
        auto resume=owner->GateQueue();
        Root root;
        Slot& current=slots[3];
        try {
            for(unsigned i=0;i<3;++i) slots[i].Submit(*owner,pipe,i+1,i==1);
            f.Publish(1,true);
            root=f.SceneData->SealRenderScene();
            auto rows=Project(root,f.Previous);
            current.Prepare(owner,pipe,root,rows,4,&slots[0]);
            Require(slots[0].Pages[1]==current.Pages[1] && slots[0].Pages[2]!=current.Pages[2] &&
                slots[0].Maps[0]==current.Maps[0] && slots[0].Maps[1]!=current.Maps[1] &&
                old->Images.at("back.tga").Handle==root->Images.at("back.tga").Handle &&
                slots[0].Maps[1]->ID.Content!=current.Maps[1]->ID.Content,"Image replacement identity");
            for(int i=0;i<3;++i) Require(!slots[i].Done->signaledValue(),"Queue gate escaped");
        } catch (...) {
            resume();
            for(int i=0;i<3;++i) if(slots[i].Receipt) slots[i].Wait();
            throw;
        }
        resume();
        for(int i=0;i<3;++i) slots[i].Wait();
        for(int i=0;i<3;++i) Verify(slots[i],old,false);
        std::cout << " images_initial_edit_us=" << slots[0].UploadTime << "/" << current.UploadTime
                  << " directory_flat=" << current.Directory->Bytes << "/" << current.Flat->Bytes
                  << " page_bytes=" << current.Pages[0]->Bytes << " bind3_us=" << current.BindTime << std::endl;
        std::vector<double> cpu[2],gpu[2];
        for(unsigned serial=4;serial<74;++serial) {
            auto local=New<NS::AutoreleasePool>();
            auto mode=serial%2;
            double us=current.Submit(*owner,pipe,serial,mode);
            current.Wait();
            Verify(current,root,true);
            if(serial==4) {
                std::cout << " build_mips_full_gpu_us=" << current.GPUTime;
                current.Reuse(*owner);
            }
            if(serial>=12) {
                cpu[mode].push_back(us);
                gpu[mode].push_back(current.GPUTime);
            }
        }
        // Instrument separately. Timestamp intervals may include synchronization.
        auto counter=New<MTL4::CounterHeapDescriptor>();
        counter->setType(MTL4::CounterHeapTypeTimestamp);
        counter->setCount(5);
        NS::Error* error=nullptr;
        current.Counters=NS::TransferPtr(device->newCounterHeap(counter.get(),&error));
        const auto frequency=device->queryTimestampFrequency();
        Require(current.Counters && frequency,"Timestamp heap unavailable");
        std::vector<double> fragment,consume,trace;
        for(unsigned serial=74;serial<105;++serial) {
            auto local=New<NS::AutoreleasePool>();
            current.Submit(*owner,pipe,serial,false);
            current.Wait();
            Verify(current,root,true);
            MTL4::TimestampHeapEntry entries[5];
            auto values=NS::RetainPtr(current.Counters->resolveCounterRange({0,5}));
            Require(values && values->length()==sizeof(entries),"Incomplete Metal timestamps");
            std::memcpy(entries,values->bytes(),sizeof(entries));
            auto interval=[&](unsigned i) {
                auto a=entries[i].timestamp,b=entries[i+1].timestamp;
                Require(b>=a && a,"Invalid timestamp pair");
                return (b-a)*1e6/frequency;
            };
            fragment.push_back(interval(0));
            consume.push_back(interval(2));
            trace.push_back(interval(3));
        }
        Stats("fragment",fragment); Stats("consume",consume); Stats("trace",trace);
        // Only accepted, decoded test bytes cross the optional translation boundary.
        for(int i=0;i<2;++i) {
            auto& slot=i ? current : slots[0];
            std::ofstream replay(temp/(i ? "new.bin" : "old.bin"),std::ios::binary);
            replay.write(static_cast<const char*>(slot.Records->Native->contents()),sizeof(Rows));
            for(auto& map:slot.Maps) {
                unsigned char data[1024];
                map->Native->Texture->getBytes(data,64,MTL::Region(0,0,16,16),0);
                replay.write(reinterpret_cast<const char*>(data),sizeof(data));
            }
            replay.write(static_cast<const char*>(slot.Output->Native->contents()),384*16);
            Require(bool(replay),"Writing translated input");
        }
        Stats("indexed_encode",cpu[0]); Stats("indexed_gpu",gpu[0]);
        Stats("bundles_encode",cpu[1]); Stats("bundles_gpu",gpu[1]);
    }
    registry.Collect();
    Require(!registry.Device()->LiveBytes && !registry.Stats().Reserved,"Registry leak");
    std::cout << " peak=" << registry.Stats().PeakBytes << " uploaded=" << registry.Stats().Uploaded
              << " PASS revisions=2 pending=3 pixels=128 rays=8 samples_per_mode=31 drained=0\n";
    return 0;
}
}
