#pragma once
// Bounded whole-population admission. No gameplay, presentation, MetalFX,
// benchmark loop or edits to the input project.
#include <sys/stat.h>
#include <sys/attr.h>
#include <unistd.h>
#include <set>

static void ScenePopulation(const std::filesystem::path& path)
{
    auto& backend = static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    const auto initial = backend.GraphStats();
    auto target = SceneTarget();
    std::vector<std::filesystem::path> snapshots;
    {
        auto project = Project::LoadCandidate(path);
        Check(bool(project),"Population project unavailable");
        auto scene = project->LoadScene(project->GetConfig().StartScene);
        auto root = scene->SealRenderScene();
        uint64_t logical = 0, allocated = 0, clones = 0, exclusive = 0, measured = 0;
        for (const auto& [key,image] : root->Images) {
            snapshots.push_back(image.Value->Snapshot);
            logical += image.Value->Bytes;
            clones += image.Value->Cloned;
            struct stat info{};
            Check(!stat(snapshots.back().c_str(), &info),"Missing accepted image snapshot");
            allocated += info.st_blocks*512;
            struct attrlist list{};
            list.bitmapcount = ATTR_BIT_MAP_COUNT;
            list.forkattr = ATTR_CMNEXT_PRIVATESIZE;
            struct __attribute__((packed)) { uint32_t Size; uint64_t Bytes; } result{};
            if (!getattrlist(snapshots.back().c_str(),&list,&result,sizeof(result),FSOPT_ATTR_CMN_EXTENDED) &&
                result.Size == sizeof(result)) {
                exclusive += result.Bytes;
                ++measured;
            }
        }
        std::set<std::tuple<TextureFilter,TextureFilter,TextureWrap,TextureWrap,bool>> samplers;
        std::set<std::filesystem::path> base;
        for (auto& [key,m] : root->Materials)
            for (unsigned i=0; i<MaterialTextureCount; ++i) {
                const auto& image = m.Value->Textures[i];
                if (image.Image.empty()) continue;
                if (!i) base.insert(image.Image);
                const auto spec = MaterialTextureSpecification(MaterialTexture(i),image);
                samplers.emplace(image.Min,image.Mag,image.S,image.T,spec.GenerateMips);
            }
        SceneCameraView camera;
        camera.Orthographic = true;
        camera.ViewProjection = camera.Projection = glm::ortho(-100.f,100.f,-100.f,100.f,-100.f,100.f);
        auto frame = SceneRenderer::ProjectView(root,camera,{256,256});
        frame.Environment.reset();
        frame.Presentation.AmbientOcclusion.Enabled = false;
        frame.Presentation.Shadows.Enabled = false;
        frame.ShadowCasters.clear();
        frame.Meshes.clear();
        for (auto& item : root->Instances) {
            frame.Meshes.emplace_back();
            static_cast<RenderMesh&>(frame.Meshes.back()) = item->Draw;
        }
        std::cout << "Population instances=" << root->Instances.size() << " geometry=" << root->Geometry.size()
                  << " materials=" << root->Materials.size() << " images=" << root->Images.size() << " samplers=" << samplers.size()
                  << " base=" << base.size() << " logical=" << logical << " blocks_bytes=" << allocated << " cloned=" << clones
                  << " exclusive_bytes=" << exclusive << " measured=" << measured
                  << " sampler_limit=" << backend.Device()->NativeDevice()->maxArgumentBufferSamplerCount()
                  << " max_buffer=" << backend.Device()->NativeDevice()->maxBufferLength() << std::endl;
        Check(base.size()>16,"Insufficient population for admission control");
        for (int run=0; run<4; ++run) {
            auto before = backend.GraphStats();
            Begin(target);
            const auto start = std::chrono::steady_clock::now();
            Renderer3D::Render(frame,false,false,run<2);
            if (run>=2) Renderer3D::Render(frame,false,false,false,nullptr,false,Renderer3D::MaterialPass::AlphaBlend);
            const auto recorded = std::chrono::steady_clock::now();
            Finish(target,*scene);
            auto s = backend.GraphStats();
            if (run==3) Check(s.DescriptorPages-before.DescriptorPages > 1 && s.MaterialLookups-before.MaterialLookups == s.MaterialHits-before.MaterialHits &&
                              s.RecordHits-before.RecordHits >= 4*(s.MaterialLookups-before.MaterialLookups),
                              "Static forward did not span pages or failed to reuse object, material, selection and map records");
            if (run==1 || run==3) Check(s.Streams==before.Streams && s.CreatedImages==before.CreatedImages,
                              "Static frame duplicated immutable resources");
            std::cout << "Population run=" << run << " streams=" << s.Streams-before.Streams
                      << " hits=" << s.GeometryHits-before.GeometryHits << " geometry=" << s.GeometryBytes-before.GeometryBytes
                      << " scene_bytes=" << s.SceneBytes << " scene_pages=" << s.ScenePages
                      << " records=" << s.Records-before.Records << " kept=" << s.RecordHits-before.RecordHits
                      << " record_upload=" << s.RecordBytes-before.RecordBytes << " tables=" << s.DescriptorPages-before.DescriptorPages
                      << " table_upload=" << s.DescriptorBytes-before.DescriptorBytes << " image_slots=" << s.Images-before.Images
                      << " sampler_slots=" << s.Samplers-before.Samplers << " image_bytes=" << s.LiveImages-initial.LiveImages
                      << " image_versions=" << s.CreatedImages-initial.CreatedImages << " image_hits=" << s.Reused-before.Reused
                      << " materials=" << s.MaterialLookups-before.MaterialLookups << " cached=" << s.MaterialHits-before.MaterialHits
                      << " record_us=" << std::chrono::duration<double,std::micro>(recorded-start).count()
                      << " lower_us=" << s.LowerUS-before.LowerUS << " scene_us=" << s.SceneUS-before.SceneUS << " lookup_us=" << s.LookupUS-before.LookupUS
                      << " realize_us=" << s.RealizeUS-before.RealizeUS << " register_us=" << s.RegisterUS-before.RegisterUS
                      << " compile_us=" << s.CompileUS-before.CompileUS << " encode_us=" << s.EncodeUS-before.EncodeUS << std::endl;
        }
        RayRequest inspection;
        inspection.Domain=RayDomain::GeometryOnly;
        inspection.Revision=root;
        inspection.Rays.push_back({{0,1.6,0},{1,0,0},.001f,200});
        auto result=backend.InspectRays(inspection);
        RayChecks::Wait(backend,result,"population-after-raster-geometry-only");
        Check(!result->Metrics.UploadedBytes && result->Metrics.Primitives==root->Geometry.size() &&
              result->Metrics.Instances==root->Instances.size(),"Ray build duplicated accepted raster geometry");
        inspection.Domain=RayDomain::InspectGeometry;
        inspection.Rays[0].Footprint={0,.005f,-1};
        // Probe triangle interiors across the five raster pages, including
        // materials outside the timing fan. Coincident geometry can win ties.
        for (const auto& instance : root->Instances) {
            const auto& mesh=instance->Draw;
            const auto& g=mesh.GeometryForDraw();
            for (const auto& part : g.Primitives) {
                for (unsigned k=0; k<8 && k<part.IndexCount/3; ++k) {
                    const auto start=part.FirstIndex+3*(uint64_t(k)*(part.IndexCount/3)/8);
                    auto corner=[&](unsigned j) {
                        return glm::dvec3(glm::dmat4(mesh.World)*glm::dvec4(g.Vertices.at(g.Indices.at(start+j)).Position,1));
                    };
                    const auto a=corner(0), b=corner(1), c=corner(2);
                    const auto n=glm::cross(b-a,c-a);
                    if (glm::length(n)<1e-10) continue;
                    const auto direction=glm::normalize(n);
                    inspection.Rays.push_back({(a+b+c)/3.+direction*.001,-glm::vec3(direction),
                                               0,.002f,255,RayMode::Closest,{.0001f,0,-1}});
                }
            }
        }
        auto surfaces=backend.InspectRays(inspection);
        RayChecks::Wait(backend,surfaces,"population-after-raster-surface");
        Check(surfaces->Metrics.Images==root->Images.size() && !surfaces->Metrics.UploadedBytes &&
              !surfaces->Metrics.BuiltPrimitives && !surfaces->Metrics.BuiltInstances &&
              !surfaces->Metrics.ImageUploads && !surfaces->Metrics.MaterialUploads,"Ray resource reuse failed");
        std::set<uint32_t> selected;
        for (size_t i=0;i<surfaces->Results.size();++i) {
            if (!surfaces->Results[i].Key.w) continue;
            const auto& decoded=surfaces->Surfaces[i];
            if (!surfaces->Resolve(i,*root).OverrideOrDefault.Textures[0].Image.empty()) {
                Check(decoded.Selection.x<surfaces->Metrics.Images,"Invalid cross-page ray index");
                selected.insert(decoded.Selection.x);
            }
        }
        Check(selected.size()>32,"Ray inspection remained within a single raster page");
        std::cout<<"PASS distinct raster base images hit="<<selected.size()<<std::endl;
        backend.ReleaseAcceleration();
    }
    target->Poll();
    for (const auto& file : snapshots) Check(!std::filesystem::exists(file),"Population snapshot outlived reader");
    auto end = backend.GraphStats();
    std::cout << "Population retired files=" << snapshots.size() << " scene_bytes=" << end.SceneBytes
              << " images=" << end.LiveImages << " initial_scene=" << initial.SceneBytes << " initial_images=" << initial.LiveImages << std::endl;
    Check(end.LiveImages <= initial.LiveImages && end.SceneBytes <= initial.SceneBytes,"Population leaked pages");
}
