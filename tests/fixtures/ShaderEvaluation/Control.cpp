// Offline only. Match MetalShaderCompiler's installed libraries and optimization.
#include <shaderc/shaderc.hpp>
#include <spirv-tools/libspirv.hpp>
#include <spirv_cross/spirv_msl.hpp>
#include <fstream>
#include <iostream>
#include <iterator>

int main(int argc,char** argv) try {
    if(argc!=4) return 2;
    std::string entry=argv[1];
    bool vs=entry=="drawVS", fs=entry=="drawFS";
    std::ifstream file("Surface.glsl");
    std::string source(std::istreambuf_iterator<char>{file},{});
    shaderc::CompileOptions options;
    options.SetTargetEnvironment(shaderc_target_env_vulkan,shaderc_env_version_vulkan_1_2);
    options.SetGenerateDebugInfo();
    options.SetOptimizationLevel(shaderc_optimization_level_performance);
    options.SetWarningsAsErrors();
    options.AddMacroDefinition(vs ? "VERT" : fs ? "FRAG" : "COMP");
    shaderc::Compiler compiler;
    auto result=compiler.CompileGlslToSpv(source,vs ? shaderc_vertex_shader : fs ? shaderc_fragment_shader :
                                         shaderc_compute_shader,"Surface.glsl",options);
    if(result.GetCompilationStatus()!=shaderc_compilation_status_success) throw std::runtime_error(result.GetErrorMessage());
    std::vector<uint32_t> words(result.cbegin(),result.cend());
    if(!spvtools::SpirvTools(SPV_ENV_VULKAN_1_2).Validate(words)) throw std::runtime_error("Invalid control SPIR-V");
    std::ofstream binary(argv[2],std::ios::binary);
    binary.write(reinterpret_cast<const char*>(words.data()),words.size()*4);
    spirv_cross::CompilerMSL cross(words);
    auto config=cross.get_msl_options();
    config.set_msl_version(3,0);
    config.argument_buffers=true;
    config.argument_buffers_tier=decltype(config.argument_buffers_tier)::Tier2;
    config.enable_decoration_binding=true;
    cross.add_discrete_descriptor_set(1);
    cross.set_msl_options(config);
    cross.rename_entry_point("main",entry,cross.get_execution_model());
    std::ofstream metal(argv[3]);
    metal<<cross.compile();
    return binary && metal ? 0 : 1;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<std::endl;
    return 1;
}
