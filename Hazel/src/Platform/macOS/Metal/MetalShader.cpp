#include "hzpch.h"
#include "MetalShader.h"
#include "MetalRendererAPI.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "MetalDevice.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Renderer/Drawing/MeshGeometry.h"
#include "Hazel/Renderer/Drawing/Renderer3DUniforms.h"
#include "Hazel/Renderer/Scene/DirectionalShadows.h"
#include "Hazel/Renderer/Scene/PointShadows.h"
#include "Hazel/Renderer/Scene/SpotShadows.h"
#include <spirv_cross/spirv_cross.hpp>
#include <dispatch/dispatch.h>
#include <algorithm>
#include <map>
#include <set>
#include <chrono>
#include <sstream>

namespace Hazel {
namespace {
void Check(bool value, const std::string& message) { if (!value) throw std::runtime_error(message); }
NS::String* Label(const std::string& text) { return NS::String::string(text.c_str(), NS::UTF8StringEncoding); }
std::string Error(NS::Error* error) { return error ? error->localizedDescription()->utf8String() : "no compiler diagnostic"; }
// The native ABI is independent of Vulkan's descriptor sets and matrix decorations.
void ValidateScene(const std::string& name, const std::string& stage, const std::map<uint32_t, MTL::BufferBinding*>& buffers,
                    std::ostringstream& output)
{
    using namespace Renderer3DUniforms;
    const bool motion = name == "MotionPBR";
    const bool forward = name == "ForwardPBR";
    const bool surface = forward || name == "TransmissionResolve";
    static_assert(MeshGeometry::VertexStride == 72 && sizeof(glm::mat4) == 64);
    static_assert(alignof(ViewData) == 16 && alignof(ObjectData) == 16 &&
                  alignof(MotionData) == 16 && alignof(MaterialData) == 16);
    auto block = [&](unsigned slot, size_t bytes, std::initializer_list<size_t> offsets) {
        const auto key = name + " " + stage + " buffer " + std::to_string(slot);
        Check(buffers.count(slot), key + " missing");
        auto* binding = buffers.at(slot);
        auto* type = binding->bufferStructType();
        Check(binding->access() == MTL::BindingAccessReadOnly && binding->bufferDataSize() == bytes &&
            binding->bufferAlignment() == (slot == 4 ? 4 : slot ? 16 : 8) && type && type->members()->count() == offsets.size(),
            key + " size/alignment/access or member count differs\n" + output.str());
        size_t index = 0;
        for (const auto offset : offsets)
        {
            auto* member = type->members()->object<MTL::StructMember>(index++);
            Check(member->offset() == offset, key + " expected member offset " + std::to_string(offset));
            const bool matrix = (slot == 2 && !offset) || (slot == 3 && offset < 128) || (slot == 5 && !offset);
            if (!slot || matrix || (slot == 4 && (offset == 80 || offset == 720 || offset == 848)))
            {
                // Slang can wrap an array in a single-member storage struct.
                while (auto* nested = member->structType())
                {
                    Check(nested->members()->count() == 1, key + " array wrapper differs");
                    member = nested->members()->object<MTL::StructMember>(0);
                    Check(member->offset() == 0, key + " array base differs");
                }
                const auto* array = member->arrayType();
                const auto scalar = offset == 848 ? MTL::DataTypeInt4 : slot ? MTL::DataTypeFloat4 : offset ? MTL::DataTypeSampler : MTL::DataTypeTexture;
                Check(array && array->arrayLength() == (matrix ? 4u : !slot ? CoveragePageSize : offset == 80 ? 34u : offset == 720 ? 4u : MaterialTextureCount) &&
                    (slot ? array->stride() == 16u : array->stride() == 0 && array->argumentIndexStride() == 1) && array->elementType() == scalar,
                    key + " array type, capacity or stride differs at offset " + std::to_string(offset) + "\n" + output.str());
                output << "  array offset=" << offset << " stride=" << array->stride() << " count=" << array->arrayLength()
                       << " type=" << scalar << '\n';
            }
            else Check(member->dataType() == (slot == 3 || slot == 6 || slot == 9 || offset == 832 ? MTL::DataTypeInt4 : MTL::DataTypeFloat4),
                       key + " member scalar type differs");
        }
    };
    if (stage == "vertex" || surface)
        block(2, sizeof(ViewData), {offsetof(ViewData, VP), offsetof(ViewData, Eye), offsetof(ViewData, ToCamera),
                                    offsetof(ViewData, LightDirection), offsetof(ViewData, Incident)});
    if (stage == "fragment")
    {
        block(0, 16 * CoveragePageSize, {0, 8 * CoveragePageSize});
        block(surface ? 9 : 6, sizeof(DrawRow), {offsetof(DrawRow, Indices), offsetof(DrawRow, Slot),
            offsetof(DrawRow, Generation), offsetof(DrawRow, MaterialVersion), offsetof(DrawRow, First)});
        block(4, sizeof(SceneMaterial),
              {offsetof(MaterialData, Base), offsetof(MaterialData, Emissive), offsetof(MaterialData, Surface),
               offsetof(MaterialData, Options), offsetof(MaterialData, Dielectric), offsetof(MaterialData, Coordinates),
               offsetof(MaterialData, Specular), offsetof(MaterialData, Anisotropy), offsetof(MaterialData, Clearcoat),
               offsetof(MaterialData, DiffuseTransmission), offsetof(MaterialData, Sheen), offsetof(MaterialData, Iridescence),
               offsetof(SceneMaterial, OpticalUV), offsetof(SceneMaterial, Transmission), offsetof(SceneMaterial, Attenuation),
               offsetof(SceneMaterial, Emission), offsetof(SceneMaterial, Revision), offsetof(SceneMaterial, Roles)});
    }
    if (surface && stage == "fragment") {
        auto record = [&](unsigned slot, size_t bytes, std::initializer_list<size_t> offsets) {
            const auto* b = buffers.at(slot);
            const auto* members = b->bufferStructType()->members();
            Check(b->bufferDataSize() == bytes && b->bufferAlignment() == 16 &&
                  b->access() == MTL::BindingAccessReadOnly && members->count() == offsets.size(),
                  name + " bad surface block " + std::to_string(slot) + "\n" + output.str());
            size_t i = 0;
            for (size_t offset : offsets)
                Check(members->object<MTL::StructMember>(i++)->offset() == offset, name + " surface member offset");
        };
        record(10, 80, {0});
        if (forward) {
            record(1, sizeof(SpotShadowData), {0,256,320});
            record(5, sizeof(DirectionalShadowData), {0,256,272,288,304,320,336});
            record(6, sizeof(EnvironmentData), {0,64,80,96,224,240,256});
            record(7, sizeof(LocalLightData), {0,16,offsetof(LocalLightData, RectMeta),offsetof(LocalLightData, RectLights)});
            record(8, sizeof(PointShadowData), {0});
        } else record(6, sizeof(VolumeViewData), {0,16});
    }
    if (surface || motion || stage == "vertex") block(3, sizeof(InstanceRow),
        {offsetof(ObjectData, Model), offsetof(ObjectData, Normal), offsetof(ObjectData, Identity),
         offsetof(InstanceRow, Epoch), offsetof(InstanceRow, Instance), offsetof(InstanceRow, Geometry),
         offsetof(InstanceRow, Topology), offsetof(InstanceRow, Vertices), offsetof(InstanceRow, VertexOffset),
         offsetof(InstanceRow, VertexCount)});
    if (motion) block(5, sizeof(MotionData), {offsetof(MotionData, PreviousMVP), offsetof(MotionData, Valid)});
}
std::string ValidateReflection(MTL::RenderPipelineState* pipeline, const MetalShaderArtifact& artifact)
{
    auto* reflection = pipeline->reflection();
    Check(reflection != nullptr, "Native pipeline reflection missing");
    std::ostringstream output;
    const auto name = artifact.Name + (artifact.Name == "Renderer2D_Quad" ? "-" + std::to_string(artifact.TextureSlots) : "");
    for (const std::string stage : {"vertex", "fragment"})
    {
        const auto* bindings = stage == "vertex" ? reflection->vertexBindings() : reflection->fragmentBindings();
        Check(bindings != nullptr, "Native stage bindings missing");
        std::map<uint32_t, MTL::BufferBinding*> buffers;
        for (size_t i = 0; i < bindings->count(); ++i)
        {
            auto* binding = bindings->object<MTL::Binding>(i);
            output << stage << " name=" << binding->name()->utf8String() << " type=" << binding->type()
                << " index=" << binding->index() << " used=" << binding->isUsed();
            if (binding->type() == MTL::BindingTypeBuffer)
            {
                auto* buffer = static_cast<MTL::BufferBinding*>(binding);
                buffers.emplace(static_cast<uint32_t>(binding->index()), buffer);
                output << " bytes=" << buffer->bufferDataSize() << " alignment=" << buffer->bufferAlignment();
                if (auto* type = buffer->bufferStructType())
                    for (size_t j = 0; j < type->members()->count(); ++j)
                    {
                        auto* member = type->members()->object<MTL::StructMember>(j);
                        output << "\n  member=" << member->name()->utf8String() << " offset=" << member->offset();
                        if (auto* array = member->arrayType())
                            output << " count=" << array->arrayLength() << " stride=" << array->stride()
                                << " argument_id=" << member->argumentIndex() << " argument_stride=" << array->argumentIndexStride();
                    }
            }
            if (binding->type() == MTL::BindingTypeTexture)
            {
                auto* texture = static_cast<MTL::TextureBinding*>(binding);
                output << " count=" << texture->arrayLength() << " dimension=" << texture->textureType()
                    << " sample_type=" << texture->textureDataType();
            }
            output << '\n';
        }
        if (artifact.Direct())
        {
            const bool motion = name == "MotionPBR";
            const bool forward = name == "ForwardPBR" && stage == "fragment";
            const bool resolve = name == "TransmissionResolve" && stage == "fragment";
            const size_t count = forward ? 11 : resolve ? 7 : motion ? 5 : 3;
            Check(bindings->count() == count + (forward ? 19 : resolve ? 9 : 0) && buffers.size() == count,
                  name + " " + stage + " unexpected resource bindings\n" + output.str());
            if (motion && stage == "vertex")
                Check(buffers.count(17) && buffers.at(17)->bufferDataSize() == MeshGeometry::VertexStride,
                      "MotionPBR previous stream differs\n" + output.str());
            if (stage == "vertex")
                Check(buffers.count(16) && buffers.at(16)->bufferDataSize() == MeshGeometry::VertexStride,
                    name + " native mesh stride differs");
            if (forward || resolve) {
                using namespace Renderer3DUniforms::ForwardMetalBindings;
                std::set<unsigned> textures, samplers;
                for (size_t i = 0; i < bindings->count(); ++i) {
                    auto* binding = bindings->object<MTL::Binding>(i);
                    const auto slot = static_cast<unsigned>(binding->index());
                    if (binding->type() == MTL::BindingTypeSampler) samplers.insert(slot);
                    if (binding->type() != MTL::BindingTypeTexture) continue;
                    textures.insert(slot);
                    auto* image = static_cast<MTL::TextureBinding*>(binding);
                    const bool cube = resolve ? slot == 11 : slot == ProbeCosine0 || (slot < ScreenAO && slot != 7);
                    const auto scalar = resolve && slot == 9 ? MTL::DataTypeInt :
                                        forward && slot == LightTiles ? MTL::DataTypeUInt : MTL::DataTypeFloat;
                    Check(image->arrayLength() == 1 && image->textureDataType() == scalar &&
                          image->textureType() == (cube ? MTL::TextureTypeCube : MTL::TextureType2D),
                          name + " image type differs at " + std::to_string(slot));
                }
                if (forward) {
                    Check(textures == std::set<unsigned>{5,6,7,13,14,16,17,18,19,20,21,22} &&
                          samplers == std::set<unsigned>(EnvironmentSamplers.begin(),EnvironmentSamplers.end()),
                          "Forward environment or visibility bindings differ");
                } else Check(textures == std::set<unsigned>{1,2,3,4,6,7,9,11} && samplers == std::set<unsigned>{11},
                             "Optical input bindings differ");
            }
            ValidateScene(name, stage, buffers, output);
            continue;
        }
        spirv_cross::Compiler source(artifact.Stages[stage == "vertex" ? 0 : 1].Spirv);
        for (const auto& resource : source.get_shader_resources().uniform_buffers)
        {
            const auto index = source.get_decoration(resource.id, spv::DecorationBinding);
            if (!buffers.count(index))
                throw std::runtime_error(stage + " native uniform buffer binding missing: " +
                    source.get_name(resource.base_type_id) + " (" + std::to_string(index) + ")\n" + output.str());
            auto* native = buffers.at(index);
            const auto& type = source.get_type(resource.base_type_id);
            Check(native->bufferDataSize() == source.get_declared_struct_size(type), "Native/SPIR-V block size differs");
            auto* members = native->bufferStructType();
            Check(members != nullptr, "Native block member reflection missing");
            for (uint32_t j = 0; j < type.member_types.size(); ++j)
            {
                auto* member = members->memberByName(Label(source.get_member_name(resource.base_type_id, j)));
                Check(member && member->offset() == source.type_struct_member_offset(type, j), "Native/SPIR-V member offset differs");
            }
        }
        const auto resources = source.get_shader_resources();
        for (const auto& images : {resources.sampled_images, resources.separate_images})
            for (const auto& resource : images)
            {
                if (name == "Renderer2D_Quad-32" && stage == "fragment") continue;
                const auto index = source.get_decoration(resource.id, spv::DecorationBinding);
                const auto& type = source.get_type(resource.type_id);
                bool found = false, samplerFound = false;
                for (size_t i = 0; i < bindings->count(); ++i)
                {
                    auto* binding = bindings->object<MTL::Binding>(i);
                    if (binding->index() != index) continue;
                    if (binding->type() == MTL::BindingTypeSampler) samplerFound = true;
                    if (binding->type() != MTL::BindingTypeTexture) continue;
                    auto* texture = static_cast<MTL::TextureBinding*>(binding);
                    const auto count = type.array.empty() ? 1 : type.array[0];
                    Check(texture->arrayLength() == count, "Native texture array extent differs");
                    Check(texture->textureType() == (type.image.dim == spv::DimCube ? MTL::TextureTypeCube : MTL::TextureType2D), "Native texture dimension differs");
                    Check(texture->textureDataType() == (source.get_type(type.image.type).basetype == spirv_cross::SPIRType::Int ? MTL::DataTypeInt : source.get_type(type.image.type).basetype == spirv_cross::SPIRType::UInt ? MTL::DataTypeUInt : MTL::DataTypeFloat), "Native texture scalar type differs");
                    found = true;
                }
                Check(found, stage + " native texture binding missing: " + resource.name);
                // Integer texelFetch needs no sampler. Float sampled images use a paired sampler.
                if (source.get_type(type.image.type).basetype == spirv_cross::SPIRType::Float)
                    Check(samplerFound, "Native sampler binding missing");
            }
        if (name == "Renderer2D_Quad-32" && stage == "fragment")
        {
            Check(buffers.count(0) != 0, "Tier2 argument buffer missing");
            auto* buffer = buffers.at(0);
            Check(buffer->bufferDataSize() == 512 && buffer->bufferAlignment() == 8, "Tier2 CPU descriptor-buffer ABI differs");
            auto* type = buffer->bufferStructType();
            Check(type != nullptr && type->members()->count() == 2, "Tier2 descriptor members differ");
            for (size_t i = 0; i < 2; ++i)
            {
                auto* member = type->members()->object<MTL::StructMember>(i);
                auto* array = member->arrayType();
                Check(array && array->arrayLength() == 32 && array->argumentIndexStride() == 1 &&
                    member->offset() == i * 256 && member->argumentIndex() == i * 32, "Tier2 texture/sampler array layout differs");
            }
        }
    }
    return output.str();
}
}
MetalShader::MetalShader(std::shared_ptr<MetalDevice> deviceOwner, const std::string& shaderName, uint32_t slots, bool drawableOutput, const RasterState* raster, bool reflectionSurface, bool opaqueCoverage, bool multisampleReflection, bool coverageRaster, bool clearcoat, bool anisotropy, bool diffuseTransmission, bool sheen, bool iridescence, unsigned samples, bool centerGuides, bool rectangles, const std::filesystem::path* privateRoot)
    : m_Device(std::move(deviceOwner))
{
    auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    MetalShaderArtifact::ValidateName(shaderName, slots);
    Check(bool(m_Device), "Metal device owner missing");
    const auto name = shaderName + (shaderName == "Renderer2D_Quad" ? "-" + std::to_string(slots) : "");
    try
    {
        if (privateRoot && (name!="ScreenReflections" || slots!=32 || multisampleReflection))
            throw std::logic_error("Unexpected background shader variant");
        const auto packaged = privateRoot ? *privateRoot/"shaders/metal/ScreenReflections.hzmetal" :
            Resources::Resolve("shaders/metal/" + name + ".hzmetal");
        const auto bytes = ReadMetalShaderFile(packaged);
        auto artifact = MetalShaderArtifact::Decode(bytes);
        Check(artifact.Name == shaderName && artifact.TextureSlots == slots, "Packaged shader/variant identity mismatch");
        const auto source = privateRoot ? *privateRoot/"shaders/ScreenReflections.glsl" :
            Resources::Resolve("shaders/" + shaderName + ".glsl");
        if (artifact.Direct())
            artifact.CheckModules(Resources::Resolve("shaders/Slang"));
        else if (std::filesystem::exists(source))
            Check(artifact.SourceIdentity == MetalShaderArtifact::SourceKey(shaderName, ReadMetalShaderFile(source), slots),
                "Packaged shader is stale; rebuild with scripts/macos/metal_shaders.py");
        m_Identity = MetalShaderArtifact::Digest(bytes);
        const auto cache = privateRoot ? std::filesystem::path{} : Resources::Get().UserData / "cache/shader/metal4" / (m_Identity + ".hzmetal");
        bool cacheValid = false;
        if (!privateRoot && std::filesystem::exists(cache))
        {
            try
            {
                const auto cached = ReadMetalShaderFile(cache);
                Check(MetalShaderArtifact::Digest(cached) == m_Identity, "Cache content identity mismatch");
                artifact = MetalShaderArtifact::Decode(cached);
                cacheValid = true;
            }
            catch (const std::exception& error) { HZ_CORE_WARN("Metal shader cache '{}' rejected: {}", cache.u8string(), error.what()); }
        }
        m_Artifact = std::move(artifact);
        auto* device = m_Device->NativeDevice();
        NS::Error* error = nullptr;
        auto compilerDescriptor = NS::TransferPtr(MTL4::CompilerDescriptor::alloc()->init());
        auto compiler = NS::TransferPtr(device->newCompiler(compilerDescriptor.get(), &error));
        Check(bool(compiler), "Native MTL4 compiler unavailable: " + Error(error));
        const char* vertexEntry = !m_Artifact.Direct() ? "main0" : shaderName == "DepthPBR" ? "depthVS" :
                                  shaderName == "AmbientPBR" ? "ambientVS" :
                                  shaderName == "MotionPBR" ? "motionVS" : "surfaceVS";
        const char* fragmentEntry = !m_Artifact.Direct() ? "main0" : shaderName == "DepthPBR" ? "depthFS" :
                                    shaderName == "AmbientPBR" ? "ambientFS" :
                                    shaderName == "MotionPBR" ? "motionFS" :
                                    shaderName == "ForwardPBR" ? "forwardFS" : "opticalFS";
        for (size_t i = 0; i < m_Libraries.size(); ++i)
        {
            const auto& data = m_Artifact.Stages[i].Library;
            auto bytesData = dispatch_data_create(data.data(), data.size(), nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
            Check(bytesData != nullptr, "Cannot allocate metallib data");
            m_Libraries[i] = NS::TransferPtr(device->newLibrary(bytesData, &error));
            dispatch_release(bytesData);
            Check(bool(m_Libraries[i]), std::string(i == 0 ? "Vertex" : "Fragment") + " metallib load: " + Error(error));
            if (m_Artifact.Direct())
            {
                const auto* functions = m_Libraries[i]->functionNames();
                const auto entry = i == 0 ? vertexEntry : fragmentEntry;
                Check(functions && functions->count() == 1 &&
                    functions->object<NS::String>(0)->isEqualToString(Label(entry)),
                    std::string("Missing pipeline entry ") + entry);
            }
        }
        auto vs = NS::TransferPtr(MTL4::LibraryFunctionDescriptor::alloc()->init());
        vs->setLibrary(m_Libraries[0].get()); vs->setName(Label(vertexEntry));
        auto fs = NS::TransferPtr(MTL4::LibraryFunctionDescriptor::alloc()->init());
        fs->setLibrary(m_Libraries[1].get()); fs->setName(Label(fragmentEntry));
        auto descriptor = NS::TransferPtr(MTL4::RenderPipelineDescriptor::alloc()->init());
        descriptor->setLabel(Label("Hazel Metal 4 " + name));
        descriptor->setVertexFunctionDescriptor(vs.get());
        descriptor->setFragmentFunctionDescriptor(fs.get());
        if (shaderName == "ForwardPBR")
        {
            const bool values[] = {!opaqueCoverage, clearcoat, anisotropy, diffuseTransmission,
                                   sheen, iridescence, centerGuides, rectangles};
            auto constants = NS::TransferPtr(MTL::FunctionConstantValues::alloc()->init());
            for (NS::UInteger i = 0; i < std::size(values); ++i)
                constants->setConstantValue(&values[i], MTL::DataTypeBool, i);
            auto specialized = NS::TransferPtr(MTL4::SpecializedFunctionDescriptor::alloc()->init());
            specialized->setFunctionDescriptor(fs.get());
            specialized->setConstantValues(constants.get());
            descriptor->setFragmentFunctionDescriptor(specialized.get());
        }
        Check(!multisampleReflection || shaderName == "ScreenReflections", "Multisample resolve requires ScreenReflections");
        m_RasterSamples = multisampleReflection ? 4 : samples;
        descriptor->setRasterSampleCount(m_RasterSamples);
        auto pipelineOptions = NS::TransferPtr(MTL4::PipelineOptions::alloc()->init());
        pipelineOptions->setShaderReflection(MTL4::ShaderReflectionBindingInfo | MTL4::ShaderReflectionBufferTypeInfo);
        descriptor->setOptions(pipelineOptions.get());
        Check(!drawableOutput || (shaderName == "DisplayOutput" || shaderName == "EntityOutline"), "Only DisplayOutput supports BGRA8 drawable format");
        Check(!coverageRaster || shaderName == "MotionPBR", "Coverage raster requires MotionPBR");
        if (shaderName == "AmbientPBR")
            descriptor->colorAttachments()->object(0)->setPixelFormat(MTL::PixelFormatRGB10A2Unorm);
        else if(shaderName!="DepthPBR" && !coverageRaster)descriptor->colorAttachments()->object(0)->setPixelFormat(drawableOutput ? MTL::PixelFormatBGRA8Unorm :
            (shaderName == "BloomFilter" || shaderName == "LensFlare") ? MTL::PixelFormatRGBA16Float : MTL::PixelFormatRGBA32Float);
        if (m_Artifact.Direct())
        {
            const bool forward = shaderName == "ForwardPBR";
            Check(forward ? (samples == 1 || ((samples == 2 || samples == 4) && !reflectionSurface)) :
                  (samples == 1 && !reflectionSurface), shaderName + " attachment/sample signature differs");
            if (samples == 1 && shaderName != "DepthPBR" && shaderName != "AmbientPBR")
                descriptor->colorAttachments()->object(1)->setPixelFormat(MTL::PixelFormatR32Sint);
        }
        else
        {
            spirv_cross::Compiler reflection(m_Artifact.Stages[1].Spirv);
            for (const auto& resource : reflection.get_shader_resources().stage_outputs)
                if (samples == 1 && reflection.get_decoration(resource.id, spv::DecorationLocation) == 1)
                {
                    const auto& type = reflection.get_type(resource.type_id);
                    if (shaderName == "DefocusGather") {
                        Check(type.basetype == spirv_cross::SPIRType::Float && type.vecsize == 4 && type.width == 32,
                            "Far defocus output must be RGBA32F");
                        descriptor->colorAttachments()->object(1)->setPixelFormat(MTL::PixelFormatRGBA32Float);
                    } else {
                        Check(type.basetype == spirv_cross::SPIRType::Int && type.vecsize == 1 && type.width == 32, "Picking output must be signed int32");
                        descriptor->colorAttachments()->object(1)->setPixelFormat(MTL::PixelFormatR32Sint);
                    }
                }
        }
        if (shaderName == "EnvironmentSky" && samples == 1)
        {
            descriptor->colorAttachments()->object(1)->setPixelFormat(MTL::PixelFormatR32Sint);
            descriptor->colorAttachments()->object(1)->setWriteMask(MTL::ColorWriteMaskNone);
        }
        if (reflectionSurface) {
            descriptor->colorAttachments()->object(2)->setPixelFormat(MTL::PixelFormatRGBA16Float);
            descriptor->colorAttachments()->object(3)->setPixelFormat(MTL::PixelFormatRGBA16Float);
            descriptor->colorAttachments()->object(4)->setPixelFormat(MTL::PixelFormatRGBA32Float);
            if (shaderName == "EnvironmentSky" && samples == 1)
                for (unsigned slot=2; slot<=4; ++slot)
                    descriptor->colorAttachments()->object(slot)->setWriteMask(MTL::ColorWriteMaskNone);
        }
        if (shaderName == "LensFlare") {
            auto* color = descriptor->colorAttachments()->object(0);
            color->setBlendingState(MTL4::BlendStateEnabled);
            color->setSourceRGBBlendFactor(MTL::BlendFactorOne);
            color->setDestinationRGBBlendFactor(MTL::BlendFactorOne);
        }
        if (raster && shaderName!="DepthPBR" && shaderName!="AmbientPBR")
        {
            auto* color = descriptor->colorAttachments()->object(0);
            color->setBlendingState(!coverageRaster && raster->Blend ? MTL4::BlendStateEnabled : MTL4::BlendStateDisabled);
            color->setSourceRGBBlendFactor(MTL::BlendFactorSourceAlpha);
            color->setDestinationRGBBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
            color->setSourceAlphaBlendFactor(MTL::BlendFactorOne);
            color->setDestinationAlphaBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
            const auto mask = [](glm::bvec4 value) {
                return MTL::ColorWriteMask((value.r ? MTL::ColorWriteMaskRed : 0) |
                    (value.g ? MTL::ColorWriteMaskGreen : 0) | (value.b ? MTL::ColorWriteMaskBlue : 0) |
                    (value.a ? MTL::ColorWriteMaskAlpha : 0));
            };
            color->setWriteMask(centerGuides ? MTL::ColorWriteMaskNone : mask(raster->ColorMask));
            descriptor->colorAttachments()->object(1)->setWriteMask(mask(raster->PickingMask));
        }
        auto vertices = NS::TransferPtr(MTL::VertexDescriptor::alloc()->init());
        const std::vector<MTL::VertexFormat> meshFormats{
            MTL::VertexFormatFloat3, MTL::VertexFormatFloat3, MTL::VertexFormatFloat4,
            MTL::VertexFormatFloat2, MTL::VertexFormatFloat4, MTL::VertexFormatFloat2};
        const std::map<std::string, std::vector<MTL::VertexFormat>> formats = {
            {"AmbientPBR", meshFormats}, {"DepthPBR", meshFormats}, {"MotionPBR", meshFormats}, {"ForwardPBR", meshFormats},
            {"TransmissionResolve", meshFormats},
            {"Renderer2D_Line", {MTL::VertexFormatFloat3, MTL::VertexFormatFloat4, MTL::VertexFormatFloat4, MTL::VertexFormatFloat4, MTL::VertexFormatInt, MTL::VertexFormatFloat4}},
            {"Renderer2D_Circle", {MTL::VertexFormatFloat3, MTL::VertexFormatFloat3, MTL::VertexFormatFloat4, MTL::VertexFormatFloat, MTL::VertexFormatFloat, MTL::VertexFormatInt, MTL::VertexFormatFloat4}},
            {"Renderer2D_Quad", {MTL::VertexFormatFloat3, MTL::VertexFormatFloat4, MTL::VertexFormatFloat2, MTL::VertexFormatFloat, MTL::VertexFormatFloat, MTL::VertexFormatInt, MTL::VertexFormatFloat4}},
            {"Renderer2D_Text", {MTL::VertexFormatFloat3, MTL::VertexFormatFloat4, MTL::VertexFormatFloat2, MTL::VertexFormatInt, MTL::VertexFormatFloat4}}};
        const auto expected = formats.find(m_Artifact.Name);
        const size_t attributeCount = expected == formats.end() ? 0 : expected->second.size();
        if (m_Artifact.Direct())
        {
            for (size_t location = 0; location < meshFormats.size(); ++location)
            {
                auto* attribute = vertices->attributes()->object(location);
                const bool previous = shaderName == "MotionPBR" && location == 1;
                attribute->setBufferIndex(previous ? 17 : 16);
                attribute->setOffset(previous ? 0 : m_Stride);
                attribute->setFormat(meshFormats[location]);
                m_Stride += 4 * (meshFormats[location] - MTL::VertexFormatFloat + 1);
            }
        }
        else
        {
            spirv_cross::Compiler inputs(m_Artifact.Stages[0].Spirv);
            std::map<uint32_t, spirv_cross::Resource> attributes;
            for (const auto& resource : inputs.get_shader_resources().stage_inputs)
                attributes.emplace(inputs.get_decoration(resource.id, spv::DecorationLocation), resource);
            Check(attributes.size() == attributeCount, "CPU vertex attribute count differs");
            for (const auto& [location, resource] : attributes)
            {
                const auto& type = inputs.get_type(resource.type_id);
                Check(location < 16 && type.columns == 1 && type.width == 32 && type.vecsize >= 1 && type.vecsize <= 4 && type.array.empty(), "Unqualified vertex attribute");
                const auto format = type.basetype == spirv_cross::SPIRType::Float ? MTL::VertexFormatFloat : MTL::VertexFormatInt;
                Check(type.basetype == spirv_cross::SPIRType::Float || type.basetype == spirv_cross::SPIRType::Int, "Unqualified vertex scalar type");
                auto* attribute = vertices->attributes()->object(location);
                attribute->setBufferIndex(16); attribute->setOffset(m_Stride);
                const auto nativeFormat = static_cast<MTL::VertexFormat>(format + type.vecsize - 1);
                Check(location < attributeCount && nativeFormat == expected->second[location], "CPU vertex attribute format/location differs");
                attribute->setFormat(nativeFormat);
                m_Stride += type.vecsize * 4;
            }
        }
        vertices->layouts()->object(16)->setStride(m_Stride);
        if (shaderName == "MotionPBR") vertices->layouts()->object(17)->setStride(m_Stride);
        const std::map<std::string, size_t> strides = {
            {"MotionPBR", MeshGeometry::VertexStride}, {"DepthPBR", MeshGeometry::VertexStride},
            {"AmbientPBR", MeshGeometry::VertexStride},
            {"ForwardPBR", MeshGeometry::VertexStride}, {"TransmissionResolve", MeshGeometry::VertexStride},
            {"Renderer2D_Line", 80},
            {"Renderer2D_Quad-16", 64}, {"Renderer2D_Quad-32", 64}, {"Renderer2D_Circle", 68}, {"Renderer2D_Text", 56}};
        Check(m_Stride == (strides.count(name) ? strides.at(name) : 0), "Reflected CPU vertex stream size differs");
        descriptor->setVertexDescriptor(vertices.get());
        const auto start = std::chrono::steady_clock::now();
        m_Pipeline = NS::TransferPtr(compiler->newRenderPipelineState(descriptor.get(), nullptr, &error));
        if (m_Artifact.Direct() && std::getenv("HAZEL_SHADER_TRACE"))
            HZ_CORE_INFO("Slang {} {} pipeline_us={}", name, m_Identity,
                std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count());
        Check(bool(m_Pipeline), "Native MTL4 pipeline " + name + ": " + Error(error));
        m_Reflection = ValidateReflection(m_Pipeline.get(), m_Artifact);
        if (!privateRoot && !cacheValid)
        {
            try { WriteMetalShaderFile(cache, bytes); }
            catch (const std::exception& error) { HZ_CORE_WARN("Metal shader cache '{}' unavailable: {}; using validated package", cache.u8string(), error.what()); }
        }
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error("Metal shader '" + name + "': " + error.what());
    }
}
namespace { [[noreturn]] void NoDrawing() { throw std::logic_error("Metal shader drawing/uniform commands require a separately qualified drawing backend"); } }
void MetalShader::Bind() const
{
    auto* backend = dynamic_cast<MetalRendererAPI*>(&RenderCommand::Backend());
    if (!backend || backend->Device() != m_Device) throw std::logic_error("Metal shader drawing requires its owning backend");
    backend->BindShader(m_Artifact.Name);
}
void MetalShader::Unbind() const {}
void MetalShader::SetInt(const std::string& name, int value)
{
    if (name != "u_Sky" || value != 5)
        throw std::invalid_argument("Metal loose uniform unavailable or sampler differs from reflected GLSL binding: " + name);
}
void MetalShader::SetIntArray(const std::string&, const int*, uint32_t) { NoDrawing(); }
void MetalShader::SetFloat(const std::string&, float) { NoDrawing(); }
void MetalShader::SetFloat2(const std::string&, const glm::vec2&) { NoDrawing(); }
void MetalShader::SetFloat3(const std::string&, const glm::vec3&) { NoDrawing(); }
void MetalShader::SetFloat4(const std::string&, const glm::vec4&) { NoDrawing(); }
void MetalShader::SetMat4(const std::string&, const glm::mat4&) { NoDrawing(); }
}
