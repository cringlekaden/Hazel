#include "hzpch.h"
#include "StillExport.h"
#include "PathTrace.h"
#include "Hazel/Assets/AssetData.h"
#include "Hazel/Core/BuildIdentity.h"
#include <chrono>
#include <sstream>
#include <type_traits>
#ifdef HZ_PLATFORM_MACOS
#include <mach-o/ldsyms.h>
#include <mach-o/loader.h>
#include <uuid/uuid.h>
#endif
#include "Hazel/Renderer/Color.h"
#include <include/lodepng.h>
#include <fstream>
#include <iomanip>
#include <random>
#include <cstdio>
#include <cstdlib>
#include <cerrno>

namespace Hazel::StillOutput {
namespace fs=std::filesystem;
Staging::~Staging() {
    if (!Temporary.empty()) { std::error_code ec; fs::remove_all(Temporary,ec); }
}
void Staging::Publish() {
#ifdef HZ_PLATFORM_MACOS
    if (renamex_np(Temporary.c_str(),Destination.c_str(),RENAME_EXCL))
        throw fs::filesystem_error("Cannot publish still to a new directory",Destination,{errno,std::generic_category()});
    Temporary.clear();
#else
    throw std::runtime_error("Exclusive still publication unavailable on this platform");
#endif
}

namespace {
using Clock=std::chrono::steady_clock;
#ifdef HZ_PLATFORM_MACOS
// The executable already loaded into this process. Its link UUID does not
// identify a Git tree, an installed shader set, or the computer.
std::string ExecutableUUID() {
    const auto& header=_mh_execute_header;
    auto* next=reinterpret_cast<const unsigned char*>(&header)+sizeof(header);
    size_t left=header.sizeofcmds;
    for (uint32_t i=0;i<header.ncmds && left>=sizeof(load_command);++i) {
        const auto& cmd=*reinterpret_cast<const load_command*>(next);
        if (cmd.cmdsize<sizeof(cmd) || cmd.cmdsize>left) break;
        if (cmd.cmd==LC_UUID && cmd.cmdsize==sizeof(uuid_command)) {
            uuid_string_t uuid;
            uuid_unparse_lower(reinterpret_cast<const uuid_command*>(next)->uuid,uuid);
            return uuid;
        }
        left-=cmd.cmdsize;
        next+=cmd.cmdsize;
    }
    return "unavailable";
}
#endif

// Hash a defined subset, in submission order. No structure dumps,
// addresses, padding, monotonic generations, asset paths or live file reads.
std::string CameraLightingHash(const StillSettings& cfg,const RenderRevision& root) {
    std::string data;
    auto scalar=[&](auto n) {
        static_assert(std::is_arithmetic_v<decltype(n)>);
        data.append(reinterpret_cast<const char*>(&n),sizeof(n));
    };
    auto rgb=[&](glm::vec3 v) { scalar(v.x); scalar(v.y); scalar(v.z); };
    const auto& camera=cfg.Camera;
    for (const auto* matrix:{&camera.View,&camera.Projection})
        for (int i=0;i<4;++i) for (int j=0;j<4;++j) scalar((*matrix)[i][j]);
    scalar(camera.Identity); scalar(camera.LensID);
    scalar(uint8_t(cfg.ThinLens));
    if (cfg.ThinLens) { scalar(camera.PupilRadius()); scalar(camera.Physical->FocusDistance); }
    scalar(uint8_t(bool(root.Light)));
    if (root.Light) { rgb(root.Light->ToLight); rgb(root.Light->Incident); }
    scalar(uint64_t(root.LocalLights.size()));
    for (const auto& light:root.LocalLights) {
        scalar(light.Identity); rgb(light.Position); rgb(light.Incident); rgb(light.Direction);
        scalar(light.Range); scalar(light.InnerCos); scalar(light.OuterCos);
    }
    scalar(uint64_t(root.RectLights.size()));
    for (const auto& light:root.RectLights) {
        scalar(light.Identity); rgb(light.Position); rgb(light.X); rgb(light.Y);
        rgb(light.Normal); rgb(light.Radiance); scalar(light.Area);
    }
    const auto& env=root.EnvironmentInstance();
    scalar(env.Yaw); scalar(env.Gain); scalar(uint8_t(env.Lighting)); scalar(uint8_t(env.Background));
    rgb(glm::vec3(root.Presentation.Background));
    scalar(uint8_t(root.Presentation.Daylight.Linked));
    if (root.Presentation.Daylight.Linked) {
        scalar(root.SolarTime); scalar(root.SolarHaze); rgb(root.SolarAxis); rgb(root.AirMean);
        scalar(uint8_t(root.Presentation.Daylight.Aerial));
    }
    if (root.Environment) data+=root.Environment->Identity;
    return AssetHash(data);
}

// The pinned non-interlaced PNG filter uses 32-bit row bit counts
// and (row bytes + one filter byte) * height before converting to size_t.
constexpr bool FitsPNG(uint64_t width,uint64_t height) {
    return width*24+7<=UINT32_MAX && height<=UINT32_MAX/(width*3+1);
}
static_assert(FitsPNG(7680,4320) && !FitsPNG(200000000,1) && !FitsPNG(40000,40000));

// Match WorldPresentation.glsl neutral() and the final sRGB boundary. No raster effects.
glm::vec3 Neutral(glm::vec3 rgb) {
    const float low=std::min({rgb.r,rgb.g,rgb.b});
    rgb-=low<.08f ? low-6.25f*low*low : .04f;
    const float high=std::max({rgb.r,rgb.g,rgb.b});
    if (high<.76f) return rgb;
    const float compressed=1.f-.0576f/(high-.52f);
    return glm::mix(rgb*(compressed/high),glm::vec3(compressed),1.f-1.f/(1.f+.15f*(high-compressed)));
}
std::ofstream Open(const fs::path& path) {
    std::ofstream out;
    out.exceptions(std::ios::badbit|std::ios::failbit);
    out.open(path,std::ios::binary);
    out.imbue(std::locale::classic());
    return out;
}
void WriteExecution(const fs::path& dir,const StillSettings& cfg,const Execution& e,
                    const std::string& renderHash,double imageSeconds) {
    const auto& p=e.Completed;
    const auto& build=BuildIdentity::Current();
    auto out=Open(dir/"execution.txt");
    out<<std::setprecision(12)<<"Hazel Reference Execution 1"
       <<"\nrender_txt_sha256 "<<renderHash
       <<"\ncamera_lighting_sha256 "<<e.CameraLightingHash
       <<"\nenvironment "<<(e.HasEnvironment ? "prepared" : "none")<<" yaw_rad "<<e.Yaw
       <<" gain "<<e.Gain<<" lighting "<<e.Lighting<<" background "<<e.Background
       <<"\nbackground_rgb "<<e.Clear.r<<' '<<e.Clear.g<<' '<<e.Clear.b
       <<"\nengine \"Hazel Alpha v2\""
       <<"\nbuild "<<build.Configuration<<' '<<build.System<<' '<<build.Architecture
#ifdef HZ_PLATFORM_MACOS
       <<"\nexecutable_uuid "<<ExecutableUUID()
#endif
       <<"\nroute "<<(cfg.Route==StillRoute::CLI ? "CLI" : cfg.Route==StillRoute::Studio ? "Studio" : "API")
       <<"\nbackend "<<e.Backend<<"\ndevice "<<std::quoted(e.Device)<<"\napi "<<std::quoted(e.Driver)
       <<"\ntile_size "<<e.Tile.x<<' '<<e.Tile.y<<"\ntile_order "<<(e.Reverse ? "reverse" : "forward")
       <<"\ntiles "<<p.Tiles<<"\nprimary_samples "<<p.PixelSamples
       <<"\nrender_wall_s "<<p.Elapsed<<"\nprepare_s "<<p.Preparation<<"\nsampling_s "<<p.Rendering
       <<"\nassembly_s "<<e.Assembly<<"\ngpu_query_sum_s "<<p.Transport<<"\ngpu_query_max_s "<<p.MaxSubmission
       <<"\ncpu_submission_phases_sum_s "<<p.CPUEncode
       <<"\nhost_rgb_bytes "<<p.HostBytes<<"\nmax_packet_resident_bytes "<<e.MaxPacketBytes
       <<"\nmax_sum_bytes "<<p.SumBytes<<"\nmax_mean_bytes "<<p.MeanBytes<<"\nmax_as_scratch_bytes "<<p.ScratchBytes;
    if (p.Elapsed>0) out<<"\nprimary_samples_per_s "<<double(p.PixelSamples)/p.Elapsed;
    out<<"\nexport_images_s "<<imageSeconds<<'\n';
    out.close();
}
}

Execution Describe(const RendererAPI& api,const StillSettings& cfg,const RenderRevision& root,glm::uvec2 tile,bool reverse) {
    Execution e;
    const auto& caps=api.GetCapabilities();
    e.Backend=caps.Metal ? "Metal" : "unknown";
    e.Device=caps.Device;
    e.Driver=caps.Driver;
    e.CameraLightingHash=CameraLightingHash(cfg,root);
    e.Tile=tile;
    e.Reverse=reverse;
    const auto& env=root.EnvironmentInstance();
    e.Yaw=env.Yaw;
    e.Gain=env.Gain;
    e.Lighting=env.Lighting;
    e.Background=env.Background;
    e.HasEnvironment=bool(root.Environment);
    e.Clear=glm::vec3(root.Presentation.Background);
    return e;
}

glm::u8vec3 Display(glm::vec3 linear,float gain) {
    const auto color=Neutral(linear*gain);
    glm::u8vec3 encoded;
    for (unsigned k=0;k<3;++k)
        encoded[k]=static_cast<unsigned char>(std::lround(255.f*std::clamp(ColorSpace::ToSRGB(color[k]),0.f,1.f)));
    return encoded;
}

void Encode(Staging& files,StillFormat format,const StillSettings& cfg,const RevisionIdentity& root,
            const Execution& report,const glm::vec3* rgb,const std::atomic<bool>& stop,
            std::optional<float> displayStops)
try {
    const auto start=Clock::now();
    const auto& p=report.Completed;
    if (p.Phase!=StillPhase::Completed || p.Tiles!=p.TotalTiles ||
        p.PixelSamples!=uint64_t(cfg.Extent.x)*cfg.Extent.y*cfg.Samples)
        throw std::logic_error("Incomplete still execution record");
    const float stops=displayStops.value_or(cfg.Camera.ExposureStops);
    if (!(std::abs(stops)<=16) || (displayStops && format==StillFormat::PFM))
        throw std::invalid_argument("Choose a PNG exposure between -16 and +16 stops");
    if (format!=StillFormat::PFM && format!=StillFormat::PNG && format!=StillFormat::Both)
        throw std::invalid_argument("Select PFM, PNG or both");
    if (fs::exists(files.Destination)) throw std::runtime_error("Choose a new output directory");
    const auto dir=files.Destination.parent_path()/(".hazel-still-"+std::to_string(std::random_device{}()));
    if (!fs::create_directory(dir)) throw std::runtime_error("Cannot stage still output");
    files.Temporary=dir;
    const auto w=cfg.Extent.x,h=cfg.Extent.y;
    if (format!=StillFormat::PFM && !FitsPNG(w,h))
        throw std::invalid_argument("PNG scanlines exceed the encoder's limits. Export PFM instead.");
    if (format!=StillFormat::PNG) {
        auto out=Open(dir/"linear.pfm");
        out<<"PF\n"<<w<<" "<<h<<"\n-1.0\n";
        for (uint32_t y=h;y;--y) {
            if (stop) return;
            out.write(reinterpret_cast<const char*>(rgb+size_t(y-1)*w),std::streamsize(w)*12);
        }
        out.close();
    }
    if (format!=StillFormat::PFM) {
        std::vector<unsigned char> display(size_t(w)*h*3);
        const float gain=std::exp2(stops);
        for (uint32_t y=0;y<h;++y) {
            if (stop) return;
            for (uint32_t x=0;x<w;++x) {
                const auto i=size_t(y)*w+x;
                const auto color=Display(rgb[i],gain);
                for (unsigned k=0;k<3;++k) display[3*i+k]=color[k];
            }
        }
        if (stop) return;
        // The vector wrapper duplicates this malloc-backed encoded stream.
        // Keep the codec's original allocation through the write, even on error.
        unsigned char* raw=nullptr;
        size_t length=0;
        const auto error=lodepng_encode24(&raw,&length,display.data(),w,h);
        std::unique_ptr<unsigned char,decltype(&std::free)> bytes(raw,&std::free);
        if (error) throw std::runtime_error(lodepng_error_text(error));
        if (stop) return;
        // This codec version ignores failures adding the header or final chunk.
        lodepng::State header;
        unsigned width=0,height=0;
        if (length<45 || lodepng_inspect(&width,&height,&header,bytes.get(),length) ||
            width!=w || height!=h || !lodepng_chunk_type_equals(bytes.get()+length-12,"IEND"))
            throw std::runtime_error("Incomplete PNG output");
        auto out=Open(dir/"display.png");
        out.write(reinterpret_cast<const char*>(bytes.get()),std::streamsize(length));
        out.close();
    }
    if (stop) return;
    const double imageSeconds=std::chrono::duration<double>(Clock::now()-start).count();
    std::ostringstream out;
    out.exceptions(std::ios::badbit|std::ios::failbit);
    out.imbue(std::locale::classic());
    out<<std::setprecision(9)<<"Hazel Reference 1\nproject "<<std::quoted(cfg.Project.filename().generic_u8string())
       <<"\nscene "<<root.SceneIdentity<<" revision "<<root.Serial<<" accepted "<<root.AcceptedEpoch
       <<"\ncamera "<<cfg.Camera.Identity<<"\nlens_camera "<<cfg.Camera.LensID
       <<"\npresentation_tick "<<cfg.Camera.Tick<<"\npresentation_alpha "<<cfg.Camera.PresentationAlpha<<"\nsize "<<w<<' '<<h<<"\nspp "<<cfg.Samples
       <<"\nseed "<<cfg.Seed<<"\ndepth "<<cfg.Depth<<"\nlight "
       <<(root.SpatialLocals ? "hierarchical-primary-spatial" : "hierarchical")
       <<" contributions all roulette 3"
       <<"\nrandom_sequence pcg4d "<<PathSequenceRevision
       <<"\nlinear RGB Rec.709 FP32\ndisplay Neutral sRGB stops "<<stops;
    out<<"\ncaptured_stops "<<cfg.Camera.ExposureStops;
    if (cfg.ThinLens) {
        const auto& lens=*cfg.Camera.Physical;
        const double gate=lens.ActiveSensorHeightMM(double(w)/h);
        out<<"\nlens thin circular pcg4d 480 481 focal_mm "<<lens.FocalLengthMM<<" f_number "<<lens.Aperture
           <<" focus_m "<<lens.FocusDistance<<" radius_m "<<cfg.Camera.PupilRadius()
           <<" gate_mm "<<gate*w/h<<' '<<gate
           <<"\nexposure_source "<<(cfg.Camera.ExposureOverride ? "camera" : "scene")
           <<" compensation "<<cfg.Camera.CompensationStops<<" shutter_s "<<lens.ShutterSeconds<<" iso "<<lens.ISO;
    }
    if (root.DaylightGeneration)
        out<<"\nlinked_daylight 1 generation "<<root.DaylightGeneration<<" sun "<<root.Sun
           <<" solar_hours "<<root.Hour<<" haze "<<root.Haze<<" aerial "<<root.Aerial
           <<"\nto_sun "<<root.ToSun.x<<' '<<root.ToSun.y<<' '<<root.ToSun.z
           <<" incident "<<root.Incident.x<<' '<<root.Incident.y<<' '<<root.Incident.z;
    if (format==StillFormat::PFM) out<<"\npng_exposure none";
    else out<<"\npng_exposure "<<(displayStops ? "display" : "captured")
            <<"\napplied_png_stops "<<stops;
    auto matrix=[&](const char* name,const glm::mat4& a) {
        out<<'\n'<<name;
        for (int i=0;i<4;++i) for (int j=0;j<4;++j) out<<' '<<a[i][j];
    };
    matrix("view_columns",cfg.Camera.View);
    matrix("projection_columns",cfg.Camera.Projection);
    out<<'\n';
    const auto text=out.str();
    auto metadata=Open(dir/"render.txt");
    metadata<<text;
    metadata.close();
    if (stop) return;
    WriteExecution(dir,cfg,report,AssetHash(text),imageSeconds);
} catch (const std::ios_base::failure&) {
    throw std::runtime_error("Could not write all still files. Check free space and folder permissions, then retry.");
}
}
