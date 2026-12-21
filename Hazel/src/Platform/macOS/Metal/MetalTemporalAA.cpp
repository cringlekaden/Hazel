#include "MetalTemporalAA.h"
#include "MetalDevice.h"
#include "MetalRendererAPI.h"
#include "MetalRenderer2DFrame.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Core/Resources.h"
#include <dispatch/dispatch.h>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <stdexcept>
#include <utility>
namespace Hazel {
namespace {void Check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}}
MetalTemporalPipeline::MetalTemporalPipeline(MetalDevice& device, MetalOpaqueResolve mode)
{
    ScopedBuffer file(FileSystem::ReadFileBinary(Resources::Resolve("shaders/metal/TemporalAA.metallib")));
    Check(bool(file)&&file.Size()<16*1024*1024,"Missing/oversized TemporalAA metallib");
    auto data=dispatch_data_create(file.Data(),file.Size(),nullptr,DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    NS::Error* error=nullptr;
    Library=NS::TransferPtr(device.NativeDevice()->newLibrary(data,&error));dispatch_release(data);
    Check(bool(Library),"Cannot load TemporalAA library");
    auto cd=NS::TransferPtr(MTL4::CompilerDescriptor::alloc()->init());
    auto compiler=NS::TransferPtr(device.NativeDevice()->newCompiler(cd.get(),&error));
    Check(bool(compiler),"Cannot create temporal Metal 4 compiler");
    auto function=NS::TransferPtr(MTL4::LibraryFunctionDescriptor::alloc()->init());
    function->setLibrary(Library.get());
    const bool geometry = mode == MetalOpaqueResolve::GeometryComposite;
    const bool spatial = mode == MetalOpaqueResolve::Spatial;
    const bool layered = mode == MetalOpaqueResolve::Layered;
    const char* entry = geometry ? "geometryComposite" : spatial ? "spatialResolve" : layered ? "temporalLayeredResolve" :
        mode == MetalOpaqueResolve::Coverage ? "temporalCoverageResolve" : "temporalResolve";
    function->setName(NS::String::string(entry,NS::UTF8StringEncoding));
    auto descriptor=NS::TransferPtr(MTL4::ComputePipelineDescriptor::alloc()->init());
    auto options=NS::TransferPtr(MTL4::PipelineOptions::alloc()->init());
    options->setShaderReflection(MTL4::ShaderReflectionBindingInfo|MTL4::ShaderReflectionBufferTypeInfo);
    descriptor->setOptions(options.get());descriptor->setComputeFunctionDescriptor(function.get());
    State=NS::TransferPtr(compiler->newComputePipelineState(descriptor.get(),nullptr,&error));
    if(!State)throw std::runtime_error(error?error->localizedDescription()->utf8String():"Cannot compile opaque reconstruction");
    auto* reflection=State->reflection();Check(reflection&&reflection->bindings(),"Temporal reflection missing");
    if (spatial) {
        unsigned mask = 0;
        for (size_t i = 0; i < reflection->bindings()->count(); ++i) {
            auto* binding = reflection->bindings()->object<MTL::Binding>(i);
            if (!binding->isUsed()) continue;
            Check(binding->type() == MTL::BindingTypeTexture && binding->index() < 2,
                "Unexpected spatial resolve binding");
            auto* texture = static_cast<MTL::TextureBinding*>(binding);
            const auto index = texture->index();
            Check(texture->textureType() == MTL::TextureType2D && texture->arrayLength() == 1 &&
                texture->textureDataType() == MTL::DataTypeFloat &&
                texture->access() == (index == 0 ? MTL::BindingAccessReadOnly : MTL::BindingAccessWriteOnly),
                "Spatial resolve texture ABI differs");
            mask |= 1u << index;
        }
        Check(mask == 3 && State->maxTotalThreadsPerThreadgroup() >= 128, "Spatial resolve resource/threadgroup ABI differs");
        return;
    }
    unsigned buffers=0,textures=0;
    for(size_t i=0;i<reflection->bindings()->count();++i) {
        auto* binding=reflection->bindings()->object<MTL::Binding>(i);if(!binding->isUsed())continue;
        if(binding->type()==MTL::BindingTypeBuffer) {
            Check(binding->index()==0 && binding->access()==MTL::BindingAccessReadOnly &&
                static_cast<MTL::BufferBinding*>(binding)->bufferDataSize()==sizeof(MetalTemporalConstants),"Temporal constant ABI differs");++buffers;
        } else if(binding->type()==MTL::BindingTypeTexture) {
            auto* texture=static_cast<MTL::TextureBinding*>(binding);auto index=texture->index();
            if (geometry) {
                Check(index < 6 && texture->textureType() == MTL::TextureType2D && texture->arrayLength() == 1 &&
                    texture->textureDataType() == (index == 2 || index == 4 ? MTL::DataTypeInt : MTL::DataTypeFloat) &&
                    texture->access() == (index == 5 ? MTL::BindingAccessReadWrite : MTL::BindingAccessReadOnly),
                    "Geometry composite texture ABI differs");
                ++textures;
                continue;
            }
            const bool signedIdentity = index==5 || index==6 || index==10 || index==11 || index==13 || index==16;
            const bool output = index==7 || index==8 || index==11 || index>=15;
            Check(index<(layered?18u:12u) && index!=4 && texture->textureType()==MTL::TextureType2D && texture->arrayLength()==1 &&
                texture->textureDataType()==(signedIdentity?MTL::DataTypeInt:MTL::DataTypeFloat) &&
                texture->access()==(output?MTL::BindingAccessWriteOnly:MTL::BindingAccessReadOnly),"Temporal texture ABI differs");++textures;
        } else throw std::runtime_error("Unexpected temporal binding");
    }
    Check(buffers==1&&textures==(geometry ? 6u : layered ? 17u : 11u)&&State->maxTotalThreadsPerThreadgroup()>=128,"Temporal resource/threadgroup ABI differs");
}
MetalTemporalCounters::MetalTemporalCounters(MetalDevice& device)
{
    auto descriptor=NS::TransferPtr(MTL4::CounterHeapDescriptor::alloc()->init());
    descriptor->setType(MTL4::CounterHeapTypeTimestamp);descriptor->setCount(8);
    NS::Error* error=nullptr;Heap=NS::TransferPtr(device.NativeDevice()->newCounterHeap(descriptor.get(),&error));
    Frequency=device.NativeDevice()->queryTimestampFrequency();
}
bool MetalRenderer2DFrame::TemporalInput(MetalTemporalRole role, const std::shared_ptr<std::atomic<bool>>& owner) const
{
    return owner && TemporalOwner==owner && TemporalRole==role && !owner->load() &&
           Attachments && Attachments==TemporalPlanes && QueueOrderedProducer;
}
void MetalFramebuffer::SetTemporalProducer(MetalTemporalRole role, const std::shared_ptr<std::atomic<bool>>& owner)
{
    Check(owner && !owner->load() && role!=MetalTemporalRole::None,"Temporal producer requires a fresh attempt");
    const bool motion=role!=MetalTemporalRole::Radiance;
    Check(!m_Frame && !m_WorldProducer && m_Specification.Attachments.Attachments.size()==3,"Temporal scratch requires an empty HDR framebuffer");
    if(!m_TemporalProducer)Check(!m_SubmittedGeneration&&m_Available.empty(),"Temporal scratch must be configured before first use");
    m_TemporalRole=role;
    m_TemporalOwner=owner;
    m_TemporalProducer=true;
    m_Attachments->Role = !m_Attachments->Targets[0] ? "taa_coverage_raster" : motion ? "taa_motion" : "taa_jittered";
}
void MetalFramebuffer::ReconstructOpaque(const Ref<Framebuffer>& radiance,const Ref<Framebuffer>& motion,
    glm::vec2 jitter,bool valid,unsigned debug,const glm::mat4& skyMotion,unsigned skyMode,const std::shared_ptr<std::atomic<bool>>& submitted,
    const std::shared_ptr<std::atomic<bool>>& predecessor, const std::shared_ptr<TemporalTiming>& timing,
    unsigned coverageLayers, const Ref<Framebuffer>& coverageRaster)
{
    const bool coverage = coverageLayers != 0;
    const bool layered = coverageLayers == 2;
    auto source=std::dynamic_pointer_cast<MetalFramebuffer>(radiance),vectors=std::dynamic_pointer_cast<MetalFramebuffer>(motion);
    const bool spatial = source && m_Frame && source->m_Frame &&
        source->m_Frame->Width == 2 * m_Frame->Width && source->m_Frame->Height == 2 * m_Frame->Height;
    Check(source&&vectors&&source.get()!=this&&vectors.get()!=this&&source!=vectors&&source->m_Device==m_Device&&vectors->m_Device==m_Device&&
        source->m_TemporalProducer&&vectors->m_TemporalProducer&&m_Frame&&source->m_Frame&&vectors->m_Frame&&Backend().IsFramebufferBound(m_Frame)&&
        !Backend().IsFramebufferBound(source->m_Frame)&&!Backend().IsFramebufferBound(vectors->m_Frame)&&m_Frame->Draws.empty()&&
        !m_TemporalProducer&&m_Specification.Attachments.Attachments.size()==3&&
        (coverage ? !spatial && source->m_Frame->Width<=m_Frame->Width && source->m_Frame->Height<=m_Frame->Height :
            (spatial || (m_Frame->Width==source->m_Frame->Width&&m_Frame->Height==source->m_Frame->Height)))&&
        (!spatial || (!debug && jitter == glm::vec2(0)))&&
        m_Frame->Width==vectors->m_Frame->Width&&m_Frame->Height==vectors->m_Frame->Height&&submitted&&timing&&
        debug<=7&&(!coverage || debug!=7)&&skyMode<=2&&std::isfinite(jitter.x)&&std::isfinite(jitter.y)&&std::abs(jitter.x)<=.5f&&std::abs(jitter.y)<=.5f,
        "Opaque reconstruction requires private unbound sample/center producers and an empty bound destination");
    Check(coverageLayers <= 2, "Unknown temporal coverage study");
    auto& pipeline = spatial ? m_SpatialPipeline : layered ? m_TemporalLayeredPipeline :
        coverage ? m_TemporalCoveragePipeline : m_TemporalPipeline;
    if (!pipeline) pipeline = std::make_shared<MetalTemporalPipeline>(*m_Device, spatial ? MetalOpaqueResolve::Spatial :
        layered ? MetalOpaqueResolve::Layered : coverage ? MetalOpaqueResolve::Coverage : MetalOpaqueResolve::Temporal);
    if(m_TemporalPrevious&&(!m_TemporalPrevious->Submitted->load()||m_TemporalPrevious->Color->Width!=m_Frame->Width||
        m_TemporalPrevious->Color->Height!=m_Frame->Height||bool(m_TemporalPrevious->Color->Targets[4])!=layered))
        m_TemporalPrevious.reset();
    auto pass=std::make_shared<MetalTemporalPass>();pass->Pipeline=pipeline;pass->Timing=timing;
    pass->Spatial = spatial;
    pass->Layered = layered;
    pass->Submitted = submitted;
    if (coverageRaster) {
        auto raster = std::dynamic_pointer_cast<MetalFramebuffer>(coverageRaster);
        Check(!spatial && !coverage && !debug && raster && raster->m_Device == m_Device &&
            raster->m_TemporalProducer && raster->m_Frame && !raster->m_Attachments->Targets[0] &&
            raster->m_Attachments->Targets[1] && raster->m_Attachments->Targets[2] &&
            raster->m_Frame->Width == m_Frame->Width * 2 && raster->m_Frame->Height == m_Frame->Height * 2 &&
            !Backend().IsFramebufferBound(raster->m_Frame), "Geometry coverage requires an unbound double-size owner raster");
        if (!m_GeometryCompositePipeline)
            m_GeometryCompositePipeline = std::make_shared<MetalTemporalPipeline>(*m_Device, MetalOpaqueResolve::GeometryComposite);
        pass->GeometryComposite = m_GeometryCompositePipeline;
        m_Frame->CoverageSource = std::move(raster->m_Frame);
        raster->m_SubmittedGeneration = true;
    }
    if (spatial) {
        m_TemporalPrevious.reset();
        m_TemporalColors.clear();
    } else {
        pass->Previous=valid?m_TemporalPrevious:nullptr;
        if (valid && (!pass->Previous || pass->Previous->Submitted!=predecessor))
            throw std::invalid_argument("Temporal predecessor identity");
        // Private GPU-only ping-pong. Queue barriers retire every earlier reader
        // before either texture is overwritten; no CPU or presentation reads it.
        m_TemporalColors.erase(std::remove_if(m_TemporalColors.begin(),m_TemporalColors.end(),[&](auto& candidate){
            return candidate->Width!=m_Frame->Width||candidate->Height!=m_Frame->Height||bool(candidate->Targets[4])!=layered;
        }),m_TemporalColors.end());
        pass->Current=std::make_shared<MetalTemporalHistory>();pass->Current->Submitted=submitted;
        for(auto& candidate:m_TemporalColors)if(!pass->Previous||candidate!=pass->Previous->Color) {
            pass->Current->Color=candidate;++timing->Reuses;break;
        }
        if(!pass->Current->Color) {
            Check(m_TemporalColors.size()<2,"Temporal ping-pong history exceeds two generations");
            pass->Current->Color=Allocate(m_Frame->Width,m_Frame->Height,true,layered);m_TemporalColors.push_back(pass->Current->Color);++timing->Allocations;
        }
    }
    for(auto& candidate:m_TemporalCounters)if(candidate.use_count()==1){pass->CounterOwner=candidate;break;}
    if(!pass->CounterOwner) {
        Check(m_TemporalCounters.size()<4,"Temporal counter heaps exceed three slots and a CPU packet");
        pass->CounterOwner=std::make_shared<MetalTemporalCounters>(*m_Device);m_TemporalCounters.push_back(pass->CounterOwner);
    }
    pass->Counters=pass->CounterOwner->Heap;pass->Frequency=pass->CounterOwner->Frequency;
    pass->Constants.ExtentJitter={float(m_Frame->Width),float(m_Frame->Height),jitter.x,jitter.y};
    pass->Constants.Options={pass->Previous?1u:0u,debug,skyMode,0};pass->Constants.SkyMotion=skyMotion;
    m_TemporalPrevious=pass->Current;
    timing->HistoryBytes=0;for(auto& color:m_TemporalColors)for(auto& texture:color->Targets)if(texture)timing->HistoryBytes+=texture->allocatedSize();
    m_Frame->Temporal=std::move(pass);m_Frame->TemporalSource=std::move(source->m_Frame);m_Frame->MotionSource=std::move(vectors->m_Frame);
    m_Frame->TemporalSource->Readback=m_Frame->MotionSource->Readback=false;
    source->m_SubmittedGeneration=vectors->m_SubmittedGeneration=true;
    m_Frame->Temporal->Frozen.emplace(*m_Frame);
}
MTL::Texture* MetalTemporalPass::Binding::Actual(const MetalRenderer2DFrame& frame) const
{
    switch (From) {
        case Source::Sample: return frame.TemporalSource->Attachments->Targets[Plane].get();
        case Source::Motion: return frame.MotionSource->Attachments->Targets[Plane].get();
        case Source::Coverage: return frame.CoverageSource->Attachments->Targets[Plane].get();
        case Source::Previous: return frame.Temporal->Previous->Color->Targets[Plane].get();
        case Source::Current: return frame.Temporal->Current->Color->Targets[Plane].get();
        case Source::Resolved: return frame.Attachments->Targets[Plane].get();
    }
    return nullptr;
}
MetalTemporalPass::Program::Program(const MetalRenderer2DFrame& frame)
{
    const auto& pass=*frame.Temporal;
    Previous=pass.Previous.get();
    Current=pass.Current.get();
    Resolve=pass.Pipeline.get();
    Composite=pass.GeometryComposite.get();
    Debug=pass.Constants.Options.y;
    using GPU::Access;
    auto bind=[&](Step& step,unsigned index,Source source,unsigned plane,Access mode=Access::Read) {
        auto& slot=step.Slots[index];
        slot={source,plane,mode,nullptr};
        slot.Texture=slot.Actual(frame);
        if (!slot.Texture) throw std::invalid_argument("Temporal texture missing");
    };
    auto& base=Steps[Count++];
    base.Name="opaque resolve";
    base.Count=pass.Spatial ? 2 : pass.Layered ? 18 : 12;
    bind(base,0,Source::Sample,0);
    if (pass.Spatial) {
        bind(base,1,Source::Resolved,0,Access::Write);
    } else {
        bind(base,1,Source::Motion,0);
        bind(base,2,Source::Motion,2);
        bind(base,3,Previous ? Source::Previous : Source::Sample,0);
        bind(base,5,Source::Motion,1);
        bind(base,6,Previous ? Source::Previous : Source::Motion,1);
        bind(base,7,Source::Current,0,Access::Write);
        bind(base,8,Source::Resolved,0,Access::Write);
        bind(base,9,Source::Sample,2);
        bind(base,10,Source::Sample,1);
        bind(base,11,Source::Current,1,Access::Write);
        if (pass.Layered) {
            bind(base,12,Previous ? Source::Previous : Source::Sample,Previous ? 2 : 0);
            bind(base,13,Previous ? Source::Previous : Source::Motion,Previous ? 3 : 1);
            bind(base,14,Previous ? Source::Previous : Source::Sample,Previous ? 4 : 0);
            for (unsigned i=2;i<5;++i) bind(base,13+i,Source::Current,i,Access::Write);
        }
    }
    if (Composite) {
        auto& geometry=Steps[Count++];
        geometry={Op::Composite,"geometry composite",6,{}};
        bind(geometry,0,Source::Sample,0);
        bind(geometry,1,Source::Sample,2);
        bind(geometry,2,Source::Sample,1);
        bind(geometry,3,Source::Coverage,2);
        bind(geometry,4,Source::Coverage,1);
        bind(geometry,5,Source::Resolved,0,Access::ReadWrite);
    }
    auto& copy=Steps[Count++];
    copy={Op::Copy,"temporal ID and depth",4,{}};
    for (unsigned i=0;i<2;++i) {
        bind(copy,2*i,Debug==7 ? Source::Sample : Source::Motion,1+i);
        bind(copy,2*i+1,Source::Resolved,1+i,Access::Write);
    }
}
void MetalTemporalPass::Program::Validate(const MetalRenderer2DFrame& frame) const
{
    const auto& pass=*frame.Temporal;
    if (pass.Previous.get()!=Previous || pass.Current.get()!=Current ||
        (Previous && (!Previous->Submitted->load() || !Previous->Writer ||
            Previous->Color->TemporalWriter!=Previous->Writer)) ||
        (Current && (Current->Submitted!=pass.Submitted || Current->Writer ||
            (Previous && Previous->Color==Current->Color))))
        throw std::invalid_argument("Temporal predecessor identity");
    if (pass.Constants.Options.y!=Debug) throw std::invalid_argument("Temporal pick version");
    if (pass.Pipeline.get()!=Resolve || pass.GeometryComposite.get()!=Composite ||
        pass.Constants.Options.x!=unsigned(bool(Previous)) || bool(Current)==pass.Spatial ||
        Count!=(Composite ? 3u : 2u) || Steps[Count-1].Kind!=Op::Copy)
        throw std::invalid_argument("Temporal program identity");
}
void MetalDevice::PrepareTemporal(const std::shared_ptr<MetalRenderer2DFrame>& frame)
{
    using Op=MetalTemporalPass::Op;
    auto& pass=*frame->Temporal;
    const auto* program=pass.Admitted;
    if (!program || program!=&*pass.Frozen) throw std::invalid_argument("Temporal admission");
    pass.Serial=m_Serial+1;
    pass.Trace=m_Trace;
    pass.Bound=nullptr;
    auto table=NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
    table->setInitializeBindings(true);
    table->setMaxBufferBindCount(pass.Spatial ? 0 : 1);
    if (pass.Counters) pass.Counters->invalidateCounterRange(NS::Range::Make(0,program->Composite ? 8 : 4));
    uint64_t address=0;
    if (!pass.Spatial) {
        auto buffer=AcquireRenderer2DBuffer(sizeof(pass.Constants),&pass.Constants);
        address=buffer->gpuAddress();
        frame->Residency->addAllocation(buffer.get());
        frame->Buffers.push_back(std::move(buffer));
    }
    for (const auto& step:*program) {
        if (step.Kind==Op::Copy) continue;
        table->setMaxTextureBindCount(step.Count);
        NS::Error* error=nullptr;
        auto& arguments=step.Kind==Op::Resolve ? pass.Arguments : pass.GeometryArguments;
        arguments=NS::TransferPtr(m_Device->newArgumentTable(table.get(),&error));
        Check(bool(arguments),"Cannot allocate temporal arguments");
        if (!pass.Spatial) arguments->setAddress(address,0);
        for (unsigned i=0;i<step.Count;++i) {
            const auto& slot=step.Slots[i];
            if (!slot.Texture) continue;
            auto* actual=slot.Actual(*frame);
            if (actual!=slot.Texture) throw std::invalid_argument("Temporal native binding");
            arguments->setTexture(actual->gpuResourceID(),i);
            frame->Residency->addAllocation(actual);
        }
    }
    pass.Bound=program;
}
void MetalDevice::EncodeTemporal(const std::shared_ptr<MetalRenderer2DFrame>& frame)
{
    using Op=MetalTemporalPass::Op;
    auto& pass=*frame->Temporal;
    const auto* program=std::exchange(pass.Admitted,nullptr);
    if (!program || program!=std::exchange(pass.Bound,nullptr) || pass.Recording!=m_Recording) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Temporal recording program");
    }
    if (program->Composite) {
        if (pass.Counters) m_Commands->writeTimestampIntoHeap(pass.Counters.get(), 4);
        m_Commands->useResidencySet(frame->CoverageSource->Residency.get());
        EncodeRenderer2DFrame(frame->CoverageSource);
        if (pass.Counters) m_Commands->writeTimestampIntoHeap(pass.Counters.get(), 5);
    }
    if(pass.Counters)m_Commands->writeTimestampIntoHeap(pass.Counters.get(),0);
    m_Commands->useResidencySet(frame->TemporalSource->Residency.get());EncodeRenderer2DFrame(frame->TemporalSource);
    if(pass.Counters)m_Commands->writeTimestampIntoHeap(pass.Counters.get(),1);
    m_Commands->useResidencySet(frame->MotionSource->Residency.get());EncodeRenderer2DFrame(frame->MotionSource);
    if (frame->TemporalSource->StoredReceiver!=m_Recording || frame->MotionSource->StoredReceiver!=m_Recording ||
        (program->Composite && frame->CoverageSource->StoredReceiver!=m_Recording)) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Temporal child stores");
    }
    auto* compute=m_Commands->computeCommandEncoder();
    if(!compute){m_Commands->endCommandBuffer();throw std::runtime_error("Cannot encode temporal resolve");}
    compute->barrierAfterQueueStages(MTL::StageAll,MTL::StageDispatch|MTL::StageBlit,MTL4::VisibilityOptionDevice);
    for (const auto& step:*program) {
        if (step.Kind==Op::Copy) {
            for (unsigned i=0;i<step.Count;i+=2) {
                const auto& read=step.Slots[i];
                const auto& write=step.Slots[i+1];
                auto* source=read.Actual(*frame);
                auto* target=write.Actual(*frame);
                if (source!=read.Texture || target!=write.Texture ||
                    source->pixelFormat()!=target->pixelFormat() ||
                    source->width()!=target->width() || source->height()!=target->height()) {
                    compute->endEncoding();
                    m_Commands->endCommandBuffer();
                    throw std::invalid_argument("Temporal copy binding");
                }
                compute->copyFromTexture(source,target);
            }
            continue;
        }
        const bool geometry=step.Kind==Op::Composite;
        if (geometry) compute->barrierAfterStages(MTL::StageDispatch, MTL::StageDispatch, MTL4::VisibilityOptionDevice);
        const unsigned stamp=geometry ? 6 : 2;
        if (pass.Counters) compute->writeTimestamp(MTL4::TimestampGranularityPrecise,pass.Counters.get(),stamp);
        compute->setComputePipelineState((geometry ? program->Composite : program->Resolve)->State.get());
        compute->setArgumentTable((geometry ? pass.GeometryArguments : pass.Arguments).get());
        compute->dispatchThreads({frame->Width,frame->Height,1},{32,4,1});
        if (pass.Counters) compute->writeTimestamp(MTL4::TimestampGranularityPrecise,pass.Counters.get(),stamp+1);
    }
    compute->endEncoding();
}
void MetalTemporalPass::ResolveTimings()
{
    if(TimingsResolved||!Counters||!Timing||!Frequency)return;
    TimingsResolved=true;
    auto data=NS::RetainPtr(Counters->resolveCounterRange(NS::Range::Make(0,4)));
    if(!data||data->length()!=4*sizeof(MTL4::TimestampHeapEntry))return;
    MTL4::TimestampHeapEntry entries[4];std::memcpy(entries,data->bytes(),sizeof(entries));
    for(unsigned i=0;i<3;++i)if(!entries[i].timestamp||entries[i+1].timestamp<=entries[i].timestamp)return;
    Timing->ShadingMilliseconds=double(entries[1].timestamp-entries[0].timestamp)*1000/double(Frequency);
    Timing->MotionMilliseconds=double(entries[2].timestamp-entries[1].timestamp)*1000/double(Frequency);
    Timing->ResolveMilliseconds=double(entries[3].timestamp-entries[2].timestamp)*1000/double(Frequency);Timing->Valid=true;
    if (Trace && GeometryComposite) {
        auto costs = NS::RetainPtr(Counters->resolveCounterRange(NS::Range::Make(4,4)));
        if (costs && costs->length() == 4 * sizeof(MTL4::TimestampHeapEntry)) {
            MTL4::TimestampHeapEntry samples[4];
            std::memcpy(samples, costs->bytes(), sizeof(samples));
            if (samples[0].timestamp && samples[1].timestamp > samples[0].timestamp &&
                samples[2].timestamp && samples[3].timestamp > samples[2].timestamp)
                std::printf("TAA_GEOMETRY_GPU frame=%llu raster_ms=%.6f composite_ms=%.6f\n",
                    (unsigned long long)Serial, double(samples[1].timestamp - samples[0].timestamp) * 1000 / double(Frequency),
                    double(samples[3].timestamp - samples[2].timestamp) * 1000 / double(Frequency));
        }
    }
    if(Trace)std::printf("%s frame=%llu pixels=%ux%u resolve_ms=%.6f history_bytes=%llu allocations=%llu reuses=%llu shading_ms=%.6f motion_ms=%.6f\n",
        Spatial ? "SPATIAL_GPU" : "TAA_GPU", (unsigned long long)Serial,unsigned(Constants.ExtentJitter.x),unsigned(Constants.ExtentJitter.y),Timing->ResolveMilliseconds,
        (unsigned long long)Timing->HistoryBytes,(unsigned long long)Timing->Allocations,(unsigned long long)Timing->Reuses,Timing->ShadingMilliseconds,Timing->MotionMilliseconds);
}
}
