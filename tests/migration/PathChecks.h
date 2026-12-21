#pragma once
#include "Hazel/Renderer/Scene/PathTrace.h"
#include "Platform/macOS/Metal/MetalPathLighting.h"
#include "Platform/macOS/Metal/MetalPathDenoiser.h"
#include <glm/gtc/matrix_transform.hpp>
#include "Hazel/Renderer/Scene/CoverageGeometry.h"
#include "Hazel/Renderer/Scene/OpticalGeometry.h"
#include <set>
#include <random>
#include <fstream>
#include <cstring>

namespace PathChecks
{
using Root=Ref<const RenderRevision>;
using Batch=Ref<const RayBatch>;
using Clock=std::chrono::steady_clock;
static void Wait(RendererAPI& api,const Batch& batch)
{
    Check(bool(batch),"Missing path submission");
    auto deadline=Clock::now()+std::chrono::seconds(30);
    while (!batch->Complete && Clock::now()<deadline) {
        api.PollRays();
        std::this_thread::yield();
    }
    Check(batch->Complete,"Path timeout");
    Check(batch->Error.empty(),batch->Error.c_str());
}
static PathSettings Camera(glm::vec3 position,float fov,uint32_t side)
{
    PathSettings cfg;
    if (std::getenv("HAZEL_TEST_WEIGHTED_PATHS")) cfg.Sampler=LightSampler::Hierarchical;
    cfg.Extent={side,side};
    cfg.View=glm::translate(glm::mat4(1),-position);
    cfg.Projection=glm::perspective(fov,1.f,.01f,100.f);
    return cfg;
}
static void Save(const std::filesystem::path& file,const PathImage& image)
{
    auto size=image.Settings.Extent;
    std::ofstream out(file,std::ios::binary);
    out<<"PF\n"<<size.x<<" "<<size.y<<"\n-1.0\n";
    for (unsigned y=size.y;y>0;--y) for (unsigned x=0;x<size.x;++x) {
        auto rgb=glm::vec3(image.Sums()[(y-1)*size.x+x])/float(image.Samples);
        out.write(reinterpret_cast<const char*>(&rgb),12);
    }
    Check(bool(out),"Cannot write path reference");
}
static void Render(MetalRendererAPI& api,const Root& root,PathSettings cfg,uint32_t count,
                   const std::filesystem::path& folder,const std::string& name)
{
    PathView view;
    uint64_t closest=0,visibility=0;
    double gpu=0,prepare=0,registration=0,compile=0,encode=0;
    uint64_t depths[17]{};
    const bool presentation=std::getenv("HAZEL_PATH_PRESENTATION")!=nullptr;
    auto start=Clock::now();
    for (uint32_t i=1;i<=count;++i) {
        view.Update(api,root,cfg,false,count,true);
        auto batch=view.Pending;
        Wait(api,batch);
        view.Update(api,root,cfg,true,count);
        const auto& stats=batch->Metrics;
        if (i==1) std::cout<<"FIRST "<<name<<" prepare_us="<<stats.PrepareUS<<" pso_us="<<stats.PipelineUS
            <<" blas_us="<<stats.PrimitiveUS<<" tlas_us="<<stats.InstanceUS<<" images="<<stats.Images
            <<" live="<<api.GraphStats().Live<<" resident="<<stats.ResidentBytes<<std::endl;
        else Check(!stats.BuiltPrimitives && !stats.BuiltInstances && !stats.MaterialUploads &&
                   !stats.ImageUploads && !stats.UploadedBytes,"Unexpected path rebuild");
        Check(view.Completed && view.Completed->Samples==i,"Incorrect path sample count");
        Check(view.Completed->Mean && view.Completed->Mean->GetWidth()==cfg.Extent.x &&
              view.Completed->Mean->GetHeight()==cfg.Extent.y,"Incorrect path mean extent");
        gpu+=stats.QueryUS;
        prepare+=stats.PrepareUS;
        registration+=stats.RegisterUS;
        compile+=stats.CompileUS;
        encode+=stats.EncodeUS;
        if (!presentation) {
            auto* pixels=view.Completed->Sums();
            for (unsigned k=0;k<cfg.Extent.x*cfg.Extent.y;++k) {
                unsigned work=unsigned(pixels[k].w);
                // Higher bits record reflected/transmitted segments and shell recovery.
                unsigned shadows=(work>>8)&31;
                Check(work%256<=cfg.Depth && shadows<=cfg.Depth && ((work>>13)&31)+((work>>18)&31)<=cfg.Depth,
                      "Invalid path counters");
                depths[work%256]++;
                closest+=work%256+1;
                visibility+=shadows;
            }
        }
        if (i==4 || i==64 || i==count) {
            std::cout<<"PATH "<<name<<" side="<<cfg.Extent.x<<" spp="<<i<<" gpu_us="<<gpu/i
                     <<" wall_ms="<<std::chrono::duration<double,std::milli>(Clock::now()-start).count()
                     <<" prep_us="<<prepare/i<<" register_us="<<registration/i<<" graph_us="<<compile/i
                     <<" encode_us="<<encode/i<<" closest="<<closest<<" visibility="<<visibility<<" depths=";
            for (unsigned j=0;j<=cfg.Depth;++j) std::cout<<depths[j]<<",";
            std::cout<<" live="<<api.GraphStats().Live<<std::endl;
            Save(folder/(name+"-"+std::to_string(i)+".pfm"),*view.Completed);
        }
    }
}
#include "PathDenoiseChecks.h"
#include "PathRigidChecks.h"
#include "PathSkinChecks.h"
#include "PathCoverageChecks.h"
#include "PathOpticsChecks.h"
#include "PathReconstructionChecks.h"
#include "PathHollowChecks.h"
#include "PathBulkFilmChecks.h"
#include "PathCurvedChecks.h"
#include "PathRoughChecks.h"
#include "PathAdvancedChecks.h"
#include "PathPerformanceChecks.h"
#include "PathStampChecks.h"
#include "PathRectChecks.h"
static void Controls(MetalRendererAPI& api,const std::filesystem::path& folder)
{
    ShaderEval::Fixture fixture(folder/"control","examples/RenderingReference/Assets/Native/Direct_v1");
    auto& scene=*fixture.SceneData;
    auto material=[&](int index,const MaterialDefinition& m) {
        std::filesystem::path path=index ? "back.hmat" : "front.hmat";
        FileSystem::WriteFileAtomically(fixture.Assets->Root()/path,[&](auto& out){out<<WriteMaterialText(m);});
        fixture.Assets->Reload(path);
    };
    auto settings=Camera({-.375f,-.75f,.5f},.0002f,96);
    settings.Sampler=LightSampler::Uniform; // frozen analytical controls
    settings.Depth=0;
    auto sample=[&](Root root,const PathSettings& cfg,glm::dvec3 origin=glm::dvec3(0)) {
        RayRequest r;
        r.Domain=RayDomain::Surface;
        r.Revision=root;
        r.RegionOrigin=origin;
        r.Path=CreateRef<PathRequest>(PathRequest{cfg,{}});
        auto batch=api.InspectRays(r);
        Wait(api,batch);
        Check(batch->Image && batch->Surfaces.empty() && batch->Results.empty(),"Missing path output");
        double total=0;
        for (unsigned i=0;i<cfg.Extent.x*cfg.Extent.y;++i) total+=batch->Image->Sums()[i].r;
        return total/(cfg.Extent.x*cfg.Extent.y);
    };
    auto near=[](const char* name,double value,double expected) {
        std::cout<<"CONTROL "<<name<<" actual="<<value<<" expected="<<expected<<std::endl;
        Check(std::abs(value-expected)<.002,name);
    };
    auto replicate=[&](const char* name,Root root,double expected) {
        double sum=0,squares=0;
        for (unsigned i=0;i<8;++i) {
            settings.Seed=13219+7919*i;
            double value=sample(root,settings);
            sum+=value; squares+=value*value;
        }
        double mean=sum/8, sem=std::sqrt(std::max(0.,squares-sum*mean)/56);
        std::cout<<"REPLICATES "<<name<<" mean="<<mean<<" sem="<<sem<<" expected="<<expected<<std::endl;
        Check(std::abs(mean-expected)<=4*sem+.003,name);
    };
    auto masked=scene.SealRenderScene();
    near("mask-rear",sample(masked,settings),3);
    settings.View=glm::translate(glm::mat4(1),glm::vec3(-.375,.75,-.5));
    near("mask-front",sample(masked,settings),2);
    auto textured=ReadMaterial(fixture.Assets->Root()/"front.hmat");
    textured.Textures[4]=textured.Textures[0];
    textured.Textures[4].Image="back.tga";
    material(0,textured);
    masked=scene.SealRenderScene();
    auto resume=api.GateQueueForTesting();
    struct Unblock { std::function<void()> Signal; ~Unblock(){Signal();} } guard{resume};
    PathView a,b,c,deferred;
    a.Update(api,masked,settings,false,3);
    auto old=a.Pending;
    textured.EmissiveStrength=4;
    material(0,textured);
    c.Update(api,scene.SealRenderScene(),settings,false,3);
    fixture.Publish(1,true);
    material(0,textured);
    auto edited=scene.SealRenderScene();
    b.Update(api,edited,settings,false,3);
    deferred.Update(api,edited,settings,false,3);
    Check(old && b.Pending && c.Pending && !deferred.Pending && !deferred.Completed &&
          api.Observe()->Snapshot().InFlight==3,"Path ring pressure was not atomic");
    auto overlap=api.GraphStats().Live;
    resume();
    Wait(api,old);
    Wait(api,b.Pending);
    Wait(api,c.Pending);
    Check(old->Image && b.Pending->Image && c.Pending->Image && b.Pending->Metrics.ImageUploads &&
          !b.Pending->Metrics.BuiltInstances,"Overlapping image replacement");
    Check(old->Image->Mean!=b.Pending->Image->Mean && old->Image->Mean!=c.Pending->Image->Mean,
          "Overlapping views reused a mean texture");
    near("old-emission",old->Image->Sums()[0].x,2*ShaderEval::Red(1,false));
    near("new-emission",c.Pending->Image->Sums()[0].x,4*ShaderEval::Red(1,false));
    near("new-image",b.Pending->Image->Sums()[0].x,0);
    std::cout<<"CONTROL overlap="<<overlap<<" after="<<api.GraphStats().Live<<std::endl;
    a.Update(api,edited,settings,true,3);
    Check(!a.Completed,"Stale image published");
    b.Update(api,edited,settings,true,3);
    scene.Presentation().Exposure.CompensationStops=1;
    auto display=scene.SealRenderScene();
    b.Update(api,display,settings,true,3);
    Check(b.Completed && b.Completed->Samples==1,"Exposure reset");
    auto serial=api.Observe()->Snapshot().Submitted;
    api.Device()->SetCriticalMemoryPressureForTesting(true);
    bool pressure=false;
    try { b.Update(api,display,settings,false,3); } catch (const MetalMemoryAdmissionError&) { pressure=true; }
    api.Device()->SetCriticalMemoryPressureForTesting(false);
    Check(pressure && !b.Pending && b.Completed->Samples==1 && api.Observe()->Snapshot().Submitted==serial,
          "Pressure mixed publication");
    b.Update(api,display,settings,false,3);
    auto pending=b.Pending;
    b.Reset();
    Wait(api,pending);
    Check(pending->Cancelled && !pending->Image,"Canceled candidate published");
    MaterialDefinition m;
    m.BaseColor={.6,.6,.6,1};
    m.SpecularFactor=0;
    m.DiffuseTransmissionFactor=.3f;
    material(0,m);
    bool rejected=false;
    try { sample(scene.SealRenderScene(),settings); } catch (const std::invalid_argument& e) {
        std::string diagnostic=e.what();
        std::cout<<"CONTROL rejected "<<diagnostic<<std::endl;
        rejected=diagnostic.find("Entity 101, section 0, material")!=std::string::npos &&
                 diagnostic.find("diffuse transmission")!=std::string::npos;
    }
    Check(rejected,"Unsupported scattering admitted");
    m.DiffuseTransmissionFactor=0;
    material(0,m);
    material(1,m);
    auto white=[&] {
        auto root=CreateRef<RenderRevision>(*scene.SealRenderScene());
        auto env=CreateRef<PreparedEnvironment>();
        env->Background.Side=8;
        env->Background.Mips.emplace_back(6*8*8*3,1.f);
        root->Environment=env;
        return root;
    };
    auto r=white();
    near("depth-zero",sample(r,settings),0);
    auto escape=Camera({4,4,.5},.001f,8);
    near("sky-primary",sample(r,escape),1);
    auto sky=CreateRef<PreparedEnvironment>(*r->Environment);
    sky->Background.Mips[0].assign(6*8*8*3,0);
    auto skyRoot=CreateRef<RenderRevision>(*r);
    skyRoot->Environment=sky;
    near("sky-black",sample(skyRoot,escape),0);
    sky=CreateRef<PreparedEnvironment>(*sky);
    skyRoot->Environment=sky;
    std::fill_n(sky->Background.Mips[0].begin(),8*8*3,1.f);
    skyRoot->Presentation.Environment.Yaw=1.570796327f;
    skyRoot->Presentation.Environment.Gain=2;
    near("sky-yaw-gain",sample(skyRoot,escape),2);
    skyRoot->Presentation.Environment.Yaw=-1.570796327f;
    settings.Depth=1;
    // Uniform-radiance +Z cube face after rotation. Integrate cos(theta)
    // over its projected square, independently of the alias construction.
    double face=0;
    for (int x=0;x<256;++x) for (int y=0;y<256;++y) {
        double u=(x+.5)/128-1,v=(y+.5)/128-1;
        face+=1.2/(std::acos(-1.)*128*128*std::pow(1+u*u+v*v,2));
    }
    replicate("sky-face",skyRoot,face);
    PathView view;
    view.Update(api,r,settings,false,1);
    Wait(api,view.Pending);
    view.Update(api,r,settings,false,1);
    auto other=CreateRef<RenderRevision>(*r);
    ++other->SceneIdentity;
    view.Update(api,other,settings,true,1);
    Check(!view.Completed,"Different scene reused path history");
    view.Update(api,r,settings,false,1);
    Wait(api,view.Pending);
    view.Update(api,r,settings,false,1);
    auto replay=view.Completed;
    view.Reset();
    view.Update(api,r,settings,false,1);
    Wait(api,view.Pending);
    Check(!std::memcmp(replay->Sums(),view.Pending->Image->Sums(),96*96*16),"Path replay changed");
    auto changedLaw=settings;
    changedLaw.Sampler=LightSampler::Hierarchical;
    view.Update(api,r,changedLaw,true,1);
    Check(!view.Completed && !view.Pending,"Accumulated across light samplers");
    auto stale=changedLaw;
    --stale.SequenceRevision;
    bool rejectedSequence=false;
    try { sample(r,stale); } catch (const std::invalid_argument&) { rejectedSequence=true; }
    Check(rejectedSequence,"Accepted stale path sequence");
    settings.Depth=1;
    replicate("uniform-MIS",r,.6);
    if (std::getenv("HAZEL_PATH_COST")) Render(api,r,settings,64,folder,"analytic");
    settings.BSDFOnly=true;
    near("uniform-cosine",sample(r,settings),.6);
    settings.RouletteStart=1;
    replicate("roulette",r,.6);
    settings.BSDFOnly=false;
    settings.RouletteStart=3;
    auto point=CreateRef<RenderRevision>(*scene.SealRenderScene());
    SubmittedLocalLight local;
    local.Position={.375,-.75,2}; local.Incident={4,4,4}; local.Range=10;
    point->LocalLights.push_back(local);
    const double pi=std::acos(-1.);
    double expected=.6/pi*4*std::pow(1-.04*.04,2)*16/std::pow(4.0001,3);
    near("point",sample(point,settings),expected);
    {
        // Equal power gives 32 identical alias columns. Half face the receiver.
        // Swapping the pairs must preserve the expectation, including when the
        // local draw is conditional on selecting the second source class.
        auto test=settings;
        test.Contributions=PathSettings::Point;
        bool pass=true;
        for (auto mode:{LightSampler::Uniform,LightSampler::Hierarchical,LightSampler::Spatial}) {
            test.Sampler=mode;
            for (unsigned order=0;order<4;++order) {
                auto lights=CreateRef<RenderRevision>(*point);
                lights->Light=SubmittedDirectional{{0,0,1},glm::vec3(0)};
                lights->LocalLights.assign(32,local);
                for (unsigned i=0;i<32;++i) {
                    auto& l=lights->LocalLights[i];
                    l.Incident/=16.f;
                    if (i&1) l.Position.z=-2;
                }
                auto& list=lights->LocalLights;
                if (order==1) std::reverse(list.begin(),list.end());
                if (order>=2) std::shuffle(list.begin(),list.end(),std::mt19937(1234+order));
                double sum=0,squares=0;
                for (unsigned i=0;i<16;++i) {
                    test.Seed=13219+7919*i;
                    const double y=sample(lights,test);
                    sum+=y;
                    squares+=y*y;
                }
                const double mean=sum/16,sem=std::sqrt(std::max(0.,squares-sum*mean)/240);
                std::cout<<"COLUMNS mode="<<unsigned(mode)<<" order="<<order<<" expected="<<expected
                         <<" mean="<<mean<<" sem="<<sem<<std::endl;
                pass &= std::abs(mean-expected)<=5*sem+.0005;
            }
        }
        Check(pass,"Local light estimate depends on column order");
        CheckEmitterFrequencies(api,point,test,local,expected);
    }
    point->LocalLights[0].OuterCos=.8f;
    point->LocalLights[0].InnerCos=.95f;
    near("spot",sample(point,settings),expected);
    point->LocalLights[0].Direction={0,0,1};
    near("outside-spot",sample(point,settings),0);
    point->LocalLights.clear();
    point->Light=SubmittedDirectional{{0,0,1},{1,1,1}};
    near("directional",sample(point,settings),.6/pi);
    LightLaws();
    auto mixture=white();
    mixture->Light=point->Light;
    mixture->LocalLights.push_back(local);
    auto distant=local;
    distant.Position.z=20;
    mixture->LocalLights.push_back(distant);
    for (auto mode:{LightSampler::Uniform,LightSampler::Power,LightSampler::Hierarchical,LightSampler::Spatial}) {
        settings.Sampler=mode;
        replicate("delta-sky",mixture,.6+.6/pi+expected);
        settings.Contributions=PathSettings::Sun;
        replicate("isolated-directional",mixture,.6/pi);
        settings.Contributions=PathSettings::All;
    }
    settings.Sampler=LightSampler::Uniform;
    // Black front sheet. Seeing the receiver requires a camera hole
    // AND an independent shadow hole through the same triangle.
    MaterialDefinition blocker;
    blocker.BaseColor={0,0,0,1};
    blocker.DoubleSided=true;
    blocker.SpecularFactor=0;
    blocker.Alpha=MaterialAlpha::Blend;
    auto blocked=[&](float alpha) {
        blocker.BaseColor.a=alpha;
        material(0,blocker);
        auto root=CreateRef<RenderRevision>(*scene.SealRenderScene());
        root->Light=point->Light;
        return root;
    };
    near("alpha-zero",sample(blocked(0),settings),.6/pi);
    near("alpha-one",sample(blocked(1),settings),0);
    replicate("independent-shadow",blocked(.5f),.25*.6/pi);
    // Tilt the shading normal 45 degrees toward +X. For L=V=Ng the
    // conservative correction is nz squared. A below-plane light is black.
    auto normalFile=fixture.Assets->Root()/"normal-source.tga";
    FileSystem::WriteFileAtomically(normalFile,[&](auto& out){
        const unsigned char tga[]={0,0,2,0,0,0,0,0,0,0,0,0,1,0,1,0,32,40,255,128,255,255};
        out.write(reinterpret_cast<const char*>(tga),sizeof(tga));
    });
    fixture.Assets->ImportTexture(normalFile,"tilt.tga","");
    m.Textures[2].Image="tilt.tga";
    material(0,m);
    auto tilt=CreateRef<RenderRevision>(*scene.SealRenderScene());
    tilt->Light=point->Light;
    near("normal-map",sample(tilt,settings),.6/pi*.5);
    tilt->Light->ToLight=glm::normalize(glm::vec3(1,0,-.2));
    near("normal-horizon",sample(tilt,settings),0);
    m.Textures[2]={};
    m.IndexOfRefraction=1.7f;
    m.SpecularFactor=.4f;
    m.SpecularColorFactor={.7,.8,.9};
    material(0,m);
    auto custom=CreateRef<RenderRevision>(*scene.SealRenderScene());
    custom->Light=point->Light;
    double f0=std::pow(.7/2.7,2)*.4*.7;
    near("IOR-specular",sample(custom,settings),(.6*std::pow(1-f0,2)+f0/(4*.0625))/pi);
    m.IndexOfRefraction=1.5f;
    m.SpecularFactor=0;
    m.SpecularColorFactor=glm::vec3(1);
    m.Metallic=1; m.Roughness=0;
    material(0,m);
    near("mirror",sample(white(),settings),.6);
    m.BaseColor=glm::vec4(1); m.Roughness=.5f;
    material(0,m);
    auto furnace=white();
    // Isotropic, V=N, F=1. Integrate over the reflection hemisphere in FP64.
    double energy=0;
    for (int i=0;i<100000;++i) {
        double z=(i+.5)/100000, a2=.0625;
        double D=a2/(pi*std::pow(1+(a2-1)*(1+z)/2,2));
        energy+=2*pi*z*D/(2*(z+std::sqrt(a2+(1-a2)*z*z)))/100000;
    }
    replicate("metal-furnace",furnace,energy);
    settings.BSDFOnly=true;
    replicate("metal-VNDF",furnace,energy);
    settings.BSDFOnly=false;
    m.BaseColor={.6,.6,.6,1}; m.Metallic=0;
    material(0,m);
    auto& rear=scene.GetEntityByUUID(102).GetComponent<TransformComponent>();
    rear.Translation={.375,-.75,1}; rear.Scale={-.75,.5,2};
    m.DoubleSided=true;
    m.Emissive={1,1,1};
    material(1,m);
    auto emitter=scene.SealRenderScene();
    double area=0;
    for (int i=0;i<800;++i) for (int j=0;j<800-i;++j) {
        double x=.75*(2*(i+.5)/800-1),y=.5*(2*(j+.5)/800-1);
        area+=.6/pi*1.5/(800.*800*std::pow(1+x*x+y*y,2));
    }
    replicate("area-MIS",emitter,area);
    settings.BSDFOnly=true;
    replicate("area-hit",emitter,area);
    m.Alpha=MaterialAlpha::Blend;
    m.BaseColor.a=.4f;
    material(1,m);
    auto fractional=scene.SealRenderScene();
    replicate("area-coverage-hit",fractional,.4*area);
    settings.BSDFOnly=false;
    replicate("area-coverage-MIS",fractional,.4*area);
    // A unit emitter replaces exactly the blocked portion of a white sky.
    // The oblique delta direction clears the transformed triangle.
    auto mixed=white();
    mixed->Light=SubmittedDirectional{{.8f,0,.6f},glm::vec3(1)};
    for (auto mode:{LightSampler::Uniform,LightSampler::Power,LightSampler::Hierarchical,LightSampler::Spatial}) {
        settings.Sampler=mode;
        replicate("delta-area-sky",mixed,.6+.36/pi);
        settings.Contributions=PathSettings::Area;
        replicate("isolated-area",mixed,.4*area);
        settings.Contributions=PathSettings::All;
    }
    // Check the sRGB transfer on the transformed fractional endpoint.
    auto lampFile=fixture.Assets->Root()/"lamp-source.tga";
    FileSystem::WriteFileAtomically(lampFile,[&](auto& out){
        const unsigned char tga[]={0,0,2,0,0,0,0,0,0,0,0,0,1,0,1,0,32,40,255,255,128,255};
        out.write(reinterpret_cast<const char*>(tga),sizeof(tga));
    });
    fixture.Assets->ImportTexture(lampFile,"lamp.tga","");
    m.Textures[unsigned(MaterialTexture::Emissive)].Image="lamp.tga";
    material(1,m);
    auto painted=scene.SealRenderScene();
    for (auto mode:{LightSampler::Uniform,LightSampler::Power,LightSampler::Hierarchical,LightSampler::Spatial}) {
        settings.Sampler=mode;
        replicate("painted-fractional",painted,.4*area*std::pow((128./255+.055)/1.055,2.4));
    }
    m.Textures[unsigned(MaterialTexture::Emissive)]={};
    settings.Sampler=LightSampler::Uniform;
    m.Alpha=MaterialAlpha::Opaque;
    m.BaseColor.a=1;
    m.Emissive={0,0,0};
    material(1,m);
    auto& front=scene.GetEntityByUUID(101).GetComponent<TransformComponent>();
    auto scaled=[&](float size,float shift,bool blocked) {
        front.Scale={size,2*size,1};
        front.Translation={shift,0,shift};
        // Receiver centre is (-.375,-.75) in local space. The blocker is
        // 1e-4 times the characteristic size away, between it and the sun.
        rear.Scale={-size,2*size,1};
        rear.Translation={shift,0,shift+(blocked?1.e-4f:-1.f)*size};
        auto root=CreateRef<RenderRevision>(*scene.SealRenderScene());
        root->Light=point->Light;
        auto cfg=Camera({shift-.375f*size,-1.5f*size,shift+size*(blocked?.00005f:.5f)},.001f,16);
        cfg.Depth=1;
        near(blocked?"contact-shadow":"scale-spawn",sample(root,cfg,{shift,0,shift}),blocked?0:.6/pi);
    };
    scaled(.001f,0,false);
    scaled(1,0,true);
    scaled(1000,0,true);
    scaled(1024,1048576,false);
    auto black=CreateRef<PreparedEnvironment>();
    black->Background.Side=4;
    black->Background.Mips.emplace_back(6*4*4*3,0.f);
    for (int test=0;test<4;++test) {
        if (test==1) black->Background.Mips[0][0]=10;
        if (test==2) for (size_t j=0;j<black->Background.Mips[0].size();++j)
            black->Background.Mips[0][j]=float(j%23);
        if (test==3) {
            auto& data=black->Background.Mips[0];
            std::fill(data.begin(),data.end(),0.f);
            data[0]=1.e10f;
            data[3]=1.e-30f;
        }
        auto cells=PathLighting::Distribution(black->Background);
        if (test==3) Check(cells[1].Threshold>std::ldexp(1.f,-24) && cells[1].Value.w>0 &&
                           cells[2].Value.w==0,"HDR sky lost positive support");
        std::vector<double> probabilities(cells.size());
        double total=0;
        for (size_t j=0;j<cells.size();++j) {
            const auto& cell=cells[j];
            probabilities.at(j)+=cell.Threshold/cells.size();
            probabilities.at(cell.Alias)+=(1-cell.Threshold)/cells.size();
            total+=cell.Value.w;
        }
        Check(std::abs(total-1)<1.e-6,"Sky normalization");
        for (size_t j=0;j<cells.size();++j)
            Check(std::abs(probabilities[j]-cells[j].Value.w)<1.e-6,"Sky alias probability mismatch");
    }
    std::cout<<"PASS analytic and publication controls"<<std::endl;
}
#include "PathInventory.h"
// Read the actual accepted overrides, rather than grepping unused assets.
static void Inventory(const std::filesystem::path& path)
{
    auto project=Project::LoadCandidate(std::filesystem::absolute(path));
    Check(bool(project),"Missing material inventory project");
    auto scene=project->LoadScene(project->GetConfig().StartScene);
    auto root=scene->SealRenderScene();
    auto layers=Placement(*root);
    const bool ordered=std::getenv("HAZEL_TEST_ORDERED_DAY")!=nullptr;
    if (ordered) {
        auto stamps=ValidateCoverageGeometry(*root,{});
        Check(stamps.size()==1 && layers==std::set<PartKey>{{36,0}},"Unexpected ordered sheet placement");
        for (const auto& [index,groups]:stamps) {
            Check(std::count_if(groups.begin(),groups.end(),[](uint32_t id){return id!=0;})==83,
                  "Unexpected stamp membership");
            layers.erase({root->Instances[index]->Draw.Identity,0});
        }
        Check(layers.empty(),"Unresolved ordered Day ambiguity");
    }
    auto eligible=CreateRef<RenderRevision>(*root);
    eligible->Instances.clear();
    eligible->Slots.clear();
    PathLighting::DielectricMaps proven;
    size_t visibility=0,unsupported=0,sections=0;
    for (const auto& item:root->Instances) {
        const auto& draw=item->Draw;
        size_t previous=unsupported;
        for (size_t i=0;i<draw.Materials.size();++i) {
            ++sections;
            const auto& m=*draw.Materials[i];
            bool layer=layers.count({draw.Identity,i})!=0;
            bool mixed=UnsupportedVisibility(m) || layer;
            bool rejected=layer || PathLighting::Unsupported(m,false,PathLighting::ProvenDielectric(m,*root,proven));
            if (!rejected && m.TransmissionFactor) {
                auto isolated=CreateRef<RenderRevision>(*root);
                isolated->Instances={item};
                try { ValidateOptics(*isolated,{},false); }
                catch (const std::invalid_argument& e) {
                    std::cout<<"OPTICAL entity="<<draw.Identity<<" "<<e.what()<<std::endl;
                    rejected=true;
                }
            }
            unsupported+=rejected;
            visibility+=mixed;
            if (!rejected && !m.TransmissionFactor && m.Alpha!=MaterialAlpha::Blend &&
                !m.AnisotropyStrength && !m.ClearcoatFactor && !m.HasSheen() && !m.IridescenceFactor) continue;
            const auto& g=draw.GeometryForDraw();
            const auto& part=g.Primitives.at(i);
            std::cout<<"SECTION entity="<<draw.Identity<<" section="<<i<<" name="<<m.Name
                     <<" spec="<<m.SpecularFactor<<" base="<<m.BaseColor.x<<","<<m.BaseColor.y<<","<<m.BaseColor.z
                     <<" mixed="<<mixed<<" blend="<<(m.Alpha==MaterialAlpha::Blend)<<" alpha="<<m.BaseColor.w
                     <<" double="<<m.DoubleSided<<" metallic="<<m.Metallic<<" roughness="<<m.Roughness
                     <<" ior="<<m.IndexOfRefraction<<" transmit="<<m.TransmissionFactor
                     <<" thickness="<<m.ThicknessFactor<<" attenuation="<<m.AttenuationDistance
                     <<" dispersion="<<m.Dispersion<<" film="<<m.IridescenceFactor<<" coat="<<m.ClearcoatFactor
                     <<" anisotropy="<<m.AnisotropyStrength<<" sheen="<<m.HasSheen()
                     <<" diffuse="<<m.DiffuseTransmissionFactor<<" maps=";
            for (size_t j=0;j<m.Textures.size();++j)
                if (!m.Textures[j].Image.empty()) std::cout<<j<<",";
            std::cout<<" layer="<<layer<<" rejected="<<rejected;
            if (m.Name=="Lamp Glass") LampProfile(g,part);
            if (m.TransmissionFactor || m.Alpha==MaterialAlpha::Blend) Topology(g,part,OpticalIntentFor(m)==OpticalIntent::RequiresClosedShell);
            std::cout<<std::endl;
        }
        if (previous==unsupported) {
            eligible->Slots[draw.Instance.Slot]=eligible->Instances.size();
            eligible->Instances.push_back(item);
        }
    }
    if (std::getenv("HAZEL_TEST_DAY_OPTICS")) {
        size_t count=0;
        for (const auto& item:eligible->Instances) count+=item->Draw.Materials.size();
        const bool film=std::getenv("HAZEL_TEST_DAY_FILM")!=nullptr;
        Check(count==84u+film+ordered && unsupported==2u-film-ordered,"Unexpected derived Day inventory");
        if (film && !ordered) {
            // The unmodified DayFilm inventory must fail before submitting a partial image.
            Check(layers==std::set<PartKey>{{36,0}},"Unexpected ambiguous DayFilm section");
            bool rejected=false;
            try {
                PathView view;
                view.Update(RenderCommand::Backend(),root,Camera({},.76f,16),false,1);
            } catch (const std::invalid_argument& error) {
                rejected=std::string(error.what()).find("Ambiguous fractional layer at entity 36, section 0 against entity 36.")==0;
            }
            Check(rejected,"Expected full DayFilm path rejection at the original dirt overlap");
            std::cout<<"PASS full DayFilm rejection before transport"<<std::endl;
        }
        auto shells=ValidateOptics(*eligible,{},false);
        Check(shells.size()==6u+film,"Combined Day optical geometry");
        std::cout<<"PASS combined optical validation sections="<<count<<" shells="<<shells.size()<<std::endl;
    }
    if (std::getenv("HAZEL_TEST_LAMP_WALLS")) {
        auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
        ProbeLampWalls(api,root);
        if (std::getenv("HAZEL_TEST_FILM_ATLAS")) ProbeFilmAtlas(api,root);
        api.ReleaseAcceleration();
        Check(!api.Device()->Registry().Device()->StructureBytes,"Lamp AS drain");
    }
    if (std::getenv("HAZEL_TEST_SHEETS")) {
        auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
        ProbeSheets(api,root,layers);
        api.ReleaseAcceleration();
    }
    std::cout<<"INVENTORY sections="<<sections<<" visibility="<<visibility<<" unsupported="<<unsupported<<std::endl;
}
static void SurfaceStudies(MetalRendererAPI& api,const std::filesystem::path& folder,const char* study)
{
    auto ordinary=Project::LoadCandidate(std::filesystem::absolute(
        "examples/RenderingShowcase/RenderingShowcase-SurfaceDetail.hproj"));
    Check(bool(ordinary),"Missing SurfaceDetail");
    auto studio=ordinary->LoadScene(ordinary->GetConfig().StartScene);
    auto studioRoot=studio->SealRenderScene();
    auto cfg=Camera({3.8f,2.3f,5.5f},.785398185f,192);
    cfg.View=glm::lookAt(glm::vec3(3.8f,2.3f,5.5f),glm::vec3(.8f,.25f,-.4f),glm::vec3(0,1,0));
    cfg.Extent={320,180};
    cfg.Projection=glm::perspective(.785398185f,16.f/9,.1f,100.f);
    Check(studioRoot->Environment && !studioRoot->Images.empty(),"Expected textured studio");
    std::cout<<"STUDIO side="<<studioRoot->Environment->Background.Side<<std::endl;
    const bool longRun=std::getenv("HAZEL_PATH_COST")!=nullptr;
    if (study) {
        const bool timing=std::string(study).find("bench")==0;
        StudyFX(api,studioRoot,cfg,folder,"studio",timing);
        if (timing) return;
    } else {
        Render(api,studioRoot,cfg,longRun?128:4,folder,"studio");
        if (std::getenv("HAZEL_PATH_PRESENTATION")) {
            auto hd=cfg;
            hd.Extent={1280,720};
            Render(api,studioRoot,hd,16,folder,"studio720");
        }
        cfg.View[3].x+=.1f;
        Render(api,studioRoot,cfg,2,folder,"studio-moved");
    }
    auto imported=Project::LoadCandidate(std::filesystem::absolute(
        "examples/RenderingReference/RenderingReference-Direct-SurfaceConventions.hproj"));
    Check(bool(imported),"Missing imported surface project");
    auto surfaces=imported->LoadScene(imported->GetConfig().StartScene);
    cfg.View=glm::translate(glm::mat4(1),glm::vec3(0,0,-10));
    if (study) StudyFX(api,surfaces->SealRenderScene(),cfg,folder,"imported",false);
    else Render(api,surfaces->SealRenderScene(),cfg,longRun?64:4,folder,"imported");
}
static int Run(const std::filesystem::path& folder) try
{
    std::filesystem::create_directories(folder);
    Resources::Configure({"Hazel/Resources",".",folder});
    Font::Initialize();
    RenderCommand::Configure(RendererAPI::API::Metal);
    if (const auto* path=std::getenv("HAZEL_PATH_INVENTORY")) {
        Inventory(path);
        RenderCommand::Shutdown();
        Font::Shutdown();
        return 0;
    }
    auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    {
        auto project=Project::LoadCandidate(std::filesystem::absolute("examples/RenderingReference/RenderingReference-Cornell.hproj"));
        Check(bool(project),"Cannot open Cornell project");
        auto scene=project->LoadScene(project->GetConfig().StartScene);
        auto root=scene->SealRenderScene();
        Check(root->Instances.size()==9,"Cornell instance count");
        auto camera=Camera({0,1,3.55f},.785398185f,96);
        auto lamp=scene->GetEntityByUUID(7).GetComponent<TransformComponent>();
        Check(std::abs(lamp.Scale.x*lamp.Scale.z-.3348f)<1.e-6,"Cornell lamp changed");
        if (std::getenv("HAZEL_TEST_RECT_PATHS")) RectPaths(api,folder);
        else if (auto skin=std::getenv("HAZEL_TEST_SKIN")) SkinChecks(api,skin,folder);
        else if (std::getenv("HAZEL_TEST_RIGID")) RigidPopulation(api,*scene);
        else if (std::getenv("HAZEL_TEST_RIGID_MOTION")) RigidMotion(api,*scene,camera,folder);
        else if (auto day=std::getenv("HAZEL_TEST_RIGID_DAY")) RigidDay(api,day,folder);
        else if (std::getenv("HAZEL_TEST_STILL")) StillJobChecks::Run(api,project,scene,root,folder);
        else if (auto replay=std::getenv("HAZEL_TEST_RECONSTRUCTION")) ReconstructionStudy(api,folder,replay);
        else if (auto group=std::getenv("HAZEL_TEST_PATH_BENCH")) PathPerformance(api,root,folder,group);
        else if (auto mode=std::getenv("HAZEL_TEST_OPTICS")) {
            if (std::string(mode)=="ordered-day" && std::getenv("HAZEL_TEST_ORDERED_DAY"))
                StampDay(api,folder,std::getenv("HAZEL_TEST_ORDERED_DAY"));
            else if (std::string(mode)=="raw" || std::string(mode)=="absorption")
                OpticalChecks(api,folder,std::string(mode)=="absorption");
            else if (std::string(mode).find("curved")==0) CurvedStudy(api,folder,mode);
            else if (std::string(mode).find("advanced-")==0) AdvancedChecks(api,folder,std::string(mode).back());
            else if (std::string(mode)=="film-study" && std::getenv("HAZEL_TEST_FILM_PROJECT"))
                FilmStudy(api,folder,std::getenv("HAZEL_TEST_FILM_PROJECT"));
            else if (std::string(mode)=="bulk-film") BulkFilmChecks(api,folder);
            else if (std::string(mode)=="hollow") HollowChecks(api);
            else if (std::string(mode)=="wall-cost") WallCost(api);
            else if (std::string(mode)=="wall-study" && std::getenv("HAZEL_TEST_WALL_PROJECT"))
                WallStudy(api,folder,std::getenv("HAZEL_TEST_WALL_PROJECT"));
            else if (std::string(mode)=="rough") RoughChecks(api);
            else OpticalStudy(api,folder,mode);
        }
        else if (const auto* coverage=std::getenv("HAZEL_TEST_COVERAGE")) {
            if (std::string(coverage)=="cost") CoverageCost(api,folder);
            else if (std::string(coverage)=="stamps") StampChecks(api,folder);
            else CoverageChecks(api,folder,std::string(coverage)=="fx");
        } else if (const auto* study=std::getenv("HAZEL_TEST_PATH_FX")) {
            const bool timing=std::string(study).find("bench")==0;
            if (timing || std::string(study)=="quality") {
                if (!timing) {
                    camera.Extent={320,320};
                    StudyFX(api,root,camera,folder,"cornell",false);
                }
                SurfaceStudies(api,folder,study);
            } else ControlsFX(api,root,camera,folder);
        } else {
            Render(api,root,camera,8,folder,"cornell");
            const bool presentation=std::getenv("HAZEL_PATH_PRESENTATION")!=nullptr;
            if (!presentation) {
                Controls(api,folder);
                CheckJointLights(api,root);
                // Miss rays see FLT_MAX. A second addition overflows. The GPU
                // failure word must reject that candidate without replacing #1.
                auto hot=CreateRef<RenderRevision>(*root);
                hot->Presentation.Background=glm::vec4(std::numeric_limits<float>::max());
                auto away=Camera({0,1,-20},.785398185f,16);
                PathView overflow;
                overflow.Update(api,hot,away,false,2);
                Wait(api,overflow.Pending);
                overflow.Update(api,hot,away,false,2);
                auto valid=overflow.Completed;
                const auto deadline=Clock::now()+std::chrono::seconds(10);
                while (!overflow.Pending->Complete && Clock::now()<deadline) api.PollRays();
                bool rejected=false;
                try { overflow.Update(api,hot,away,true,2); }
                catch (const std::runtime_error& e) {
                    rejected=std::string(e.what()).find("Nonfinite path sum")!=std::string::npos;
                }
                Check(valid && valid->Samples==1 && rejected && overflow.Completed==valid &&
                      !overflow.Pending,"Failed GPU mean corrupted history");
                std::cout<<"PASS nonfinite candidate rejected"<<std::endl;
            }
            else {
                camera.Extent={320,320};
                Render(api,root,camera,64,folder,"box");
            }
            const bool longRun=std::getenv("HAZEL_PATH_COST")!=nullptr;
            if (longRun && !presentation) {
                camera.Seed=811;
                Render(api,root,camera,2048,folder,"reference");
                for (auto seed:{17,313,4903,17341}) {
                    camera.Seed=seed;
                    Render(api,root,camera,256,folder,"seed"+std::to_string(seed));
                }
                camera.Depth=1;
                Render(api,root,camera,256,folder,"direct");
                camera.Depth=4;
                camera.Extent={320,320};
                Render(api,root,camera,128,folder,"large");
                if (std::getenv("HAZEL_PATH_REFERENCE"))
                    Render(api,root,camera,4096,folder,"cornell-display");
            }
            SurfaceStudies(api,folder,nullptr);
        }
    }
    auto stats=api.Observe()->Snapshot();
    std::cout<<"NATIVE peak="<<stats.PeakNativeBytes<<" tracked="<<stats.PeakTrackedBytes<<std::endl;
    api.ReleaseAcceleration();
    auto device=api.Device()->Registry().Device();
    std::cout<<"PATH peak="<<api.GraphStats().Peak<<" live="<<device->LiveBytes<<std::endl;
    RenderCommand::Shutdown();
    Font::Shutdown();
    Check(!device->LiveBytes && !device->StructureBytes,"Path drain leak");
    std::cout<<"PASS path drain"<<std::endl;
    return 0;
} catch (...) {
    // A rejected batch must drain the scaler worker before static
    // destruction, while MetalFX and its framework dependencies are live.
    RenderCommand::Shutdown();
    Font::Shutdown();
    throw;
}
}
