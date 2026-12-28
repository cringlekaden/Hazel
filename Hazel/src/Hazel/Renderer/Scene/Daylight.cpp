#include "hzpch.h"
#include "Daylight.h"
#include "Hazel/Assets/Environment.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <stdexcept>

namespace Hazel
{
bool DaylightTraceEnabled()
{
    static const bool enabled=std::getenv("HAZEL_DAYLIGHT_TRACE") &&
        (std::getenv("HAZEL_SMOKE_FRAMES") || std::getenv("HAZEL_TEST_DAYLIGHT_PROJECT") ||
         std::getenv("HAZEL_TEST_RENDER_STUDIO"));
    return enabled;
}

void DaylightSettings::Validate() const
{
    auto valid=[](float x, float a, float b) { return x>=a && x<=b; };
    if (!valid(Time,0,24) || !valid(Rate,-240,240) || !valid(Latitude,-90,90) ||
        !valid(North,-360,360) || !valid(Haze,.25f,3) || !valid(Azimuth,-360,360) ||
        !valid(Elevation,-90,90) || Day<1 || Day>366)
        throw std::invalid_argument("Invalid linked daylight settings or solar time");
}
bool DaylightSettings::operator==(const DaylightSettings& b) const
{
    return Sun==b.Sun && Linked==b.Linked && Manual==b.Manual && Run==b.Run && Time==b.Time &&
        Rate==b.Rate && Latitude==b.Latitude && North==b.North && Haze==b.Haze &&
        Azimuth==b.Azimuth && Elevation==b.Elevation && Day==b.Day && Aerial==b.Aerial;
}
double SolarHour(double hour)
{
    if (!std::isfinite(hour)) throw std::invalid_argument("Nonfinite solar time");
    double value=std::fmod(hour,24.);
    return value<0 ? value+24. : value;
}
namespace
{
constexpr double Pi=3.14159265358979323846, Rad=Pi/180.;

double Declination(int day)
{
    return 23.44*Rad*std::sin(2*Pi*(day-81)/365.);
}
}

std::optional<double> SolarEventHour(const DaylightSettings& settings, SolarEvent event)
{
    settings.Validate();
    if (settings.Manual) return std::nullopt;
    if (event==SolarEvent::Noon) return 12.;
    const double latitude=settings.Latitude*Rad;
    const double dec=Declination(settings.Day);
    // Invert the up component from EvaluateSun. Test the open daily
    // range before division, including roundoff at either tangent and pole.
    const double target=std::sin((event==SolarEvent::Twilight ? -2. : 5.)*Rad);
    const double offset=target-std::sin(latitude)*std::sin(dec);
    const double amplitude=std::cos(latitude)*std::cos(dec);
    if (std::abs(offset)>=amplitude-1e-14) return std::nullopt;
    const double delta=std::acos(offset/amplitude)/(15*Rad);
    return SolarHour(event==SolarEvent::FirstLight ? 12.-delta : 12.+delta);
}

SolarPosition EvaluateSun(const DaylightSettings& settings, double hour)
{
    settings.Validate();
    double el=settings.Elevation*Rad, az=settings.Azimuth*Rad;
    if (!settings.Manual) {
        double lat=settings.Latitude*Rad, dec=Declination(settings.Day);
        double t=(SolarHour(hour)-12)*15*Rad;
        double east=-std::cos(dec)*std::sin(t);
        double north=std::cos(lat)*std::sin(dec)-std::sin(lat)*std::cos(dec)*std::cos(t);
        double up=std::sin(lat)*std::sin(dec)+std::cos(lat)*std::cos(dec)*std::cos(t);
        el=std::atan2(up,std::hypot(east,north));
        az=(std::abs(east)+std::abs(north)<1e-12 ? 0 : std::atan2(east,north));
    }
    az=std::remainder(az+settings.North*Rad,2*Pi);
    return {{float(std::cos(el)*std::sin(az)),float(std::sin(el)),float(-std::cos(el)*std::cos(az))},
            float(az/Rad),float(el/Rad),float(Pi*.5-az)};
}
namespace
{
using Vec3d=glm::dvec3;
constexpr double Radius=6360, Top=100, Eye=.002, Solar=6., G=.8;
const Vec3d Air(.005802,.013558,.0331), Ozone(.00065,.001881,.000085);

double Cosine(double sine) { return std::sqrt(std::max(0.,1.-sine*sine)); }
double Limb(double h) { return -std::sqrt(h*(2*Radius+h))/(Radius+h); }
// Solve the smaller positive root against ground, or exit through top.
// Rationalize the near root to avoid subtracting two planetary radii.
double Distance(double h, double mu)
{
    const double b=(Radius+h)*mu;
    if (mu<Limb(h)) {
        double c=h*(2*Radius+h);
        return c/(-b+std::sqrt(std::max(0.,b*b-c)));
    }
    double c=(Top-h)*(2*Radius+Top+h);
    double root=std::sqrt(b*b+c);
    return b>0 ? c/(root+b) : root-b;
}
double Altitude(double h, double mu, double t)
{
    const double d=h*(2*Radius+h)+t*(t+2*(Radius+h)*mu);
    return std::max(0.,d/(std::sqrt(Radius*Radius+d)+Radius));
}
Vec3d Density(double h)
{
    return {std::exp(-h/8.),std::exp(-h/1.2),std::max(0.,1.-std::abs(h-25.)/15.)};
}
Vec3d Tau(Vec3d column, double haze)
{
    return Air*column.x+Vec3d(.00444*haze*column.y)+Ozone*column.z;
}
// Two transmittance coordinates: sqrt altitude, distance above geometric
// horizon warped toward tangency. Entries store species columns in km.
struct Columns
{
    static constexpr int W=160, H=72;
    std::array<Vec3d,(W+1)*(H+1)> Data;
    Columns()
    {
        for (int y=0;y<=H;++y) {
            const double h=Top*y*y/(H*H), limb=Limb(h);
            for (int x=0;x<=W;++x) {
                const double mu=limb+(1-limb)*x*x/(W*W);
                double length=Distance(h,mu), last=0;
                Vec3d sum(0.);
                constexpr int steps=96;
                for (int i=1;i<=steps;++i) {
                    double end=length*i*i/(steps*steps);
                    sum+=Density(Altitude(h,mu,(last+end)*.5))*(end-last);
                    last=end;
                }
                Data[y*(W+1)+x]=sum;
            }
        }
    }
    Vec3d At(double h, double mu, double haze) const
    {
        double limb=Limb(h);
        if (mu<limb) return Vec3d(0);
        double u=W*std::sqrt(std::min(1.,(mu-limb)/(1-limb)));
        double v=H*std::sqrt(std::min(1.,h/Top));
        int x=std::min(int(u),W-1), y=std::min(int(v),H-1);
        auto row=[&](int i) { int j=i*(W+1)+x; return Data[j]+(Data[j+1]-Data[j])*(u-x); };
        return glm::exp(-Tau(row(y)*(1.-v+y)+row(y+1)*(v-y),haze));
    }
};
const Columns& OpticalDepth() { static const Columns data; return data; }

// Coordinates are shared by all viewpoints at the same altitude. Tabulate
// exp(-tau) once per air mass setting instead of per step of every sun edit.
struct Transmission
{
    static constexpr int W=Columns::W, H=Columns::H;
    std::array<Vec3d,(W+1)*(H+1)> Data;
    explicit Transmission(double haze)
    {
        const auto& source=OpticalDepth().Data;
        for (size_t i=0;i<Data.size();++i) Data[i]=glm::exp(-Tau(source[i],haze));
    }
    struct Row
    {
        double Horizon, Scale, Weight;
        int Base;
        explicit Row(double h)
        {
            Horizon=Limb(h);
            Scale=(W*W)/(1-Horizon);
            double v=H*std::sqrt(std::min(1.,h/Top));
            int y=std::min(int(v),H-1);
            Base=y*(W+1);
            Weight=v-y;
        }
    };
    Vec3d At(const Row& row, double mu) const
    {
        if (mu<row.Horizon) return Vec3d(0.);
        double u=std::sqrt(std::min(double(W*W),(mu-row.Horizon)*row.Scale));
        int x=std::min(int(u),W-1), i=row.Base+x;
        auto a=Data[i]+(Data[i+1]-Data[i])*(u-x);
        i+=W+1;
        auto b=Data[i]+(Data[i+1]-Data[i])*(u-x);
        return a+(b-a)*row.Weight;
    }
};

// Isotropic closure, following the angular-average idea of Hillaire (2020).
// Incoming sky at a scattering point varies with its altitude AND the local
// solar cosine, especially inside the planet's twilight shadow. The second
// order source is the angular mean of single scatter plus lit ground. Return
// fraction is the angular mean response to unit isotropic volume lighting.
struct AngularMean
{
    static constexpr int H=18, W=40;
    std::array<Vec3d,(H+1)*(W+1)> Mean{};
    double PeakReturn=0;
    AngularMean(const Transmission& t,double haze)
    {
        constexpr int rings=5, steps=18;
        const Transmission::Row ground(0);
        for (int y=0;y<=H;++y) {
            const double h=Top*y*y/(H*H);
            auto* row=&Mean[y*(W+1)];
            Vec3d fraction(0);
            for (int k=0;k<2*rings;++k) {
                int i=k%rings;
                // dOmega/4pi = dmu/2 dazimuth/2pi. Quadratic midpoints
                // concentrate samples near grazing. Two azimuths per ring.
                const double mu=(k<rings ? -1. : 1.)*(i+.5)*(i+.5)/(rings*rings);
                const double dw=(2*i+1)*.5/(rings*rings);
                const bool surface=mu<Limb(h);
                const double length=Distance(h,mu);
                Vec3d tr(1);
                auto accumulate=[&](double distance,double height,Vec3d weight,bool bottom) {
                    const Transmission::Row r(height);
                    const double inv=1/(Radius+height);
                    for (int x=0;x<=W;++x) {
                        const double u=(x-16)/24.;
                        const double sun=u*std::abs(u);
                        const double center=((Radius+h)+distance*mu)*sun*inv;
                        const double side=distance*Cosine(mu)*Cosine(sun)*.7071067811865475*inv;
                        if (bottom) {
                            row[x]+=weight*(t.At(ground,center-side)*std::max(0.,center-side)+
                                            t.At(ground,center+side)*std::max(0.,center+side));
                        } else {
                            row[x]+=weight*(t.At(r,center-side)+t.At(r,center+side));
                        }
                    }
                };
                double last=0;
                for (int j=1;j<=steps;++j) {
                    double f=double(j)/steps;
                    double end=length*(surface ? f*(2-f) : f*f);
                    double mid=.5*(end+last), h1=Altitude(h,mu,mid);
                    auto rho=Density(h1), beta=Tau(rho,haze);
                    auto next=tr*glm::exp(-beta*(end-last));
                    Vec3d gain=(tr-next)/beta*(Air*rho.x+Vec3d(.003996*haze*rho.y))*dw;
                    fraction+=gain;
                    accumulate(mid,h1,gain*(Solar/(8*Pi)),false);
                    last=end;
                    tr=next;
                }
                if (surface) accumulate(length,0,tr*(dw*.16*Solar/(2*Pi)),true);
            }
            PeakReturn=std::max({PeakReturn,fraction.r,fraction.g,fraction.b});
            if (!(PeakReturn<.98)) throw std::runtime_error("Unbounded atmospheric return");
            for (int x=0;x<=W;++x) row[x]/=Vec3d(1)-fraction;
        }
    }
    struct Row {
        double Weight;
        int Base;
        explicit Row(double h)
        {
            double v=H*std::sqrt(std::min(1.,h/Top));
            int y=std::min(int(v),H-1);
            Base=y*(W+1);
            Weight=v-y;
        }
    };
    Vec3d At(const Row& row,double mu) const
    {
        double u=std::clamp(16.+std::copysign(std::sqrt(std::abs(mu))*24.,mu),0.,double(W));
        int x=std::min(int(u),W-1), i=row.Base+x;
        auto a=Mean[i]+(Mean[i+1]-Mean[i])*(u-x);
        i+=W+1;
        auto b=Mean[i]+(Mean[i+1]-Mean[i])*(u-x);
        return a+(b-a)*row.Weight;
    }
};

struct Path
{
    struct Step {
        double Origin, Ray;
        Transmission::Row Sun{0};
        AngularMean::Row Sky{0};
        Vec3d Molecules, Aerosols;
    };
    static constexpr int N=48;
    std::array<Step,N> Steps;
    Path(double h,double mu,double haze)
    {
        const double length=Distance(h,mu);
        Vec3d trans(1);
        double start=0;
        for (int i=1;i<=N;++i) {
            double end=length*i*i/(N*N), mid=.5*(start+end);
            double height=Altitude(h,mu,mid);
            auto& step=Steps[i-1];
            step.Origin=(Radius+h)/(Radius+height);
            step.Ray=mid/(Radius+height);
            step.Sun=Transmission::Row(height);
            step.Sky=AngularMean::Row(height);
            Vec3d rho=Density(height), extinction=Tau(rho,haze);
            Vec3d next=trans*glm::exp(-extinction*(end-start));
            Vec3d weight=(trans-next)/extinction;
            step.Molecules=weight*Air*rho.x;
            step.Aerosols=weight*(.003996*haze*rho.y);
            trans=next;
            start=end;
        }
    }
    Vec3d Radiance(double sun,double phaseCos,const Transmission& t,const AngularMean* higher) const
    {
        double r=Solar*3/(16*Pi)*(1+phaseCos*phaseCos);
        double d=1+G*G-2*G*phaseCos;
        double m=Solar*(1-G*G)/(4*Pi*d*std::sqrt(d));
        Vec3d sum(0);
        for (const auto& p:Steps) {
            double solarMu=p.Origin*sun+p.Ray*phaseCos;
            auto incident=t.At(p.Sun,solarMu);
            sum+=incident*(p.Molecules*r+p.Aerosols*m);
            if (higher) sum+=higher->At(p.Sky,solarMu)*(p.Molecules+p.Aerosols);
        }
        return sum;
    }
};
}
AtmosphereRay InspectAtmosphere(double haze, double sun, double view, double azimuth)
{
    auto mu=std::sin(view*Rad), s=std::sin(sun*Rad);
    auto dot=mu*s+Cosine(mu)*Cosine(s)*std::cos(azimuth*Rad);
    return {OpticalDepth().At(Eye,s,haze),Path(Eye,mu,haze).Radiance(s,dot,Transmission(haze),nullptr)};
}

namespace
{
// Half-vault about the local solar meridian. Concentrate rows near the horizon.
constexpr int W=65, H=41, Ground=W*H, Size=64, Diffuse=16, Levels=5;
using Vault=std::array<glm::vec3,Ground+1>;
using V=glm::vec3;
struct Tap
{
    uint16_t Index;
    float Weight;
};
struct Projection
{
    std::vector<uint32_t> Ends;
    std::vector<Tap> Taps;
    // Gather normalized quadrature weights into four neighboring vault cells.
    // Collapse repeated cells once, independent of haze, clock or observer yaw.
    Projection()
    {
        // Avoid moving the packed angular kernels during first-use construction.
        Taps.reserve(1792*1024);
        Ends.reserve(6*(Size*Size*4/3+Diffuse*Diffuse));
        std::array<double,Ground+1> weights{};
        std::vector<int> touched;
        auto add=[&](int index,double weight) {
            if (weight<=0) return;
            if (!weights[index]) touched.push_back(index);
            weights[index]+=weight;
        };
        auto deposit=[&](Vec3d v,double weight) {
            if (v.y<0) { add(Ground,weight); return; }
            double x=std::atan2(std::abs(v.z),v.x)*(W-1)/Pi, y=std::sqrt(std::min(1.,v.y))*(H-1);
            int i=std::min(int(x),W-2), j=std::min(int(y),H-2);
            x-=i; y-=j;
            int base=j*W+i;
            add(base,weight*(1-x)*(1-y)); add(base+1,weight*x*(1-y));
            add(base+W,weight*(1-x)*y); add(base+W+1,weight*x*y);
        };
        auto layer=[&](int side,int level) {
            const int count=level==0 ? 0 : level==1 ? 64 : level==2 ? 128 : 256;
            const double r=double(level)/(Levels-1), alpha=r*r;
            std::vector<Vec3d> samples;
            for (int i=0;i<count;++i) {
                const double u=(i+.5)/count, a=2.399963229728653*i;
                // Sample the NDF projected around V=N, conditioned on N.L>0.
                double z=level==Levels-1 ? std::sqrt(u) :
                    2*(1-u/(1+alpha*alpha))/(1+(alpha*alpha-1)*u/(1+alpha*alpha))-1;
                samples.emplace_back(Cosine(z)*std::cos(a),Cosine(z)*std::sin(a),z);
            }
            for (int f=0;f<6;++f) for (int y=0;y<side;++y) for (int x=0;x<side;++x) {
                auto n=CubeDirection(f,(x+.5)/side,(y+.5)/side);
                if (!count) deposit(n,1.);
                else {
                    auto t=glm::normalize(glm::cross(std::abs(n.y)<.999 ? Vec3d(0,1,0) : Vec3d(1,0,0),n));
                    auto b=glm::cross(n,t);
                    for (auto d:samples) deposit(t*d.x+b*d.y+n*d.z,level==Levels-1 ? 1. : d.z);
                }
                double sum=0;
                for (int at:touched) sum+=weights[at];
                // For a cosine disk the projected lower hemisphere covers
                // exactly (1-N.y)/2. Integrate its sharp horizon analytically.
                const bool cosine=level==Levels-1 && sum>weights[Ground];
                const double ground=cosine ? .5*(1.-n.y) : 0.;
                const double scale=cosine ? (1.-ground)/(sum-weights[Ground]) : 1./sum;
                if (cosine && !weights[Ground] && ground>0)
                    Taps.push_back({Ground,float(ground)});
                for (int at:touched) {
                    const double mass=cosine && at==Ground ? ground : weights[at]*scale;
                    Taps.push_back({uint16_t(at),float(mass)});
                    weights[at]=0;
                }
                touched.clear();
                Ends.push_back(uint32_t(Taps.size()));
            }
        };
        layer(Size,0);
        layer(Diffuse,Levels-1);
        for (int i=1;i<Levels;++i) layer(Size>>i,i);
    }
    void Apply(const Vault& sky, PreparedEnvironment& out) const
    {
        uint32_t pixel=0, offset=0;
        auto project=[&](int side,float scale) {
            std::vector<float> data(6*side*side*3);
            for (size_t i=0;i<data.size();i+=3) {
                V value(0);
                uint32_t end=Ends[pixel++];
                for (;offset<end;++offset) value+=sky[Taps[offset].Index]*Taps[offset].Weight;
                for (int j=0;j<3;++j) data[i+j]=value[j]*scale;
            }
            return data;
        };
        out.Background={1,LightingImageKind::Background,Size,{project(Size,1)}};
        out.Irradiance={1,LightingImageKind::Irradiance,Diffuse,{project(Diffuse,float(Pi))}};
        out.Specular={2,LightingImageKind::Specular,Size,{out.Background.Mips[0]}};
        for (int i=1;i<Levels;++i) out.Specular.Mips.push_back(project(Size>>i,1));
    }
};
const Projection& Filters() { static const Projection projection; return projection; }

struct SkyBasis
{
    std::vector<Path> Paths;
    double Haze;
    Transmission T;
    AngularMean Higher;
    explicit SkyBasis(double haze):Haze(haze),T(haze),Higher(T,haze)
    {
        Paths.reserve(H);
        for (int y=0;y<H;++y) Paths.emplace_back(Eye,double(y*y)/((H-1)*(H-1)),haze);
    }
    Vault Integrate(double angle) const
    {
        Vault sky{};
        if (angle<=-18.) return sky; // no stars, moon or night emission
        double s=std::sin(angle*Rad), c=Cosine(s);
        Vec3d diffuse(0);
        for (int y=0;y<H;++y) {
            double mu=double(y*y)/((H-1)*(H-1));
            Vec3d row(0);
            for (int x=0;x<W;++x) {
                double dot=mu*s+Cosine(mu)*c*std::cos(Pi*x/(W-1));
                auto value=Paths[y].Radiance(s,dot,T,&Higher);
                sky[y*W+x]=V(value);
                row+=value*((x==0 || x==W-1) ? .5 : 1.);
            }
            diffuse+=row*(2*Pi/(W-1)*mu*2*y/((H-1)*(H-1))*(y==H-1 ? .5 : 1.));
        }
        // Distant, uniform Lambertian lower hemisphere. Include the ground
        // return only after integrating incident irradiance from the sky.
        Vec3d ground=.16/Pi*(diffuse+Solar*std::max(s,0.)*OpticalDepth().At(Eye,s,Haze));
        sky[Ground]=V(ground);
        return sky;
    }
};
std::atomic<uint64_t> NextDaylight{1};
}
void InspectDaylightFilter(glm::vec3 radiance, PreparedEnvironment& result)
{
    Vault flat;
    flat.fill(radiance);
    Filters().Apply(flat,result);
}
struct DaylightProvider::Cache
{
    std::unique_ptr<SkyBasis> Model;
    struct Knot { int Key=-1000; PreparedEnvironment Values; };
    std::array<Knot,3> Knots;
    unsigned Cursor=0;
    DaylightSample Active;
    const PreparedEnvironment& Get(int key)
    {
        for (auto& knot:Knots) if (knot.Key==key) return knot.Values;
        auto& knot=Knots[Cursor++%Knots.size()];
        PreparedEnvironment result;
        const auto a=DaylightTraceEnabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        const auto& kernels=Filters();
        const auto b=DaylightTraceEnabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        auto sky=Model->Integrate(.5*key);
        const auto c=DaylightTraceEnabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        kernels.Apply(sky,result);
        if (DaylightTraceEnabled()) {
            using Millis=std::chrono::duration<double,std::milli>;
            std::fprintf(stderr,"DAYLIGHT_KNOT key=%d init_ms=%.4f integrate_ms=%.4f filter_ms=%.4f kernel_bytes=%zu taps=%zu\n",
                key,Millis(b-a).count(),Millis(c-b).count(),Millis(std::chrono::steady_clock::now()-c).count(),
                kernels.Taps.capacity()*sizeof(Tap)+kernels.Ends.capacity()*sizeof(uint32_t),kernels.Taps.size());
        }
        knot.Values=std::move(result);
        knot.Key=key;
        return knot.Values;
    }
};
DaylightProvider::DaylightProvider():m_Cache(std::make_unique<Cache>()) {}
DaylightProvider::~DaylightProvider()=default;
DaylightSample DaylightProvider::Evaluate(const DaylightSettings& settings, double hour)
{
    const auto start=DaylightTraceEnabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    auto& c=*m_Cache;
    DaylightSample sample;
    sample.Hour=SolarHour(hour);
    sample.Haze=settings.Haze;
    sample.Sun=EvaluateSun(settings,sample.Hour);
    if (c.Active.Sky && c.Active.Haze==sample.Haze && (c.Active.Sun.Elevation==sample.Sun.Elevation ||
        (c.Active.Sun.Elevation<=-18 && sample.Sun.Elevation<=-18))) {
        sample.Sky=c.Active.Sky;
        sample.Incident=c.Active.Incident;
        sample.AirMean=c.Active.AirMean;
        sample.Generation=c.Active.Generation;
        return c.Active=sample;
    }
    if (!c.Model || c.Model->Haze!=sample.Haze) {
        c.Model=std::make_unique<SkyBasis>(sample.Haze);
        for (auto& knot:c.Knots) knot.Key=-1000;
        if (DaylightTraceEnabled())
            std::fprintf(stderr,"DAYLIGHT_TABLES cpu_ms=%.4f max_return=%.6f\n",
                std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),
                c.Model->Higher.PeakReturn);
    }
    double mu=std::sin(sample.Sun.Elevation*Rad);
    double edge=std::clamp(double(sample.Sun.Elevation)/.266,0.,1.);
    sample.Incident=V(Solar*edge*edge*(3-2*edge)*OpticalDepth().At(Eye,mu,sample.Haze));
    if (sample.Sun.Elevation>-18)
        sample.AirMean=V(c.Model->Higher.At(AngularMean::Row(Eye),mu));
    float key=std::max(-36.f,sample.Sun.Elevation*2);
    int lo=int(std::floor(key));
    auto count=c.Cursor;
    // Linear convolution commutes with blending. Copy before looking up the
    // other endpoint, since a reverse scrub may evict the first cached knot.
    auto env=std::make_shared<PreparedEnvironment>(c.Get(lo));
    if (key>lo) {
        const auto& upper=c.Get(lo+1);
        const float weight=key-lo;
        auto blend=[weight](LightingImage& a,const LightingImage& b) {
            for (size_t mip=0;mip<a.Mips.size();++mip) {
                auto& dst=a.Mips[mip];
                const auto& src=b.Mips[mip];
                for (size_t i=0;i<dst.size();++i) dst[i]+=weight*(src[i]-dst[i]);
            }
        };
        blend(env->Background,upper.Background);
        blend(env->Specular,upper.Specular);
        blend(env->Irradiance,upper.Irradiance);
    }
    env->Background.Validate(); env->Specular.Validate(); env->Irradiance.Validate();
    env->Identity="Hazel.LinkedDaylight.1";
    env->GeneratedSky=true;
    env->Producer="SunFrame.RGB.2";
    env->Generation=NextDaylight.fetch_add(1);
    if (DaylightTraceEnabled()) env->Seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
    sample.Sky=env;
    sample.Generation=env->Generation;
    if (DaylightTraceEnabled())
        std::fprintf(stderr,"DAYLIGHT generation=%llu hour=%.8f elevation=%.6f azimuth=%.6f haze=%.3f knots=%u ms=%.4f direct=%.6f,%.6f,%.6f\n",
            (unsigned long long)sample.Generation,sample.Hour,sample.Sun.Elevation,sample.Sun.Azimuth,
            sample.Haze,c.Cursor-count,env->Seconds*1000,sample.Incident.r,sample.Incident.g,sample.Incident.b);
    return c.Active=sample;
}
}
