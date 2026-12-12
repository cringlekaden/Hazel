#pragma once

#include "RawForwardQualification.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <stdexcept>

// Draw the existing forward and motion writers at the same raster position.
// Independently intersect the visible front plane and project it with the
// previous rigid model and unjittered view. Readback rows are bottom-up.
inline void SampleMotionQualification(const std::filesystem::path& output,
    const std::function<Hazel::Ref<const Hazel::FramebufferReadback>(const Hazel::Ref<Hazel::Framebuffer>&)>& capture)
{
    using namespace Hazel;
    constexpr unsigned width=321, height=183;
    constexpr int owner=-2000000003;
    const auto project=Project::LoadCandidate(std::filesystem::absolute(
        "examples/RenderingReference/RenderingReference-Direct-PerspectivePBR.hproj"));
    auto assets=CreateRef<ProjectAssets>(project->GetAssetRoot());
    auto mesh=assets->Mesh("Native/Direct_v1/UnitCube.hmesh");
    if(!mesh.Accepted)throw std::runtime_error(mesh.Error);
    auto material=CreateRef<MaterialDefinition>();
    material->Model=MaterialModel::Unlit;
    material->BaseColor={.72f,.51f,.23f,1};
    material->Alpha=MaterialAlpha::Mask;
    material->AlphaCutoff=.5f;
    SceneSubmission frame;
    frame.Assets=assets;
    SubmittedMesh draw;
    draw.Identity=100;
    draw.Picking=owner;
    draw.Geometry=mesh.Accepted;
    draw.Materials={material};
    frame.Meshes={draw};

    const auto target=RawForwardQualification::Target(width,height);
    auto drawGeometry=[&](bool motion) {
        target->Bind();
        target->Clear(glm::vec4(0));
        target->ClearAttachment(1,-1);
        Renderer3D::Render(frame,!motion,false,motion);
        const auto image=capture(target);
        if(!image || !image->Completed || !image->Error.empty() ||
            image->Depth.size()!=width*height || image->Entity.size()!=width*height ||
            image->Color.size()!=width*height)
            throw std::runtime_error("Incomplete sample motion readback");
        return image;
    };
    std::ofstream csv(output/"sample-motion.csv");
    csv<<"projection,path,accepted_interiors,coverage_difference,depth_difference,max_previous_depth_error,"
        "motion_rms,max_motion_error,mean_x,mean_y,missing_validity\n";
    const glm::dvec2 extent(width,height);
    const auto bounds=mesh.Accepted->Geometry.Bounds;
    for(const bool orthographic : {false,true}) {
        const auto projection=orthographic?glm::ortho(-1.6f,1.6f,-.9f,.9f,.1f,20.f):
            glm::perspective(glm::radians(47.f),float(width)/height,.1f,20.f);
        const glm::vec3 eye={0,0,3};
        const auto vp=projection*glm::lookAt(eye,glm::vec3(0),glm::vec3(0,1,0));
        frame.Camera.Position=eye;
        frame.Camera.Orthographic=orthographic;
        frame.Camera.ToCamera={0,0,1};
        frame.PreviousViewProjection=vp;
        for(unsigned path=0;path<12;++path) {
            // Keep paths 0..5 as the frozen F1 control. All camera offsets are
            // previous-frame poses, composed independently of the jittered raster.
            frame.PreviousViewProjection = vp;
            glm::vec3 previousEye = eye;
            if (path == 6) previousEye.x += .125f;
            if (path == 7) previousEye.y -= .087f;
            if (path == 8) previousEye.z += .4f;
            if (path == 9) previousEye.z -= .3f;
            if (path == 10) previousEye.x += .001f;
            if (path >= 6) {
                auto direction = path == 11 ? glm::vec3(.07f,.04f,-1.f) : glm::vec3(0,0,-1);
                frame.PreviousViewProjection = projection * glm::lookAt(previousEye, previousEye+direction, glm::vec3(0,1,0));
            }
            const bool analytic = path < 3 || path >= 6;
            const bool masked=path==5;
            material->BaseColor.a=masked?.25f:1.f;
            glm::mat4 shift(1);
            shift[3][0]=2*.3125f/width;
            shift[3][1]=2*-.375f/height;
            frame.Camera.ViewProjection=shift*vp;
            auto& item=frame.Meshes.front();
            const auto scale=glm::scale(glm::mat4(1),glm::vec3(1.2f,.75f,.12f));
            item.SetWorld(scale);
            item.PreviousWorld=path==1?glm::translate(scale,{-.07f,.13f,0}):
                path==2?glm::rotate(glm::mat4(1),-.14f,glm::vec3(0,0,1))*scale:scale;
            if(path==3) {
                item.SetWorld(glm::translate(glm::mat4(1),{0,0,2.87f})*scale);
                item.PreviousWorld=item.World;
            }
            item.PreviousValid=path!=4;
            const auto color=drawGeometry(false);
            const auto motion=drawGeometry(true);
            frame.ReconstructionMotionJitterUV = glm::vec2(.3125f / width, -.375f / height);
            const auto displacement = drawGeometry(true);
            frame.ReconstructionMotionJitterUV.reset();
            const glm::dmat4 inverse=glm::inverse(glm::dmat4(frame.Camera.ViewProjection*item.World));
            const glm::dmat4 previous=glm::dmat4(frame.PreviousViewProjection)*glm::dmat4(item.PreviousWorld);
            const glm::dmat4 current=glm::dmat4(vp)*glm::dmat4(item.World);
            size_t interiors=0, differentID=0,differentDepth=0,missing=0;
            double squared=0,maxError=0,depthError=0;
            glm::dvec2 sum(0);
            for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
                const size_t index=size_t(y)*width+x;
                differentID+=color->Entity[index]!=motion->Entity[index];
                differentDepth+=color->Depth[index]!=motion->Depth[index];
                if(motion->Entity[index]!=owner)continue;
                const auto packed=glm::dvec4(motion->Color[index]);
                if((packed.w>.5)!=item.PreviousValid)++missing;
                if(!analytic)continue;
                const glm::dvec2 raster=(glm::dvec2(x,y)+.5)/extent*2.-1.;
                const auto nearH=inverse*glm::dvec4(raster,-1,1),farH=inverse*glm::dvec4(raster,1,1);
                const auto near=glm::dvec3(nearH)/nearH.w,far=glm::dvec3(farH)/farH.w;
                const auto local=near+(far-near)*((double(bounds.Max.z)-near.z)/(far.z-near.z));
                if(local.x<bounds.Min.x+.02 || local.x>bounds.Max.x-.02 ||
                    local.y<bounds.Min.y+.02 || local.y>bounds.Max.y-.02)
                    continue;
                const auto old=previous*glm::dvec4(local,1),now=current*glm::dvec4(local,1);
                const auto oldUV=glm::dvec2(old)/old.w*.5+.5,nowUV=glm::dvec2(now)/now.w*.5+.5;
                const auto encoded=(glm::dvec2(packed)-nowUV)*extent;
                const auto expected=(oldUV-nowUV)*extent;
                const auto delta = glm::dvec2(displacement->Color[index]) * extent;
                if (!std::isfinite(delta.x) || !std::isfinite(delta.y) ||
                    glm::length(delta - expected) > .01)
                    throw std::runtime_error("MetalFX current-to-previous surface displacement differs");
                const auto error=glm::length(encoded-expected);
                squared+=error*error;
                maxError=std::max(maxError,error);
                depthError=std::max(depthError,std::abs(packed.z-(old.z/old.w*.5+.5)));
                sum+=encoded;
                ++interiors;
            }
            const double divisor=double(std::max(size_t(1),interiors));
            const double rms=std::sqrt(squared/divisor);
            const auto mean=sum/divisor;
            csv<<(orthographic?"ortho":"perspective")<<','<<path<<','<<interiors<<','<<differentID<<','
                <<differentDepth<<','<<depthError<<','<<rms<<','<<maxError<<','<<mean.x<<','<<mean.y<<','<<missing<<'\n';
            if(differentID || differentDepth || missing || (analytic && (interiors<100 || rms>.1 || depthError>1e-5)) ||
                (masked && std::any_of(motion->Entity.begin(),motion->Entity.end(),[](int id){return id==owner;})))
                throw std::runtime_error("Sample motion and coverage diverged");
        }
    }
    if(!csv)throw std::runtime_error("Could not write sample motion results");
}
