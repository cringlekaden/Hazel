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
void MetalFramebuffer::SetTemporalProducer(bool motion)
{
    Check(!m_Frame && !m_WorldProducer && m_Specification.Attachments.Attachments.size()==3,"Temporal scratch requires an empty HDR framebuffer");
    if(!m_TemporalProducer)Check(!m_SubmittedGeneration&&m_Available.empty(),"Temporal scratch must be configured before first use");
    m_TemporalProducer=true;
    m_Attachments->Role = !m_Attachments->Targets[0] ? "taa_coverage_raster" : motion ? "taa_motion" : "taa_jittered";
}
void MetalFramebuffer::ReconstructOpaque(const Ref<Framebuffer>& radiance,const Ref<Framebuffer>& motion,
    glm::vec2 jitter,bool valid,unsigned debug,const glm::mat4& skyMotion,unsigned skyMode,const std::shared_ptr<std::atomic<bool>>& submitted,
    const std::shared_ptr<TemporalTiming>& timing, unsigned coverageLayers, const Ref<Framebuffer>& coverageRaster)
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
}
void MetalDevice::PrepareTemporal(const std::shared_ptr<MetalRenderer2DFrame>& frame)
{
    auto& pass=*frame->Temporal;pass.Serial=m_Serial+1;pass.Trace=m_Trace;
    const auto& motion=*frame->MotionSource->Attachments;
    auto table=NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
    table->setInitializeBindings(true);
    table->setMaxBufferBindCount(pass.Spatial ? 0 : 1);
    table->setMaxTextureBindCount(pass.Spatial ? 2 : pass.Layered ? 18 : 12);
    NS::Error* error=nullptr;pass.Arguments=NS::TransferPtr(m_Device->newArgumentTable(table.get(),&error));
    Check(bool(pass.Arguments),"Cannot allocate temporal arguments");
    if(pass.Counters)pass.Counters->invalidateCounterRange(NS::Range::Make(0,pass.GeometryComposite ? 8 : 4));
    if (pass.Spatial) {
        auto* source = frame->TemporalSource->Attachments->Targets[0].get();
        auto* destination = frame->Attachments->Targets[0].get();
        pass.Arguments->setTexture(source->gpuResourceID(), 0);
        pass.Arguments->setTexture(destination->gpuResourceID(), 1);
        frame->Residency->addAllocation(source);
        frame->Residency->addAllocation(destination);
        return;
    }
    auto buffer=AcquireRenderer2DBuffer(sizeof(pass.Constants),&pass.Constants);
    const auto constantsAddress = buffer->gpuAddress();
    pass.Arguments->setAddress(constantsAddress,0);frame->Residency->addAllocation(buffer.get());frame->Buffers.push_back(std::move(buffer));
    MTL::Texture* textures[]={frame->TemporalSource->Attachments->Targets[0].get(),motion.Targets[0].get(),motion.Targets[2].get(),
        pass.Previous?pass.Previous->Color->Targets[0].get():frame->TemporalSource->Attachments->Targets[0].get(),nullptr,
        motion.Targets[1].get(),pass.Previous?pass.Previous->Color->Targets[1].get():motion.Targets[1].get(),
        pass.Current->Color->Targets[0].get(),frame->Attachments->Targets[0].get(),
        frame->TemporalSource->Attachments->Targets[2].get(),frame->TemporalSource->Attachments->Targets[1].get(),pass.Current->Color->Targets[1].get()};
    for(unsigned i=0;i<12;++i)if(textures[i]){pass.Arguments->setTexture(textures[i]->gpuResourceID(),i);frame->Residency->addAllocation(textures[i]);}
    if (pass.GeometryComposite) {
        table->setMaxTextureBindCount(6);
        pass.GeometryArguments = NS::TransferPtr(m_Device->newArgumentTable(table.get(), &error));
        Check(bool(pass.GeometryArguments), "Cannot allocate geometry composite arguments");
        pass.GeometryArguments->setAddress(constantsAddress, 0);
        const auto& grid = frame->CoverageSource->Attachments->Targets;
        MTL::Texture* inputs[] = {textures[0], textures[9], textures[10], grid[2].get(), grid[1].get(), textures[8]};
        for (unsigned i=0; i<6; ++i) {
            pass.GeometryArguments->setTexture(inputs[i]->gpuResourceID(), i);
            frame->Residency->addAllocation(inputs[i]);
        }
    }
    if (pass.Layered) {
        const auto* previous = pass.Previous ? pass.Previous->Color.get() : nullptr;
        const auto& output = pass.Current->Color->Targets;
        MTL::Texture* layers[] = {
            previous ? previous->Targets[2].get() : textures[0],
            previous ? previous->Targets[3].get() : textures[5],
            previous ? previous->Targets[4].get() : textures[0],
            output[2].get(),output[3].get(),output[4].get()
        };
        for (unsigned i=0; i<6; ++i) {
            pass.Arguments->setTexture(layers[i]->gpuResourceID(),i+12);
            frame->Residency->addAllocation(layers[i]);
        }
    }
}
void MetalDevice::EncodeTemporal(const std::shared_ptr<MetalRenderer2DFrame>& frame)
{
    auto& pass=*frame->Temporal;
    if (pass.GeometryComposite) {
        if (pass.Counters) m_Commands->writeTimestampIntoHeap(pass.Counters.get(), 4);
        m_Commands->useResidencySet(frame->CoverageSource->Residency.get());
        EncodeRenderer2DFrame(frame->CoverageSource);
        if (pass.Counters) m_Commands->writeTimestampIntoHeap(pass.Counters.get(), 5);
    }
    if(pass.Counters)m_Commands->writeTimestampIntoHeap(pass.Counters.get(),0);
    m_Commands->useResidencySet(frame->TemporalSource->Residency.get());EncodeRenderer2DFrame(frame->TemporalSource);
    if(pass.Counters)m_Commands->writeTimestampIntoHeap(pass.Counters.get(),1);
    m_Commands->useResidencySet(frame->MotionSource->Residency.get());EncodeRenderer2DFrame(frame->MotionSource);
    auto* compute=m_Commands->computeCommandEncoder();
    if(!compute){m_Commands->endCommandBuffer();throw std::runtime_error("Cannot encode temporal resolve");}
    compute->barrierAfterQueueStages(MTL::StageAll,MTL::StageDispatch|MTL::StageBlit,MTL4::VisibilityOptionDevice);
    if(pass.Counters)compute->writeTimestamp(MTL4::TimestampGranularityPrecise,pass.Counters.get(),2);
    compute->setComputePipelineState(pass.Pipeline->State.get());compute->setArgumentTable(pass.Arguments.get());
    // Contiguous rows improve the measured overlapping cubic-gather workload.
    compute->dispatchThreads({frame->Width,frame->Height,1},{32,4,1});
    if(pass.Counters)compute->writeTimestamp(MTL4::TimestampGranularityPrecise,pass.Counters.get(),3);
    if (pass.GeometryComposite) {
        compute->barrierAfterStages(MTL::StageDispatch, MTL::StageDispatch, MTL4::VisibilityOptionDevice);
        if (pass.Counters) compute->writeTimestamp(MTL4::TimestampGranularityPrecise, pass.Counters.get(), 6);
        compute->setComputePipelineState(pass.GeometryComposite->State.get());
        compute->setArgumentTable(pass.GeometryArguments.get());
        compute->dispatchThreads({frame->Width,frame->Height,1}, {32,4,1});
        if (pass.Counters) compute->writeTimestamp(MTL4::TimestampGranularityPrecise, pass.Counters.get(), 7);
    }
    // Debug-only correlated current color/identity/depth. Picking always
    // follows the exact center producer during normal reconstruction.
    const auto& copySource = pass.Constants.Options.y == 7 ? frame->TemporalSource : frame->MotionSource;
    for(unsigned i=1;i<3;++i)compute->copyFromTexture(copySource->Attachments->Targets[i].get(),frame->Attachments->Targets[i].get());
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
