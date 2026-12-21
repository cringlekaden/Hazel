#pragma once
#include "Hazel/Renderer/Resources/EnvironmentResources.h"
static void IBLQualityRenderingChecks()
{
    const auto selected=FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT");
    Check(!selected.empty(),"IBL quality requires maintained Reference content");
    auto project=Project::LoadCandidate(selected);const auto root=project->GetAssetRoot();
    const auto metadata=YAML::Load(FileDocument::Read(root/"Reference/IBLQuality_v2/conditions.yaml"));
    Check(metadata["Version"].as<unsigned>()==2 && metadata["PreparationRecipe"].as<std::string>()==EnvironmentPreparationRecipe,"IBL quality conditions changed");
    for (const auto &entry : metadata["Files"])
    {
        const auto name = entry.first.as<std::string>();
        const auto expected = entry.second.as<std::string>();
        const auto actual = AssetHash(ReadAssetBytes(root / std::filesystem::u8path(name), LightingArtifactByteLimit));
        if (actual != expected)
            throw std::runtime_error("Frozen IBLQuality_v2 bytes changed: " + name +
                                     " expected " + expected + ", got " + actual);
    }
    RenderCommand::StateScope stateScope;
    auto captures=FileSystem::GetEnvironmentPath("HAZEL_IBL_QUALITY_CAPTURE");
    if(!captures.empty()){Check(captures.is_absolute(),"Quality capture requires an owned absolute output path");std::filesystem::create_directories(captures);}
    auto target=MakeNativeTestFramebuffer(1280,720);SceneRenderView view;
    for(auto name:{"Photo","TinyEmitter","Constant"})
    {
        const auto entry=metadata["Cases"][name];
        auto authored=project->LoadScene(std::filesystem::u8path(entry["Scene"].as<std::string>()));
        authored->OnViewportResize(1280,720);
        auto authoredState=SceneSerializer(authored).CaptureAuthoredState();
        auto cameraEntity=authored->GetEntityByUUID(1);const auto &camera=cameraEntity.GetComponent<CameraComponent>().Camera;
        auto world=authored->GetWorldTransform(cameraEntity);
        SceneCameraView cameraView{camera.GetProjection()*glm::inverse(world),glm::vec3(world[3]),glm::normalize(glm::vec3(world[2])),camera.GetProjectionType()==SceneCamera::ProjectionType::Orthographic};
        auto frame=SceneRenderer::Collect(*authored,cameraView);frame.Light.reset();
        frame.Presentation.Background={0,0,0,1}; // Same black surround for term/combined captures.
        // Only the controlled 18 spheres: labels/other world content cannot
        // contaminate a lighting-term or energy comparison.
        std::vector<SubmittedMesh> controlled;std::vector<int> metallicIDs;
        for(unsigned row=0;row<3;++row)for(unsigned col=0;col<6;++col)
        {
            int id=int(uint32_t(authored->GetEntityByUUID(10+row*6+col)));
            auto draw=std::find_if(frame.Meshes.begin(),frame.Meshes.end(),[&](auto &d){return d.Picking==id;});
            Check(draw!=frame.Meshes.end(),"Controlled IBL sphere was culled/missing");controlled.push_back(*draw);if(row==2)metallicIDs.push_back(id);
        }
        frame.Meshes=controlled;
        auto current=frame.Environment;
        for(bool baseline:{true,false})
        {
            if(baseline && std::string(name)=="TinyEmitter")continue; // CPU baseline is separately inventoried research data.
            frame.Environment=baseline?CreateRef<PreparedEnvironment>(ReadPreparedEnvironment(root,std::string("Reference/IBL_v1/")+(std::string(name)=="Photo"?"Photo":"Constant")+".henv")):current;
            for(unsigned step=0;step<4;++step)
            {
                frame.Presentation.Environment.Yaw=step*.08f;
                frame.Presentation.Environment.Background=false;
                std::vector<glm::vec4> diffuse,specular;
                for(auto mode:{SurfaceView::DiffuseIBL,SurfaceView::SpecularIBL,SurfaceView::Shaded})
                {
                    auto raster=RenderCommand::GetRasterState();raster.ClipEnabled=false;raster.DepthTest=raster.DepthWrite=true;raster.ColorMask=raster.PickingMask=glm::bvec4(true);RenderCommand::SetRasterState(raster);
                    target->Bind();target->Clear({0,0,0,1});
                    frame.Debug=mode;frame.LinearLightingInspection=mode!=SurfaceView::Shaded;
                    frame.CaptureRadiance=mode==SurfaceView::Shaded;
                    SceneRenderer::Render(frame,view,target,[]{},[]{});
                    const auto sample=FinishNativeTestFramebuffer(target);
                    const auto& pixels=sample->Color;
                    for(auto &p:pixels)Check(std::isfinite(p.r)&&std::isfinite(p.g)&&std::isfinite(p.b)&&std::min({p.r,p.g,p.b})>=0,"Nonfinite/negative IBL radiance");
                    const char *term=mode==SurfaceView::DiffuseIBL?"diffuse":mode==SurfaceView::SpecularIBL?"specular":"combined";
                    // Capture exactly the same camera/materials/EV for old/new.
                    const bool saveFrame=(std::string(name)=="Photo" && (step==0 || (!baseline && mode==SurfaceView::Shaded)))
                        || (!baseline && std::string(name)=="TinyEmitter" && (step==0 || (step==3 && mode==SurfaceView::Shaded)))
                        || (!baseline && std::string(name)=="Constant" && step==0 && mode==SurfaceView::Shaded);
                    if(!captures.empty() && saveFrame)
                        SaveNativeTestPPM(captures/(std::string(baseline?"v1-":"v2-")+name+"-"+term+"-yaw"+std::to_string(step)+".ppm"),*sample);
                    if(mode==SurfaceView::DiffuseIBL){
                        diffuse=pixels;
                        for(size_t i=0;i<sample->Entity.size();++i)
                            if(std::find(metallicIDs.begin(),metallicIDs.end(),sample->Entity[i])!=metallicIDs.end())
                                Check(glm::length(glm::vec3(diffuse[i]))<1e-6,"Fully metallic spheres have nonzero diffuse IBL");
                    }
                    else if(mode==SurfaceView::SpecularIBL)specular=pixels;
                    else {for(size_t i=0;i<pixels.size();++i)for(int c=0;c<3;++c)Check(std::abs(pixels[i][c]-diffuse[i][c]-specular[i][c])<1e-5f*std::max(1.f,pixels[i][c]),"Combined IBL differs from independently captured diffuse+specular");}
                }
            }
        }
        Check(SceneSerializer(authored).CaptureAuthoredState()==authoredState,"Quality inspection changed authored content");
    }
    std::cout<<"PASS: IBLQuality_v2 controlled metallic/roughness grid, zero metallic diffuse, separated FP32 terms/combined, yaw motion; same pipeline for retained v1 data\n";
}
