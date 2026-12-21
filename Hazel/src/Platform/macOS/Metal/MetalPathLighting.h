#pragma once
#include "Hazel/Renderer/Scene/LightSampling.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Renderer/Scene/RenderRevision.h"
#include <algorithm>
#include <cmath>

namespace Hazel::PathLighting
{
struct Camera
{
    glm::vec4 Origin, Forward, Right, Up;
    glm::uvec4 Frame, Control;
    glm::vec4 Environment, Clear;
    glm::vec4 SolarDisk{}, SolarBeam{}, AirSource{};
};
struct SkyCell
{
    glm::vec4 Value;
    float Threshold=1;
    uint32_t Alias=0;
    glm::uvec2 Reserved{};
};
static_assert(sizeof(Camera)==176 && offsetof(Camera,SolarDisk)==128 && offsetof(Camera,Control)==80 &&
               sizeof(SkyCell)==32 && offsetof(SkyCell,Alias)==20);

// CompletedCells and Generation are written after the worker's final
// copy. Inspect them on the device thread only after future::get.
struct SkyReceipt
{
    std::weak_ptr<const PreparedEnvironment> Source;
    double Integral=0;
    size_t CompletedCells=0;
    uint64_t Generation=0;

    bool Ready(const Ref<const PreparedEnvironment>& requested,size_t bytes) const
    {
        if (!requested || Source.lock()!=requested || Generation!=requested->Generation ||
            (requested->GeneratedSky && !Generation) || !std::isfinite(Integral) || Integral<0)
            return false;
        const size_t n=requested->Background.Side;
        return n && n<=512 && CompletedCells==6*n*n && bytes/sizeof(SkyCell)>=CompletedCells;
    }
};

// For a linear, uncooked image, zero blue everywhere is invariant under
// generated mip reduction, wrap and interpolation. Never infer this from
// selected UVs or the uncompressed fallback of an independently cooked chain.
using DielectricMaps = std::vector<std::weak_ptr<const AcceptedImage>>;
inline bool ProvenDielectric(const MaterialDefinition& m,const RenderRevision& root,
                             DielectricMaps& current,const DielectricMaps* prior=nullptr)
{
    if (!m.ThicknessFactor || !m.TransmissionFactor || !m.Metallic || !m.IridescenceFactor) return false;
    const auto& map=m.Textures[unsigned(MaterialTexture::MetallicRoughness)];
    auto it=root.Images.find(map.Image);
    if (map.Image.empty() || it==root.Images.end()) return false;
    const auto& image=it->second.Value;
    if (!image || image->Cooked) return false;
    auto known=[&](const DielectricMaps& list) {
        return std::any_of(list.begin(),list.end(),[&](const auto& entry){return entry.lock()==image;});
    };
    if (known(current)) return true;
    if (!prior || !known(*prior)) {
        auto data=Texture2D::ReadImage(image->Snapshot,ImageFormat::RGBA8);
        if (data.Pixels.empty()) return false;
        for (size_t i=2;i<data.Pixels.size();i+=4) if (data.Pixels[i]) return false;
    }
    current.emplace_back(image);
    return true;
}

inline const char* Unsupported(const MaterialDefinition& m,bool paired=false,bool provenDielectric=false)
{
    if (m.Model!=MaterialModel::MetallicRoughness) return "unlit shading";
    if (m.DiffuseTransmissionFactor) return "diffuse transmission";
    if ((!m.TransmissionFactor && m.HasVolumeProperties()) || m.Dispersion) return "volume or dispersion";
    if (m.AnisotropyStrength && (m.TransmissionFactor || m.Roughness<.001f))
        return "anisotropic transmission or singular anisotropy";
    if (m.ClearcoatFactor && m.TransmissionFactor && (paired || m.ThicknessFactor || m.Metallic))
        return "clearcoat on metallic, solid or paired glass";
    if (m.HasSheen() && (m.Metallic || m.TransmissionFactor || m.AnisotropyStrength || m.IridescenceFactor))
        return "sheen with metal, transmission, anisotropy or film";
    const bool bulkFilm=m.ThicknessFactor && m.IridescenceFactor;
    const bool metal=m.Metallic && !(bulkFilm && provenDielectric);
    if (m.IridescenceFactor) {
        if (m.AnisotropyStrength || m.HasSpecularFactors() ||
            !m.Textures[unsigned(MaterialTexture::SpecularColor)].Image.empty() ||
            !m.Textures[unsigned(MaterialTexture::SpecularWeight)].Image.empty())
            return "iridescence with anisotropy or custom specular";
        if (m.IridescenceIOR>4 || !(m.IndexOfRefraction>1 && m.IndexOfRefraction<=4))
            return "iridescence outside qualified IOR range";
        if (m.TransmissionFactor && bulkFilm && metal)
            return "metallic bulk film (requires zero metallic factor or a wholly dielectric uncooked metallic-roughness map)";
        if (m.TransmissionFactor && ((paired && !bulkFilm) || metal || m.TransmissionFactor!=1 ||
            !m.Textures[unsigned(MaterialTexture::Transmission)].Image.empty()))
            return "iridescence on paired, metallic or non-unit transmission";
    }
    if (m.TransmissionFactor) {
        auto map=[&](MaterialTexture role){ return !m.Textures[unsigned(role)].Image.empty(); };
        const bool sheet=paired && !m.ThicknessFactor;
        if (sheet && m.Roughness!=0) return "rough parallel sheet";
        if (metal && (sheet || m.ThicknessFactor || m.IndexOfRefraction==1))
            return "metallic solid, parallel sheet or equal-IOR transmission";
        if (!(m.IndexOfRefraction>=1 && m.IndexOfRefraction<=4)) return "unsupported glass IOR (require 1 to 4)";
        if (m.HasSpecularFactors() || map(MaterialTexture::SpecularColor) ||
            map(MaterialTexture::SpecularWeight)) return "modified glass specular";
        if ((sheet || m.ThicknessFactor) && map(MaterialTexture::Normal)) return "solid or paired normal map";
        if (!m.ThicknessFactor && (std::isfinite(m.AttenuationDistance) || m.AttenuationColor!=glm::vec3(1)))
            return "attenuation without a closed medium";
        if (m.Alpha==MaterialAlpha::Blend) return "blended transmission";
        if (m.ThicknessFactor || paired) {
            if (m.TransmissionFactor!=1 || map(MaterialTexture::Transmission) ||
                (!bulkFilm && (glm::vec3(m.BaseColor)!=glm::vec3(1) || map(MaterialTexture::BaseColor))) ||
                m.Alpha!=MaterialAlpha::Opaque || m.Emissive!=glm::vec3(0))
                return "mixed, masked, tinted or emissive solid/paired glass";
            if (paired && !m.ThicknessFactor && !m.DoubleSided) return "one-sided paired sheet";
        }
    }
    return nullptr;
}

// Walker alias table over piecewise constant cube cells. Integrate the exact
// solid angle between corners before normalizing in double precision.
inline std::vector<SkyCell> Distribution(const LightingImage& image,double* integral=nullptr)
{
    image.Validate();
    if (image.Kind!=LightingImageKind::Background) throw std::invalid_argument("Expected background cube");
    const unsigned n=image.Side, count=6*n*n;
    std::vector<SkyCell> cells(count);
    std::vector<double> weights(count);
    std::vector<double> corners((n+1)*(n+1));
    for (unsigned y=0;y<=n;++y) for (unsigned x=0;x<=n;++x) {
        double a=2.*x/n-1,b=2.*y/n-1;
        corners[y*(n+1)+x]=std::atan2(a*b,std::sqrt(1+a*a+b*b));
    }
    const auto& data=image.Mips.at(0);
    double sum=0;
    for (unsigned i=0;i<count;++i) {
        auto& v=cells[i].Value;
        v={data[3*i],data[3*i+1],data[3*i+2],0};
        unsigned j=(i/n%n)*(n+1)+i%n;
        double omega=corners[j]+corners[j+n+2]-corners[j+1]-corners[j+n+1];
        sum+=weights[i]=omega*(.2126*v.x+.7152*v.y+.0722*v.z);
    }
    if (integral) *integral=sum;
    // dimension() samples the centers of 2^23 intervals. A positive
    // threshold below half an interval otherwise has no reachable outcome.
    constexpr double bins=8388608.;
    bool tiny=false;
    std::vector<unsigned> small,large;
    for (unsigned i=0;i<count;++i) {
        double mass=sum>0 ? weights[i]/sum : 1./count;
        cells[i].Value.w=float(mass);
        weights[i]=mass*count;
        tiny |= weights[i]>0 && weights[i]<1./bins;
        (weights[i]<1 ? small : large).push_back(i);
    }
    while (!small.empty() && !large.empty()) {
        unsigned i=small.back(),j=large.back();
        small.pop_back(); large.pop_back();
        cells[i].Threshold=float(weights[i]);
        cells[i].Alias=j;
        weights[j]-=1-weights[i];
        (weights[j]<1 ? small : large).push_back(j);
    }
    // Reconstruct the actual 23-bit midpoint intervals, including ties.
    // Keep the legacy reverse density in Value.w for the frozen uniform
    // stream. Both laws share the same immutable cube across camera changes.
    std::fill(weights.begin(),weights.end(),0.);
    for (unsigned i=0;i<count;++i) {
        auto& cell=cells[i];
        const double minimum=tiny && glm::vec3(cell.Value)!=glm::vec3(0) ? 1. : 0.;
        const double q=std::max(minimum,std::ceil(cell.Threshold*bins-.5))/bins;
        if (tiny) cell.Threshold=float(q);
        weights[i]+=q;
        weights[cell.Alias]+=1-q;
    }
    for (unsigned i=0;i<count;++i) {
        const float realized=float(weights[i]/count);
        cells[i].Reserved.x=glm::floatBitsToUint(realized);
        if (tiny) cells[i].Value.w=realized;
    }
    return cells;
}
}
