#pragma once
#include "RenderRevision.h"
#include "OpticalBoundary.h"
#include <map>
#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>
#include <stdexcept>

namespace Hazel::CoverageGeometry
{
// Admission only. Index the fractional triangles temporarily, stream the
// rest of the scene once, and discard this scratch before GPU submission.
using Point=glm::dvec3;
struct Bounds
{
    Point Low{INFINITY}, High{-INFINITY};
    void Add(Point p) { Low=glm::min(Low,p); High=glm::max(High,p); }
    bool Meets(const Bounds& b,double margin) const {
        return glm::all(glm::lessThanEqual(Low,b.High+margin)) &&
               glm::all(glm::lessThanEqual(b.Low,High+margin));
    }
};
struct Triangle
{
    Point V[3], Normal;
    Bounds Box;
    uint64_t Entity;
    size_t Instance, Section;
    uint32_t First;
    double Error;
};
template<class Visit>
void Triangles(const RenderRevision& root,Point origin,bool fractionalOnly,Visit visit,size_t only=SIZE_MAX)
{
    for (size_t i=only==SIZE_MAX ? 0 : only;i<root.Instances.size() && (only==SIZE_MAX || i==only);++i) {
        const auto& draw=root.Instances[i]->Draw;
        if (fractionalOnly && draw.Posed && std::none_of(draw.Materials.begin(),draw.Materials.end(),
            [](const auto& m){return m->Alpha==MaterialAlpha::Blend;})) continue;
        const auto& g=draw.GeometryForDraw();
        glm::dmat4 world(draw.World);
        world[3]=glm::dvec4(glm::vec3(Point(world[3])-origin),1);
        for (size_t j=0;j<draw.Materials.size();++j) {
            if (fractionalOnly && draw.Materials[j]->Alpha!=MaterialAlpha::Blend) continue;
            const auto& part=g.Primitives.at(j);
            for (uint32_t k=0;k<part.IndexCount;k+=3) {
                Triangle t{};
                t.Entity=draw.Identity; t.Instance=i; t.Section=j; t.First=part.FirstIndex+k;
                for (unsigned c=0;c<3;++c) {
                    auto v=g.Vertices.at(g.Indices.at(t.First+c)).Position;
                    t.V[c]=Point(world*glm::dvec4(v,1));
                    t.Box.Add(t.V[c]);
                }
                auto n=glm::cross(t.V[1]-t.V[0],t.V[2]-t.V[0]);
                if (glm::dot(n,n)==0) continue;
                t.Normal=glm::normalize(n);
                // Scale the plane tolerance with region-space coordinates.
                Point extent=glm::max(glm::abs(t.Box.Low),glm::abs(t.Box.High));
                t.Error=8*std::numeric_limits<float>::epsilon()*glm::dot(glm::abs(t.Normal),extent+Point(1));
                visit(t);
            }
        }
    }
}

// Separating axes in the projected plane. Shared vertices and edges do
// not constitute a layer. No triangle priority or material-name heuristic.
inline bool Ambiguous(const Triangle& a,const Triangle& b)
{
    if (a.Instance==b.Instance && a.Section==b.Section && a.First==b.First) return false;
    if (std::abs(glm::dot(a.Normal,b.Normal))<1-1e-8) return false;
    for (auto v:b.V)
        if (std::abs(glm::dot(a.Normal,v-a.V[0]))>a.Error+b.Error) return false;
    auto separated=[](const Triangle& p,const Triangle& q) {
        for (unsigned i=0;i<3;++i) {
            auto axis=glm::cross(p.Normal,p.V[(i+1)%3]-p.V[i]);
            double limit=0;
            for (auto v:q.V) limit=std::max(limit,glm::dot(axis,v-p.V[i]));
            if (limit<=1e-12*glm::dot(axis,axis)) return true;
        }
        return false;
    };
    return !separated(a,b) && !separated(b,a);
}

struct Index
{
    struct Node { Bounds Box; size_t Begin,End,Left,Right; double Margin; };
    std::vector<Triangle> Faces;
    std::vector<Node> Nodes;
    // Reject only disjoint envelopes. Use the same rounded translation
    // as Triangles and bound its plane tolerance over the entire envelope.
    bool MayMeet(const RenderMesh& draw,Point origin) const
    {
        if (Faces.empty()) return false;
        const auto& b=draw.BoundsForDraw();
        glm::dmat4 world(draw.World);
        world[3]=glm::dvec4(glm::vec3(Point(world[3])-origin),1);
        Bounds box;
        for (unsigned i=0;i<8;++i) {
            Point v(i&1 ? b.Max.x : b.Min.x,i&2 ? b.Max.y : b.Min.y,i&4 ? b.Max.z : b.Min.z);
            box.Add(Point(world*glm::dvec4(v,1)));
        }
        auto magnitude=glm::max(glm::abs(box.Low),glm::abs(box.High))+Point(1);
        double margin=8*std::numeric_limits<float>::epsilon()*glm::length(magnitude);
        return box.Meets(Nodes[0].Box,Nodes[0].Margin+margin);
    }
    size_t Build(size_t begin,size_t end)
    {
        size_t id=Nodes.size();
        Nodes.emplace_back();
        Node node{{},begin,end,0,0,0};
        for (size_t i=begin;i<end;++i) {
            node.Box.Add(Faces[i].Box.Low); node.Box.Add(Faces[i].Box.High);
            node.Margin=std::max(node.Margin,Faces[i].Error);
        }
        if (end-begin>8) {
            auto d=node.Box.High-node.Box.Low;
            int axis=d.x>d.y ? 0 : 1;
            if (d.z>d[axis]) axis=2;
            size_t mid=begin+(end-begin)/2;
            std::nth_element(Faces.begin()+begin,Faces.begin()+mid,Faces.begin()+end,
                [axis](const Triangle& a,const Triangle& b) {
                    return a.Box.Low[axis]+a.Box.High[axis]<b.Box.Low[axis]+b.Box.High[axis];
                });
            node.Left=Build(begin,mid);
            node.Right=Build(mid,end);
        }
        Nodes[id]=node;
        return id;
    }
    template<class Visit>
    void Query(size_t id,const Triangle& t,double margin,const Visit& visit) const
    {
        const auto& n=Nodes[id];
        if (!n.Box.Meets(t.Box,n.Margin+t.Error+margin)) return;
        if (n.Left) {
            Query(n.Left,t,margin,visit);
            Query(n.Right,t,margin,visit);
        } else for (size_t i=n.Begin;i<n.End;++i) {
            const auto& f=Faces[i];
            if (f.Box.Meets(t.Box,f.Error+t.Error+margin)) visit(f,t);
        }
    }
};
template<class Visit>
void Neighbours(const RenderRevision& root,Point origin,double margin,Visit visit,Index* retained=nullptr)
{
    Index index;
    Triangles(root,origin,true,[&](const Triangle& t){index.Faces.push_back(t);});
    if (index.Faces.empty()) return;
    index.Build(0,index.Faces.size());
    Triangles(root,origin,false,[&](const Triangle& t){index.Query(0,t,margin,visit);});
    if (retained) *retained=std::move(index);
}
}

namespace Hazel
{
// Per-instance, single-section source triangle membership. Zero denotes
// ordinary geometry. The mesh reader verifies the digest and index bounds.
using StampTables=std::map<size_t,std::vector<uint32_t>>;
inline StampTables ValidateCoverageGeometry(const RenderRevision& root,glm::dvec3 origin,CoverageGeometry::Index* retained=nullptr)
{
    using namespace CoverageGeometry;
    StampTables tables;
    for (size_t instance=0;instance<root.Instances.size();++instance) {
        const auto& draw=root.Instances[instance]->Draw;
        const auto& groups=draw.Geometry->Definition.StampGroups;
        if (groups.empty()) continue;
        const auto& material=*draw.Materials.at(0);
        if (draw.Materials.size()!=1 || material.Alpha!=MaterialAlpha::Blend || material.DoubleSided ||
            UnsupportedVisibility(material) || (material.EmissiveStrength && material.Emissive!=glm::vec3(0)))
            throw std::invalid_argument("Ordered stamps require one single-sided nonemissive BLEND section");
        const auto& geometry=draw.GeometryForDraw();
        const auto& part=geometry.Primitives.at(0);
        auto& table=tables[instance];
        table.resize(part.IndexCount/3);
        uint32_t id=0;
        for (const auto& group:groups) {
            ++id;
            std::vector<Triangle> sheet;
            for (uint32_t face:group) {
                if (table.at(face)) throw std::invalid_argument("Repeated stamp triangle");
                table[face]=id;
                Triangle t{};
                t.First=part.FirstIndex+3*face;
                // Compare relative placed coordinates. Large translations
                // must never make physically separate sheets admissible.
                for (unsigned c=0;c<3;++c)
                    t.V[c]=glm::dmat3(draw.World)*Point(geometry.Vertices.at(geometry.Indices.at(t.First+c)).Position);
                auto cross=glm::cross(t.V[1]-t.V[0],t.V[2]-t.V[0]);
                if (!(glm::length(cross)>0)) throw std::invalid_argument("Degenerate stamp");
                t.Normal=glm::normalize(cross);
                t.Error=4e-6;
                for (const auto& prior:sheet) {
                    if (glm::dot(t.Normal,prior.Normal)<1-1e-8)
                        throw std::invalid_argument("Inconsistent stamp orientation");
                    for (auto p:prior.V)
                        if (std::abs(glm::dot(t.Normal,p-t.V[0]))>8e-6)
                            throw std::invalid_argument("Separated stamp planes");
                    bool duplicate=true;
                    for (auto v:t.V) {
                        if (std::abs(glm::dot(prior.Normal,v-prior.V[0]))>8e-6)
                            throw std::invalid_argument("Separated stamp planes");
                        bool matches=false;
                        for (auto p:prior.V) matches |= glm::length(p-v)<=8e-6;
                        duplicate &= matches;
                    }
                    if (duplicate) throw std::invalid_argument("Redundant stamp triangles");
                }
                sheet.push_back(t);
            }
            // Each declared sheet must be a connected overlap component.
            // Mere shared edges do not join pieces.
            for (size_t i=1;i<sheet.size();++i) {
                auto next=std::find_if(sheet.begin()+i,sheet.end(),[&](const Triangle& t) {
                    return std::any_of(sheet.begin(),sheet.begin()+i,[&](const Triangle& a){return Ambiguous(a,t);});
                });
                if (next==sheet.end()) throw std::invalid_argument("Disconnected stamp sheet");
                std::iter_swap(sheet.begin()+i,next);
            }
        }
    }
    Neighbours(root,origin,0,[&](const auto& a,const auto& b) {
        if (!Ambiguous(a,b)) return;
        if (a.Instance==b.Instance && a.Section==b.Section) {
            auto it=tables.find(a.Instance);
            if (it!=tables.end()) {
                auto first=root.Instances[a.Instance]->Draw.GeometryForDraw().Primitives[a.Section].FirstIndex;
                auto group=it->second.at((a.First-first)/3);
                if (group && it->second.at((b.First-first)/3)==group) return;
            }
        }
        throw std::invalid_argument("Ambiguous fractional layer at entity "+std::to_string(a.Entity)+
            ", section "+std::to_string(a.Section)+" against entity "+std::to_string(b.Entity)+
            ". Separate the surfaces or use raster.");
    },retained);
    return tables;
}
}
