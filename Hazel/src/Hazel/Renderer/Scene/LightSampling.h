#pragma once
#include "PathTrace.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Renderer/Scene/RenderRevision.h"
#include <algorithm>
#include <cmath>
#include <fstream>

namespace Hazel::PathLighting
{
// All indices are scoped to one immutable ordered revision. The first Count
// words identify analytic ordinals, (section, primitive) or the last sky leaf.
// Then alias ranges, an optional local descriptor and three vec4s per analytic.
// A rectangle's front section is one leaf. Bit 31 of its reverse offset
// marks two equal-area triangles sharing that leaf (see RayQuery.slang).
// The forward key stores its first triangle. Ordinary offsets fit in 22 bits.
inline constexpr uint32_t RectSection=0x80000000u;
using Word=glm::uvec4;
static_assert(sizeof(Word)==16);
struct Table
{
    std::vector<Word> Words;
    std::vector<uint32_t> First;
    uint32_t Count=0, RootSize=0;
};

struct Range
{
    uint32_t Start, Count;
    double Weight;
};

// Realized mass includes integer threshold rounding, even for extreme ratios.
// A small uniform component preserves proposals missed by texture quadrature.
inline std::vector<double> Alias(std::vector<Word>& words,const std::vector<Range>& entries,double uniform)
{
    const uint32_t n=uint32_t(entries.size()),base=uint32_t(words.size());
    if (!n) throw std::invalid_argument("Empty light range");
    double sum=0;
    for (auto& e:entries) {
        if (!(e.Weight>=0)) throw std::invalid_argument("Invalid light power");
        sum+=e.Weight;
    }
    if (!std::isfinite(sum)) throw std::invalid_argument("Light power overflow");
    std::vector<double> scaled(n),mass(n);
    std::vector<uint32_t> small,large;
    for (uint32_t i=0;i<n;++i) {
        auto& e=entries[i];
        scaled[i]=sum>0 ? uniform+(1-uniform)*n*(e.Weight/sum) : 1;
        (scaled[i]<1 ? small : large).push_back(i);
        words.emplace_back(0,base+i,e.Start,e.Count);
    }
    constexpr double bins=4294967296.;
    while (!small.empty() && !large.empty()) {
        uint32_t i=small.back(),j=large.back();
        small.pop_back(); large.pop_back();
        words[base+i].x=uint32_t(std::clamp(std::round(scaled[i]*bins),1.,bins-1));
        words[base+i].y=base+j;
        scaled[j]-=1-scaled[i];
        (scaled[j]<1 ? small : large).push_back(j);
    }
    for (uint32_t i=0;i<n;++i) {
        auto& b=words[base+i];
        double q=b.x/bins;
        mass[i]+=q/n;
        mass[b.y-base]+=(1-q)/n;
    }
    return mass;
}

inline double Luma(glm::dvec3 v) { return glm::dot(v,glm::dvec3(.2126,.7152,.0722)); }

// Proxy only. A bounded RGBA fallback mip avoids decoding full BC7 chains.
// The path always evaluates the actual accepted texture at its ray footprint.
struct Proxy
{
    TextureImage Data;
    MaterialImage Map;
    Proxy(const RenderRevision& root,const MaterialImage& map) : Map(map) {
        if (map.Image.empty()) return;
        const auto& image=*root.Images.at(map.Image).Value;
        if (image.Cooked) {
            std::ifstream file(image.Snapshot,std::ios::binary);
            const auto& levels=image.Cooked->Levels;
            auto it=std::find_if(levels.begin(),levels.end(),[](auto& m){return std::max(m.Width,m.Height)<=256;});
            if (it==levels.end()) throw std::invalid_argument("Incomplete light importance mip chain");
            const auto& mip=*it;
            Data={mip.Width,mip.Height,ImageFormat::RGBA8,ReadCookedTextureLevel(file,mip.RGBA8)};
        } else Data=Texture2D::ReadImage(image.Snapshot,ImageFormat::RGBA8);
        if (Data.Pixels.empty()) throw std::runtime_error("Missing light importance pixels");
    }
    glm::dvec4 Sample(glm::dvec2 uv) const {
        if (Data.Pixels.empty()) return glm::dvec4(1);
        auto index=[](double x,unsigned n,TextureWrap wrap) {
            if (wrap==TextureWrap::ClampToEdge) x=std::clamp(x,0.,1.);
            else if (wrap==TextureWrap::MirroredRepeat) x=1-std::abs(1-(x-2*std::floor(x*.5)));
            else x-=std::floor(x);
            return std::min(unsigned(x*n),n-1);
        };
        const auto& coord=Map.Coordinates;
        uv=glm::dmat2(coord.LinearTransform())*uv+glm::dvec2(coord.Offset);
        auto* p=&Data.Pixels[4*(index(uv.y,Data.Height,Map.T)*Data.Width+index(uv.x,Data.Width,Map.S))];
        auto linear=[](double x){ x/=255; return x<=.04045 ? x/12.92 : std::pow((x+.055)/1.055,2.4); };
        return {linear(p[0]),linear(p[1]),linear(p[2]),p[3]/255.};
    }
};

inline double TrianglePower(const MaterialDefinition& m,const Proxy& emission,const Proxy& base,
                            const MeshVertex& a,const MeshVertex& b,const MeshVertex& c,glm::dmat3 world)
{
    auto edge=[&](const MeshVertex& v){return world*(glm::dvec3(v.Position)-glm::dvec3(a.Position));};
    double area=.5*glm::length(glm::cross(edge(b),edge(c)));
    double mean=0;
    for (int k=0;k<3;++k) {
        glm::dvec3 w(1./6);
        w[k]=2./3;
        auto sample=[&](const Proxy& p) {
            auto uv=[&](auto& v){return glm::dvec2(p.Map.Coordinates.Set ? v.UV1 : v.UV);};
            return p.Sample(w.x*uv(a)+w.y*uv(b)+w.z*uv(c));
        };
        double alpha=1;
        if (m.Alpha!=MaterialAlpha::Opaque) {
            alpha=sample(base).a*m.BaseColor.a*glm::dot(w,glm::dvec3(a.Color.a,b.Color.a,c.Color.a));
            alpha=m.Alpha==MaterialAlpha::Mask ? double(alpha>=m.AlphaCutoff) : std::clamp(alpha,0.,1.);
        }
        mean+=alpha*Luma(glm::dvec3(sample(emission))*glm::dvec3(m.Emissive))/3;
    }
    return area*std::acos(-1.)*(m.DoubleSided ? 2 : 1)*mean*m.EmissiveStrength;
}

inline double ProjectedDisk(const RenderRevision& root)
{
    glm::dvec3 lo(INFINITY),hi(-INFINITY);
    for (auto& item:root.Instances) {
        auto& draw=item->Draw;
        auto box=draw.BoundsForDraw();
        for (unsigned k=0;k<8;++k) {
            glm::dvec3 p=glm::dmat4(draw.World)*glm::dvec4(k&1?box.Max.x:box.Min.x,k&2?box.Max.y:box.Min.y,
                                                         k&4?box.Max.z:box.Min.z,1);
            lo=glm::min(lo,p); hi=glm::max(hi,p);
        }
    }
    return std::acos(-1.)*.25*glm::dot(hi-lo,hi-lo);
}

// Analytic poses live in the final three words per light. Movement alone
// changes neither alias thresholds nor the reverse MIS masses.
inline void WriteAnalyticPoses(Word* payload,const RenderRevision& root,glm::dvec3 origin)
{
    if (root.Light) {
        payload[2]=glm::floatBitsToUint(glm::vec4(root.Light->ToLight,0));
        payload+=3;
    }
    for (const auto& l:root.LocalLights) {
        payload[0]=glm::floatBitsToUint(glm::vec4(glm::vec3(glm::dvec3(l.Position)-origin),l.Range));
        payload[2]=glm::floatBitsToUint(glm::vec4(l.Direction,l.OuterCos));
        payload+=3;
    }
}

inline bool SameAnalyticPower(const RenderRevision& a,const RenderRevision& b)
{
    if (bool(a.Light)!=bool(b.Light) || a.LocalLights.size()!=b.LocalLights.size()) return false;
    if (a.Light && a.Light->Incident!=b.Light->Incident) return false;
    for (size_t i=0;i<a.LocalLights.size();++i) {
        auto& x=a.LocalLights[i]; auto& y=b.LocalLights[i];
        if (x.Incident!=y.Incident || x.Range!=y.Range || x.InnerCos!=y.InnerCos || x.OuterCos!=y.OuterCos)
            return false;
    }
    return true;
}

// Pass a copy only between SamePathTopology revisions. Accepted material,
// image, triangle and section identity are fixed by that contract. Translation
// cancels in area. Each changed linear transform gets a fresh vector.
struct AreaPower
{
    glm::mat3 Basis{1};
    Ref<const std::vector<double>> Values;
};
using AreaPowers=std::vector<AreaPower>;

inline Table Build(const RenderRevision& root,glm::dvec3 origin,bool sky,LightSampler mode,double integral,
                   AreaPowers* powers=nullptr)
{
    Table t;
    const bool weighted=mode!=LightSampler::Uniform;
    const double pi=std::acos(-1.);
    const double disk=weighted && (sky || root.Light) ? ProjectedDisk(root) : 0;
    std::vector<Word> payload;
    std::vector<Range> leaves,meshes,classes;
    auto leaf=[&](Word key,double weight) {
        if (weighted) leaves.push_back({uint32_t(t.Words.size()),0,weight});
        t.Words.push_back(key);
    };
    auto analytic=[&](unsigned kind,glm::vec4 incident,double weight) {
        leaf({kind,uint32_t(payload.size()),0,0},weight);
        payload.resize(payload.size()+3,Word(0));
        payload[payload.size()-2]=glm::floatBitsToUint(incident);
    };
    if (root.Light) {
        auto& sun=*root.Light;
        analytic(0,{sun.Incident,0},disk*Luma(sun.Incident));
    }
    const uint32_t locals=uint32_t(t.Words.size());
    for (auto& l:root.LocalLights) {
        // Integrated smoothstep cone. Approximate radial flux at R/4,
        // including the centimetre core and finite range window.
        double angle=l.OuterCos<0 ? 4*pi : 2*pi*(1-.5*(double(l.InnerCos)+l.OuterCos));
        double r2=double(l.Range)*l.Range/16,core=r2/(r2+.0001);
        double weight=Luma(l.Incident)*angle*core*core*core*std::pow(1-1./256,2);
        analytic(1,{l.Incident,l.InnerCos},weight);
    }
    const uint32_t areas=uint32_t(t.Words.size());
    for (auto& item:root.Instances) {
        auto& draw=item->Draw;
        const auto& g=draw.Geometry->Geometry; // Deforming emitters are rejected at admission.
        for (size_t i=0;i<draw.Materials.size();++i) {
            auto& m=*draw.Materials[i];
            uint32_t row=uint32_t(t.First.size()),start=uint32_t(t.Words.size());
            t.First.push_back(start);
            if (!m.EmissiveStrength || m.Emissive==glm::vec3(0)) continue;
            const auto& part=g.Primitives.at(i);
            uint32_t count=part.IndexCount/3;
            if (draw.RectPanel) {
                if (i!=0 || count!=2 || m.DoubleSided || m.Alpha!=MaterialAlpha::Opaque)
                    throw std::invalid_argument("Rectangle needs one opaque, one-sided, two-triangle emitting section");
                t.First.back() |= RectSection;
            }
            if (!count) continue;
            const uint32_t proposals=draw.RectPanel ? 1u : count;
            if (start+proposals>4194304) throw std::invalid_argument("Too many emissive triangles");
            const glm::mat3 basis(draw.World);
            AreaPower* cache=nullptr;
            if (weighted && powers) {
                if (powers->size()<=row) powers->resize(row+1);
                cache=&powers->at(row);
            }
            const bool reuse=cache && cache->Values && cache->Basis==basis && cache->Values->size()==count;
            auto fresh=cache && !reuse ? CreateRef<std::vector<double>>(count) : nullptr;
            Proxy emission(root,weighted && !reuse ? m.Textures[unsigned(MaterialTexture::Emissive)] : MaterialImage{});
            Proxy base(root,weighted && !reuse && m.Alpha!=MaterialAlpha::Opaque ? m.Textures[0] : MaterialImage{});
            double total=0;
            for (uint32_t j=0;j<count;++j) {
                auto v=[&](unsigned k)->const MeshVertex& {return g.Vertices.at(g.Indices.at(part.FirstIndex+3*j+k));};
                double w=reuse ? (*cache->Values)[j] : weighted ?
                    TrianglePower(m,emission,base,v(0),v(1),v(2),glm::dmat3(basis)) : 0;
                if (fresh) (*fresh)[j]=w;
                if (!draw.RectPanel) leaf({2,row,j,0},w);
                total+=w;
            }
            if (fresh) *cache={basis,std::move(fresh)};
            if (draw.RectPanel) leaf({2,row,0,0},total);
            meshes.push_back({start,proposals,total});
        }
    }
    if (sky) leaf({3,0,0,0},disk*integral*root.EnvironmentInstance().Gain);
    t.Count=uint32_t(t.Words.size());
    constexpr double support=1./1024;
    auto assign=[&](uint32_t id,double p){ t.Words[id].w=glm::floatBitsToUint(float(p)); };
    if (weighted && t.Count) {
        if (mode==LightSampler::Power) {
            t.RootSize=t.Count;
            auto mass=Alias(t.Words,leaves,support);
            for (uint32_t i=0;i<t.Count;++i) assign(i,mass[i]);
        } else {
            auto group=[&](unsigned first,unsigned count) {
                if (!count) return;
                double sum=0;
                for (unsigned i=0;i<count;++i) sum+=leaves[first+i].Weight;
                classes.push_back({first,count,sum});
            };
            group(0,locals);
            group(locals,areas-locals);
            group(areas,t.Count-areas-unsigned(sky));
            if (sky) group(t.Count-1,1);
            t.RootSize=uint32_t(classes.size());
            const auto top=Alias(t.Words,classes,.5);
            auto range=[&](uint32_t node,const Range& r,double parent) {
                t.Words[node].z=uint32_t(t.Words.size());
                auto mass=Alias(t.Words,{leaves.begin()+r.Start,leaves.begin()+r.Start+r.Count},support);
                for (uint32_t i=0;i<r.Count;++i) assign(r.Start+i,parent*mass[i]);
            };
            for (unsigned j=0;j<classes.size();++j) {
                auto& r=classes[j];
                auto node=t.Count+j;
                if (r.Count==1) {
                    t.Words[node].w=0;
                    assign(r.Start,top[j]);
                } else if (r.Start==areas && !meshes.empty()) {
                    auto begin=uint32_t(t.Words.size());
                    t.Words[node].z=begin;
                    t.Words[node].w=uint32_t(meshes.size());
                    auto mass=Alias(t.Words,meshes,support);
                    for (unsigned k=0;k<meshes.size();++k) range(begin+k,meshes[k],top[j]*mass[k]);
                } else range(node,r,top[j]);
            }
            if (ConditionLocals(mode,areas-locals)) {
                // Only local keys have a spare z. Preserve global w for later events.
                const auto descriptor=uint32_t(t.Words.size());
                for (unsigned i=locals;i<areas;++i) t.Words[i].z=descriptor;
                const float mass=float(top[root.Light ? 1 : 0]);
                t.Words.emplace_back(locals,areas-locals,glm::floatBitsToUint(mass),0);
            }
        }
    }
    for (unsigned j=0;j<areas;++j) t.Words[j].y+=uint32_t(t.Words.size());
    WriteAnalyticPoses(payload.data(),root,origin);
    t.Words.insert(t.Words.end(),payload.begin(),payload.end());
    if (t.Words.empty()) t.Words.emplace_back(0);
    return t;
}
}
