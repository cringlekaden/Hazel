#pragma once
#include <iomanip>
#include <sstream>
#include "Hazel/Renderer/Scene/Daylight.h"
static void SkyFilterChecks(const Hazel::PreparedEnvironment& sky)
{
    using namespace Hazel;
    using D=glm::dvec3;
    constexpr double pi=3.141592653589793;
    // Uniform radiance must survive all levels. Only the irradiance carries pi.
    PreparedEnvironment unit;
    InspectDaylightFilter({.25f,1.5f,4.f},unit);
    auto invalid=[](const LightingImage& image) {
        try { image.Validate(); } catch (const std::runtime_error&) { return true; }
        return false;
    };
    auto damaged=unit.Specular;
    for (float value:{-1.f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN(),5e10f}) {
        damaged.Mips.back().back()=value;
        Check(invalid(damaged),"Accepted invalid last component");
    }
    LightingImage tail{1,LightingImageKind::BRDF,2,{{.4f,.2f,.4f,.2f,.4f,.2f,.4f}}};
    Check(invalid(tail),"Short BRDF table");
    tail.Mips[0].push_back(.2f);
    tail.Validate();
    tail.Mips[0].back()=.7f;
    Check(invalid(tail),"Unbounded BRDF pair");
    double dc=0,seam=0;
    for (auto* layer:{&unit.Background,&unit.Irradiance,&unit.Specular})
        for (auto& mip:layer->Mips)
            for (size_t i=0;i<mip.size();++i)
                dc=std::max(dc,std::abs(mip[i]/(D(.25,1.5,4.)[i%3]*(layer==&unit.Irradiance ? pi : 1.))-1));
    Check(dc<2e-5,"Sky filter broke constant energy");
    for (int i=0;i<3;++i) for (double t:{-.75,-.1,0.,.39,.92})
        for (double a:{-1.,1.}) for (double b:{-1.,1.}) {
            D d(0);
            d[i]=a;
            d[(i+1)%3]=b;
            d[(i+2)%3]=t;
            auto l=d,r=d;
            l[i]*=1.0000001;
            r[(i+1)%3]*=1.0000001;
            seam=std::max(seam,glm::length(SampleBackgroundCube(sky.Background,l)-SampleBackgroundCube(sky.Background,r)));
        }
    Check(seam<1e-4,"Sky seam");
    std::cout<<"FILTER unit="<<dc<<" seam="<<seam<<std::endl;

    // Independent spherical quadrature over the reconstructed visible source.
    // Integrate normalized GGX*NoL directly, without drawing half-vectors.
    constexpr unsigned count=65536;
    std::vector<std::pair<D,D>> samples;
    for (unsigned i=0;i<count;++i) {
        double mu=2.*(i+.5)/count-1, a=i*2.399963229728653, r=std::sqrt(1-mu*mu);
        D d(r*std::sin(a),mu,r*std::cos(a));
        samples.emplace_back(d,SampleBackgroundCube(sky.Background,d));
    }
    for (auto* texture:{&sky.Irradiance,&sky.Specular}) {
        bool diffuse=texture==&sky.Irradiance;
        for (unsigned level=diffuse ? 0 : 1;level<texture->Mips.size();++level) {
            auto side=texture->Side>>level;
            double worst=0,rel=0;
            for (unsigned face=0;face<6;++face) {
                unsigned x=side*3/8, y=side/3;
                D n=CubeDirection(face,(x+.5)/side,(y+.5)/side);
                double rough=diffuse ? 1. : double(level)/(texture->Mips.size()-1);
                double a2=std::pow(rough,4), total=0;
                D sum(0);
                for (const auto& pair:samples) {
                    double c=std::max(0.,glm::dot(n,pair.first));
                    double denominator=1+(a2-1)*(.5+.5*c);
                    double weight=c*a2/(denominator*denominator);
                    total+=weight;
                    sum+=weight*pair.second;
                }
                auto reference=sum/total*(diffuse ? pi : 1.);
                auto offset=3*((face*side+y)*side+x);
                auto data=texture->Mips[level].data()+offset;
                D measured(data[0],data[1],data[2]);
                worst=std::max(worst,glm::length(reference-measured));
                rel=std::max(rel,glm::length(reference-measured)/glm::length(reference));
            }
            std::cout<<"FILTER "<<(diffuse ? "diffuse" : "ggx")<<" level="<<level<<" rgb_norm="<<worst<<" relative="<<rel<<std::endl;
            Check(rel<.08,"Generated IBL quadrature error");
        }
    }
}

static void DaylightChecks(const char* input, const char* output)
{
    using namespace Hazel;
    std::ifstream f(input);
    std::ofstream result(output);
    std::string line;
    Check(bool(std::getline(f,line)),"Expected atmosphere ray CSV");
    result<<"haze,sun_deg,view_deg,az_deg,tr,tg,tb,lr,lg,lb\n"<<std::setprecision(15);
    while (std::getline(f,line)) {
        std::replace(line.begin(),line.end(),',',' ');
        std::istringstream stream(line);
        double haze,sun,view,az;
        Check(bool(stream>>haze>>sun>>view>>az),"Malformed atmosphere ray");
        auto ray=InspectAtmosphere(haze,sun,view,az);
        result<<haze<<','<<sun<<','<<view<<','<<az;
        for (auto color:{ray.Transmittance,ray.Single})
            for (int i=0;i<3;++i) result<<','<<color[i];
        result<<'\n';
    }
    result.close();
    Check(bool(result),"Atmosphere CSV write failed");
    for (int day:{1,81,172,266,355,366}) {
        for (float latitude:{-90.f,-89.99999f,-88.f,-85.f,-71.f,-45.f,0.f,45.f,71.f,85.f,88.f,89.99999f,90.f}) {
            DaylightSettings site;
            site.Latitude=latitude;
            site.Day=day;
            Check(SolarEventHour(site,SolarEvent::Noon)==12.,"Solar noon");
            for (auto event:{SolarEvent::FirstLight,SolarEvent::Evening,SolarEvent::Twilight}) {
                const float target=event==SolarEvent::Twilight ? -2.f : 5.f;
                const auto time=SolarEventHour(site,event);
                const bool crosses=EvaluateSun(site,0).Elevation<target && EvaluateSun(site,12).Elevation>target;
                Check(bool(time)==crosses,"Expected strict crossing, excluding poles and tangencies");
                if (!time) continue;
                const auto sun=EvaluateSun(site,*time);
                Check(std::abs(EvaluateSun(site,float(*time)).Elevation-target)<.00003f &&
                      (event==SolarEvent::FirstLight ? 0<*time && *time<12 : 12<*time && *time<24),
                      "Seasonal preset elevation or branch");
                site.North=90;
                Check(SolarEventHour(site,event)==time && glm::length(sun.ToSun-EvaluateSun(site,*time+24).ToSun)>1,
                      "North changed event time or failed to rotate the sun");
                site.North=0;
                if (latitude==45 && (day==172 || day==355))
                    std::cout<<"EVENT "<<day<<" "<<int(event)<<" "<<std::setprecision(10)<<*time<<std::endl;
            }
            site.Manual=true;
            for (auto event:{SolarEvent::FirstLight,SolarEvent::Noon,SolarEvent::Evening,SolarEvent::Twilight})
                Check(!SolarEventHour(site,event),"Manual mode exposed solar presets");
        }
    }
    DaylightSettings d;
    d.Linked=true;
    d.Latitude=0;
    Check(EvaluateSun(d,6).ToSun.x>.99999f && EvaluateSun(d,18).ToSun.x<-.99999f,"East/west sign");
    Check(EvaluateSun(d,12).ToSun.y>.99999f && EvaluateSun(d,-24).ToSun.y<-.99999f,"Zenith/wrap");
    d.Latitude=90; d.Day=172;
    Check(EvaluateSun(d,0).ToSun.y>.39f,"Polar day");
    d.North=90; d.Manual=true; d.Elevation=0; d.Azimuth=0;
    Check(EvaluateSun(d,1).ToSun.x>.99999f,"North adjustment");
    auto scene=CreateRef<Scene>();
    auto lamp=scene->CreateEntity("Sun");
    d.Sun=lamp.GetUUID();
    lamp.AddComponent<DirectionalLightComponent>();
    auto& settings=scene->Presentation();
    settings.SceneReferred=true;
    settings.Daylight=d;
    SceneSerializer writer(scene);
    auto saved=writer.CaptureAuthoredState();
    auto dawn=scene->SealRenderScene();
    Check(!dawn->Light && dawn->Environment && dawn->Environment->GeneratedSky,"Horizon leaking sunlight");
    settings.Daylight.Manual=false;
    settings.Daylight.Time=12;
    scene->SetDaylightPlaying(true);
    saved=writer.CaptureAuthoredState();
    auto noon=scene->SealRenderScene();
    scene->AdvanceDaylight(60);
    Check(scene->SolarTime()==13 && writer.CaptureAuthoredState()==saved,"Transient clock dirtied scene");
    scene->SetSolarTime(12);
    auto repeat=scene->SealRenderScene();
    Check(noon->Environment==repeat->Environment && noon->Light && noon->Light->Incident.r>0,"Static daylight reuse");
    auto copy=CreateRef<Scene>();
    SceneSerializer reader(copy);
    Check(reader.DeserializeText(writer.SerializeText()) && copy->Presentation()==settings,"Daylight round trip");
    // Linkage deliberately ignores parent rotations, but dropping the link
    // restores the exact authored travel axis, including both parent axes.
    auto parent=scene->CreateEntity("Pivot");
    scene->Reparent(lamp,parent,TransformPolicy::KeepLocal);
    auto& e=settings.Daylight;
    e.Manual=true;
    e.North=13;
    e.Elevation=37;
    e.Azimuth=61;
    auto linked=scene->SealRenderScene();
    Check(linked->Light && glm::length(linked->Light->ToLight-EvaluateSun(e,0).ToSun)<1e-6,"Manual orientation");
    auto& pivot=parent.GetComponent<TransformComponent>();
    pivot.Rotation={.34f,.79f,0};
    auto inherited=scene->SealRenderScene();
    Check(inherited->Light->ToLight==linked->Light->ToLight && inherited->Environment==linked->Environment,"Double parent rotation");
    inherited->Presentation.Validate();
    SkyFilterChecks(*linked->Environment);
    e.Linked=false;
    for (auto rotation:{glm::vec3(0),glm::vec3(1.5707963f,0,0),glm::vec3(0,-1.5707963f,0),glm::vec3(.25,.76,-.42)}) {
        pivot.Rotation=rotation;
        auto legacy=scene->SealRenderScene();
        auto z=glm::normalize(glm::vec3(scene->GetWorldTransform(lamp)[2]));
        Check(!legacy->Environment && glm::length(legacy->Light->ToLight-z)<1e-5,"Legacy light changed after unlink");
    }
    e.Linked=true;
    auto extra=scene->CreateEntity("Duplicate");
    extra.AddComponent<DirectionalLightComponent>();
    std::string problem;
    auto diagnostic=scene->SealRenderScene(&problem);
    Check(!problem.empty() && diagnostic->Diagnostic && !diagnostic->Light && !diagnostic->Environment,"Multiple light ambiguity");
    scene->DestroyEntity(extra);
    Check(scene->DaylightProblem().empty(),"Selection did not recover");
    e.Manual=false;
    e.Latitude=-90;
    e.Day=172;
    e.Rate=-120;
    e.Run=true;
    scene->ResetDaylight();
    scene->SetSolarTime(.5);
    // The authoring clock runs only on an explicit preview.
    scene->SetDaylightPlaying(true);
    scene->AdvanceDaylight(.5);
    Check(scene->SolarTime()==23.5 && EvaluateSun(e,12).Elevation<-23,"Reverse polar wrap");
    auto night=scene->SealRenderScene();
    scene->SetSolarTime(7);
    Check(!night->Light && night->Environment==scene->SealRenderScene()->Environment,"Polar night churn");
    scene->SetDaylightPlaying(false);
    scene->AdvanceDaylight(100);
    Check(scene->SolarTime()==7,"Pause advanced");
    bool nonfinite=false;
    try { scene->SetSolarTime(std::numeric_limits<double>::quiet_NaN()); }
    catch (const std::exception&) { nonfinite=true; }
    Check(nonfinite && scene->SolarTime()==7,"Clock accepted NaN");
    for (float haze:{.25f,3.f}) for (float angle:{-90.f,-.05f,0.f,.03f,.26f,13.123f,89.999f,90.f}) {
        e.Manual=true; e.Elevation=angle; e.Haze=haze;
        auto r=scene->SealRenderScene();
        r->Environment->Background.Validate();
        Check(bool(r->Light)==(angle>0),"Disk/horizon exposure");
    }
    e.Manual=false; e.Haze=1.f; e.Day=81; e.Latitude=36;
    auto a=scene->SealRenderScene();
    scene->SetSolarTime(17);
    auto b=scene->SealRenderScene();
    Check(a->Environment==b->Environment && a->EnvironmentInstance().Yaw!=b->EnvironmentInstance().Yaw &&
        a->Light->ToLight!=b->Light->ToLight,"Equal-altitude yaw reuse");
    auto unknown=SceneDefaults::Encode(settings);
    unknown["Daylight"]["Version"]=2;
    bool rejectedVersion=false;
    try { (void)SceneDefaults::ReadPresentation(unknown); }
    catch (const std::exception&) { rejectedVersion=true; }
    Check(rejectedVersion,"Unsupported daylight version accepted");
    lamp.GetComponent<DirectionalLightComponent>().Enabled=false;
    Check(!scene->DaylightProblem().empty(),"Disabled light accepted");
    auto invalid=dawn->Environment->Specular;
    invalid.Mips.pop_back();
    bool rejected=false;
    try { invalid.Validate(); } catch (...) { rejected=true; }
    Check(rejected,"Accepted incomplete prefilter");
    std::cout<<"PASS daylight, solar time, versioned scene, idle reuse, rejection and optical samples\n";
}
