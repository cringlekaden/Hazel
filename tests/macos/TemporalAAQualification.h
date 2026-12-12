#pragma once
#include "Renderer3DParity.h"
#include "Hazel/Renderer/Drawing/Renderer2D.h"
#include <chrono>
#include <iostream>
inline void TemporalAAQualification(const std::filesystem::path& output,
    const std::function<Hazel::Ref<const Hazel::FramebufferReadback>(const Hazel::Ref<Hazel::Framebuffer>&)>& capture)
{
    using namespace Hazel;
    const auto coverageProfile = FileSystem::GetEnvironmentPath("HAZEL_TEMPORAL_COVERAGE_EIGHTHS").string();
    const unsigned coverageEighths = coverageProfile.empty() ? 0u : unsigned(std::stoul(coverageProfile));
    const bool layeredCoverage = !FileSystem::GetEnvironmentPath("HAZEL_TEMPORAL_LAYERED").empty();
    const bool geometryCoverage = !FileSystem::GetEnvironmentPath("HAZEL_TEMPORAL_GEOMETRY").empty();
    const auto selected=FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT");
    const auto projectRoot=selected.empty()?std::filesystem::absolute("examples/RenderingReference"):selected.parent_path();
    auto project=Project::LoadCandidate(projectRoot/"RenderingReference-Direct-PerspectivePBR.hproj");
    auto assets=CreateRef<ProjectAssets>(project->GetAssetRoot());
    auto mesh=assets->Mesh("Native/Direct_v1/UnitCube.hmesh");if(!mesh.Accepted)throw std::runtime_error(mesh.Error);
    FramebufferSpecification spec;spec.Width=320;spec.Height=180;
    spec.Attachments={FramebufferTextureFormat::RGBA32F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::DEPTH32F};
    auto target=Framebuffer::Create(spec);
    SceneSubmission frame;frame.Assets=assets;frame.SceneIdentity=99;frame.Presentation.SceneReferred=true;
    frame.Presentation.Background={.02f,.02f,.02f,1};
    auto floorMaterial=CreateRef<MaterialDefinition>();floorMaterial->BaseColor={.45f,.45f,.45f,1};floorMaterial->Model=MaterialModel::Unlit;
    auto boxMaterial=CreateRef<MaterialDefinition>();boxMaterial->BaseColor={3,.1f,.01f,1};boxMaterial->Model=MaterialModel::Unlit;
    SubmittedMesh floor;floor.Geometry=mesh.Accepted;floor.Materials={floorMaterial};floor.Picking=-2000000003;floor.Identity=1;
    floor.SetWorld(glm::scale(glm::mat4(1),{10,10,.1f}));
    SubmittedMesh box=floor;box.Materials={boxMaterial};box.Picking=123456789;box.Identity=2;
    frame.Meshes={floor,box};
    SceneRenderView view,referenceView,independentView;
    std::function<void()> world2D=[]{ };
    auto render=[&](SceneRenderView& renderView,bool enabled) {
        renderView.TemporalCoverageEighths = coverageEighths;
        renderView.TemporalLayeredCoverage = layeredCoverage;
        renderView.TemporalGeometryCoverage = geometryCoverage;
        frame.Presentation.TemporalAA=enabled;
        target->Bind();target->Clear(frame.Presentation.Background);
        SceneRenderer::Render(frame,renderView,target,world2D,[]{});
        auto image=capture(target);
        if(!image||!image->Completed||!image->Error.empty())throw std::runtime_error("Temporal capture incomplete");
        for(auto c:image->Color)for(int i=0;i<4;++i)if(!std::isfinite(c[i]))throw std::runtime_error("Nonfinite temporal output");
        return image;
    };
    if (std::getenv("HAZEL_F32_SIGNALS")) {
        frame.Camera.Position={0,0,4};
        frame.Camera.ToCamera={0,0,1};
        frame.Camera.Orthographic=true;
        frame.Camera.ViewProjection=glm::ortho(-2.f,2.f,-1.125f,1.125f,.1f,20.f)*
            glm::lookAt(frame.Camera.Position,glm::vec3(0),glm::vec3(0,1,0));
        frame.Camera.Physical=PhysicalCamera{};
        frame.FrameSeconds=1.f/30;
        std::ofstream log(output/"temporal-signals.csv");
        log<<"frame,auto_exposure,source_r,reference_r,temporal_r,reference_g,temporal_g,reference_b,temporal_b,max_alpha_difference,reset\n";
        for (unsigned i=0;i<128;++i) {
            const bool alpha=i>=112;
            const float light=i<24 ? .02f : i<56 ? 16.f : i<96 ? 16.f*std::exp2(-float(i-56)/5.f) : .08f;
            frame.Presentation.Exposure.Mode=i<48 ? ExposureMode::ManualPhysical : ExposureMode::Automatic;
            frame.Presentation.Exposure.CompensationStops=i>=80 && i<96 ? 2.f : 0.f;
            frame.CameraDiscontinuity=i==96;
            frame.Presentation.Background={.05f,.12f,.2f,.35f};
            floorMaterial->BaseColor={light,light*.25f,light*.0625f,1};
            boxMaterial->Alpha=MaterialAlpha::Blend;
            boxMaterial->BaseColor={.1f,.8f,.2f,.4f};
            frame.Meshes[1].SetWorld(glm::translate(glm::mat4(1),{-1.4f+float(i)*.012f,0,.5f})*
                glm::scale(glm::mat4(1),{.3f,.8f,.1f}));
            if(alpha) {
                frame.Meshes.clear();
                world2D=[]{
                    Renderer2D::BeginScene(glm::mat4(1));
                    Renderer2D::DrawQuad(glm::scale(glm::mat4(1),{.8f,.8f,1}),{.2f,.5f,.1f,.4f},-1234);
                    Renderer2D::EndScene();
                };
            }
            target->SetReconstruction(ReconstructionMode::Basic);
            auto base=render(referenceView,false);
            target->SetReconstruction(ReconstructionMode::MetalFXTemporal);
            auto fx=render(view,false);
            if (!view.Temporal.MetalFX || base->Entity!=fx->Entity || base->Depth!=fx->Depth)
                throw std::runtime_error("Signal fixture lost MetalFX or stable surface correspondence");
            float maxAlpha=0;
            for(size_t n=0;n<fx->Color.size();++n) maxAlpha=std::max(maxAlpha,std::abs(fx->Color[n].a-base->Color[n].a));
            if(maxAlpha>1e-5f || (alpha && (std::abs(fx->Color.front().a-.35f)>1e-5f ||
                    std::abs(fx->Color[90*320+160].a-.61f)>1e-5f)))
                throw std::runtime_error("MetalFX fractional background or world overlay alpha changed");
            const auto a=base->Color[90*320+240],b=fx->Color[90*320+240];
            log<<i<<','<<(i>=48)<<','<<light<<','<<a.r<<','<<b.r<<','<<a.g<<','<<b.g<<','<<a.b<<','<<b.b<<','
               <<maxAlpha<<','<<view.Temporal.ResetHistory<<'\n';
            if(alpha) frame.Meshes={floor,box};
        }
        return;
    }
    auto save=[&](const std::string& name,const auto& result) {
        std::ofstream file(output/(name+".bin"),std::ios::binary);
        for(size_t i=0;i<result->Color.size();++i) {
            file.write(reinterpret_cast<const char*>(&result->Color[i]),16);
            file.write(reinterpret_cast<const char*>(&result->Entity[i]),4);
            file.write(reinterpret_cast<const char*>(&result->Depth[i]),4);
        }
    };
    std::ofstream velocityMetrics(output/"velocity.csv");velocityMetrics<<"projection,pixels,max_error_pixels,max_depth_error,max_velocity_pixels\n";
    for(bool orthographic:{false,true}) {
        SceneSubmission probe=frame;probe.Meshes={box};
        auto& draw=probe.Meshes[0];draw.SetWorld(glm::rotate(glm::translate(glm::mat4(1),{.2f,0,.2f}),.2f,glm::vec3(0,1,0)));
        draw.PreviousWorld=glm::rotate(glm::translate(glm::mat4(1),{-.1f,0,.3f}),-.1f,glm::vec3(0,1,0));draw.PreviousValid=true;
        probe.Camera.Orthographic=orthographic;probe.Camera.Position={.3f,.1f,4};
        auto projection=orthographic?glm::ortho(-2.f,2.f,-1.125f,1.125f,.1f,20.f):glm::perspective(glm::radians(45.f),320.f/180.f,.1f,20.f);
        probe.Camera.ViewProjection=projection*glm::lookAt(probe.Camera.Position,glm::vec3(0),glm::vec3(0,1,0));
        probe.PreviousViewProjection=projection*glm::lookAt(glm::vec3(0,0,4),glm::vec3(0),glm::vec3(0,1,0));
        target->Bind();target->Clear(glm::vec4(0));
        {RenderCommand::StateScope scope;auto state=RenderCommand::GetRasterState();state.ColorMask=state.PickingMask=glm::bvec4(true);RenderCommand::SetRasterState(state);
        Renderer3D::Render(probe,false,false,true);}
        auto image=capture(target);auto inverseVP=glm::inverse(probe.Camera.ViewProjection),inverseWorld=glm::inverse(draw.World);
        float maxError=0,maxDepth=0,maxVelocity=0;size_t count=0;
        for(unsigned y=0;y<180;++y)for(unsigned x=0;x<320;++x) {
            size_t p=size_t(y)*320+x;if(image->Entity[p]!=draw.Picking)continue;
            glm::vec2 uv=(glm::vec2(x,y)+.5f)/glm::vec2(320,180);
            auto world=inverseVP*glm::vec4(uv*2.f-1.f,image->Depth[p]*2-1,1);world/=world.w;
            auto previous=probe.PreviousViewProjection*draw.PreviousWorld*inverseWorld*world;
            auto expected=glm::vec3(previous)/previous.w*.5f+.5f;
            auto error=glm::abs(glm::vec2(image->Color[p])-glm::vec2(expected))*glm::vec2(320,180);
            maxError=std::max(maxError,std::max(error.x,error.y));maxDepth=std::max(maxDepth,std::abs(image->Color[p].z-expected.z));
            maxVelocity=std::max(maxVelocity,glm::length((uv-glm::vec2(expected))*glm::vec2(320,180)));++count;
            if(image->Color[p].w!=1)throw std::runtime_error("Rigid motion validity was lost");
        }
        if(count<100 || maxError>.01f || maxDepth>1e-5f || maxVelocity<1)throw std::runtime_error("Camera/object raster velocity differs from independent depth reprojection");
        velocityMetrics<<(orthographic?"ortho":"perspective")<<','<<count<<','<<maxError<<','<<maxDepth<<','<<maxVelocity<<'\n';
        save(orthographic?"velocity-ortho":"velocity-perspective",image);
    }
    std::ofstream metrics(output/"temporal.csv");metrics<<"projection,frame,resolve_ms,allocations,reuses,history_bytes,interior_error\n";
    for(bool ortho:{false,true}) {
        view.Reset();referenceView.Reset();
        frame.Camera.Orthographic=ortho;
        for(unsigned index=0;index<80;++index) {
            // Warmup/static, independent rigid motion, then camera motion, then
            // a cut and exposed floor. Actual scene matrices change every frame.
            float x=index<16?0:index<48?float(index-16)*.018f:index<64?.576f:0;
            float eyeX=index<48?0:index<64?float(index-48)*.012f:index<72?1.2f:0;
            frame.Camera.Position={eyeX,0,4};frame.Camera.ToCamera={0,0,1};
            auto projection=ortho?glm::ortho(-2.f,2.f,-1.125f,1.125f,.1f,20.f):glm::perspective(glm::radians(45.f),320.f/180.f,.1f,20.f);
            frame.Camera.ViewProjection=projection*glm::lookAt(frame.Camera.Position,glm::vec3(eyeX,0,0),glm::vec3(0,1,0));
            frame.Meshes[1].SetWorld(glm::scale(glm::rotate(glm::translate(glm::mat4(1),{x,0,.3f}),.12f,glm::vec3(0,0,1)),{.2f,.8f,.5f}));
            auto off=render(referenceView,false),on=render(view,true);
            double error=0;size_t interiors=0;
            for(unsigned y=2;y<178;++y)for(unsigned xPixel=2;xPixel<318;++xPixel) {
                size_t p=size_t(y)*320+xPixel;
                if(on->Entity[p]!=off->Entity[p]||on->Depth[p]!=off->Depth[p])throw std::runtime_error("TAA changed authoritative signed ID/depth");
                bool interior=true;for(int yy=-2;yy<=2;++yy)for(int xx=-2;xx<=2;++xx)
                    interior&=off->Entity[size_t(int(y)+yy)*320+unsigned(int(xPixel)+xx)]==off->Entity[p];
                if(interior) {error+=glm::length(glm::vec3(on->Color[p]-off->Color[p]));++interiors;}
            }
            error/=double(std::max<size_t>(interiors,1));
            if(error>.015)throw std::runtime_error("Temporal rigid-motion interior has persistent color trail");
            const auto& timing=*view.TemporalMetrics;
            if(!timing.Valid)throw std::runtime_error("Temporal GPU resolve timing missing");
            metrics<<(ortho?"ortho":"perspective")<<','<<index<<','<<timing.ResolveMilliseconds<<','<<timing.Allocations<<','<<timing.Reuses<<','<<timing.HistoryBytes<<','<<error<<'\n';
            if(index%4==0||index>=64)save(std::string(ortho?"ortho":"perspective")+"-"+std::to_string(index),on);
            if(index==15) {
                view.TemporalDebug=4;auto contribution=render(view,true);view.TemporalDebug=0;
                size_t accepted=0;for(auto color:contribution->Color)if(color.r>.25f)++accepted;
                if(accepted<1000)throw std::runtime_error("Temporal history was never accepted");
                save(std::string(ortho?"ortho":"perspective")+"-contribution",contribution);
            }
            if(index==32) {
                const auto phase=view.Temporal.Phase;auto isolated=render(independentView,true);
                if(independentView.Temporal.Phase!=1 || view.Temporal.Phase!=phase)throw std::runtime_error("Temporal view histories are shared");
                (void)isolated;
            }
        }
        auto off=render(referenceView,false),repeat=render(referenceView,false);
        if(off->Color!=repeat->Color||off->Entity!=repeat->Entity||off->Depth!=repeat->Depth)throw std::runtime_error("TAA disabled is nondeterministic");
        // A CPU-only cancelled frame must not become the next frame's history.
        frame.Presentation.TemporalAA=true;target->Bind();target->Clear(glm::vec4(0));
        SceneRenderer::Render(frame,view,target,[]{},[]{});target->Cancel();
        render(view,true);
        if(view.Temporal.Phase!=1)throw std::runtime_error("Cancelled temporal frame advanced history");
    }
    {
        // FP32 HDR is not limited by the compressed clipping coordinates.
        frame.Camera.Orthographic=false;frame.Camera.Position={0,0,4};
        frame.Camera.ViewProjection=glm::perspective(glm::radians(45.f),320.f/180.f,.1f,20.f)*glm::lookAt(frame.Camera.Position,glm::vec3(0),glm::vec3(0,1,0));
        frame.Presentation.Exposure.CompensationStops=-16;boxMaterial->BaseColor={1000000,200000,30000,1};
        frame.Meshes[1].SetWorld(glm::scale(glm::mat4(1),glm::vec3(1)));
        view.Reset();referenceView.Reset();
        auto off=render(referenceView,false);
        for(unsigned index=0;index<4;++index) {
            auto on=render(view,true);size_t p=90*320+160;
            if(glm::length(on->Color[p]-off->Color[p])>1e-3f)throw std::runtime_error("TAA clipping coordinates capped high HDR radiance");
        }
        boxMaterial->BaseColor={120000,24000,3600,1};
        for(unsigned index=0;index<3;++index)render(view,true);
        boxMaterial->BaseColor={100000,20000,3000,1};
        auto changedOff=render(referenceView,false),changedOn=render(view,true);
        if(glm::length(changedOn->Color[90*320+160]-changedOff->Color[90*320+160])>1e-3f)
            throw std::runtime_error("TAA clipping epsilon retained an obsolete high-HDR highlight");
        boxMaterial->BaseColor={3,.1f,.01f,1};frame.Presentation.Exposure.CompensationStops=0;
    }
    {
        auto demo=Project::LoadCandidate(projectRoot/"RenderingReference-XeGTAO.hproj");
        auto requests=demo->GetRendererRequests();requests.TextureSlots=RenderCommand::GetSettings().TextureSlots;demo->GetConfig().Rendering=requests;
        RuntimeSession session;session.Start(demo,demo->LoadScene(demo->GetConfig().StartScene));
        session.Resize(320,180);session.ResizeFramebuffer(320,180);
        auto& scene=*session.GetScene();auto camera=scene.GetEntityByUUID(1),occluder=scene.GetEntityByUUID(13);
        const auto originalCamera=camera.GetComponent<TransformComponent>(),originalObject=occluder.GetComponent<TransformComponent>();
        const int label=int(scene.GetEntityByUUID(71)),backing=int(scene.GetEntityByUUID(72));
        SceneRenderView temporalView,plainView;
        std::ofstream study(output/"ao-motion.csv");study<<"quality,frame,resolve_ms,history_bytes\n";
        auto draw=[&](SceneRenderView& renderView,bool enabled) {
            renderView.TemporalCoverageEighths = coverageEighths;
            renderView.TemporalLayeredCoverage = layeredCoverage;
            renderView.TemporalGeometryCoverage = geometryCoverage;
            scene.Presentation().TemporalAA=enabled;
            target->Bind();target->Clear(glm::vec4(0));scene.OnUpdateRuntime(Timestep(0),&renderView,target);
            if(!scene.RenderError().empty())throw std::runtime_error(scene.RenderError());
            return capture(target);
        };
        for(int quality=-1;quality<4;++quality) {
            temporalView.Reset();plainView.Reset();
            scene.Presentation().AmbientOcclusion.Enabled=quality>=0;
            if(quality>=0)scene.Presentation().AmbientOcclusion.Quality=unsigned(quality);
            for(unsigned index=0;index<64;++index) {
                auto currentCamera=originalCamera,currentObject=originalObject;
                currentCamera.Translation.x=index<16?0:float(index-16)*.007f;
                if(index>=32)currentObject.Translation.x+=.35f*std::sin(float(index-32)*.12f);
                scene.SetLocalTransform(camera,currentCamera);scene.SetLocalTransform(occluder,currentObject);
                auto plain=draw(plainView,false),resolved=draw(temporalView,true);
                if(plain->Entity!=resolved->Entity || plain->Depth!=resolved->Depth)throw std::runtime_error("Authored temporal AO changed signed IDs/depth");
                unsigned uiPixels=0;
                for(size_t p=0;p<plain->Color.size();++p) {
                    for(int component=0;component<4;++component)if(!std::isfinite(resolved->Color[p][component]))throw std::runtime_error("Nonfinite temporal AO study");
                    if(plain->Entity[p]==label || plain->Entity[p]==backing) {
                        ++uiPixels;if(plain->Color[p]!=resolved->Color[p])throw std::runtime_error("Temporal AA changed independent screen UI");
                    }
                }
                if(uiPixels<20)throw std::runtime_error("Temporal UI fixture has no coverage");
                study<<quality<<','<<index<<','<<temporalView.TemporalMetrics->ResolveMilliseconds<<','<<temporalView.TemporalMetrics->HistoryBytes<<'\n';
                if(index>=16 && index%4==0) {
                    auto name="study-q"+std::to_string(quality)+"-"+std::to_string(index);
                    save(name+"-off",plain);save(name+"-on",resolved);
                }
            }
        }
        session.Stop();temporalView.Reset();plainView.Reset();
    }
    {
        // Private generated qualification texture; never modify authored or frozen assets.
        auto textureRoot=output/"texture-assets";std::filesystem::create_directories(textureRoot);
        std::ofstream texture(textureRoot/"Fine.tga",std::ios::binary);
        unsigned char header[18]{};header[2]=2;header[12]=128;header[14]=64;header[16]=32;header[17]=8;
        texture.write(reinterpret_cast<const char*>(header),18);
        for(unsigned y=0;y<64;++y)for(unsigned x=0;x<128;++x) {
            unsigned char value=((x/2+y/2)%2)?144:112;
            unsigned char pixel[4]={value,value,value,static_cast<unsigned char>((x/8)%2?255:0)};
            texture.write(reinterpret_cast<const char*>(pixel),4);
        }
        texture.close();
        auto originalAssets=frame.Assets;frame.Assets=CreateRef<ProjectAssets>(textureRoot);
        auto detail=CreateRef<MaterialDefinition>();detail->Model=MaterialModel::Unlit;detail->Textures[0].Image="Fine.tga";
        detail->Textures[0].Min=detail->Textures[0].Mag=TextureFilter::Nearest;
        frame.Meshes.resize(1);frame.Meshes[0].Materials={detail};frame.Meshes[0].Identity=1;
        frame.Presentation.AmbientOcclusion.Enabled=false;frame.Camera.Orthographic=false;
        SceneRenderView detailView,plainView;
        for(unsigned kind=0;kind<3;++kind) {
            detailView.Reset();plainView.Reset();
            detail->Alpha=kind==1?MaterialAlpha::Mask:MaterialAlpha::Opaque;
            detail->Model=kind==2?MaterialModel::MetallicRoughness:MaterialModel::Unlit;
            detail->Metallic=kind==2?1.f:0.f;detail->Roughness=.06f;
            detail->Textures[0].Image=kind==2?"":"Fine.tga";
            frame.Environment=kind==2?CreateRef<PreparedEnvironment>(ReadPreparedEnvironment(project->GetAssetRoot(),"Reference/IBL_v1/Photo.henv")):nullptr;
            for(unsigned index=0;index<32;++index) {
                frame.Camera.Position={float(index)*.002f,0,4};frame.Camera.ToCamera={0,0,1};
                frame.Camera.ViewProjection=glm::perspective(glm::radians(45.f),320.f/180.f,.1f,20.f)*
                    glm::lookAt(frame.Camera.Position,frame.Camera.Position+glm::vec3(0,0,-1),glm::vec3(0,1,0));
                frame.Meshes[0].SetWorld(glm::scale(glm::rotate(glm::translate(glm::mat4(1),{.003f*std::sin(float(index)*.3f),0,0}),.1f,glm::vec3(0,0,1)),{3,1.5f,.1f}));
                auto off=render(plainView,false),on=render(detailView,true);
                if(off->Entity!=on->Entity || off->Depth!=on->Depth)throw std::runtime_error("Textured/masked/specular TAA changed authoritative IDs/depth");
                if(index%4==0) {auto name="detail-"+std::to_string(kind)+"-"+std::to_string(index);save(name+"-off",off);save(name+"-on",on);}
            }
            if(kind==0) {
                Ref<const FramebufferReadback> converged;
                for(unsigned settle=0;settle<48;++settle)converged=render(detailView,true);
                auto plain=render(plainView,false);
                auto largeSpec=spec;largeSpec.Width=1280;largeSpec.Height=720;
                auto large=Framebuffer::Create(largeSpec);SceneRenderView supersampleView;auto highFrame=frame;highFrame.Presentation.TemporalAA=false;
                large->Bind();large->Clear(frame.Presentation.Background);SceneRenderer::Render(highFrame,supersampleView,large,[]{},[]{});
                auto high=capture(large);auto reference=CreateRef<FramebufferReadback>();reference->Width=320;reference->Height=180;
                reference->Color.resize(320*180);reference->Entity=plain->Entity;reference->Depth=plain->Depth;
                for(unsigned y=0;y<180;++y)for(unsigned x=0;x<320;++x) {
                    glm::vec4 sum(0);for(unsigned yy=0;yy<4;++yy)for(unsigned xx=0;xx<4;++xx)sum+=high->Color[size_t(y*4+yy)*1280+x*4+xx];
                    reference->Color[size_t(y)*320+x]=sum/16.f;
                }
                double errorTAA=0,errorOff=0,sumTAA=0,sumRef=0,sumSqTAA=0,sumSqRef=0;size_t count=0;
                for(unsigned y=3;y<177;++y)for(unsigned x=3;x<317;++x) {
                    size_t p=size_t(y)*320+x;if(plain->Entity[p]!=frame.Meshes[0].Picking)continue;
                    bool interior=true;for(int yy=-3;yy<=3;++yy)for(int xx=-3;xx<=3;++xx)interior&=plain->Entity[size_t(int(y)+yy)*320+unsigned(int(x)+xx)]==plain->Entity[p];
                    if(!interior)continue;
                    double a=converged->Color[p].r,b=plain->Color[p].r,r=reference->Color[p].r;
                    errorTAA+=(a-r)*(a-r);errorOff+=(b-r)*(b-r);sumTAA+=a;sumRef+=r;sumSqTAA+=a*a;sumSqRef+=r*r;++count;
                }
                double rmsTAA=std::sqrt(errorTAA/double(count)),rmsOff=std::sqrt(errorOff/double(count));
                double contrastTAA=std::sqrt(std::max(0.,sumSqTAA/double(count)-std::pow(sumTAA/double(count),2)));
                double contrastRef=std::sqrt(std::max(0.,sumSqRef/double(count)-std::pow(sumRef/double(count),2)));
                std::ofstream quality(output/"detail-reference.csv");quality<<"pixels,taa_rmse,off_rmse,taa_contrast,reference_contrast\n"<<count<<','<<rmsTAA<<','<<rmsOff<<','<<contrastTAA<<','<<contrastRef<<'\n';
                save("detail-static-taa",converged);save("detail-static-off",plain);save("detail-static-4x-reference",reference);
                if(count<100 || rmsTAA>=rmsOff || contrastTAA<.85*contrastRef || contrastTAA>1.2*contrastRef)
                    throw std::runtime_error("TAA detail reconstruction failed independent 4x supersampled error/contrast bounds");
                supersampleView.Reset();large.reset();
            }
        }
        frame.Assets=originalAssets;frame.Environment.reset();detailView.Reset();plainView.Reset();
    }
    {
        auto meshes=frame.Meshes;const auto background=frame.Presentation.Background;
        frame.Meshes.clear();frame.Presentation.Background={.05f,.12f,.2f,.35f};
        world2D=[]{
            Renderer2D::BeginScene(glm::mat4(1));
            Renderer2D::DrawQuad(glm::scale(glm::mat4(1),{.8f,.8f,1}),{.2f,.5f,.1f,.4f},-1234);
            Renderer2D::EndScene();
        };
        auto off=render(referenceView,false);
        for(unsigned index=0;index<4;++index) {
            auto on=render(view,true);
            if(on->Entity!=off->Entity || on->Depth!=off->Depth)throw std::runtime_error("Temporal world-2D identity/depth changed");
            for(size_t p=0;p<on->Color.size();++p)
                if(glm::length(on->Color[p]-off->Color[p])>1e-5f)throw std::runtime_error("Temporal resolve changed fractional background/world-2D alpha compositing");
        }
        if(std::abs(off->Color[0].a-.35f)>1e-5f || std::abs(off->Color[90*320+160].a-.61f)>1e-5f)
            throw std::runtime_error("Temporal world-2D alpha fixture lacks fractional coverage");
        world2D=[]{ };frame.Meshes=std::move(meshes);frame.Presentation.Background=background;
    }
    {
        auto requireReset = [&](const char* event) {
            render(view, true);
            if (view.Temporal.Phase != 1)
                throw std::runtime_error(std::string("TAA retained history after ") + event);
            render(view, true);
            if (view.Temporal.Phase != 2)
                throw std::runtime_error(std::string("TAA did not resume accumulation after ") + event);
            std::cout << "TAA_INVALIDATION " << event << " phase=1 then 2\n";
        };
        render(view, true);
        const auto setCamera = [&](glm::vec3 eye, const glm::vec3& direction) {
            frame.Camera.Position = eye;
            frame.Camera.ToCamera = -direction;
            frame.Camera.View = glm::lookAt(eye, eye + direction, glm::vec3(0, 1, 0));
            frame.Camera.Projection = glm::perspective(glm::radians(45.f), 320.f / 180.f, .1f, 20.f);
            frame.Camera.ViewProjection = frame.Camera.Projection * frame.Camera.View;
        };
        setCamera({0, 0, -4}, {0, 0, 1});
        requireReset("reverse-angle cut");
        setCamera({5, 0, -4}, {0, 0, 1});
        requireReset("same-camera teleport");
        ++frame.SceneIdentity;
        requireReset("scene change");
        view.Reset();
        requireReset("explicit view reset");
    }
    for(auto extent:{glm::uvec2(1,1),glm::uvec2(321,181),glm::uvec2(320,180)}) {
        target->Resize(extent.x,extent.y);render(view,true);
        if(view.Temporal.Phase!=1)throw std::runtime_error("Resize did not reset temporal history");
    }
    view.Reset();referenceView.Reset();independentView.Reset();
}

// Exercise the production scene target and history. Only the qualification
// consumer performs the nearest-texel output transfer, after GPU completion.
inline void ViewResolutionQualification(const std::filesystem::path& output,
    const std::function<Hazel::Ref<const Hazel::FramebufferReadback>(const Hazel::Ref<Hazel::Framebuffer>&)>& capture)
{
    using namespace Hazel;
    const auto require = [](bool ok, int line=__builtin_LINE()) { if (!ok) throw std::runtime_error("View resolution contract failed at line " + std::to_string(line)); };
    for (auto size : {glm::uvec2{1280,720}, {1920,1080}, {2560,1440}, {3024,1964}, {321,183}})
    {
        const auto native = ViewResolution::Native(size);
        const glm::dvec2 last = glm::dvec2(size) - 0.5;
        require(native.OutputToScene(last) == last);
    }
    for (const auto& layout : {ViewResolution{ViewSurface::Full({1280,720}),ViewSurface::Full({2560,1440})},
                               ViewResolution{ViewSurface::Full({1920,1080}),ViewSurface::Full({3840,2160})}})
        require(layout.OutputToScene({1,1}) == glm::dvec2(.5));
    auto geometry = ViewResolution::Native({320,180});
    FramebufferSpecification spec;
    spec.Width=320; spec.Height=180;
    spec.Attachments={FramebufferTextureFormat::RGBA32F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::DEPTH32F};
    auto target=Framebuffer::Create(spec);
    SceneSubmission frame;
    frame.SceneIdentity=1;
    frame.Presentation.SceneReferred=true;
    frame.Presentation.TemporalAA=true;
    frame.Camera.Position={0,0,4};
    frame.Camera.ToCamera={0,0,1};
    frame.Camera.Projection=glm::perspective(glm::radians(45.f),16.f/9.f,.1f,20.f);
    frame.Camera.View=glm::lookAt(frame.Camera.Position,glm::vec3(0),glm::vec3(0,1,0));
    frame.Camera.ViewProjection=frame.Camera.Projection*frame.Camera.View;
    SceneRenderView view;
    const auto world=[] {
        Renderer2D::BeginScene(glm::mat4(1));
        Renderer2D::DrawQuad(glm::scale(glm::translate(glm::mat4(1),{-.35f,.25f,0}),{.7f,.8f,1}),{1,.25f,.125f,1},-1234567);
        Renderer2D::EndScene();
    };
    const auto render=[&](bool reset) {
        target->Bind(); target->Clear({0,0,0,1}); target->ClearAttachment(1,-1);
        SceneRenderer::Render(frame,view,target,world,[]{},&geometry);
        auto image=capture(target);
        require(image && image->Completed && image->Error.empty() && view.Temporal.ResetHistory==reset);
        return image;
    };
    auto reference=render(true);
    render(false);
    // Compare the production composition pass against independent pixel-center
    // sampling of the native GPU result, including the signed ID and depth.
    Ref<Framebuffer> storage;
    for (glm::uvec2 size : {glm::uvec2{640,360}, {517,291}, {157,89}}) {
        target->SetOutputSize(size);
        target->Bind(); target->Clear({0,0,0,1}); target->ClearAttachment(1,-1);
        SceneRenderer::Render(frame,view,target,world,[]{},&geometry);
        const auto composed=target->BeginOutputComposition(storage);
        const auto actual=capture(composed);
        require(actual && actual->Error.empty());
        const unsigned w=actual->Width, h=actual->Height;
        const auto expectedSize=ViewResolution::Fit({320,180},size).Output.Extent;
        require(w==expectedSize.x && h==expectedSize.y);
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            const double sx=(x+.5)*320/w, sy=(y+.5)*180/h;
            const unsigned row=179-((2*(h-1-y)+1)*180/(2*h));
            const unsigned owner=row*320+(2*x+1)*320/(2*w);
            const auto pixel=y*w+x;
            if (actual->Entity[pixel]!=reference->Entity[owner])
                throw std::runtime_error("Spatial ID mismatch at "+std::to_string(x)+","+std::to_string(y)+
                    " of "+std::to_string(w)+"x"+std::to_string(h)+" source "+std::to_string(sx)+","+std::to_string(sy)+
                    " actual "+std::to_string(actual->Entity[pixel])+" expected "+std::to_string(reference->Entity[owner]));
            require(std::abs(actual->Depth[pixel]-reference->Depth[owner])<1e-6f);
            const int ix=int(std::floor(sx-.5)), iy=int(std::floor(sy-.5));
            const auto sample=[&](int dx,int dy) {
                return reference->Color[std::clamp(iy+dy,0,179)*320+std::clamp(ix+dx,0,319)];
            };
            const float fx=float(sx-.5-ix), fy=float(sy-.5-iy);
            const auto rgb=glm::mix(glm::mix(sample(0,0),sample(1,0),fx),glm::mix(sample(0,1),sample(1,1),fx),fy);
            require(glm::length(actual->Color[pixel]-rgb)<.009f);
        }
    }
    if (RequestedReconstructionMode() == ReconstructionMode::MetalFX) {
        geometry = ViewResolution::Fit({320,180}, {517,291});
        target->SetOutputSize(geometry.Output.Allocation);
        const auto checkComposition = [&](ReconstructionMode mode, bool reset) {
            target->SetReconstruction(mode);
            target->Bind(); target->Clear({0,0,0,1}); target->ClearAttachment(1,-1);
            SceneRenderer::Render(frame,view,target,world,[]{},&geometry);
            const auto image = capture(target->BeginOutputComposition(storage));
            require(image && image->Completed && image->Error.empty() && view.Temporal.ResetHistory == reset);
            require(image->Width == geometry.Output.Extent.x && image->Height == geometry.Output.Extent.y);
            require(target->ReconstructionStatus() == (mode == ReconstructionMode::MetalFX ?
                "requested=metalfx active=metalfx" : "requested=basic active=basic"));
        };
        checkComposition(ReconstructionMode::MetalFX, true);
        checkComposition(ReconstructionMode::Basic, false);
        checkComposition(ReconstructionMode::MetalFX, false);
        ++frame.SceneIdentity;
        checkComposition(ReconstructionMode::MetalFX, true);
        view.Suspend();
        checkComposition(ReconstructionMode::MetalFX, true);
        checkComposition(ReconstructionMode::MetalFX, false);
        target->SetReconstruction(ReconstructionMode::Basic);
    }
    target->SetOutputSize({320,180});
    geometry.Output={{513,301},{7,11},{496,279}};
    auto scaled=render(true);
    render(false);
    require(reference->Entity==scaled->Entity && reference->Depth==scaled->Depth);
    unsigned covered=0;
    std::ofstream preview(output/"scaled.ppm",std::ios::binary);
    preview<<"P6\n513 301\n255\n";
    for (unsigned y=0;y<301;++y) for (unsigned x=0;x<513;++x)
    {
        unsigned char rgb[3]{};
        const auto point=geometry.OutputToScene({x+.5,y+.5});
        const bool inside=x>=7 && x<503 && y>=11 && y<290;
        require(bool(point)==inside);
        if (inside)
        {
            const auto sx=((x-7)*2+1)*320/(2*496);
            const auto sy=((y-11)*2+1)*180/(2*279);
            require(unsigned(point->x)==sx && unsigned(point->y)==sy);
            const auto i=(179-sy)*320+sx;
            covered+=scaled->Entity[i]==-1234567;
            for (int c=0;c<3;++c) rgb[c]=static_cast<unsigned char>(255*glm::clamp(scaled->Color[i][c],0.f,1.f));
        }
        preview.write(reinterpret_cast<const char*>(rgb),3);
    }
    require(covered>100 && preview.good());
    geometry.Output.Origin.x++; render(true);
    geometry.Output=ViewSurface::Full({160,90}); render(true);
    geometry.Scene=ViewSurface::Full({640,360}); target->Resize(640,360); render(true);
    geometry=ViewResolution::Native({321,183}); target->Resize(321,183); render(true);
    view.Suspend(); view.Suspend(); require(!view.Resolution()); render(true); render(false);
    ++frame.SceneIdentity; render(true);
    frame.CameraDiscontinuity=true; render(true); frame.CameraDiscontinuity=false;
    frame.Camera.Projection[0][0]=1.25f; frame.Camera.ViewProjection=frame.Camera.Projection*frame.Camera.View; render(true); render(false);
    frame.Presentation.TemporalAA=false; render(true);
    frame.Presentation.TemporalAA=true; render(true); render(false);
    for (auto size : {glm::uvec2{1280,720}, {1920,1080}, {2560,1440}, {3024,1964}}) {
        target->Resize(size.x,size.y);
        geometry=ViewResolution::Native(size);
        const auto image=render(true);
        require(image->Width==size.x && image->Height==size.y);
        if (size.y==720 || size.y==1080) {
            geometry.Output=ViewSurface::Full(size*2u);
            const auto doubled=render(true);
            require(doubled->Entity==image->Entity && doubled->Depth==image->Depth);
            render(false);
        }
    }
    geometry.Output.Extent.x--; require(!geometry.Valid());
    target->Bind();
    bool rejected=false;
    try { SceneRenderer::Render(frame,view,target,world,[]{},&geometry); }
    catch (const std::invalid_argument&) { rejected=true; }
    target->Unbind();
    target->Cancel();
    require(rejected);
}
