#pragma once
#include "OpticalBoundary.h"
#include "CoverageGeometry.h"
#include <array>
#include <map>
#include <set>

namespace Hazel
{
namespace ShellGeometry
{
using namespace CoverageGeometry;
using Face=std::array<unsigned,3>;

// Prove separation, including coplanar faces. For incident pairs prove
// strict separation of the relative interiors through their common simplex.
// Failure to find a well-conditioned witness is a rejection.
inline bool Separate(const Triangle& a,const Triangle& b,double margin)
{
    Point common[3],rays[4];
    double minimum=INFINITY;
    unsigned shared=0,count=0;
    for (auto v:a.V) for (auto w:b.V) if (v==w) common[shared++]=v;
    if (shared>=3) return false;
    if (shared) {
        auto append=[&](Point v,double sign) {
            if (v==common[0] || (shared==2 && v==common[1])) return;
            Point d=sign*(v-common[0]);
            if (shared==2) {
                Point e=glm::normalize(common[1]-common[0]);
                d-=e*glm::dot(d,e);
            }
            minimum=std::min(minimum,glm::length(d));
            rays[count++]=glm::normalize(d);
        };
        for (auto v:a.V) append(v,1);
        for (auto v:b.V) append(v,-1);
        // A spherical cap containing all directions is supported by at
        // most three. Try its possible axes, always verify the actual gap.
        auto strict=[&](Point axis) {
            double length=glm::length(axis);
            if (!(length>1e-12)) return false;
            for (unsigned i=0;i<count;++i)
                if (!(glm::dot(axis,rays[i])*minimum>margin*length)) return false;
            return true;
        };
        for (unsigned i=0;i<count;++i) for (unsigned j=0;j<i;++j) {
            if (strict(rays[i]+rays[j])) return true;
            for (unsigned k=0;k<j;++k) {
                auto n=glm::cross(rays[j]-rays[i],rays[k]-rays[i]);
                if (strict(n) || strict(-n)) return true;
            }
        }
        return false;
    }
    auto gap=[&](Point n) {
        double length=glm::length(n);
        if (!(length>0)) return false;
        double lo=INFINITY,hi=-INFINITY;
        for (auto v:a.V) for (auto w:b.V) {
            double d=glm::dot(v-w,n);
            lo=std::min(lo,d); hi=std::max(hi,d);
        }
        return lo>margin*length || hi < -margin*length;
    };
    if (gap(a.Normal) || gap(b.Normal)) return true;
    for (unsigned i=0;i<3;++i) {
        auto u=a.V[(i+1)%3]-a.V[i],v=b.V[(i+1)%3]-b.V[i];
        if (gap(glm::cross(u,a.Normal)) || gap(glm::cross(v,b.Normal))) return true;
        for (unsigned j=0;j<3;++j)
            if (gap(glm::cross(u,b.V[(j+1)%3]-b.V[j]))) return true;
    }
    return false;
}

inline bool Inside(const std::vector<Point>& vertices,const std::vector<Face>& faces,Point p,double margin)
{
    double sum=0;
    for (auto f:faces) {
        Point a=vertices[f[0]]-p,b=vertices[f[1]]-p,c=vertices[f[2]]-p;
        auto n=glm::normalize(glm::cross(b-a,c-a));
        if (std::abs(glm::dot(a,n))<=margin) {
            auto outside=[&](Point x,Point y) {
                return glm::dot(glm::cross(y-x,-x),n) < -margin*glm::length(y-x);
            };
            if (!outside(a,b) && !outside(b,c) && !outside(c,a))
                throw std::invalid_argument("Camera on dielectric boundary");
        }
        a=glm::normalize(a); b=glm::normalize(b); c=glm::normalize(c);
        sum+=2*std::atan2(glm::dot(a,glm::cross(b,c)),1+glm::dot(a,b)+glm::dot(a,c)+glm::dot(b,c));
    }
    if (std::abs(sum)<1e-7) return false;
    if (std::abs(std::abs(sum)-4*std::acos(-1.))<1e-7) return true;
    throw std::invalid_argument("Ambiguous dielectric winding");
}
}

// A dense token is meaningful only with the retained section table. No
// identity, plane or camera containment is shared across placement edits.
struct OpticalShell
{
    OpticalBoundary Entry;
    uint32_t Token;
    CoverageGeometry::Bounds Box;
    double Margin;
    std::vector<glm::dvec4> Planes;

    std::vector<glm::dvec3> Vertices;
    std::vector<ShellGeometry::Face> Faces;
    bool Convex() const { return Faces.empty(); }

    bool Contains(glm::dvec3 position) const {
        if (!Box.Meets({position,position},Margin)) return false;
        if (!Convex()) return ShellGeometry::Inside(Vertices,Faces,position,Margin);
        double distance=-INFINITY;
        for (auto p:Planes) distance=std::max(distance,glm::dot(p,glm::dvec4(position,1)));
        if (std::abs(distance)<=Margin) throw std::invalid_argument("Camera on dielectric boundary");
        return distance<0;
    }
};

inline OpticalShell ValidateShell(const RenderMesh& draw,size_t section,uint32_t token,glm::dvec3 origin)
{
    const auto& g=draw.GeometryForDraw();
    const auto& part=g.Primitives.at(section);
    auto reject=[&](const char* why) {
        throw std::invalid_argument("Entity "+std::to_string(draw.Identity)+", section "+
            std::to_string(section)+": invalid dielectric shell ("+why+")");
    };
    if (part.IndexCount%3 || part.IndexCount<12 || part.IndexCount>3*8192) reject("expected 4 to 8192 triangles");
    using Point=glm::dvec3;
    using Face=std::array<unsigned,3>;
    std::map<std::array<float,3>,unsigned> weld;
    std::vector<Point> points;
    std::set<std::pair<unsigned,unsigned>> edges;
    CoverageGeometry::Bounds box;
    std::vector<Face> faces(part.IndexCount/3);
    glm::dmat3 linear(draw.World);
    if (!(glm::determinant(linear)*draw.Handedness>0)) reject("invalid placement orientation");
    Point offset(glm::vec3(Point(draw.World[3])-origin));
    double scale=glm::length(offset);
    for (unsigned i=0;i<part.IndexCount;++i) {
        auto v=g.Vertices.at(g.Indices.at(part.FirstIndex+i)).Position;
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) reject("nonfinite position");
        auto [it,fresh]=weld.emplace(std::array<float,3>{v.x,v.y,v.z},unsigned(points.size()));
        if (fresh) {
            auto p=offset+linear*Point(v);
            points.push_back(p);
            box.Add(p);
            scale=std::max(scale,glm::length(offset)+glm::length(linear[0]*double(v.x))+
                glm::length(linear[1]*double(v.y))+glm::length(linear[2]*double(v.z)));
        }
        faces[i/3][i%3]=it->second;
    }
    std::vector<std::map<unsigned,unsigned>> links(points.size());
    for (auto f:faces) for (unsigned i=0;i<3;++i) {
        auto a=f[i],b=f[(i+1)%3];
        if (a==b) reject("degenerate edge");
        if (!edges.emplace(a,b).second) reject("nonmanifold or inconsistent winding");
        links[a].emplace(b,f[(i+2)%3]);
    }
    for (auto edge:edges) if (!edges.count({edge.second,edge.first})) reject("open edge");
    for (const auto& link:links) {
        auto start=link.begin()->first,v=start;
        size_t count=0;
        do { v=link.at(v); ++count; } while (v!=start);
        if (count!=link.size()) reject("disconnected vertex link");
    }
    std::vector<unsigned> connected{0};
    std::vector<bool> seen(points.size());
    seen[0]=true;
    for (size_t i=0;i<connected.size();++i) for (const auto& edge:links[connected[i]]) {
        if (!seen[edge.first]) connected.push_back(edge.first);
        seen[edge.first]=true;
    }
    if (connected.size()!=points.size()) reject("disconnected components");
    const auto euler=int(points.size())-int(edges.size()/2)+int(faces.size());
    if (euler!=2 && euler!=0) reject("expected genus zero or one");

    Point center(0);
    for (auto p:points) center+=p/double(points.size());
    double margin=32*std::numeric_limits<float>::epsilon()*scale;
    double omega=0, volume6=0;
    // A handle always requires the full separation and winding proof.
    bool convex=euler==2;
    std::vector<glm::dvec4> planes;
    for (auto f:faces) {
        auto a=points[f[0]],b=points[f[1]],c=points[f[2]];
        auto n=glm::cross(b-a,c-a);
        double area=glm::length(n);
        if (!(area>margin*std::max({glm::length(b-a),glm::length(c-a),glm::length(c-b)})))
            reject("unresolved triangle");
        n*=draw.Handedness<0 ? -1/area : 1/area;
        volume6+=glm::dot(a-center,n)*area;
        if (!(glm::dot(a-center,n)>margin)) convex=false;
        if (convex) for (auto p:points) {
            if (glm::dot(p-a,n)>1e-11*scale) { convex=false; break; }
        }
        if (!convex) continue;
        planes.emplace_back(n,-glm::dot(n,a));
        a=glm::normalize(a-center); b=glm::normalize(b-center); c=glm::normalize(c-center);
        omega+=2*std::atan2(std::abs(glm::dot(a,glm::cross(b,c))),
                            1+glm::dot(a,b)+glm::dot(a,c)+glm::dot(b,c));
    }
    if (!(volume6>0)) reject("inward or unresolved interior");
    auto entry=DescribeBoundary(draw,section,true,uint32_t(section+1));
    if (convex) {
        if (!(std::abs(omega-4*std::acos(-1.))<1e-7)) reject("invalid coverage");
        return {entry,token,box,margin,std::move(planes),{},{}};
    }
    CoverageGeometry::Index index;
    for (auto f:faces) {
        CoverageGeometry::Triangle t{};
        t.First=uint32_t(index.Faces.size());
        for (unsigned k=0;k<3;++k) t.Box.Add(t.V[k]=points[f[k]]);
        t.Normal=glm::cross(t.V[1]-t.V[0],t.V[2]-t.V[0]);
        index.Faces.push_back(t);
    }
    index.Build(0,index.Faces.size());
    for (const auto& t:index.Faces) index.Query(0,t,margin,[&](const auto& a,const auto& b) {
        if (a.First<b.First && !ShellGeometry::Separate(a,b,margin)) reject("self-intersection or insufficient clearance");
    });
    return {entry,token,box,margin,{},std::move(points),std::move(faces)};
}

inline std::vector<OpticalShell> ValidateOptics(const RenderRevision& root,glm::dvec3 origin,bool paired,CoverageGeometry::Index* retained=nullptr)
{
    using namespace CoverageGeometry;
    std::vector<OpticalShell> shells;
    uint32_t row=0;
    for (const auto& item:root.Instances) {
        const auto& draw=item->Draw;
        for (size_t i=0;i<draw.Materials.size();++i) {
            ++row;
            const auto& m=*draw.Materials[i];
            if (!m.TransmissionFactor) continue;
            if (m.ThicknessFactor || paired) {
                const auto& g=draw.GeometryForDraw();
                const auto& part=g.Primitives.at(i);
                for (unsigned j=0;j<part.IndexCount;++j)
                    if (glm::vec3(g.Vertices.at(g.Indices.at(part.FirstIndex+j)).Color)!=glm::vec3(1))
                        throw std::invalid_argument("Lossless glass requires white vertex colors");
            }
            if (!m.ThicknessFactor) continue;
            auto shell=ValidateShell(draw,i,row,origin);
            for (const auto& s:shells) if (s.Box.Meets(shell.Box,s.Margin+shell.Margin))
                throw std::invalid_argument("Overlapping or nested dielectric bounds");
            shells.push_back(std::move(shell));
        }
    }
    Index optical;
    Triangles(root,origin,false,[&](const Triangle& t){
        const auto& draw=root.Instances[t.Instance]->Draw;
        const auto intent=OpticalIntentFor(*draw.Materials[t.Section]);
        if (intent==OpticalIntent::Surface) return;
        if (intent==OpticalIntent::ThinSheet) {
            for (const auto& s:shells) if (s.Box.Meets(t.Box,s.Margin+t.Error))
                throw std::invalid_argument("Thin sheet overlaps dielectric bounds");
        }
        optical.Faces.push_back(t);
    });
    if (!optical.Faces.empty()) {
        optical.Build(0,optical.Faces.size());
        Triangles(root,origin,false,[&](const Triangle& t){
            optical.Query(0,t,0,[](const Triangle& a,const Triangle& b){
                if (Ambiguous(a,b)) throw std::invalid_argument("Ambiguous optical surface");
            });
        });
    }
    if (retained) *retained=std::move(optical);
    return shells;
}
}
