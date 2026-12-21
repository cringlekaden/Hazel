#include "MetalComputePipeline.h"
#include "MetalDevice.h"
#include "Hazel/Core/FileSystem.h"
#include <dispatch/dispatch.h>
#include <stdexcept>
namespace Hazel {
MetalComputePipeline::MetalComputePipeline(std::shared_ptr<MetalDevice> device, const std::filesystem::path& library, const std::string& entry) : MetalComputePipeline(device ? device->NativeDevice() : nullptr, library, entry) {
    m_Device=std::move(device);
}
MetalComputePipeline::MetalComputePipeline(MTL::Device* native, const std::filesystem::path& library, const std::string& entry) {
    if (!native || entry.empty()) throw std::invalid_argument("Compute pipeline requires a device and entry point");
    auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    ScopedBuffer contents(FileSystem::ReadFileBinary(library));
    if (!contents) {
        std::error_code error;
        const auto size = std::filesystem::file_size(library, error);
        const auto reason = error ? error.message() : size == 0 ? "empty file" : "read failed";
        throw std::invalid_argument("Cannot read " + library.generic_u8string() + " for " + entry + ": " + reason);
    }
    if (contents.Size() > 16 * 1024 * 1024)
        throw std::invalid_argument("Compute metallib exceeds 16 MiB: " + library.generic_u8string());
    auto bytes = dispatch_data_create(contents.Data(), contents.Size(), nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    NS::Error* error = nullptr;
    m_Library = NS::TransferPtr(native->newLibrary(bytes, &error));
    dispatch_release(bytes);
    if (!m_Library) throw std::runtime_error(error ? error->localizedDescription()->utf8String() : "Cannot load compute metallib");
    bool found = false;
    const auto* names = m_Library->functionNames();
    for (size_t i = 0; i < names->count(); ++i) if (entry == names->object<NS::String>(i)->utf8String()) found = true;
    if (!found) throw std::invalid_argument("Compute entry point is missing: " + entry);
    auto compilerDescriptor = NS::TransferPtr(MTL4::CompilerDescriptor::alloc()->init());
    auto compiler = NS::TransferPtr(native->newCompiler(compilerDescriptor.get(), &error));
    if (!compiler) throw std::runtime_error("Cannot create native Metal 4 compute compiler");
    auto function = NS::TransferPtr(MTL4::LibraryFunctionDescriptor::alloc()->init());
    function->setLibrary(m_Library.get()); function->setName(NS::String::string(entry.c_str(), NS::UTF8StringEncoding));
    auto descriptor = NS::TransferPtr(MTL4::ComputePipelineDescriptor::alloc()->init());
    auto options = NS::TransferPtr(MTL4::PipelineOptions::alloc()->init());
    options->setShaderReflection(MTL4::ShaderReflectionBindingInfo | MTL4::ShaderReflectionBufferTypeInfo);
    descriptor->setOptions(options.get());
    descriptor->setComputeFunctionDescriptor(function.get());
    m_Pipeline = NS::TransferPtr(compiler->newComputePipelineState(descriptor.get(), nullptr, &error));
    if (!m_Pipeline) throw std::runtime_error(error ? error->localizedDescription()->utf8String() : "Cannot compile native Metal 4 compute pipeline");
    const auto* reflection = m_Pipeline->reflection();
    if (!reflection || !reflection->bindings()) throw std::runtime_error("Compute reflection is unavailable");
    if (entry=="skinVertices") {
        unsigned mask=0;
        for (size_t i=0;i<reflection->bindings()->count();++i) {
            auto* b=reflection->bindings()->object<MTL::Binding>(i);
            if (!b->isUsed()) continue;
            if (b->index()>=4 || b->type()!=MTL::BindingTypeBuffer ||
                b->access()!=(b->index()==2 ? MTL::BindingAccessReadWrite : MTL::BindingAccessReadOnly))
                throw std::runtime_error("Skin vertex buffer ABI mismatch");
            mask|=1u<<b->index();
        }
        if (mask!=15 || m_Pipeline->maxTotalThreadsPerThreadgroup()<64)
            throw std::runtime_error("Incomplete skin vertex kernel");
        return;
    }
    if(entry=="temporalSun" || entry=="resolveSun" || entry=="resolveMirrorSun") {
        unsigned mask=0;
        for(size_t i=0;i<reflection->bindings()->count();++i) {
            auto* b=reflection->bindings()->object<MTL::Binding>(i);
            if(!b->isUsed()) continue;
            bool image=b->type()==MTL::BindingTypeTexture;
            auto slot=b->index();
            if((!image && b->type()!=MTL::BindingTypeBuffer) || slot>(image ? 2 : 3) ||
                b->access()!=((image ? slot==2 : slot==0 || slot==3) ? MTL::BindingAccessReadWrite : MTL::BindingAccessReadOnly))
                throw std::invalid_argument("Solar resource ABI mismatch");
            mask|=1u<<(slot+(image?4:0));
        }
        if(mask!=(entry=="temporalSun" ? 63u : 74u) || m_Pipeline->maxTotalThreadsPerThreadgroup()<64)
            throw std::invalid_argument("Solar kernel incomplete");
        return;
    }
    const bool path = entry=="integratePaths";
    const bool directional = entry=="inspectRays" && (library.stem()=="Directional256" || library.stem()=="Mirror256" || library.stem()=="SolarDirectional256" || library.stem()=="SolarMirror256");
    const bool guided=library.stem()=="PathTraceGuided256";
    if (entry=="inspectRays" || path) {
        const size_t reach = library.stem()=="RaySurface32" ? 32 : (library.stem()=="RaySurface256" || directional || path) ? 256 : 0;
        unsigned mask = 0;
        for (size_t i=0; i<reflection->bindings()->count(); ++i) {
            const auto* b = reflection->bindings()->object<MTL::Binding>(i);
            if (!b->isUsed()) continue;
            const auto slot = b->index();
            if (directional && b->type()==MTL::BindingTypeTexture) {
                auto* image=static_cast<const MTL::TextureBinding*>(b);
                if (slot>2 || image->textureType()!=MTL::TextureType2D || image->arrayLength()!=1 ||
                    image->textureDataType()!=MTL::DataTypeFloat ||
                    image->access()!=(slot==2 ? MTL::BindingAccessReadWrite : MTL::BindingAccessReadOnly))
                    throw std::runtime_error("Directional receiver or visibility binding differs from the offline ABI");
                mask |= 1u<<(10+slot);
                continue;
            }
            if (path && b->type()==MTL::BindingTypeTexture) {
                auto* image=static_cast<const MTL::TextureBinding*>(b);
                if (slot>(guided ? 7u : 0u) || image->textureType()!=MTL::TextureType2D ||
                    image->textureDataType()!=MTL::DataTypeFloat || image->access()!=MTL::BindingAccessReadWrite)
                    throw std::runtime_error("Path mean binding differs from the offline ABI");
                mask |= 1u<<(10+slot);
                continue;
            }
            if (slot > (guided ? 8u : path ? 9u : reach ? 6u : 3u) || b->type() != (slot == 3 ? MTL::BindingTypeInstanceAccelerationStructure : MTL::BindingTypeBuffer) ||
                (slot != 3 && b->access() != (slot == 2 || (path && slot == 9) || (!path && slot == 5) ? MTL::BindingAccessReadWrite : MTL::BindingAccessReadOnly)))
                throw std::runtime_error("Ray resource binding differs from the offline ABI");
            if (slot == 6) {
                auto* block = static_cast<const MTL::BufferBinding*>(b);
                auto* type = block->bufferStructType();
                if (!type || type->members()->count()!=4 || block->bufferDataSize() != ((guided ? 5 : 4)*reach+16)*8)
                    throw std::runtime_error("Ray descriptor layout mismatch");
                const size_t counts[]{reach,16,(guided ? 3 : 2)*reach,reach};
                size_t offset = 0;
                for (size_t j=0; j<4; ++j) {
                    auto* field = type->members()->object<MTL::StructMember>(j);
                    if (field->offset()!=offset) throw std::runtime_error("Ray descriptor offset mismatch");
                    while (auto* nested = field->structType()) {
                        if (nested->members()->count()!=1) throw std::runtime_error("Ray array wrapper mismatch");
                        field = nested->members()->object<MTL::StructMember>(0);
                    }
                    auto* array = field->arrayType();
                    if (!array || array->arrayLength()!=counts[j] || array->elementType()!=
                        (j==0 ? MTL::DataTypeTexture : j==1 ? MTL::DataTypeSampler : MTL::DataTypePointer))
                        throw std::runtime_error("Ray descriptor type or capacity mismatch");
                    offset += counts[j]*8;
                }
            }
            mask |= 1u << slot;
        }
        if (mask != (directional ? 0x1c7fu : guided ? 0x3fdffu : path ? 2047u : reach ? 127u : 15u) || m_Pipeline->maxTotalThreadsPerThreadgroup() < 32)
            throw std::runtime_error("Incomplete ray kernel");
        return;
    }
    if (entry=="cullLocalLights") {
        unsigned mask=0;
        for (size_t i=0;i<reflection->bindings()->count();++i) {
            auto* b=reflection->bindings()->object<MTL::Binding>(i);
            if (!b->isUsed()) continue;
            if(b->type()==MTL::BindingTypeBuffer && b->index()<3 && b->access()==MTL::BindingAccessReadOnly) {
                const size_t sizes[]={15376,128,32};
                if(static_cast<MTL::BufferBinding*>(b)->bufferDataSize()!=sizes[b->index()])
                    throw std::runtime_error("Local culling buffer ABI differs");
                mask|=1u<<b->index();
            } else if(b->type()==MTL::BindingTypeTexture && b->index()==0) {
                auto* t=static_cast<MTL::TextureBinding*>(b);
                if(t->textureType()!=MTL::TextureType2D || t->textureDataType()!=MTL::DataTypeUInt || t->access()!=MTL::BindingAccessWriteOnly)
                    throw std::runtime_error("Local culling tile texture ABI differs");
                mask|=8;
            } else throw std::runtime_error("Unexpected local culling resource");
        }
        if(mask!=15)throw std::runtime_error("Incomplete local culling reflection");
        return;
    }
    unsigned textures = 0, buffers = 0;
    for (size_t i = 0; i < reflection->bindings()->count(); ++i) {
        const auto* binding = reflection->bindings()->object<MTL::Binding>(i);
        if (!binding->isUsed()) continue;
        if (binding->type() == MTL::BindingTypeBuffer && binding->index() == 0 && binding->access() == MTL::BindingAccessReadOnly) {
            m_ParameterBytes = static_cast<const MTL::BufferBinding*>(binding)->bufferDataSize(); ++buffers;
        } else if (binding->type() == MTL::BindingTypeTexture) {
            const auto* texture = static_cast<const MTL::TextureBinding*>(binding);
            if (texture->index() > 1 || texture->textureType() != MTL::TextureType2D || texture->textureDataType() != MTL::DataTypeFloat || texture->arrayLength() != 1 ||
                texture->access() != (texture->index() == 0 ? MTL::BindingAccessReadOnly : MTL::BindingAccessWriteOnly))
                throw std::invalid_argument("Compute texture binding differs from the color-pass ABI");
            ++textures;
        } else throw std::invalid_argument("Compute resource binding differs from the color-pass ABI");
    }
    if (textures != 2 || buffers != 1 || !m_ParameterBytes || m_ParameterBytes > 256) throw std::invalid_argument("Compute reflection differs from the color-pass ABI");
    if (m_Pipeline->maxTotalThreadsPerThreadgroup() < 64) throw std::runtime_error("Compute pipeline cannot execute the 8x8 color-pass contract");
}
}
