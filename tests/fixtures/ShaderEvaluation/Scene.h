#pragma once
#include "Hazel/Assets/ImportedAsset.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Renderer/Scene/RenderRevision.h"
#include "Hazel/Scene/Entity.h"
#include <filesystem>
#include <iostream>

namespace ShaderEval {
using namespace Hazel;
namespace fs = std::filesystem;
using Root = Ref<const RenderRevision>;

inline void Require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}
struct alignas(16) Record {
    glm::vec4 Position, UV, World, Map, Surface;
    glm::ivec4 Keys;
};
static_assert(alignof(Record)==16 && sizeof(Record)==96 && offsetof(Record,Position)==0 &&
    offsetof(Record,UV)==16 && offsetof(Record,World)==32 && offsetof(Record,Map)==48 &&
    offsetof(Record,Surface)==64 && offsetof(Record,Keys)==80);
using Rows = std::array<Record,3>;

struct Fixture {
    Ref<Scene> SceneData = CreateRef<Scene>();
    Ref<ProjectAssets> Assets;
    Root Previous;

    Fixture(const fs::path& folder, const fs::path& native, void (*customize)(GeometryData&) = nullptr) {
        Require(fs::create_directory(folder), "Need a fresh isolated fixture directory");
        Assets = CreateRef<ProjectAssets>(folder);
        SceneData->SetAssets(Assets);
        SceneData->Presentation().SceneReferred=true;
        // Reuse the native diagnostic manifest and slot in a private copy only.
        fs::create_directory(folder/"Native");
        fs::copy(native, folder/"Native/Direct_v1", fs::copy_options::recursive);
        const auto path = folder/"Native/Direct_v1/Import.himport";
        auto manifest = ReadImport(path);
        auto& mesh = manifest.Meshes.at(0);
        GeometryData g;
        g.Mesh = mesh.ID;
        for (glm::vec2 p : {glm::vec2(-1,-1),glm::vec2(1,-1),glm::vec2(-1,1)}) {
            MeshVertex v;
            v.Position = {p,0};
            v.UV = (p+1.f)*.5f;
            v.UV1 = v.UV*.5f;
            g.Vertices.push_back(v);
        }
        g.Indices = {0,1,2};
        g.Primitives.push_back({7,0,3,MeshUV0|MeshUV1,{}});
        if (customize) customize(g);
        g.UpdateBounds();
        auto bytes = EncodeGeometry(g);
        mesh.GeometryHash = AssetHash(bytes);
        FileSystem::WriteFileAtomically(folder/mesh.Geometry,[&](auto& out){ out << bytes; });
        FileSystem::WriteFileAtomically(path,[&](auto& out){ out << WriteImportText(manifest); });
        for (int i=0;i<2;++i) {
            Publish(i,false);
            auto entity = SceneData->CreateEntityWithUUID(101+i, i ? "back" : "front");
            auto& transform = entity.GetComponent<TransformComponent>();
            transform.Scale = {i ? -1.f : 1.f,1,2};
            transform.Translation = {i ? .25f : -.125f,0,-float(i)};
            auto& binding = entity.AddComponent<MeshRendererComponent>();
            binding.Mesh = mesh.Output;
            binding.Materials[7] = i ? "back.hmat" : "front.hmat";
        }
        Previous = SceneData->SealRenderScene();
        for (int i=0;i<2;++i)
            SceneData->GetEntityByUUID(101+i).GetComponent<TransformComponent>().Translation.x = 0;
    }
    void Publish(int i, bool edit) {
        MaterialDefinition mat;
        mat.Alpha = MaterialAlpha::Mask;
        mat.DoubleSided = true;
        mat.Emissive = {1,0,0};
        mat.EmissiveStrength = i ? 3 : 2;
        auto& tex = mat.Textures[0];
        tex.Image = i ? "back.tga" : "front.tga";
        tex.Min = TextureFilter::NearestMipmapNearest;
        tex.Mag = TextureFilter::Nearest;
        if (i) {
            tex.Coordinates = {1,{1,0},{2,2},0};
            tex.S = edit ? TextureWrap::MirroredRepeat : TextureWrap::ClampToEdge;
        }
        auto root = Assets->Root();
        const auto file = root/tex.Image;
        FileSystem::WriteFileAtomically(root/"test.tga",[&](auto& out){
            const unsigned char header[] = {0,0,2,0,0,0,0,0,0,0,0,0,16,0,16,0,32,40};
            out.write(reinterpret_cast<const char*>(header),18);
            for (int n=0;n<256;++n) {
                int x=n%16;
                out.put(char(x>=14 || x==4 || x==5 ? 255 : 0));
                out.put(char(x%2 ? 255 : 0));
                out.put(char(!i ? 255 : edit ? 0 : 128));
                out.put(char(i || x>=8 ? 255 : 0));
            }
        });
        Assets->ImportTexture(root/"test.tga",tex.Image,edit ? AssetHash(ReadAssetBytes(file,4096)) : "");
        fs::path material = i ? "back.hmat" : "front.hmat";
        FileSystem::WriteFileAtomically(root/material,[&](auto& out){out << WriteMaterialText(mat);});
        if(edit) Assets->Reload(material);
    }
};

inline const RenderMesh& Draw(const Root& root, unsigned i) {
    for (auto& instance : root->Instances)
        if(instance->Draw.Identity==101+i) return instance->Draw;
    throw std::runtime_error("Missing accepted override");
}

inline Rows Project(const Root& root, const Root& previous) {
    Rows rows{};
    Require(root->Instances.size()==2 && Draw(root,0).Geometry==Draw(root,1).Geometry &&
        Draw(root,0).Materials.at(0)!=Draw(root,1).Materials.at(0),"Expected two overrides on one accepted mesh");
    const auto& geometry = Draw(root,0).GeometryForDraw();
    for(unsigned v=0;v<3;++v) {
        auto& p=geometry.Vertices.at(geometry.Indices.at(v));
        rows[v].Position={p.Position,1};
        rows[v].UV={p.UV,p.UV1};
    }
    // The shared planar triangle has a constant frame.
    rows[2].World=geometry.Vertices.at(0).Tangent;
    rows[2].Map={geometry.Vertices.at(0).Normal,0};
    for(int i=0;i<2;++i) {
        auto& d=Draw(root,i);
        auto& prior=Draw(previous,i);
        Require(d.Instance==prior.Instance,"Motion instance changed");
        const auto& mat=*d.Materials.at(0);
        const auto& uv=mat.Textures[0].Coordinates;
        Require(mat.Alpha==MaterialAlpha::Mask && !uv.Rotation && uv.Set<2,"Unsupported discriminator material");
        rows[i].World={d.World[0].x,d.World[1].y,d.World[3].z,prior.World[3].x};
        rows[i].Map={uv.Scale,uv.Offset};
        rows[i].Surface={mat.AlphaCutoff,mat.Emissive.x*mat.EmissiveStrength,
                         geometry.Vertices.at(0).Tangent.w,float(d.Handedness)};
        // Stress signed transport independently of the allocator's low entity indices.
        rows[i].Keys={i,1-i,int(uv.Set),i ? d.Picking : -123456789};
    }
    return rows;
}
}
