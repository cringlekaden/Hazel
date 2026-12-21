// Included by PathChecks. Preserve the sealed geometry and the host camera.
static void CurvedStudy(MetalRendererAPI& api,const std::filesystem::path& folder,const std::string& mode)
{
    OpticalFixture glass("SmoothGlass");
    auto root=glass.World->SealRenderScene();
    std::ofstream mesh(folder/"triangles.txt");
    mesh.precision(12);
    for (const auto& item:root->Instances) {
        const auto& draw=item->Draw;
        const auto& g=draw.GeometryForDraw();
        if (draw.Identity==3) Check(g.Indices.size()==3*5120,"Curved reference topology changed");
        const auto& m=*draw.Materials.at(0);
        const auto le=m.Emissive*m.EmissiveStrength;
        mesh<<draw.Identity<<' '<<g.Indices.size()/3<<' '<<le.x<<' '<<le.y<<' '<<le.z<<' '<<m.IndexOfRefraction<<'\n';
        for (size_t i=0;i<g.Indices.size();++i) {
            auto& v=g.Vertices.at(g.Indices[i]);
            auto p=glm::dmat4(draw.World)*glm::dvec4(v.Position,1);
            auto n=glm::normalize(glm::dmat3(draw.Normal)*glm::dvec3(v.Normal));
            mesh<<p.x<<' '<<p.y<<' '<<p.z<<' '<<n.x<<' '<<n.y<<' '<<n.z<<'\n';
        }
    }
    mesh.close();
    Check(bool(mesh),"Curved geometry export");
    auto capture=[&](unsigned w,unsigned depth,unsigned count,unsigned seed=1) {
        auto cfg=Camera({0,1,3.55f},.785398185f,w);
        cfg.Extent.y=w==768 ? 354 : w*9/16;
        cfg.Projection=glm::perspective(.785398185f,float(w)/cfg.Extent.y,.01f,100.f);
        cfg.Depth=depth;
        cfg.Seed=seed;
        PathView view;
        std::vector<double> times;
        uint64_t recovered=0;
        glm::vec3 edge(0);
        for (unsigned i=1;i<=count;++i) {
            view.Update(api,root,cfg,false,count,true);
            auto batch=view.Pending;
            try { Wait(api,batch); } catch (...) { std::cout<<"Failed index="<<i-1<<std::endl; throw; }
            view.Update(api,root,cfg,true,count);
            if (i>4) times.push_back(batch->Metrics.QueryUS);
            if (w==320 && depth==4 && seed==1 && i==1 && mode!="curved-probe") {
                // FP64 plane intersections and angular Snell references at y=89.
                // The center, shoulder and rim reach different emissive cards.
                auto witness=[&](unsigned x,unsigned r,unsigned t,glm::vec3 le) {
                    auto sum=view.Completed->Sums()[89*320+x];
                    unsigned events=unsigned(sum.w);
                    Check(((events>>13)&31)==r && ((events>>18)&31)==t &&
                        glm::length(glm::vec3(sum)-le)<1e-5f,"Curved transmission witness");
                };
                witness(125,0,2,{.025,.04,.09});
                witness(103,0,2,{.08,.46,.85});
                witness(83,0,2,{1,1,1});
                witness(92,1,2,glm::vec3(.08,.46,.85)/.95f);
                witness(225,1,2,glm::vec3(1)/.95f);
            }
            if (w==320 && depth==4 && seed==1 && i==574) {
                // Exterior back-face false positive at the slab silhouette.
                // The unoccluded gold emitter is the next physical hit.
                auto delta=glm::vec3(view.Completed->Sums()[20018])-edge;
                Check(glm::length(delta-glm::vec3(1,.42,.06))<.0001f,"Slab silhouette crossing");
            }
            if (i==573 && w==320) edge=glm::vec3(view.Completed->Sums()[20018]);
            if (i!=count && i!=8 && i!=64 && i!=256) continue;
            auto name=std::to_string(w)+"-d"+std::to_string(depth)+"-s"+std::to_string(seed)+"-"+std::to_string(i);
            Save(folder/(name+".pfm"),*view.Completed);
            for (unsigned j=0;j<w*cfg.Extent.y;++j) recovered+=unsigned(view.Completed->Sums()[j].w)>>23;
            auto sorted=times;
            std::sort(sorted.begin(),sorted.end());
            std::cout<<"CURVED "<<name<<" recovered_on_saved_frames="<<recovered;
            if (!sorted.empty()) std::cout<<" median_us="<<sorted[sorted.size()/2]<<" p95_us="<<sorted[sorted.size()*95/100];
            std::cout<<std::endl;
        }
    };
    if (mode=="curved-short") { capture(320,4,574); return; }
    if (mode=="curved-view") { capture(768,4,2015); return; }
    if (mode=="curved-probe") { capture(320,4,1); return; }
    capture(320,4,2015);
    capture(320,4,2015,811);
    for (unsigned depth:{2,8,16}) capture(320,depth,512);
    capture(640,4,512);
    capture(1280,4,128);
}
