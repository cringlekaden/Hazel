// Included inside PathChecks. Inspect the same accepted sections and placements
// used for admission. Exact position welding is diagnostic only.
// Strict edge-through-interior test in double precision. A positive
// result disproves simplicity. Coplanar contacts, grazing and coincident
// vertices need robust predicates before any solid can be certified.
using Face=std::array<glm::dvec3,3>;
static bool Pierces(const Face& a,const Face& b)
{
    auto n=glm::cross(b[1]-b[0],b[2]-b[0]);
    for (unsigned i=0;i<3;++i) {
        auto p=a[i],q=a[(i+1)%3];
        double u=glm::dot(p-b[0],n),v=glm::dot(q-b[0],n);
        if (u*v>=0) continue;
        auto hit=p+(q-p)*(u/(u-v));
        bool inside=true;
        for (unsigned k=0;k<3;++k)
            inside &= glm::dot(n,glm::cross(b[(k+1)%3]-b[k],hit-b[k]))>1e-10*glm::dot(n,n);
        if (inside) return true;
    }
    return false;
}
// Which axis carries the open rim, and are the walls doubled?
static void LampProfile(const GeometryData& g,const MeshPrimitive& part)
{
    using P=std::array<float,3>;
    std::map<std::pair<P,P>,int> edges;
    std::map<P,glm::dvec3> normals;
    for (unsigned i=0;i<part.IndexCount;i+=3) {
        P v[3];
        for (unsigned j=0;j<3;++j) {
            const auto& a=g.Vertices.at(g.Indices.at(part.FirstIndex+i+j));
            v[j]={a.Position.x,a.Position.y,a.Position.z};
            normals[v[j]]=glm::dvec3(a.Normal);
        }
        for (unsigned j=0;j<3;++j) ++edges[std::minmax(v[j],v[(j+1)%3])];
    }
    CoverageGeometry::Bounds rim;
    for (auto& [e,count]:edges) if (count==1) {
        auto p=e.first;
        rim.Add({p[0],p[1],p[2]});
        p=e.second;
        rim.Add({p[0],p[1],p[2]});
    }
    if (!std::isfinite(rim.Low.x)) return;
    auto width=rim.High-rim.Low;
    unsigned axis=width.x<width.y ? 0 : 1;
    if (width.z<width[axis]) axis=2;
    auto center=(rim.High+rim.Low)*.5;
    std::map<int,std::pair<double,int>> rings;
    for (auto& [p,n]:normals) {
        auto d=glm::dvec3(p[0],p[1],p[2])-center;
        int bin=int(std::round(d[axis]*10000));
        d[axis]=0;
        auto& ring=rings[bin];
        ring.first=std::max(ring.first,glm::length(d));
        ring.second+=(glm::dot(n,d)>0 ? 1 : -1);
    }
    std::cout<<" axis="<<axis<<" height:radius:outward=";
    for (auto& [h,r]:rings) std::cout<<h<<":"<<r.first<<":"<<r.second<<",";
}
static void Topology(const GeometryData& g,const MeshPrimitive& part,bool solid)
{
    using Point=std::array<float,3>;
    struct Edge { std::vector<unsigned> Faces; int Balance=0; };
    std::map<std::pair<Point,Point>,Edge> edges;
    std::vector<std::vector<unsigned>> links(part.IndexCount/3);
    std::vector<double> volumes(links.size());
    auto vertex=[&](unsigned i)->const auto& { return g.Vertices.at(g.Indices.at(part.FirstIndex+i)); };
    std::vector<Face> faces;
    size_t degenerate=0,flipped=0;
    glm::dvec3 origin(vertex(0).Position);
    for (unsigned j=0;j<part.IndexCount;j+=3) {
        std::array<Point,3> p;
        glm::dvec3 v[3],n(0);
        for (unsigned i=0;i<3;++i) {
            const auto& a=vertex(j+i);
            p[i]={a.Position.x,a.Position.y,a.Position.z};
            v[i]=glm::dvec3(a.Position)-origin;
            n+=glm::dvec3(a.Normal);
        }
        if (solid) faces.push_back({v[0],v[1],v[2]});
        auto cross=glm::cross(v[1]-v[0],v[2]-v[0]);
        degenerate+=glm::length(cross)<=1e-12;
        flipped+=glm::dot(n,cross)<0;
        volumes[j/3]=glm::dot(v[0],cross)/6;
        for (unsigned i=0;i<3;++i) {
            auto a=p[i],b=p[(i+1)%3];
            auto& edge=edges[std::minmax(a,b)];
            edge.Faces.push_back(j/3);
            edge.Balance+=a<b ? 1 : -1;
        }
    }
    size_t open=0,nonmanifold=0,winding=0;
    std::map<Point,std::vector<Point>> rim;
    for (const auto& [ends,e]:edges) {
        if (e.Faces.size()==1) {
            ++open;
            rim[ends.first].push_back(ends.second);
            rim[ends.second].push_back(ends.first);
        } else if (e.Faces.size()>2) ++nonmanifold;
        else if (e.Balance) ++winding;
        for (size_t i=1;i<e.Faces.size();++i) {
            links[e.Faces[0]].push_back(e.Faces[i]);
            links[e.Faces[i]].push_back(e.Faces[0]);
        }
    }
    size_t rims=0,branches=0;
    while (!rim.empty()) {
        ++rims;
        std::vector<Point> work{rim.begin()->first};
        while (!work.empty()) {
            auto it=rim.find(work.back()); work.pop_back();
            if (it==rim.end()) continue;
            branches+=it->second.size()!=2;
            work.insert(work.end(),it->second.begin(),it->second.end());
            rim.erase(it);
        }
    }
    std::vector<bool> seen(links.size());
    size_t components=0,inward=0;
    for (unsigned i=0;i<links.size();++i) if (!seen[i]) {
        ++components;
        std::vector<unsigned> work{i};
        double volume=0;
        while (!work.empty()) {
            auto face=work.back(); work.pop_back();
            if (seen[face]) continue;
            seen[face]=true;
            volume+=volumes[face];
            work.insert(work.end(),links[face].begin(),links[face].end());
        }
        inward+=volume<=0;
    }
    std::cout<<" triangles="<<links.size()<<" components="<<components<<" open="<<open<<" rims="<<rims
             <<" branches="<<branches<<" nonmanifold="<<nonmanifold<<" same_direction="<<winding
             <<" degenerate="<<degenerate<<" normal_disagreement="<<flipped;
    if (!(open+nonmanifold+winding+degenerate)) std::cout<<" nonpositive_volume="<<inward;
    if (solid) {
        size_t intersections=0;
        for (size_t i=0;i<faces.size();++i) for (size_t j=0;j<i;++j) {
            const auto& a=faces[i];
            const auto& b=faces[j];
            bool adjacent=false;
            for (auto v:a) adjacent |= v==b[0] || v==b[1] || v==b[2];
            if (!adjacent && (Pierces(a,b) || Pierces(b,a))) ++intersections;
        }
        std::cout<<" transverse_pairs="<<intersections;
    }
}

using PartKey=std::pair<uint64_t,size_t>;
static std::set<PartKey> Placement(const RenderRevision& root)
{
    using namespace CoverageGeometry;
    struct Measurements {
        std::map<uint32_t,double> Gap;
        std::set<uint32_t> AmbiguousFaces;
        std::set<uint64_t> Against;
    };
    std::map<PartKey,Measurements> results;
    Triangles(root,{},true,[&](const Triangle& a){ results[{a.Entity,a.Section}].Gap[a.First]=INFINITY; });
    auto start=Clock::now();
    Neighbours(root,{},.01,[&](const Triangle& a,const Triangle& b) {
        if (a.Instance==b.Instance && a.Section==b.Section && a.First==b.First) return;
        auto& m=results.at({a.Entity,a.Section});
        if (Ambiguous(a,b)) {
            m.AmbiguousFaces.insert(a.First);
            m.Against.insert(b.Entity);
        }
        if (a.Instance==b.Instance) return;
        // Cast from each centroid along both geometric normal directions.
        double cosine=glm::dot(a.Normal,b.Normal);
        if (std::abs(cosine)<.9) return;
        auto center=(a.V[0]+a.V[1]+a.V[2])/3.;
        double t=glm::dot(b.V[0]-center,b.Normal)/cosine;
        auto& gap=m.Gap.at(a.First);
        if (std::abs(t)>.01 || std::abs(t)>=std::abs(gap)) return;
        auto hit=center+t*a.Normal;
        for (unsigned i=0;i<3;++i)
            if (glm::dot(b.Normal,glm::cross(b.V[(i+1)%3]-b.V[i],hit-b.V[i]))<0) return;
        gap=t;
    });
    std::set<PartKey> unresolved;
    for (auto& [key,m]:results) {
        size_t ahead=0,behind=0,zero=0;
        std::vector<double> distances;
        for (auto [index,gap]:m.Gap) if (std::isfinite(gap)) {
            if (std::abs(gap)<1e-7) ++zero;
            else if (gap<0) ++behind;
            else ++ahead;
            distances.push_back(std::abs(gap));
        }
        std::sort(distances.begin(),distances.end());
        std::cout<<"PLACEMENT entity="<<key.first<<" triangles="<<m.Gap.size()<<" ahead="<<ahead
                 <<" behind="<<behind<<" tied="<<zero<<" ambiguous_faces="<<m.AmbiguousFaces.size();
        if (!distances.empty()) std::cout<<" min="<<distances.front()<<" median="<<distances[distances.size()/2];
        for (auto other:m.Against) std::cout<<" against="<<other;
        std::cout<<std::endl;
        if (!m.AmbiguousFaces.empty()) unresolved.insert(key);
    }
    std::cout<<"PLACEMENT ms="<<std::chrono::duration<double,std::milli>(Clock::now()-start).count()<<std::endl;
    return unresolved;
}

// Exercise a private section in isolation, retaining its actual accepted
// geometry, material, transforms and handles. Never save or qualify this as
// a rendering of the project.
static void ProbeSheets(MetalRendererAPI& api,const Root& root,const std::set<PartKey>& layers)
{
    for (const auto& item:root->Instances) {
        auto& draw=item->Draw;
        if (draw.Materials.size()==1 && !PathLighting::Unsupported(*draw.Materials[0]) &&
            (draw.Materials[0]->Name=="LensesMat" || draw.Materials[0]->ClearcoatFactor ||
             draw.Materials[0]->HasSheen() || draw.Materials[0]->IridescenceFactor || draw.Materials[0]->AnisotropyStrength)) {
            auto lens=CreateRef<RenderRevision>(*root);
            lens->Instances={item};
            lens->Slots={{draw.Instance.Slot,0}};
            lens->LocalLights.clear();
            lens->Light.reset();
            auto sky=CreateRef<PreparedEnvironment>();
            sky->Background.Side=8;
            sky->Background.Mips.emplace_back(6*64*3,1.f);
            lens->Environment=sky;
            glm::dvec3 point{},normal{};
            double largest=0;
            CoverageGeometry::Triangles(*lens,{},false,[&](const CoverageGeometry::Triangle& t) {
                auto area=glm::length(glm::cross(t.V[1]-t.V[0],t.V[2]-t.V[0]));
                if (area<=largest) return;
                point=(t.V[0]+t.V[1]+t.V[2])/3.;
                normal=t.Normal*double(draw.Handedness);
                largest=area;
            });
            auto cfg=Camera({},.01f,64);
            cfg.View=glm::mat4(glm::lookAt(point+.01*normal,point,
                std::abs(normal.y)>.9 ? glm::dvec3(1,0,0) : glm::dvec3(0,1,0)));
            PathView view;
            view.Update(api,lens,cfg,false,1);
            Wait(api,view.Pending);
            unsigned transmissions=0;
            for (unsigned k=0;k<4096;++k) transmissions+=(unsigned(view.Pending->Image->Sums()[k].w)>>18)&31;
            if (!draw.Materials[0]->TransmissionFactor) {
                unsigned events=0;
                for (unsigned k=0;k<4096;++k) events+=unsigned(view.Pending->Image->Sums()[k].w)&255;
                Check(events>0,"No scattering on advanced material");
                std::cout<<"ADVANCED entity="<<draw.Identity<<" events="<<events<<std::endl;
                continue;
            }
            Check(transmissions>0,"No lens transmission");
            std::cout<<"LENS entity="<<draw.Identity<<" T="<<transmissions<<" / 4096"<<std::endl;
        }
        if (draw.Materials.size()!=1 || draw.Materials[0]->Alpha!=MaterialAlpha::Blend) continue;
        auto single=CreateRef<RenderRevision>(*root);
        single->Instances={item};
        single->Slots={{draw.Instance.Slot,0}};
        RayRequest request;
        request.Domain=RayDomain::Surface;
        request.Revision=single;
        bool ambiguous=layers.count({draw.Identity,0})!=0;
        using namespace CoverageGeometry;
        Triangles(*single,{},true,[&](const Triangle& t) {
            if (!request.Rays.empty()) return;
            auto center=(t.V[0]+t.V[1]+t.V[2])/3.;
            std::mt19937 random(4903);
            for (unsigned i=0;i<(ambiguous?1u:16384u);++i) {
                double sign=i%2 ? 1 : -1;
                request.Rays.push_back({center+sign*.001*t.Normal,glm::vec3(-sign*t.Normal),0,.002f,255,
                                        RayMode::Closest,{0,0,0},uint32_t(random())});
            }
        });
        if (ambiguous) {
            bool rejected=false;
            try { api.InspectRays(request); } catch (const std::invalid_argument& e) {
                rejected=std::string(e.what()).find("Ambiguous fractional layer")!=std::string::npos;
                std::cout<<"LAYER "<<e.what()<<std::endl;
            }
            Check(rejected,"Ambiguous isolated sheet admitted");
        } else {
            auto b=api.InspectRays(request);
            Wait(api,b);
            unsigned hits[2]{};
            for (size_t i=0;i<request.Rays.size();++i) hits[i%2]+=b->Results[i].Key.w;
            if (draw.Materials[0]->Name=="lamp_glass_01")
                for (auto count:hits) Check(std::abs(count/8192.-.28)<.025,"Lamp sheet coverage");
            std::cout<<"SHEET entity="<<draw.Identity<<" front="<<hits[1]/8192.<<" back="<<hits[0]/8192.<<std::endl;
        }
    }
}

// Keep the actual placements together. The source control exercises the
// same geometry-only AS path without pretending its open surface is glass.
static void ProbeLampWalls(MetalRendererAPI& api,const Root& root)
{
    auto group=CreateRef<RenderRevision>(*root);
    group->Instances.clear();
    group->Slots.clear();
    group->LocalLights.clear();
    group->Light.reset();
    for (const auto& item:root->Instances) {
        auto& draw=item->Draw;
        if (draw.Materials.size()!=1 || draw.Materials[0]->Name!="Lamp Glass") continue;
        group->Slots[draw.Instance.Slot]=group->Instances.size();
        group->Instances.push_back(item);
    }
    Check(group->Instances.size()==6,"Expected six repeated placements");
    auto report=[](const RayMetrics& m) {
        std::cout<<"AS geometry="<<m.GeometryBytes<<" blas="<<m.PrimitiveBytes<<" tlas="<<m.InstanceBytes
                 <<" scratch="<<m.ScratchBytes<<" children="<<m.Primitives<<" instances="<<m.Instances
                 <<" build_us="<<m.PrimitiveUS<<","<<m.InstanceUS<<" prepare_us="<<m.PrepareUS<<std::endl;
        Check(m.Instances==6 && m.Primitives==1,"Lamp structure reuse");
    };
    if (group->Instances[0]->Draw.GeometryForDraw().Indices.size()==1504*3) {
        RayRequest request;
        request.Revision=group;
        request.Domain=RayDomain::GeometryOnly;
        request.Rays.push_back({{0,0,0},{0,0,-1},0,100,255,RayMode::Closest});
        request.Measure=true;
        auto batch=api.InspectRays(request);
        Wait(api,batch);
        report(batch->Metrics);
        return;
    }
    auto sky=CreateRef<PreparedEnvironment>();
    sky->Background.Side=8;
    sky->Background.Mips.emplace_back(6*64*3,1.f);
    group->Environment=sky;
    group->Presentation.Environment.Gain=1;
    for (unsigned trial=0;trial<3;++trial) {
        auto start=Clock::now();
        auto shells=ValidateOptics(*group,{},false);
        auto us=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
        Check(shells.size()==6 && !shells[0].Convex(),"Lamp certification");
        auto& s=shells.front();
        std::cout<<"LAMP validate_us="<<us<<" shell_bytes="<<sizeof(s)+s.Vertices.capacity()*sizeof(glm::dvec3)+
            s.Faces.capacity()*sizeof(ShellGeometry::Face)<<" margin="<<s.Margin<<std::endl;
    }
    bool first=true;
    for (const auto& item:group->Instances) {
        const auto& draw=item->Draw;
        auto point=[&](double z) {
            return glm::dvec3(glm::dmat4(draw.World)*glm::dvec4(-.008,-.17,z,1));
        };
        auto eye=point(.245),target=point(.132);
        auto distances=Crossings(*group,eye,target-eye);
        Check(distances.size()>=4,"No two-wall chord");
        auto cfg=Camera({},.01f,128);
        cfg.View=glm::mat4(glm::lookAt(eye,target,glm::dvec3(0,1,0)));
        cfg.Depth=8;
        cfg.RouletteStart=17;
        PathView view;
        std::vector<double> cost;
        double t=0,r=0,energy=0;
        for (unsigned sample=0;sample<12;++sample) {
            view.Update(api,group,cfg,false,12,true);
            auto batch=view.Pending;
            Wait(api,batch);
            view.Update(api,group,cfg,true,12);
            if (first) { report(batch->Metrics); first=false; }
            else Check(!batch->Metrics.BuiltPrimitives && !batch->Metrics.BuiltInstances,"Rebuilt lamp AS");
            if (sample>=2) cost.push_back(batch->Metrics.QueryUS);
            for (unsigned k=0;k<16384;++k) {
                auto data=view.Completed->Sums()[k];
                t+=((unsigned(data.w)>>18)&31)/196608.;
                r+=((unsigned(data.w)>>13)&31)/196608.;
                if (sample==11) energy+=data.g/196608.;
            }
        }
        std::sort(cost.begin(),cost.end());
        std::cout<<"LAMP entity="<<draw.Identity<<" chord_m="<<distances[1]-distances[0]+distances[3]-distances[2]
                 <<" T="<<t<<" R="<<r<<" G="<<energy<<" p50_us="<<cost[4]<<" p95_us="<<cost[9]<<std::endl;
        Check(t>3.4 && t<4.5 && r>0 && energy>.96 && energy<1.01,"Lamp transmission");
    }
}

// Inspect the accepted material decoder without granting path admission.
static void ProbeFilmAtlas(MetalRendererAPI& api,const Root& root)
{
    for (const auto& item:root->Instances) {
        const auto& draw=item->Draw;
        if (draw.Materials[0]->Name!="IridescenceLampTransmissionIridescence") continue;
        auto single=CreateRef<RenderRevision>(*root);
        single->Instances={item};
        single->Slots={{draw.Instance.Slot,0}};
        const bool isolated=std::getenv("HAZEL_TEST_DAY_FILM")!=nullptr;
        for (unsigned trial=0;trial<5;++trial) {
            auto start=Clock::now();
            auto shell=ValidateShell(draw,0,1,{});
            auto us=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
            Check(!shell.Convex() && shell.Vertices.size()==2816 && shell.Faces.size()==5632,"Film shell");
            auto point=[&](double z) {
                return glm::dvec3(glm::dmat4(draw.World)*glm::dvec4(.0002,.126,z,1));
            };
            auto ts=Crossings(*single,point(.2),{0,0,-1});
            Check(ts.size()==4 && !shell.Contains(point(0)) && !shell.Contains(point(.2)) &&
                shell.Contains(point(.2)-glm::dvec3(0,0,(ts[0]+ts[1])*.5)),"Film parity");
            std::cout<<"FILM proof_us="<<us<<" margin="<<shell.Margin<<" bytes="
                     <<sizeof(shell)+shell.Vertices.capacity()*sizeof(glm::dvec3)+
                        shell.Faces.capacity()*sizeof(ShellGeometry::Face)<<" chord_m="
                     <<ts[1]-ts[0]+ts[3]-ts[2]<<std::endl;
        }
        auto start=Clock::now();
        PathLighting::DielectricMaps proof;
        Check(PathLighting::ProvenDielectric(*draw.Materials[0],*single,proof)==isolated,"Film atlas proof");
        std::cout<<"FILM map_us="<<std::chrono::duration<double,std::micro>(Clock::now()-start).count()<<std::endl;
        RayRequest request;
        request.Domain=RayDomain::InspectGeometry;
        request.Revision=single;
        CoverageGeometry::Triangles(*single,{},false,[&](const CoverageGeometry::Triangle& t){
            auto center=(t.V[0]+t.V[1]+t.V[2])/3.;
            request.Rays.push_back({center+.0001*t.Normal,glm::vec3(-t.Normal),0,.0002f,255,RayMode::Closest,{0,0,0}});
        });
        for (unsigned level=0;level<=22;++level) {
            for (auto& ray:request.Rays) ray.Footprint.FixedLOD=.5f*level;
            auto batch=api.InspectRays(request);
            Wait(api,batch);
            float low=1,high=0;
            unsigned nonzero=0,matched=0;
            for (size_t k=0;k<request.Rays.size();++k) {
                auto hit=batch->Results[k].Key;
                if (!hit.w || hit.z!=k) continue;
                ++matched;
                auto metal=batch->Surfaces[k].Parameters.x;
                low=std::min(low,metal); high=std::max(high,metal);
                if (metal>0) ++nonzero;
            }
            Check(matched>5500 && (!isolated || !nonzero),"Film filtered material samples");
            std::cout<<"FILM lod="<<.5f*level<<" matched="<<matched<<" nonzero="<<nonzero
                     <<" min="<<low<<" max="<<high<<std::endl;
        }
        // Production pinhole primary cone at the study camera. Include
        // oblique silhouettes and minification far beyond the first mip.
        for (int height:{288,72,18}) {
            request.Rays.clear();
            float spread=2*std::tan(.38f)/height;
            for (int y=0;y<height;++y) for (int x=0;x<height;++x) {
                glm::vec3 d=glm::normalize(glm::vec3((x+.5f-height*.5f)*spread,(y+.5f-height*.5f)*spread,-1));
                request.Rays.push_back({{-5.94,1.055,5.28},d,0,1,255,RayMode::Closest,{0,spread,-1}});
            }
            auto batch=api.InspectRays(request);
            Wait(api,batch);
            float lo=100,hi=-100,peak=0;
            unsigned hits=0,metal=0;
            for (size_t k=0;k<request.Rays.size();++k) {
                if (!batch->Results[k].Key.w) continue;
                const auto& s=batch->Surfaces[k];
                ++hits;
                metal+=s.Parameters.x>0;
                peak=std::max(peak,s.Parameters.x);
                lo=std::min(lo,s.BaseChart.z); hi=std::max(hi,s.BaseChart.z);
                if (isolated) Check(s.Parameters.x==0 && s.Parameters.y<=.068f &&
                    s.Film.z>=385 && s.Film.z<=405 && glm::vec3(s.Base)==glm::vec3(1),"Film cone channels");
            }
            std::cout<<"CONE height="<<height<<" hits="<<hits<<" lod="<<lo<<","<<hi
                     <<" metal="<<metal<<" peak="<<peak<<std::endl;
            Check(hits>0 && (isolated || height!=18 || metal>0),"Missing atlas cone witness");
        }
    }
}
