#pragma once

#include "Renderer3DParity.h"

// The same linear FP32 inspection route
// exercises production forward packets, lighting, atlas allocation and readback.
template<class Capture>
void RectLightingQualification(Hazel::SceneSubmission& frame, const Hazel::SubmittedMesh& draw, const Hazel::Ref<Hazel::Framebuffer>& target,
                               Hazel::MaterialDefinition* material, Capture render)
{
    using namespace Hazel;
    constexpr size_t pixel = 24*65+32;
    const glm::vec3 origin(render(SurfaceView::WorldPosition)->Color[pixel]);
    auto addLight = [&](glm::vec3 delta, glm::vec3 x, glm::vec3 y, float intensity, bool shadow) {
        SubmittedRectLight l;
        l.Position = origin + delta;
        l.X = x;
        l.Y = y;
        l.Area = glm::length(glm::cross(x,y));
        l.Normal = -glm::normalize(glm::cross(x,y));
        l.Radiance = glm::vec3(intensity);
        l.CastShadows = shadow;
        frame.RectLights = {l};
    };
    auto probe = [&](SurfaceView debug = SurfaceView::Direct) {
        auto image = render(debug);
        float value = image->Color[pixel].r;
        if (image->Entity[pixel] != draw.Picking || !(value >= 0 && std::isfinite(value)))
            throw std::runtime_error("Rectangle probe lost receiver or returned invalid radiance");
        return value;
    };
    struct Case { const char* Name; glm::vec3 Position; float Width, Height, Roll, Yaw, View; };
    for (auto c : std::initializer_list<Case>{
        {"normal",{0,0,3},2,1,0,0,0}, {"wide",{0,0,2},4,1,0,0,0},
        {"aspect",{.4,.3,2},4,.27,0,0,0}, {"rot",{.4,.3,2},4,.27,.7,0,0},
        {"far",{-.7,.1,10},3,1,.4,.5,.1}, {"close",{0,0,.3},2,1,0,0,0},
        {"offaxis",{-2,.3,3},2,1,.2,.2,.55}, {"edge",{-1,.3,3},2,1,.25,0,.6},
        {"grazing",{-2,0,.4},1.4,1.2,0,-1.3,1.4}, {"horizon",{-2,0,.12},1.4,1.2,0,-1.35,1.2},
        {"mapped",{-.5,.5,1.8},2,1,.35,-.4,.25}, {"tilt",{1,0,2},3,1,.7,.6,.2}, {"behind",{0,0,-3},2,1,0,glm::pi<float>(),0},
        {"rear",{0,0,3},2,1,0,glm::pi<float>(),0}}) {
        const glm::vec3 u(std::cos(c.Yaw),0,-std::sin(c.Yaw)), v(0,1,0);
        addLight(c.Position, c.Width*(std::cos(c.Roll)*u + std::sin(c.Roll)*v),
                 c.Height*(std::cos(c.Roll)*v - std::sin(c.Roll)*u),1,false);
        frame.Camera.ToCamera = {std::sin(c.View),0,std::cos(c.View)};
        material->Textures[2].Image.clear();
        frame.Meshes[0].Geometry = draw.Geometry;
        if (std::string(c.Name) == "mapped") {
            // Rotate the Direct_v1 (+1,+129,+255) tangent slope to (.25,-.2).
            auto plane = CreateRef<MeshAsset>(*draw.Geometry);
            ++plane->Generation;
            plane->Geometry.Vertices.resize(4);
            plane->Geometry.Indices.resize(6);
            plane->Geometry.Primitives[0].IndexCount = 6;
            plane->Geometry.UpdateBounds();
            const float angle = std::atan2(-.2f,.25f) - std::atan2(129.f,1.f);
            for (auto& point : plane->Geometry.Vertices) {
                point.UV = {.25f,.25f};
                point.Tangent = {std::cos(angle),std::sin(angle),0,1};
            }
            frame.Meshes[0].Geometry = plane;
            material->NormalScale = glm::length(glm::vec2(.25,-.2))*255.f/std::hypot(1.f,129.f);
            material->Textures[2].Image = "Reference/Direct_v1/Surfaces/NormalPlusY.tga";
        }
        for (float r : {.045f,.11f,.28f,.55f,.85f}) for (int metal : {1,0}) {
            material->Roughness = r;
            material->Metallic = float(metal);
            material->BaseColor = glm::vec4(glm::vec3(metal ? 1.f : .65f),1);
            const float single = probe(SurfaceView::DirectGGX);
            const float total = probe();
            if ((c.Position.z < 0 || std::string(c.Name)=="rear") && total != 0)
                throw std::runtime_error("Rectangle back emission");
            if (std::string(c.Name)=="normal" && r==.28f && metal && std::abs(single-.688144f)>.035f)
                throw std::runtime_error("Rectangle GGX disagrees with area quadrature");
            std::cout<<"RECT_LINEAR "<<c.Name<<" "<<r<<" "<<metal<<" "<<single<<" "<<total<<std::endl;
        }
    }
    frame.Camera.ToCamera = {0,0,1};
    material->Roughness = .5f;
    material->Metallic = 0;
    material->BaseColor = {.6,.6,.6,1};
    material->SpecularFactor = 0;
    addLight({-.2,.05,1},{1.5,0,0},{0,1,0},2,true);
    const auto clear = probe();
    if (std::abs(clear-.364908f)>.001f) throw std::runtime_error("Rectangle Lambert integral");
    target->Resize(87,63);
    auto larger = render(SurfaceView::Direct);
    target->Resize(65,49);
    if (std::abs(larger->Color[31*87+43].r-clear)>.0001f || std::abs(probe()-clear)>.0001f)
        throw std::runtime_error("Rectangle changed across resize");
    auto occlusion = [&](std::string name,float left,float right,float bottom,float depth) {
        auto block = draw;
        block.Picking = 31;
        block.SetWorld(glm::translate(glm::mat4(1),origin+glm::vec3((left+right)/2,(bottom+1)/2,depth)) *
                       glm::scale(glm::mat4(1),glm::vec3(right-left,1-bottom,.0001f)));
        frame.ShadowCasters = {block};
        float result = probe();
        if (name=="wall" && result>.001f) throw std::runtime_error("Rectangle shadow through wall");
        std::cout<<"RECT_VIS "<<name<<" "<<result<<" "<<clear<<std::endl;
    };
    occlusion("wall",-1,1,-1,.5f);
    occlusion("thin",-.125f,-.075f,-1,.5f);
    occlusion("corner",0,1,0,.5f);
    for (float depth : {.05f,.5f}) {
        int i=0;
        for (float edge : {-.16f,-.04f,0.f,.02f,.16f})
            occlusion((depth<.1f ? "near" : "far")+std::to_string(i++),edge,1,-1,depth);
    }
    auto panels = CreateRef<Scene>();
    panels->Presentation().SceneReferred = true;
    auto plate = panels->CreateEntity("Opaque second panel");
    plate.AddComponent<RectLightComponent>().Intensity = 0;
    for (float z : {1.f,-1.f}) {
        auto& tr = plate.GetComponent<TransformComponent>();
        tr.Translation = origin+glm::vec3(0,0,.5f);
        tr.Scale.z = z;
        auto revision = panels->SealRenderScene();
        auto packet = SceneRenderer::ProjectView(revision,frame.Camera,{65,49});
        // This probe uses an unsealed receiver. Reuse the real panel geometry
        // and both winding sections as an unsealed caster in the same domain.
        const auto& visible = packet.ShadowCasters.at(0);
        SubmittedMesh panel;
        panel.Geometry = visible.Geometry;
        panel.Materials = visible.Materials;
        panel.SetWorld(visible.World);
        frame.ShadowCasters = {panel};
        std::cout << "RECT_BLOCK " << z << " " << probe() << std::endl;
        if (probe()>.001f) throw std::runtime_error("Rectangle did not occlude second source");
    }
    frame.ShadowCasters.clear();
    material->Textures[0].Image = "Reference/Direct_v1/Surfaces/NormalPlusY.tga";
    const float colored = probe();
    material->Textures[0].Image.clear();
    if (!(colored>0 && colored<clear)) throw std::runtime_error("Rectangle base texture missing");
    std::cout << "RECT_TEXTURE " << colored << " " << clear << std::endl;
    frame.RectLights.clear();

    // A fixed smooth shoulder edge with independently reconstructed triangle
    // normals. An ideal tangent-space normal must equal no normal texture.
    const glm::vec3 ns(.8094556f,.5401275f,-.2303126f), eye(.0910250f,.0376801f,-.9951355f);
    frame.Light = SubmittedDirectional{{-.1247723f,.8833528f,.4517960f},glm::vec3(1)};
    for (auto ng : {glm::vec3(.7518949,.609008,-.252514),glm::vec3(.7199312,-.2890093,-.6310093)}) {
        auto plane = CreateRef<MeshAsset>(*draw.Geometry);
        auto& g = plane->Geometry;
        g.Vertices.resize(4);
        g.Indices.resize(6);
        g.Primitives[0].IndexCount = 6;
        const auto u=glm::normalize(glm::cross(glm::vec3(0,1,0),ng)), v=glm::cross(ng,u);
        for (auto& point : g.Vertices) {
            point.Position = u*point.Position.x + v*point.Position.y;
            point.Normal = ns;
            point.Tangent = glm::vec4(glm::normalize(glm::cross(glm::vec3(0,1,0),ns)),1);
            point.UV = {.25f,.25f};
        }
        g.UpdateBounds();
        frame.Meshes[0].Geometry = plane;
        for (float yaw : {-3.f,0.f,3.f}) {
            auto V=glm::vec3(glm::rotate(glm::mat4(1),glm::radians(yaw),glm::vec3(0,1,0))*glm::vec4(eye,0));
            frame.Camera.ToCamera = V;
            frame.Camera.ViewProjection=glm::ortho(-.8f,.8f,-.6f,.6f,.1f,10.f)*
                glm::lookAt(V*3.f,glm::vec3(0),glm::vec3(0,1,0));
            material->Textures[2].Image.clear();
            const auto original=probe();
            material->Textures[2].Image="Reference/Direct_v1/Surfaces/NormalPlusY.tga";
            material->NormalScale=0;
            const auto neutral=probe();
            std::cout<<"RECT_FRAME "<<yaw<<" "<<original<<" "<<neutral<<std::endl;
            if (std::abs(neutral-original)>.00005f) throw std::runtime_error("Neutral map changed direct shading");
        }
    }
}
