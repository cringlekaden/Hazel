#include "hzpch.h"
#include "MetalShaderArtifact.h"
#include "Hazel/Renderer/Drawing/Renderer3DUniforms.h"
#include "Hazel/Renderer/Resources/Framebuffer.h"
#include "Hazel/Renderer/Scene/DepthOfField.h"
#include "Hazel/Renderer/Scene/CameraMotion.h"
#include "Hazel/Renderer/Scene/LensEffects.h"
#include "Hazel/Renderer/Scene/WorldPresentation.h"
#include "Hazel/Renderer/Scene/DirectionalShadows.h"
#include "Hazel/Renderer/Scene/SpotShadows.h"
#include "Hazel/Renderer/Scene/PointShadows.h"
#include <shaderc/shaderc.hpp>
#include <spirv-tools/libspirv.hpp>
#include <spirv_cross/spirv_msl.hpp>
#include <cstddef>
#include <set>
#include <sstream>

namespace Hazel {
namespace {
void Check(bool value, const std::string& message) { if (!value) throw std::runtime_error(message); }
void Replace(std::string& source, const std::string& before, const std::string& after)
{
    const auto position = source.find(before);
    Check(position != std::string::npos, "Missing qualified declaration: " + before);
    source.replace(position, before.size(), after);
}
struct Layout { size_t Size; std::vector<size_t> Offsets; };
Layout CPUContract(const std::string& name)
{
    using namespace Hazel::Renderer3DUniforms;
    if (name == "View") return {sizeof(ViewData), {offsetof(ViewData, VP), offsetof(ViewData, Eye), offsetof(ViewData, ToCamera), offsetof(ViewData, LightDirection), offsetof(ViewData, Incident)}};
    if (name == "Object") return {sizeof(ObjectData), {offsetof(ObjectData, Model), offsetof(ObjectData, Normal), offsetof(ObjectData, Identity)}};
    if (name == "Motion") return {sizeof(MotionData), {offsetof(MotionData, PreviousMVP), offsetof(MotionData, Valid)}};
    if (name == "Material" || name == "ForwardMaterial") {
        const size_t size = name == "ForwardMaterial" ? sizeof(MaterialData) :
            offsetof(MaterialData, Coordinates) + 2 * sizeof(glm::vec4);
        Layout layout{size, {offsetof(MaterialData, Base), offsetof(MaterialData, Emissive),
            offsetof(MaterialData, Surface), offsetof(MaterialData, Options),
            offsetof(MaterialData, Dielectric), offsetof(MaterialData, Coordinates)}};
        if (name == "ForwardMaterial")
        {
            layout.Offsets.push_back(offsetof(MaterialData, Specular));
            layout.Offsets.push_back(offsetof(MaterialData, Anisotropy));
            layout.Offsets.push_back(offsetof(MaterialData, Clearcoat));
            layout.Offsets.push_back(offsetof(MaterialData, DiffuseTransmission));
            layout.Offsets.push_back(offsetof(MaterialData, Sheen));
            layout.Offsets.push_back(offsetof(MaterialData, Iridescence));
        }
        return layout;
    }
    if (name == "Environment") return {sizeof(EnvironmentData), {offsetof(EnvironmentData, InverseVP), offsetof(EnvironmentData, RotationGain), offsetof(EnvironmentData, Options), offsetof(EnvironmentData, Probes)}};
    if (name == "Camera") return {sizeof(glm::mat4), {0}};
    if (name == "DirectionalShadows") return {sizeof(DirectionalShadowData), {offsetof(DirectionalShadowData,VP), offsetof(DirectionalShadowData,Splits),
        offsetof(DirectionalShadowData,Eye), offsetof(DirectionalShadowData,Forward), offsetof(DirectionalShadowData,Parameters),
        offsetof(DirectionalShadowData,Range), offsetof(DirectionalShadowData,TexelDepth)}};
    if (name == "PointShadows") return {sizeof(PointShadowData), {offsetof(PointShadowData, Parameters)}};
    if (name == "SpotShadows") return {sizeof(SpotShadowData), {offsetof(SpotShadowData, VP),
        offsetof(SpotShadowData, Tiles), offsetof(SpotShadowData, LightIndices)}};
    if (name == "LocalLights") return {sizeof(Renderer3DUniforms::LocalLightData), {0, 16}};
    if (name == "OpticalMaterial") return {sizeof(Renderer3DUniforms::OpticalMaterialData), {0, 16, 32, 48, 64, 80, 96, 112, 128, 144}};
    if (name == "VolumeView") return {sizeof(Renderer3DUniforms::VolumeViewData), {0, 16}};
    if (name == "Presentation") return {sizeof(WorldPresentationParameters), {0, 16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176}};
    if (name == "DefocusPrefilter") return {2 * sizeof(glm::vec4), {0, 16}};
    if (name == "LensFlare") return {sizeof(FlareParameters),
        {offsetof(FlareParameters, Ghost), offsetof(FlareParameters, Shape), offsetof(FlareParameters, Lens)}};
    if (name == "Bloom") return {3 * sizeof(glm::vec4), {0, 16, 32}};
    if (name == "ShutterFilter") return {sizeof(ShutterParameters),
        {offsetof(ShutterParameters, CurrentToPrevious), offsetof(ShutterParameters, SkyToPrevious),
         offsetof(ShutterParameters, Shutter), offsetof(ShutterParameters, Projection), offsetof(ShutterParameters, MovingIDMask)}};
    if (name == "DefocusGather") return {sizeof(DefocusParameters),
        {offsetof(DefocusParameters, Lens), offsetof(DefocusParameters, Gather), offsetof(DefocusParameters, Taps)}};
    if (name == "DefocusTiles") return {sizeof(glm::vec4), {0}};
    if (name == "Reflections") return {sizeof(ScreenReflectionResolve), {
        offsetof(ScreenReflectionResolve,Projection), offsetof(ScreenReflectionResolve,InverseProjection),
        offsetof(ScreenReflectionResolve,View), offsetof(ScreenReflectionResolve,Trace),
        offsetof(ScreenReflectionResolve,Camera), offsetof(ScreenReflectionResolve,ViewToPlanar),
        offsetof(ScreenReflectionResolve,FloorBounds), offsetof(ScreenReflectionResolve,Floor),
        offsetof(ScreenReflectionResolve,Options)}};
    if (name == "SpatialOutput") return {16, {0}};
    if (name == "Outline") return {48, {0, 4, 8, 16, 32}}; // Explicit declaration-only legacy adaptation.
    throw std::runtime_error("Unqualified CPU block: " + name);
}
void Reflect(spirv_cross::CompilerMSL& cross, std::ostream& output)
{
    const auto resources = cross.get_shader_resources();
    Check(resources.storage_buffers.empty() && resources.storage_images.empty() &&
        resources.push_constant_buffers.empty() &&
        resources.separate_samplers.empty() && resources.subpass_inputs.empty() &&
        resources.atomic_counters.empty() && resources.acceleration_structures.empty() &&
        resources.shader_record_buffers.empty(), "Unqualified resource class");
    std::set<uint32_t> buffers, textures;
    using namespace Renderer3DUniforms::ForwardMetalBindings;
    // Separate Metal buffer/texture/sampler namespaces. Preserve GLSL bindings;
    // vertex streams reserve buffer 16, outside the qualified UBO range 0..7.
    for (const auto& resource : resources.uniform_buffers)
    {
        const auto binding = cross.get_decoration(resource.id, spv::DecorationBinding);
        Check(cross.get_decoration(resource.id, spv::DecorationDescriptorSet) == 0 &&
            binding < 8 && buffers.insert(binding).second, "Invalid/colliding UBO binding");
        Check(cross.get_type(resource.type_id).array.empty(), "Uniform buffer arrays are outside the binding contract");
        const auto& type = cross.get_type(resource.base_type_id);
        const auto cpu = CPUContract(cross.get_name(resource.base_type_id));
        Check(cross.get_declared_struct_size(type) == cpu.Size && type.member_types.size() == cpu.Offsets.size(), "CPU/GPU uniform size/member count differs");
        output << "buffer " << resource.name << " binding=" << binding
            << " size=" << cross.get_declared_struct_size(type) << '\n';
        for (uint32_t i = 0; i < type.member_types.size(); ++i)
        {
            const auto& member = cross.get_type(type.member_types[i]);
            Check(cross.type_struct_member_offset(type, i) == cpu.Offsets[i], "CPU/GPU uniform member offset differs: " + cross.get_member_name(resource.base_type_id, i));
            if (member.columns > 1)
                Check(cross.type_struct_member_matrix_stride(type, i) == 16 && !cross.has_member_decoration(resource.base_type_id, i, spv::DecorationRowMajor), "Matrix stride/major order differs");
            output << "  " << cross.get_member_name(resource.base_type_id, i)
                << " offset=" << cross.type_struct_member_offset(type, i)
                << " size=" << cross.get_declared_struct_member_size(type, i);
            if (member.columns > 1)
                output << " matrix_stride=" << cross.type_struct_member_matrix_stride(type, i);
            if (!member.array.empty())
                output << " array_stride=" << cross.type_struct_member_array_stride(type, i);
            output << '\n';
        }
    }
    for (const auto& resource : resources.separate_images)
    {
        const auto binding = cross.get_decoration(resource.id, spv::DecorationBinding);
        const auto& type = cross.get_type(resource.type_id);
        Check(IsTexelLoad(resource.name, binding) && cross.get_decoration(resource.id, spv::DecorationDescriptorSet) == 0 &&
              !type.image.arrayed && type.image.dim == spv::Dim2D && type.array.empty() &&
              textures.insert(binding).second, "Unqualified samplerless image");
        output << "texel_load " << resource.name << " texture=" << binding << " sample_type="
               << cross.get_type(type.image.type).basetype << '\n';
    }
    for (const auto& resource : resources.sampled_images)
    {
        const auto binding = cross.get_decoration(resource.id, spv::DecorationBinding);
        const auto set = cross.get_decoration(resource.id, spv::DecorationDescriptorSet);
        const auto& type = cross.get_type(resource.type_id);
        Check(!type.image.arrayed && (type.image.dim == spv::Dim2D || type.image.dim == spv::DimCube), "Unqualified sampled-image dimension");
        const auto scalar = cross.get_type(type.image.type).basetype;
        Check(scalar == spirv_cross::SPIRType::Float || scalar == spirv_cross::SPIRType::Int || scalar == spirv_cross::SPIRType::UInt, "Unqualified image scalar type");
        uint32_t count = 1;
        for (size_t i = 0; i < type.array.size(); ++i)
        {
            Check(type.array_size_literal[i] && type.array[i] > 0 && type.array[i] <= 32 / count, "Unbounded sampled-image array");
            count *= type.array[i];
        }
        if (set == MaterialDescriptorSet)
        {
            Check(resource.name == "u_MaterialMaps" && binding == 0 &&
                count == ForwardMaterialTextureCount && type.image.dim == spv::Dim2D &&
                scalar == spirv_cross::SPIRType::Float, "Invalid forward material map table");
            output << "material_maps count=" << count << " buffer=" << MaterialDescriptorBuffer << '\n';
            continue;
        }
        Check(set == 0 && binding < 32 && count <= 32 - binding, "Texture table exceeds qualification bounds");
        for (uint32_t i = 0; i < count; ++i)
            Check(textures.insert(binding + i).second, "Colliding texture binding");
        output << "sampled_image " << resource.name << " texture=" << binding << " sampler="
            << (UsesFixedSampler(resource.name) ? "constexpr-linear-clamp" : std::to_string(binding))
            << " count=" << count << " dimension=" << type.image.dim
            << " arrayed=" << type.image.arrayed << " sample_type=" << cross.get_type(type.image.type).basetype << '\n';
    }
    for (const auto& pair : {std::make_pair("input", resources.stage_inputs),
                            std::make_pair("output", resources.stage_outputs)})
        for (const auto& resource : pair.second)
        {
            const auto& type = cross.get_type(resource.type_id);
            output << pair.first << ' ' << resource.name << " location="
                << cross.get_decoration(resource.id, spv::DecorationLocation)
                << " type=" << type.basetype << " width=" << type.width
                << " vectors=" << type.vecsize << " columns=" << type.columns << '\n';
        }
}
}
std::string ReflectMetalShader(const std::vector<uint32_t>& words)
{
    Check(spvtools::SpirvTools(SPV_ENV_VULKAN_1_2).Validate(words), "Invalid Vulkan 1.2 SPIR-V");
    spirv_cross::CompilerMSL cross(words);
    std::ostringstream output;
    Reflect(cross, output);
    return output.str();
}
MetalShaderArtifact CompileMetalShader(const std::string& name, const std::string& input, uint32_t slots)
{
    MetalShaderArtifact::ValidateName(name, slots);
    MetalShaderArtifact artifact;
    artifact.Name = name; artifact.TextureSlots = slots;
    artifact.SourceIdentity = MetalShaderArtifact::SourceKey(name, input, slots);
    shaderc::Compiler compiler;
    Check(compiler.IsValid(), "Metal shader producer: shaderc unavailable");
    for (const std::string stage : {"vertex", "fragment"})
    {
        try
        {
            const auto marker = input.find("#type " + stage);
            Check(marker != std::string::npos, "Stage missing");
            const auto eol = input.find('\n', marker);
            Check(eol != std::string::npos, "Stage marker has no source");
            Check(input.find("#type " + stage, eol) == std::string::npos, "Duplicate shader stage");
            const auto start = eol + 1;
            const auto end = input.find("#type", start);
            auto source = input.substr(start, end == std::string::npos ? end : end - start);
            if (name == "Renderer2D_Quad" && stage == "fragment")
                Replace(source, "#define HZ_MAX_TEXTURE_SLOTS 32", "#define HZ_MAX_TEXTURE_SLOTS " + std::to_string(slots));
            // Legacy GLSL loose uniforms cannot form Vulkan SPIR-V. Lift only
            // declarations to std140; the authoritative function body is untouched.
            if (name == "EntityOutline")
            {
                Replace(source, "#version 410 core", "#version 450 core");
                if (stage == "vertex")
                {
                    // Vulkan names the same zero-based non-indexed builtin VertexIndex.
                    while (source.find("gl_VertexID") != std::string::npos)
                        Replace(source, "gl_VertexID", "gl_VertexIndex");
                }
                if (stage == "fragment")
                {
                    Replace(source, "uniform isampler2D u_Entities;", "layout(binding=0) uniform isampler2D u_Entities;");
                    Replace(source, "uniform int u_Selected;\nuniform int u_Radius;\nuniform int u_FlipY;\nuniform vec4 u_EncodedColor;\nuniform vec4 u_OutputRect;",
                        "layout(std140,binding=7) uniform Outline { int u_Selected; int u_Radius; int u_FlipY; vec4 u_EncodedColor; vec4 u_OutputRect; };");
                }
            }
            shaderc::CompileOptions options;
            options.AddMacroDefinition("HZ_METAL", "1");
            options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_2);
            options.SetGenerateDebugInfo();
            options.SetOptimizationLevel(shaderc_optimization_level_performance);
            auto result = compiler.CompileGlslToSpv(source, stage == "vertex" ? shaderc_vertex_shader : shaderc_fragment_shader,
                (name + ".glsl").c_str(), options);
            Check(result.GetCompilationStatus() == shaderc_compilation_status_success, result.GetErrorMessage());
            Check(result.GetNumWarnings() == 0, result.GetErrorMessage());
            std::vector<uint32_t> words(result.cbegin(), result.cend());
            Check(spvtools::SpirvTools(SPV_ENV_VULKAN_1_2).Validate(words), "SPIR-V validation failed");
            spirv_cross::CompilerMSL cross(words);
            auto mslOptions = cross.get_msl_options();
            mslOptions.platform = spirv_cross::CompilerMSL::Options::macOS;
            mslOptions.set_msl_version(3, 0);
            mslOptions.enable_decoration_binding = false;
            using namespace Renderer3DUniforms::ForwardMetalBindings;
            const bool quadTable = name == "Renderer2D_Quad" && slots == 32 && stage == "fragment";
            const bool materialTable = name == "ForwardPBR" && stage == "fragment";
            mslOptions.argument_buffers = quadTable || materialTable;
            mslOptions.argument_buffers_tier = spirv_cross::CompilerMSL::Options::ArgumentBuffersTier::Tier2;
            cross.set_msl_options(mslOptions);
            if (materialTable)
            {
                cross.add_discrete_descriptor_set(0);
                spirv_cross::MSLResourceBinding mapping;
                mapping.stage = spv::ExecutionModelFragment;
                mapping.desc_set = MaterialDescriptorSet;
                mapping.binding = spirv_cross::kArgumentBufferBinding;
                mapping.msl_buffer = MaterialDescriptorBuffer;
                cross.add_msl_resource_binding(mapping);
            }
            auto common = cross.get_common_options();
            common.vertex.fixup_clipspace = true; // OpenGL [-w,w] -> Metal [0,w].
            // Offscreen attachments retain OpenGL lower-left rows. Final window output
            // samples those rows in reverse exactly once; intermediate passes preserve them.
            common.vertex.flip_vert_y = name != "DisplayOutput";
            cross.set_common_options(common);
            std::ostringstream reflection;
            Reflect(cross, reflection);
            if (quadTable) reflection << "tier2_argument_buffer fragment_buffer=0 textures_id=0 count=32 samplers_id=32 count=32\n";
            const auto reflected = cross.get_shader_resources();
            std::set<std::pair<uint32_t, uint32_t>> mapped;
            for (const auto& list : {reflected.uniform_buffers, reflected.sampled_images, reflected.separate_images})
                for (const auto& resource : list)
                {
                    const auto binding = cross.get_decoration(resource.id, spv::DecorationBinding);
                    const auto set = cross.get_decoration(resource.id, spv::DecorationDescriptorSet);
                    if (!mapped.emplace(set, binding).second) continue;
                    spirv_cross::MSLResourceBinding mapping;
                    mapping.stage = stage == "vertex" ? spv::ExecutionModelVertex : spv::ExecutionModelFragment;
                    mapping.desc_set = set;
                    mapping.binding = binding;
                    mapping.msl_buffer = binding;
                    mapping.msl_texture = binding;
                    mapping.msl_sampler = set == MaterialDescriptorSet ? ForwardMaterialTextureCount :
                        (quadTable ? 32 + binding : binding);
                    cross.add_msl_resource_binding(mapping);
                }
            for (const auto& resource : reflected.sampled_images)
            {
                if (!UsesFixedSampler(resource.name))
                {
                    const auto binding = cross.get_decoration(resource.id, spv::DecorationBinding);
                    Check(quadTable || cross.get_decoration(resource.id, spv::DecorationDescriptorSet) == MaterialDescriptorSet ||
                          binding < 16, "Metal dynamic sampler binding exceeds native range");
                    continue;
                }
                spirv_cross::MSLConstexprSampler sampler;
                sampler.min_filter = sampler.mag_filter = spirv_cross::MSL_SAMPLER_FILTER_LINEAR;
                cross.remap_constexpr_sampler(resource.id, sampler);
            }
            const auto msl = cross.compile();
            // Cross reports actual assigned indices after compile; fail on a mismatch.
            const auto resources = cross.get_shader_resources();
            for (const auto& resource : resources.uniform_buffers)
                Check(cross.get_automatic_msl_resource_binding(resource.id) == cross.get_decoration(resource.id, spv::DecorationBinding), "MSL buffer mapping differs");
            for (const auto& list : {resources.sampled_images, resources.separate_images})
                for (const auto& resource : list)
                {
                    const auto binding = cross.get_decoration(resource.id, spv::DecorationBinding);
                    Check(cross.get_automatic_msl_resource_binding(resource.id) == binding, "MSL texture mapping differs");
                    if (IsTexelLoad(resource.name, binding) || UsesFixedSampler(resource.name)) continue;
                    const auto set = cross.get_decoration(resource.id, spv::DecorationDescriptorSet);
                    const auto sampler = set == MaterialDescriptorSet ? ForwardMaterialTextureCount :
                        (quadTable ? 32 + binding : binding);
                    Check(cross.get_automatic_msl_resource_binding_secondary(resource.id) == sampler, "MSL sampler mapping differs");
                }
            auto& data = artifact.Stages[stage == "vertex" ? 0 : 1];
            data.Source = source; data.Spirv = std::move(words);
            data.MSL = msl; data.Reflection = reflection.str();
        }
        catch (const std::exception& error)
        {
            throw std::runtime_error("Metal shader " + name + " slots=" + std::to_string(slots) + " " + stage + ": " + error.what());
        }
    }
    artifact.Validate(false);
    return artifact;
}
}
