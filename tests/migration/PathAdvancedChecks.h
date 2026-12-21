// Raw, scene-linear single-interface measurements. advanced.py owns the
// independent directional integrals. No shader formula is called by the scorer.
static void AdvancedChecks(MetalRendererAPI& api,const std::filesystem::path& folder,char stage)
{
    ShaderEval::Fixture fixture(folder/"advanced","examples/RenderingReference/Assets/Native/Direct_v1");
    auto sky=CreateRef<PreparedEnvironment>();
    sky->Background.Side=8;
    sky->Background.Mips.emplace_back(6*64*3,1.f);
    auto measure=[&](const std::string& name,MaterialDefinition m,float mu=1.f,bool mirror=false) {
        auto& transform=fixture.SceneData->GetEntityByUUID(101).GetComponent<TransformComponent>();
        transform.Scale.x=mirror ? -1 : 1;
        FileSystem::WriteFileAtomically(fixture.Assets->Root()/"front.hmat",
            [&](auto& out){out<<WriteMaterialText(m);});
        fixture.Assets->Reload("front.hmat");
        auto root=CreateRef<RenderRevision>(*fixture.SceneData->SealRenderScene());
        auto item=root->Instances.at(root->Instances[0]->Draw.Identity==101 ? 0 : 1);
        root->Instances={item};
        root->Slots={{item->Draw.Instance.Slot,0}};
        root->Environment=sky;
        glm::vec3 target(transform.Scale.x*-.375f,-.75f,0);
        const float x=std::sqrt((1-mu*mu)*.5f);
        auto eye=target+glm::vec3(x,x,mu);
        auto cfg=Camera(eye,.00001f,96);
        cfg.View=glm::lookAt(eye,target,glm::vec3(0,1,0));
        cfg.Depth=name.find("emission")==0 ? 0 : 1;
        for (bool hitOnly:{true,false}) for (unsigned seed=0;seed<8;++seed) {
            cfg.BSDFOnly=hitOnly;
            cfg.Seed=313+7919*seed;
            PathView view;
            unsigned count=!hitOnly && (name=="brush" || name=="coat" || name=="cloth" || name=="filmThin") ? 16 : 1;
            for (unsigned i=1;i<=count;++i) {
                view.Update(api,root,cfg,false,count);
                Wait(api,view.Pending);
                view.Update(api,root,cfg,true,count);
                if (i!=1 && i!=count) continue;
                glm::dvec3 sum{},square{};
                unsigned valid=0;
                for (unsigned j=0;j<9216;++j) {
                    auto v=view.Completed->Sums()[j];
                    glm::dvec3 rgb=glm::dvec3(v)/double(i);
                    sum+=rgb;
                    square+=rgb*rgb;
                    valid+=unsigned(v.w)&255;
                }
                std::cout<<"ADV "<<name<<" "<<hitOnly<<" "<<seed<<" "<<i;
                for (auto a:{sum,square}) for (unsigned k=0;k<3;++k) std::cout<<" "<<a[k]/9216;
                std::cout<<" "<<valid/9216.<<std::endl;
            }
        }
    };
    // Back texel 5 is RGBA=(128,255,255,255), 4=(128,0,255,255).
    auto bind=[](MaterialDefinition& m,MaterialTexture role) {
        auto& image=m.Textures[unsigned(role)];
        image.Image="back.tga";
        image.Coordinates={1,{.03125f,0},{2,2},0};
    };
    MaterialDefinition metal;
    metal.Metallic=1;
    metal.AnisotropyStrength=.95f;
    metal.AnisotropyRotation=.78539816f;
    if (stage=='a') {
        measure("brush",metal,.28f);
        measure("mirror",metal,.28f,true);
        auto mapped=metal;
        // UV1 x=.15625 -> texel 5. RG=(128,255), B=255. UV0 would select 10.
        bind(mapped,MaterialTexture::Anisotropy);
        measure("texture",mapped,.28f);
        metal.AnisotropyRotation+=1.57079633f;
        measure("rotated",metal,.28f);
        metal.AnisotropyStrength=0;
        measure("iso",metal,.28f);
        metal.AnisotropyStrength=.0001f;
        measure("limit",metal,.28f);
        metal.TransmissionFactor=1;
        Check(PathLighting::Unsupported(metal),"Anisotropic transmission admitted");
    }
    MaterialDefinition base;
    base.BaseColor={.8,.45,.2,1};
    auto coat=base;
    coat.ClearcoatFactor=.8f;
    coat.ClearcoatRoughness=.45f;
    if (stage=='b') {
        measure("coat",coat,.4f);
        auto mapped=coat;
        bind(mapped,MaterialTexture::ClearcoatWeight);
        bind(mapped,MaterialTexture::ClearcoatRoughness);
        measure("coatMaps",mapped,.4f);
        bind(mapped,MaterialTexture::ClearcoatNormal);
        mapped.Emissive=glm::vec3(1);
        measure("emissionMapped",mapped,.4f);
        metal.ClearcoatFactor=.25f;
        metal.ClearcoatRoughness=.45f;
        measure("lamp",metal,.28f);
        auto light=coat;
        light.Emissive=glm::vec3(1);
        measure("emission",light,.4f);
        coat.ClearcoatRoughness=0;
        measure("deltaCoat",coat,.4f);
        coat.Roughness=0;
        measure("bothDelta",coat,.4f);
        coat.TransmissionFactor=1;
        coat.ClearcoatRoughness=.45f;
        measure("coatGlass",coat,.4f);
        coat.Roughness=.5f;
        measure("coatFrost",coat,.4f);
    }
    if (stage=='c') {
        base.SheenColor={1,.32,.1};
        base.SheenRoughness=.8f;
        measure("cloth",base,.4f);
        auto fabric=base;
        bind(fabric,MaterialTexture::SheenColor);
        bind(fabric,MaterialTexture::SheenRoughness);
        measure("sheenMaps",fabric,.4f);
        fabric.TransmissionFactor=1;
        Check(PathLighting::Unsupported(fabric),"Transmitting sheen admitted");
        measure("edge",base,.065f);
        base.ClearcoatFactor=.8f;
        base.ClearcoatRoughness=.45f;
        measure("varnish",base,.4f);
        base.Roughness=0;
        measure("clothDelta",base,.4f);
    }
    if (stage=='d') {
        base.IridescenceFactor=1;
        base.IridescenceIOR=1.8f;
        base.IridescenceThicknessMaximum=500;
        measure("film",base,.4f);
        auto mapped=base;
        bind(mapped,MaterialTexture::IridescenceWeight);
        bind(mapped,MaterialTexture::IridescenceThickness);
        measure("filmMaps",mapped,.4f);
        mapped.TransmissionFactor=1;
        mapped.ThicknessFactor=.1f;
        Check(!PathLighting::Unsupported(mapped),"Dielectric bulk film rejected");
        mapped.Metallic=.01f;
        Check(PathLighting::Unsupported(mapped),"Metallic bulk film admitted without proof");
        measure("filmFace",base);
        base.Metallic=1;
        measure("filmMetal",base,.4f);
        base.Metallic=0;
        base.TransmissionFactor=1;
        measure("filmThin",base,.4f);
        base.ClearcoatFactor=.8f;
        base.ClearcoatRoughness=.45f;
        measure("filmCoat",base,.4f);
        base.ClearcoatFactor=0;
        base.Roughness=0;
        measure("filmSmooth",base,.4f);
        base.IridescenceThicknessMaximum=300;
        measure("film300",base,.4f);
        base.IridescenceThicknessMaximum=0;
        base.IridescenceThicknessMinimum=0;
        measure("zeroThickness",base,.4f);
        base.IridescenceFactor=0;
        base.IridescenceThicknessMaximum=500;
        measure("zeroWeight",base,.4f);
    }
}
