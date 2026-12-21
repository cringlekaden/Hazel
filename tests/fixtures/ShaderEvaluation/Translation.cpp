// Mac-only translation replay. Consume the two snapshots checked by Metal.h.
#include <vulkan/vulkan_raii.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace vr = vk::raii;
namespace fs = std::filesystem;
using Layout = vk::ImageLayout;
using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;
using Type = vk::DescriptorType;
using Usage = vk::ImageUsageFlagBits;
using Aspect = vk::ImageAspectFlagBits;
using Memory = vk::MemoryPropertyFlagBits;

static void Replay(const vr::PhysicalDevice& gpu,const fs::path& dir,const fs::path& file,bool edit) {
    auto props=gpu.getProperties2<vk::PhysicalDeviceProperties2,vk::PhysicalDeviceDriverProperties>();
    auto limits=gpu.getProperties().limits;
    auto all=gpu.getFeatures2<vk::PhysicalDeviceFeatures2,vk::PhysicalDeviceVulkan12Features>();
    auto& f=all.get<vk::PhysicalDeviceVulkan12Features>();
    std::cout<<props.get<vk::PhysicalDeviceDriverProperties>().driverName.data()<<" "<<dir.filename()
             <<" edit="<<edit<<" sampledNonUniform="<<f.shaderSampledImageArrayNonUniformIndexing
             <<" runtime="<<f.runtimeDescriptorArray<<" variable="<<f.descriptorBindingVariableDescriptorCount
             <<" partial="<<f.descriptorBindingPartiallyBound<<" update="<<f.descriptorBindingSampledImageUpdateAfterBind
             <<" stageImages="<<limits.maxPerStageDescriptorSampledImages<<" samplers="<<limits.maxPerStageDescriptorSamplers<<std::endl;
    if(!f.shaderSampledImageArrayNonUniformIndexing) throw std::runtime_error("Missing sampled nonuniform indexing");
    float priority=1;
    vk::DeviceQueueCreateInfo queueInfo({},0,1,&priority);
    vk::PhysicalDeviceVulkan11Features f11;
    f11.setShaderDrawParameters(dir.filename()=="slang");
    vk::PhysicalDeviceVulkan12Features f12;
    f12.setShaderSampledImageArrayNonUniformIndexing(true).setPNext(&f11);
    vk::PhysicalDeviceVulkan13Features f13;
    f13.setSynchronization2(true).setDynamicRendering(true).setPNext(&f12);
    vk::DeviceCreateInfo info({},queueInfo);
    info.setPNext(&f13);
    const char* subset="VK_KHR_portability_subset";
    for(auto& e:gpu.enumerateDeviceExtensionProperties())
        if(!std::strcmp(e.extensionName,subset)) info.setPEnabledExtensionNames(subset);
    vr::Device device(gpu,info);
    vr::Queue queue(device,0,0);
    auto allocate=[&](vk::MemoryRequirements req,vk::MemoryPropertyFlags flags) {
        auto mem=gpu.getMemoryProperties();
        for(unsigned i=0;i<mem.memoryTypeCount;++i)
            if((req.memoryTypeBits&(1u<<i)) && (mem.memoryTypes[i].propertyFlags&flags)==flags)
                return vr::DeviceMemory(device,vk::MemoryAllocateInfo(req.size,i));
        throw std::runtime_error("Missing memory type");
    };
    vr::DeviceMemory memory(nullptr);
    vr::Buffer buffer(device,vk::BufferCreateInfo({},16384,vk::BufferUsageFlagBits::eStorageBuffer|vk::BufferUsageFlagBits::eTransferSrc));
    memory=allocate(buffer.getMemoryRequirements(),Memory::eHostVisible|Memory::eHostCoherent);
    buffer.bindMemory(*memory,0);
    auto* bytes=static_cast<char*>(memory.mapMemory(0,16384));
    struct Mapping { vr::DeviceMemory& m; ~Mapping(){m.unmapMemory();} } mapped{memory};
    std::ifstream input(file,std::ios::binary);
    input.read(bytes,288+2048);
    float expected[384*4];
    input.read(reinterpret_cast<char*>(expected),sizeof(expected));
    if(!input) throw std::runtime_error("Truncated Hazel replay");
    std::vector<vr::DeviceMemory> storage;
    std::vector<vr::Image> images;
    std::vector<vr::ImageView> views;
    const vk::Format formats[]={vk::Format::eR32G32B32A32Sfloat,vk::Format::eR32Sint};
    for(unsigned i=0;i<4;++i) {
        auto fmt=i<2 ? vk::Format::eR8G8B8A8Srgb : formats[i-2];
        auto usage=Usage::eSampled | (i<2 ? Usage::eTransferSrc|Usage::eTransferDst : vk::ImageUsageFlags(Usage::eColorAttachment));
        images.emplace_back(device,vk::ImageCreateInfo({},vk::ImageType::e2D,fmt,{16,i<2?16u:8u,1},i<2?2:1,1,
                            vk::SampleCountFlagBits::e1,vk::ImageTiling::eOptimal,usage));
        storage.push_back(allocate(images.back().getMemoryRequirements(),Memory::eDeviceLocal));
        images.back().bindMemory(*storage.back(),0);
        views.emplace_back(device,vk::ImageViewCreateInfo({},*images.back(),vk::ImageViewType::e2D,fmt,{},
                           {Aspect::eColor,0,i<2?2u:1u,0,1}));
    }
    vk::SamplerCreateInfo samp;
    samp.setMaxLod(1);
    vr::Sampler repeat(device,samp);
    samp.setAddressModeU(edit ? vk::SamplerAddressMode::eMirroredRepeat : vk::SamplerAddressMode::eClampToEdge);
    vr::Sampler other(device,samp);
    auto stages=vk::ShaderStageFlagBits::eFragment|vk::ShaderStageFlagBits::eCompute;
    const vk::DescriptorSetLayoutBinding maps[]={{0,Type::eSampledImage,2,stages},{2,Type::eSampler,2,stages}};
    const auto cs=vk::ShaderStageFlagBits::eCompute;
    const vk::DescriptorSetLayoutBinding data[]={{1,Type::eStorageBuffer,1,stages|vk::ShaderStageFlagBits::eVertex},
        {2,Type::eStorageBuffer,1,cs},{4,Type::eSampledImage,1,cs},{5,Type::eSampledImage,1,cs}};
    vr::DescriptorSetLayout a(device,vk::DescriptorSetLayoutCreateInfo({},maps)),b(device,vk::DescriptorSetLayoutCreateInfo({},data));
    const vk::DescriptorSetLayout layouts[]={*a,*b};
    vr::PipelineLayout layout(device,vk::PipelineLayoutCreateInfo({},layouts));
    const vk::DescriptorPoolSize sizes[]={{Type::eStorageBuffer,2},{Type::eSampledImage,4},{Type::eSampler,2}};
    vr::DescriptorPool pool(device,vk::DescriptorPoolCreateInfo(vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,2,sizes));
    vr::DescriptorSets sets(device,vk::DescriptorSetAllocateInfo(*pool,layouts));
    const vk::DescriptorSet bound[]={*sets[0],*sets[1]};
    const auto read=Layout::eShaderReadOnlyOptimal;
    vk::DescriptorImageInfo textures[4];
    for(int i=0;i<4;++i) textures[i]={{},*views[i],read};
    const vk::DescriptorImageInfo samplers[]={{*other},{*repeat}};
    const vk::DescriptorBufferInfo buffers[]={{*buffer,0,288},{*buffer,4096,sizeof(expected)}};
    const vk::WriteDescriptorSet writes[]={{bound[0],0,0,2,Type::eSampledImage,textures},{bound[0],2,0,2,Type::eSampler,samplers},
        {bound[1],1,0,1,Type::eStorageBuffer,nullptr,buffers},{bound[1],2,0,1,Type::eStorageBuffer,nullptr,buffers+1},
        {bound[1],4,0,1,Type::eSampledImage,textures+2},{bound[1],5,0,1,Type::eSampledImage,textures+3}};
    device.updateDescriptorSets(writes,{});
    std::vector<vr::ShaderModule> modules;
    auto shader=[&](const char* name,vk::ShaderStageFlagBits stage) {
        auto path=dir/(std::string(name)+".spv");
        std::vector<uint32_t> words(fs::file_size(path)/4);
        std::ifstream(path,std::ios::binary).read(reinterpret_cast<char*>(words.data()),words.size()*4);
        modules.emplace_back(device,vk::ShaderModuleCreateInfo({},words));
        return vk::PipelineShaderStageCreateInfo({},stage,*modules.back(),dir.filename()=="dxc"?name:"main");
    };
    const vk::PipelineShaderStageCreateInfo graphics[]={shader("drawVS",vk::ShaderStageFlagBits::eVertex),
                                                       shader("drawFS",vk::ShaderStageFlagBits::eFragment)};
    vr::Pipeline compute(device,nullptr,vk::ComputePipelineCreateInfo({},shader("consumeCS",cs),*layout));
    vk::PipelineRenderingCreateInfo rendering(0,formats);
    vk::PipelineVertexInputStateCreateInfo vi;
    vk::PipelineInputAssemblyStateCreateInfo ia({},vk::PrimitiveTopology::eTriangleList);
    vk::Viewport viewport(0,8,16,-8,0,1);
    vk::Rect2D rect({0,0},{16,8});
    vk::PipelineViewportStateCreateInfo vp({},viewport,rect);
    vk::PipelineRasterizationStateCreateInfo raster;
    raster.setLineWidth(1);
    vk::PipelineMultisampleStateCreateInfo ms;
    vk::PipelineColorBlendAttachmentState blend[2];
    for(auto& state:blend) state.setColorWriteMask(vk::ColorComponentFlags(15));
    vk::PipelineColorBlendStateCreateInfo cb({},false,vk::LogicOp::eCopy,blend);
    vk::GraphicsPipelineCreateInfo config({},graphics,&vi,&ia,nullptr,&vp,&raster,&ms,nullptr,&cb,nullptr,*layout);
    config.setPNext(&rendering);
    vr::Pipeline draw(device,nullptr,config);
    vr::CommandPool commands(device,vk::CommandPoolCreateInfo({},0));
    vr::CommandBuffers cmds(device,vk::CommandBufferAllocateInfo(*commands,vk::CommandBufferLevel::ePrimary,1));
    auto& cmd=cmds.front();
    cmd.begin({});
    auto transition=[&](unsigned i,unsigned level,Layout from,Layout to) {
        vk::ImageMemoryBarrier2 edge(Stage::eAllCommands,Access::eMemoryWrite,Stage::eAllCommands,
            Access::eMemoryRead|Access::eMemoryWrite,from,to,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,
            *images[i],{Aspect::eColor,level,1,0,1});
        cmd.pipelineBarrier2(vk::DependencyInfo({}, {}, {},edge));
    };
    constexpr auto dst=Layout::eTransferDstOptimal,src=Layout::eTransferSrcOptimal,rt=Layout::eColorAttachmentOptimal;
    vk::RenderingAttachmentInfo targets[2];
    for(int i=0;i<2;++i) {
        transition(i,0,Layout::eUndefined,dst);
        transition(i,1,Layout::eUndefined,dst);
        cmd.copyBufferToImage(*buffer,*images[i],dst,vk::BufferImageCopy(288+i*1024,0,0,{Aspect::eColor,0,0,1},{},{16,16,1}));
        transition(i,0,dst,src);
        vk::ImageBlit region;
        region.srcSubresource={Aspect::eColor,0,0,1};
        region.dstSubresource={Aspect::eColor,1,0,1};
        region.srcOffsets[1]=vk::Offset3D(16,16,1);
        region.dstOffsets[1]=vk::Offset3D(8,8,1);
        cmd.blitImage(*images[i],src,*images[i],dst,region,vk::Filter::eLinear);
        transition(i,0,src,read);
        transition(i,1,dst,read);
        transition(i+2,0,Layout::eUndefined,rt);
        vk::ClearValue clear;
        clear.color.int32[0]=i?-1:0;
        targets[i].setImageView(*views[i+2]).setImageLayout(rt).setLoadOp(vk::AttachmentLoadOp::eClear)
            .setStoreOp(vk::AttachmentStoreOp::eStore).setClearValue(clear);
    }
    cmd.beginRendering(vk::RenderingInfo({},rect,1,0,targets));
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,*draw);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,*layout,0,bound,{});
    cmd.draw(6,1,0,0);
    cmd.endRendering();
    for(int i=2;i<4;++i) transition(i,0,rt,read);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute,*compute);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute,*layout,0,bound,{});
    cmd.dispatch(4,1,1);
    vk::MemoryBarrier2 host(Stage::eComputeShader,Access::eShaderStorageWrite,Stage::eHost,Access::eHostRead);
    cmd.pipelineBarrier2(vk::DependencyInfo({},host));
    cmd.end();
    vk::CommandBufferSubmitInfo submit(*cmd);
    queue.submit2(vk::SubmitInfo2({}, {},submit));
    queue.waitIdle();
    float worst=0;
    for(int n=0;n<384*4;++n) {
        auto ptr=bytes+4096+4*n;
        float actual;
        std::memcpy(&actual,ptr,4);
        if(n%12==4 ? std::memcmp(ptr,&expected[n],4)!=0 : !(std::abs(actual-expected[n])<=.004f))
            throw std::runtime_error("component "+std::to_string(n)+" expected "+std::to_string(expected[n])+
                                     " got "+std::to_string(actual));
        if(n%12!=4) worst=std::max(worst,std::abs(actual-expected[n]));
    }
    std::cout<<"PASS translated raster+compute pixels=128 max_delta="<<worst<<std::endl;
}

int main(int argc,char** argv) try {
    if(argc!=3) return 2;
    vr::Context context;
    vk::ApplicationInfo app("Hazel shader evaluation",1,nullptr,0,VK_API_VERSION_1_3);
    const char* ext="VK_KHR_portability_enumeration";
    vk::InstanceCreateInfo info(vk::InstanceCreateFlagBits::eEnumeratePortabilityKHR,&app);
    info.setPEnabledExtensionNames(ext);
    vr::Instance instance(context,info);
    auto devices=instance.enumeratePhysicalDevices();
    if(devices.empty()) return 2;
    for(auto& gpu:devices) for(bool edit:{false,true})
        Replay(gpu,argv[1],fs::path(argv[2])/(edit?"new.bin":"old.bin"),edit);
    return 0;
} catch(const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<std::endl;
    return 1;
}
