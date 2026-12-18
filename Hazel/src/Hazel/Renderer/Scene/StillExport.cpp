#include "hzpch.h"
#include "StillExport.h"
#include "PathTrace.h"
#include "Hazel/Renderer/Color.h"
#include <include/lodepng.h>
#include <fstream>
#include <iomanip>
#include <random>
#include <cstdio>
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
}

glm::u8vec3 Display(glm::vec3 linear,float gain) {
    const auto color=Neutral(linear*gain);
    glm::u8vec3 encoded;
    for (unsigned k=0;k<3;++k)
        encoded[k]=static_cast<unsigned char>(std::lround(255.f*std::clamp(ColorSpace::ToSRGB(color[k]),0.f,1.f)));
    return encoded;
}

void Encode(Staging& files,StillFormat format,const StillSettings& cfg,RevisionIdentity root,
            const glm::vec3* rgb,const std::atomic<bool>& stop,std::optional<float> displayStops)
try {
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
        std::vector<unsigned char> bytes;
        auto error=lodepng::encode(bytes,display,w,h,LCT_RGB);
        if (error) throw std::runtime_error(lodepng_error_text(error));
        if (stop) return;
        auto out=Open(dir/"display.png");
        out.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
        out.close();
    }
    auto out=Open(dir/"render.txt");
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
    out.close();
} catch (const std::ios_base::failure&) {
    throw std::runtime_error("Could not write all still files. Check free space and folder permissions, then retry.");
}
}
