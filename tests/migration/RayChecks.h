#pragma once
#include "Hazel/Renderer/Scene/RayQuery.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Renderer/Text/Font.h"

namespace RayChecks
{
using Batch = Ref<const RayBatch>;
static void Wait(RendererAPI& backend, const Batch& batch, const char* name)
{
    Check(bool(batch),"No ray submission slot");
    const auto start = std::chrono::steady_clock::now();
    auto deadline = start+std::chrono::seconds(15);
    while (!batch->Complete && std::chrono::steady_clock::now()<deadline) {
        backend.PollRays();
        std::this_thread::yield();
    }
    Check(batch->Complete,"Ray timeout");
    Check(batch->Error.empty(),batch->Error.c_str());
    const auto& s = batch->Metrics;
    std::cout << "RAY " << name << " instances=" << s.Instances << " triangles=" << s.Triangles
              << " unique=" << s.Primitives << " builds=" << s.BuiltPrimitives << "/" << s.BuiltInstances
              << " geometry=" << s.GeometryBytes << " uploaded=" << s.UploadedBytes
              << " blas=" << s.PrimitiveBytes << " tlas=" << s.InstanceBytes << " live_as=" << s.LiveStructures
              << " poll_us=" << std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count()
              << " prepare_us=" << s.PrepareUS << " compact=" << s.CompactPrimitiveBytes << " scratch=" << s.ScratchBytes << " register_us=" << s.RegisterUS << " compile_us=" << s.CompileUS
              << " edges=" << s.Edges << " barriers=" << s.Barriers << " encode_us=" << s.EncodeUS
              << " blas_us=" << s.PrimitiveUS << " tlas_us=" << s.InstanceUS << " query_us=" << s.QueryUS
              << " capacity=" << s.Capacity << " sections=" << s.Sections << " records=" << s.Materials
              << " images=" << s.Images << " samplers=" << s.Samplers << " unsupported=" << s.Unsupported
              << " material_bytes=" << s.MaterialBytes << " material_upload=" << s.MaterialUploads
              << " image_bytes=" << s.ImageBytes << " image_upload=" << s.ImageUploads << " generated=" << s.MipWrites
              << " table=" << s.TableBytes << " rows=" << s.SectionBytes << " resident=" << s.ResidentBytes
              << " rays=" << batch->Results.size() << " hits=" << std::count_if(batch->Results.begin(),batch->Results.end(),
                  [](const auto& hit){return hit.Key.w==1;}) << std::endl;
}

// Independent FP64 Moller-Trumbore in world coordinates, limited to the fixture.
static void Compare(const RayRequest& request, const Batch& batch)
{
    const auto& root = *request.Revision;
    double error = 0;
    for (size_t lane=0; lane<request.Rays.size(); ++lane) {
        const auto& ray = request.Rays[lane];
        const auto& result = batch->Results.at(lane);
        glm::dvec3 direction(ray.Direction);
        double distance = ray.Max;
        glm::dvec4 expected{};
        glm::uvec4 key{};
        for (size_t j=0; j<root.Instances.size(); ++j) {
            if (!(ray.Mask & (request.InstanceMasks.empty() ? 255 : request.InstanceMasks.at(j)))) continue;
            const auto& draw = root.Instances[j]->Draw;
            const auto& g = draw.GeometryForDraw();
            for (size_t k=0; k<g.Primitives.size(); ++k) {
                const auto& part = g.Primitives[k];
                for (uint32_t n=0; n<part.IndexCount/3; ++n) {
                    auto point = [&](int i) {
                        const auto& v = g.Vertices.at(g.Indices.at(part.FirstIndex+3*n+i));
                        return glm::dvec3(glm::dmat4(draw.World)*glm::dvec4(v.Position,1));
                    };
                    auto a = point(0), e = point(1)-a, f = point(2)-a, p = glm::cross(direction,f);
                    double det = glm::dot(e,p);
                    if (std::abs(det)<1e-12) continue;
                    bool front = det*glm::sign(glm::determinant(glm::dmat3(draw.World))) > 0;
                    if (!front && request.Domain==RayDomain::Opaque && !draw.Materials[k]->DoubleSided) continue;
                    auto offset = ray.Origin-a, q = glm::cross(offset,e);
                    double u = glm::dot(offset,p)/det, v = glm::dot(direction,q)/det, t = glm::dot(f,q)/det;
                    if (u<0 || v<0 || u+v>1 || t<ray.Min || t>=distance) continue;
                    distance=t;
                    expected={t,u,v,front ? 1. : 0.};
                    key={uint32_t(j),uint32_t(k),n,1};
                }
            }
        }
        if (ray.Mode==RayMode::Visibility) {
            key={0,0,0,key.w};
            expected={};
        }
        const auto diff = glm::abs(expected-glm::dvec4(result.Intersection));
        const auto delta = std::max({diff.x,diff.y,diff.z,diff.w});
        error = std::max(error,delta);
        if (result.Key!=key || !(delta<=2e-5)) {
            std::cerr << "lane=" << lane << " expected and native";
            for (int k=0;k<4;++k) std::cerr << " " << key[k] << "/" << result.Key[k];
            for (int k=0;k<4;++k) std::cerr << " " << expected[k] << "/" << result.Intersection[k];
            throw std::runtime_error(" Ray oracle mismatch");
        }
        if (key.w && ray.Mode==RayMode::Closest) {
            const auto resolved = batch->Resolve(lane,root);
            auto& draw = root.Instances.at(key.x)->Draw;
            Check(&resolved.Instance.Draw == &draw && resolved.Primitive.Slot==(key.y ? 0x100000077ULL : 7) &&
                &resolved.OverrideOrDefault==draw.Materials.at(key.y).get() &&
                resolved.Material.Slot==draw.Bindings.at(key.y).Slot &&
                resolved.OriginalTriangle==resolved.Primitive.FirstIndex/3+key.z,"Hit remap changed");
        }
    }
    std::cout << "PASS oracle lanes=" << request.Rays.size() << " maximum=" << error << std::endl;
}

static void Controlled(MetalRendererAPI& backend,const std::filesystem::path& directory)
{
    ShaderEval::Fixture fixture(directory/"mesh","examples/RenderingReference/Assets/Native/Direct_v1");
    auto& scene = *fixture.SceneData;
    RayRequest request;
    request.Measure = true;
    request.Revision = scene.SealRenderScene();
    request.Rays = {{{-.375,-.75,1},{0,0,-1},0,4},{{.375,-.75,1},{0,0,-1},1.5f,4},
        {{-.375,-.75,-2},{0,0,1},0,4},{{.375,-.75,-2},{0,0,1},0,4},
        {{-1.1,0,1},{0,0,-1},0,4},{{-.99999,-.5,1},{0,0,-1},0,4},
        {{-.375,-.75,1},{0,0,-1},0,1},{{-.375,-.75,1},{0,0,-1},1,2},
        {{-.375,-.75,1},{0,0,-1},1.001f,2},{{-.375,-.75,1},{0,0,-1},0,4,0}};
    const size_t count = request.Rays.size();
    for (size_t i=0; i<count; ++i) {
        auto r = request.Rays[i];
        r.Mode=RayMode::Visibility;
        request.Rays.push_back(r);
    }
    bool rejected = false;
    try { backend.InspectRays(request); } catch (const std::invalid_argument&) { rejected=true; }
    Check(rejected,"Masked visibility accepted");
    auto publish = [&](bool back, bool both, float roughness) {
        MaterialDefinition m;
        m.DoubleSided = both;
        m.Roughness = roughness;
        const std::filesystem::path path = back ? "back.hmat" : "front.hmat";
        FileSystem::WriteFileAtomically(fixture.Assets->Root()/path,[&](auto& out){out<<WriteMaterialText(m);});
        fixture.Assets->Reload(path);
    };
    publish(false,true,.3f);
    publish(true,true,.6f);
    request.Revision = scene.SealRenderScene();
    auto run = [&](const char* name) {
        auto result = backend.InspectRays(request);
        Wait(backend,result,name);
        Compare(request,result);
        return result;
    };
    auto first = run("first");
    auto plain=request;
    plain.Domain=RayDomain::Surface;
    for (auto& ray : plain.Rays) ray.Footprint={.01f,0,-1};
    auto untextured=backend.InspectRays(plain);
    Wait(backend,untextured,"untextured");
    Compare(plain,untextured);
    Check(!untextured->Metrics.Images && untextured->Surfaces[0].Base==glm::vec4(1) &&
          untextured->Surfaces[0].Parameters.y==.3f,"Untextured surface mismatch");
    Check(first->Metrics.BuiltPrimitives==1 && first->Metrics.BuiltInstances==1 &&
        first->Resolve(0,*request.Revision).OverrideOrDefault.Roughness != first->Resolve(1,*request.Revision).OverrideOrDefault.Roughness,
        "Shared geometry override mismatch");
    auto reuse = run("reuse");
    Check(!reuse->Metrics.BuiltInstances && !reuse->Metrics.BuiltPrimitives && !reuse->Metrics.UploadedBytes,"Static rebuild");
    // Re-sealing a material change replaces lookup records independently of AS.
    publish(false,false,.7f);
    request.Revision = scene.SealRenderScene();
    auto sided = run("single-sided");
    Check(!sided->Metrics.BuiltInstances && !sided->Metrics.BuiltPrimitives,"Material rebuilt AS");
    request.InstanceMasks = {1,2};
    request.Rays[0].Mask = 1;
    request.Rays[1].Mask = 2;
    request.RegionOrigin={2,-1,4};
    auto masked = run("masks");
    Check(masked->Metrics.BuiltInstances==1 && !masked->Metrics.BuiltPrimitives,"Mask placement");
    request.InstanceMasks.clear();
    request.RegionOrigin={};
    request.Rays[0].Mask=request.Rays[1].Mask=255;
    auto invalid = request;
    invalid.Rays.front().Min=invalid.Rays.front().Max;
    rejected=false;
    try { backend.InspectRays(invalid); } catch (const std::invalid_argument&) { rejected=true; }
    Check(rejected,"Empty interval reached traversal");
    auto serial = backend.Observe()->Snapshot().Submitted;
    auto cancel = std::make_shared<std::atomic<bool>>(true);
    request.Cancel = cancel;
    Check(backend.InspectRays(request)->Cancelled && backend.Observe()->Snapshot().Submitted==serial,"Precommit cancellation");
    request.Cancel.reset();
    backend.Device()->SetCriticalMemoryPressureForTesting(true);
    bool pressure=false;
    try { backend.InspectRays(request); } catch (const MetalMemoryAdmissionError&) { pressure=true; }
    backend.Device()->SetCriticalMemoryPressureForTesting(false);
    Check(pressure && backend.Observe()->Snapshot().Submitted==serial &&
        !backend.Device()->Registry().Stats().Reserved,"Mixed pressure publication");
    auto prior = request;
    prior.InstanceMasks={1,2};
    prior.RegionOrigin={2,-1,4};
    auto retained = backend.InspectRays(prior);
    Wait(backend,retained,"pressure-retry");
    Check(!retained->Metrics.BuiltPrimitives && !retained->Metrics.BuiltInstances,"Pressure evicted the last good AS");
    request.Measure=false; // exercise unsplit lowering with pending dependencies
    auto resume = backend.GateQueueForTesting();
    struct Unblock { std::function<void()> Signal; ~Unblock(){Signal();} } guard{resume};
    const auto previous = request;
    auto a = backend.InspectRays(previous);
    auto& transform = scene.GetEntityByUUID(101).GetComponent<TransformComponent>();
    transform.Translation.x=12;
    transform.Scale={1.5f,.75f,2};
    request.Revision=scene.SealRenderScene();
    SceneCameraView camera;
    camera.Orthographic=true;
    auto view = SceneRenderer::ProjectView(request.Revision,camera,{256,256});
    Check(view.Meshes.size()==1 && view.Meshes.front().Identity==102,"Expected off-camera instance");
    request.Rays.push_back({{11.625,-.5,1},{0,0,-1},0,5});
    const auto moved = request;
    auto b = backend.InspectRays(moved);
    const auto folder = fixture.Assets->Root();
    const auto path = folder/"Native/Direct_v1/Import.himport";
    auto manifest = ReadImport(path);
    auto& mesh = manifest.Meshes.at(0);
    auto geometry = ReadGeometry(folder/mesh.Geometry);
    for (auto& v : geometry.Vertices) v.Position.z=.125f;
    auto v = geometry.Vertices[1];
    v.Position.y=1;
    geometry.Vertices.push_back(v);
    geometry.Indices.insert(geometry.Indices.end(),{1,3,2});
    // A second section starts twelve bytes into the accepted index range.
    // Both the accepted generation and its slot exceed native compact ordinals.
    const uint64_t slot = 0x100000077ULL;
    geometry.Primitives.push_back({slot,3,3,MeshUV0|MeshUV1,{}});
    auto definition = ReadMesh(folder/mesh.Output);
    definition.Slots.push_back({slot,"Added section",definition.Slots.front().Material});
    mesh.Slots.push_back({slot,mesh.Slots.front().Source,mesh.Slots.front().Material,"native/added"});
    FileSystem::WriteFileAtomically(folder/mesh.Output,[&](auto& out){out<<WriteMeshText(definition);});
    scene.GetEntityByUUID(101).GetComponent<MeshRendererComponent>().Materials[slot]="front.hmat";
    scene.GetEntityByUUID(102).GetComponent<MeshRendererComponent>().Materials[slot]="back.hmat";
    geometry.UpdateBounds();
    auto bytes = EncodeGeometry(geometry);
    manifest.Generation=0x100000022ULL;
    mesh.Geometry=mesh.Geometry.parent_path().parent_path()/AssetKey(manifest.Generation)/"UnitCube.hgeom";
    std::filesystem::create_directories((folder/mesh.Geometry).parent_path());
    mesh.GeometryHash=AssetHash(bytes);
    FileSystem::WriteFileAtomically(folder/mesh.Geometry,[&](auto& out){out<<bytes;});
    FileSystem::WriteFileAtomically(path,[&](auto& out){out<<WriteImportText(manifest);});
    fixture.Assets->Reload(mesh.Output);
    request.Revision=scene.SealRenderScene();
    request.Rays.push_back({{12.375,.5,1},{0,0,-1},0,5});
    auto c = backend.InspectRays(request);
    Check(a && b && c && !a->Complete && !b->Complete && !c->Complete && !backend.InspectRays(request) &&
        !b->Metrics.BuiltPrimitives && b->Metrics.BuiltInstances==1 && c->Metrics.BuiltPrimitives==1 &&
        c->Metrics.BuiltInstances==1 && backend.Observe()->Snapshot().InFlight==3,"Pending AS versions");
    scene.DestroyEntity(scene.GetEntityByUUID(101));
    auto deleted=scene.SealRenderScene();
    Check(!deleted->Resolve(ShaderEval::Draw(request.Revision,0).Instance),"Deleted instance survived");
    resume();
    Wait(backend,a,"pending-a"); Compare(previous,a);
    Wait(backend,b,"pending-move"); Compare(moved,b);
    Wait(backend,c,"pending-replace"); Compare(request,c);
    auto textured=request;
    textured.Domain=RayDomain::Surface;
    for (auto& ray : textured.Rays) ray.Footprint={0,.01f,-1};
    auto section=backend.InspectRays(textured);
    Wait(backend,section,"section-surface");
    const auto& row=section->Surfaces.back();
    Check(row.Identity.x==uint32_t(slot) && row.Identity.y==1 && row.Selection.z==1 &&
          std::abs(row.Position.z-.25f)<2e-5 && row.Parameters.y==.7f,
          "Shader lost original material slot or section index offset");
    const auto added = c->Resolve(request.Rays.size()-1,*request.Revision);
    Check(added.OriginalTriangle==1 && added.Primitive.Slot==slot &&
          added.Instance.Draw.Geometry->Generation==manifest.Generation,"Original triangle or generation lost");
    rejected=false;
    try { c->Resolve(request.Rays.size()-1,*deleted); } catch (const std::invalid_argument&) { rejected=true; }
    Check(rejected,"Stale revision accepted");
    request.Measure=true;
    request.Revision=deleted;
    auto removal=run("delete");
    Check(!removal->Metrics.BuiltPrimitives && removal->Metrics.BuiltInstances,"Deletion policy");
    for (int i=0;i<4;++i) {
        scene.GetEntityByUUID(102).GetComponent<TransformComponent>().Translation.x+=.11f;
        request.Revision=scene.SealRenderScene();
        auto update=run("move");
        Check(!update->Metrics.BuiltPrimitives && update->Metrics.BuiltInstances,"Update rebuilt geometry");
    }
    cancel->store(false);
    request.Cancel=cancel;
    request.RegionOrigin={1,0,0};
    auto abandoned=backend.InspectRays(request);
    cancel->store(true);
    Wait(backend,abandoned,"abandoned");
    Check(abandoned->Cancelled && abandoned->Metrics.BuiltInstances,"Submitted cancellation escaped");
    request.Cancel.reset();
    Check(!run("after-cancel")->Metrics.BuiltInstances,"Committed build lost on cancellation");
    request.Revision=Scene::Copy(fixture.SceneData)->SealRenderScene();
    auto replacement=run("scene-replace");
    Check(replacement->Metrics.BuiltInstances==1 && replacement->Metrics.BuiltPrimitives==1 &&
        !replacement->Metrics.UploadedBytes,"Scene replacement reused stale structure or duplicated streams");
    std::cout << "PASS sharing overrides sidedness masks pressure stale cancellation pending=3" << std::endl;
}

static void Surfaces(MetalRendererAPI& backend,const std::filesystem::path& directory)
{
    ShaderEval::Fixture fixture(directory/"surface","examples/RenderingReference/Assets/Native/Direct_v1");
    RayRequest q;
    q.Domain=RayDomain::Surface;
    q.Revision=fixture.SceneData->SealRenderScene();
    for (auto mode : {RayMode::Closest,RayMode::Visibility})
        for (auto x : {-.375,.375}) for (auto limit : {4.f,1.5f})
            q.Rays.push_back({{x,-.75,1},{0,0,-1},0,limit,255,mode,{0,0,0}});
    auto batch=backend.InspectRays(q);
    Wait(backend,batch,"masked");
    for (unsigned i=0;i<8;++i) {
        const auto& hit=batch->Results[i];
        Check(hit.Key.w==unsigned(i%4!=1),"Mask interval or visibility mismatch");
        if (i>=4) Check(hit.Key==glm::uvec4(0,0,0,hit.Key.w) && hit.Intersection==glm::vec4(0),
                        "Visibility exposed closest-hit data");
    }
    const auto& rear=batch->Surfaces[0];
    Check(batch->Resolve(0,*q.Revision).Instance.Draw.Identity==102 &&
          batch->Resolve(2,*q.Revision).Instance.Draw.Identity==101 &&
          std::abs(rear.Base.r-ShaderEval::Red(1,false))<.001f && rear.Base.b==1 &&
          rear.BaseChart.x==1.6875f && rear.UV.z==.34375f && rear.Position.z==-1 &&
          rear.Tangent.w==-1 && rear.Bitangent.y==1,"Masked correspondence");

    // Fixed mip 1 averages the alternating green columns. At 8 texels per
    // world unit, the primary cone subtends two texels at distance one.
    auto mip=q;
    mip.Rays.assign(3,q.Rays[2]);
    mip.Rays[1].Footprint={0,0,1};
    mip.Rays[2].Footprint={0,.25f,-1};
    auto filtered=backend.InspectRays(mip);
    Wait(backend,filtered,"primary-mips");
    const auto& levels=filtered->Surfaces;
    Check(levels[0].Base.g==1 && levels[1].Base.g<.75f && levels[1].Base.g>.15f &&
          levels[2].Base==levels[1].Base && levels[2].BaseChart.z==1,"Mip or cone sampling mismatch");

    // Drain only after sealing a replacement while all three slots are gated.
    auto resume=backend.GateQueueForTesting();
    struct Unblock { std::function<void()> Signal; ~Unblock(){Signal();} } guard{resume};
    auto a=backend.InspectRays(q);
    // Publish a different material version before the first
    // reader completes, then change the image itself while the ring is full.
    auto path=fixture.Assets->Root()/"front.hmat";
    auto front=ReadMaterial(path);
    front.BaseColor.r=.625f;
    front.AlphaCutoff=.45f;
    FileSystem::WriteFileAtomically(path,[&](auto& out){out<<WriteMaterialText(front);});
    fixture.Assets->Reload("front.hmat");
    q.Revision=fixture.SceneData->SealRenderScene();
    auto b=backend.InspectRays(q);
    auto cancel=std::make_shared<std::atomic<bool>>(false);
    q.Cancel=cancel;
    auto c=backend.InspectRays(q);
    cancel->store(true);
    q.Cancel.reset();
    fixture.Publish(1,true);
    q.Revision=fixture.SceneData->SealRenderScene();
    Check(a && b && c && !a->Complete && !b->Complete && !c->Complete && !backend.InspectRays(q) &&
          backend.Observe()->Snapshot().InFlight==3,"Ray edit did not overlap three submissions");
    resume();
    Wait(backend,a,"old-a"); Wait(backend,b,"old-b"); Wait(backend,c,"cancelled-c");
    Check(c->Cancelled && a->Surfaces[0].Base==rear.Base && b->Surfaces[0].Base==rear.Base &&
          a->Surfaces[2].Base.r==1 && b->Surfaces[2].Base.r==.625f && !b->Metrics.BuiltInstances,
          "Submitted surface was overwritten");
    const auto before=backend.GraphStats().LiveImages;
    auto changed=backend.InspectRays(q);
    Wait(backend,changed,"edited");
    Check(changed->Surfaces[0].Base.r==0 && !changed->Metrics.BuiltPrimitives &&
          !changed->Metrics.BuiltInstances && changed->Metrics.ImageUploads==1024 &&
          backend.GraphStats().LiveImages>before,"Stale image or unexpected rebuild");
    std::cout<<"PASS pending=3 image_bytes="<<before<<" overlap="<<backend.GraphStats().LiveImages<<std::endl;
    RayRequest coarse=q;
    coarse.Rays={q.Rays[1],q.Rays[1],q.Rays[1],q.Rays[5]};
    coarse.Rays[1].Footprint={0,0,4};
    coarse.Rays[2].Footprint=coarse.Rays[3].Footprint={0,2,-1};
    auto minified=backend.InspectRays(coarse);
    Wait(backend,minified,"coarse-opacity");
    Check(!minified->Results[0].Key.w && minified->Results[3].Key.w &&
          minified->Resolve(1,*q.Revision).Instance.Draw.Identity==101 &&
          minified->Resolve(2,*q.Revision).Instance.Draw.Identity==101 &&
          minified->Surfaces[1].Base==minified->Surfaces[2].Base &&
          std::abs(minified->Surfaces[2].Base.a-.5f)<=1.f/255 && minified->Surfaces[2].BaseChart.z==4,
          "Minified candidate and committed coverage differ");
    const auto serial=backend.Observe()->Snapshot().Submitted;
    auto reject=[&](RayRequest invalid) {
        bool failed=false;
        try { backend.InspectRays(invalid); } catch (const std::invalid_argument&) { failed=true; }
        Check(failed && backend.Observe()->Snapshot().Submitted==serial,"Invalid surface escaped");
    };
    auto invalid=q;
    invalid.Rays.front().Footprint={};
    reject(invalid);
    invalid=q;
    auto stale=CreateRef<RenderRevision>(*q.Revision);
    stale->Images.at("back.tga").Handle.Epoch++;
    invalid.Revision=stale;
    reject(invalid);
    stale->Images.erase("back.tga");
    reject(invalid);
    invalid=q;
    invalid.Domain=RayDomain::InspectGeometry;
    reject(invalid);
    backend.Device()->SetCriticalMemoryPressureForTesting(true);
    bool pressure=false;
    try { backend.InspectRays(q); } catch (const MetalMemoryAdmissionError&) { pressure=true; }
    backend.Device()->SetCriticalMemoryPressureForTesting(false);
    Check(pressure && serial==backend.Observe()->Snapshot().Submitted && !backend.Device()->Registry().Stats().Reserved,
          "Surface pressure mixed publication");
    auto retry=backend.InspectRays(q);
    Wait(backend,retry,"surface-retry");
    Check(!retry->Metrics.BuiltInstances && retry->Surfaces[0].Base==changed->Surfaces[0].Base,"Surface retry mismatch");

    // Comparable aligned launch populations for mask and footprint timing.
    q.Measure=true;
    const auto rays=q.Rays;
    q.Rays.resize(131072);
    for (int pass=0;pass<9;++pass) {
        for (size_t i=0;i<q.Rays.size();++i) {
            auto& ray=q.Rays[i];
            ray=rays[i%4];
            if (pass>=3) ray.Mode=RayMode::Visibility;
            if (pass>=6) ray.Footprint={0,.125f,-1};
        }
        auto result=backend.InspectRays(q);
        Wait(backend,result,pass<3 ? "mask-closest" : pass<6 ? "mask-visibility" : "mask-cone-visibility");
        for (size_t i=0;i<q.Rays.size();++i)
            Check(result->Results[i].Key.w==unsigned(i%4!=1),"Mask timing visibility mismatch");
    }
}

static void Attributes(MetalRendererAPI& backend,const std::filesystem::path& directory)
{
    ShaderEval::Fixture fixture(directory/"attributes","examples/RenderingReference/Assets/Native/Direct_v1",
        [](GeometryData& g) {
            g.Primitives[0].Attributes|=MeshColor0;
            for (auto& v:g.Vertices) {
                v.Normal={0,.6f,.8f};
                v.Color={.5f,.75f,1,.5f+.5f*v.UV.x};
            }
        });
    auto& scene=*fixture.SceneData;
    auto& transform=scene.GetEntityByUUID(101).GetComponent<TransformComponent>();
    transform.Scale={-2,1,.5f};
    transform.Translation={12,0,0};
    auto folder=fixture.Assets->Root();
    auto mat=ReadMaterial(folder/"front.hmat");
    mat.BaseColor={1,1,1,.8f};
    mat.Metallic=.625f;
    mat.Roughness=.375f;
    mat.NormalScale=.5f;
    mat.ClearcoatFactor=.5f;
    mat.IridescenceFactor=.25f;
    mat.SheenColor={.5f,1,.25f};
    mat.SheenRoughness=.75f;
    for (unsigned i=0;i<17;++i) {
        auto& t=mat.Textures[i];
        t=mat.Textures[0];
        t.Image="back.tga";
        t.Coordinates={1,{.40625f,0},{4,2},0};
    }
    RayRequest q;
    q.Domain=RayDomain::Surface;
    q.RegionOrigin={10,1,0};
    auto publish=[&] {
        FileSystem::WriteFileAtomically(folder/"front.hmat",[&](auto& out){out<<WriteMaterialText(mat);});
        fixture.Assets->Reload("front.hmat");
        q.Revision=scene.SealRenderScene();
    };
    publish();
    // World point corresponds to object (-.4375,-.75,0). Transformed UV1
    // lands at the centre of column 15, RGBA=(128,255,255,255).
    const glm::dvec3 point(12.875,-.75,0);
    q.Rays.push_back({point+glm::dvec3(0,0,1),{0,0,-1},0,8,255,RayMode::Closest,{0,0,0}});
    q.Rays.push_back({point-glm::dvec3(0,0,1),{0,0,1},0,8,255,RayMode::Closest,{0,0,0}});
    for (float cosine : {1.f,.5f,.25f,.125f}) {
        glm::vec3 direction(std::sqrt(1-cosine*cosine),0,-cosine);
        q.Rays.push_back({point-2.*glm::dvec3(direction),direction,0,8,255,RayMode::Closest,{.125f,.0625f,-1}});
    }
    auto run=[&] {
        auto result=backend.InspectRays(q);
        Wait(backend,result,"attributes");
        return result;
    };
    auto batch=run();
    const auto& s=batch->Surfaces[0];
    const auto n=glm::normalize(glm::vec3(0,.6f,1.6f));
    const glm::vec3 tangent(-1,0,0);
    const auto bitangent=-glm::cross(n,tangent);
    const auto normal=glm::normalize(n+bitangent*.5f+tangent*(.5f/255));
    const float red=ShaderEval::Red(1,false);
    Check(batch->Resolve(0,*q.Revision).Instance.Draw.Identity==101 &&
          glm::length(glm::vec3(s.Position)+glm::vec3(q.RegionOrigin-point))<2e-5 &&
          s.Geometric==glm::vec4(0,0,1,1) && glm::length(glm::vec3(s.Interpolated)-n)<2e-5 &&
          s.Tangent==glm::vec4(tangent,-1) && glm::length(glm::vec3(s.Bitangent)-bitangent)<2e-5 &&
          glm::length(glm::vec3(s.Normal)-normal)<2e-5 && s.UV==glm::vec4(.28125,.125,.140625,.0625) &&
          s.BaseChart.x==.96875f && s.Color.a==.640625f && std::abs(s.Base.a-.5125f)<2e-5 &&
          std::abs(s.Base.r-.5f*red)<.001 && std::abs(s.Emission.r-2*red)<.001 &&
          s.Parameters.x==.625f && s.Parameters.y==.375f &&
          std::abs(s.Coat.x-.5f*128/255)<2e-5 && s.Sheen.w==.75f && s.Film.z==400,
          "World frame, charts or material decode mismatch");
    const auto& reverse=batch->Surfaces[1];
    Check(reverse.Geometric.w==0 && glm::length(glm::vec3(reverse.Normal)+normal)<2e-5,
          "Double-sided shading direction");
    // Independent neighbouring parallel lines displaced perpendicular to
    // the ray intersect the plane a diameter/cosine apart in X. The chart
    // scales by 1/2 UV per metre on either axis after the mirror.
    for (size_t i=2;i<q.Rays.size();++i) {
        const auto& ray=q.Rays[i];
        glm::dvec3 direction(ray.Direction);
        auto intersect=[&](glm::dvec3 origin){return origin-direction*(origin.z/direction.z);};
        auto shifted=ray.Origin+.25*glm::dvec3(-direction.z,0,direction.x);
        const double lod=std::log2(8.*glm::length(intersect(shifted)-intersect(ray.Origin)));
        const auto& chart=batch->Surfaces[i].BaseChart;
        Check(std::abs(chart.z-lod)<2e-5 && std::abs(chart.w-ray.Footprint.Advanced(2).Width)<2e-5,
              "Projected cone differed from ray differential");
    }
    mat.AlphaCutoff=.52f;
    publish();
    Check(!run()->Results[0].Key.w,"Factor times interpolated vertex alpha ignored");
    mat.DoubleSided=false;
    mat.AlphaCutoff=.5f;
    publish();
    auto single=run();
    Check(single->Results[0].Key.w && !single->Results[1].Key.w,"Masked back face accepted");
    mat.TransmissionFactor=.25f;
    mat.ThicknessFactor=.4f;
    mat.Textures[17]=mat.Textures[18]=mat.Textures[0];
    publish();
    bool failed=false;
    try { backend.InspectRays(q); } catch (const std::invalid_argument&) { failed=true; }
    Check(failed,"Optical visibility was inferred");
    q.Domain=RayDomain::InspectGeometry;
    auto optical=run();
    const auto& decoded=optical->Surfaces[0];
    auto entering=optical->Resolve(0,*q.Revision);
    auto leaving=optical->Resolve(1,*q.Revision);
    Check(entering.GeometricFront && !leaving.GeometricFront &&
          OpticalIntentFor(entering.OverrideOrDefault)==OpticalIntent::RequiresClosedShell,
          "Geometric interface orientation lost");
    bool unvalidated=false;
    try { entering.Boundary(); } catch (const std::invalid_argument&) { unvalidated=true; }
    Check(unvalidated,"Thickness alone supplied an interior");
    Check(decoded.Identity.w && std::abs(decoded.Transmission.x-.25f*128/255)<2e-5 &&
          decoded.Transmission.z==.4f && decoded.Transmission.y==1.5f,"Optical role decode mismatch");
    std::cout<<"PASS cone differentials, transformed charts, tilted normals, optical inspection"<<std::endl;
}

static void Reach(MetalRendererAPI& backend,const std::filesystem::path& directory)
{
    ShaderEval::Fixture fixture(directory/"reach","examples/RenderingReference/Assets/Native/Direct_v1");
    auto& scene=*fixture.SceneData;
    const auto mesh=scene.GetEntityByUUID(101).GetComponent<MeshRendererComponent>().Mesh;
    const auto folder=fixture.Assets->Root();
    RayRequest q;
    q.Domain=RayDomain::Surface;
    // Column zero is green. Translate U by one period so clamp and repeat
    // select opposite columns even at a linear-filtered texel centre.
    std::set<unsigned> selected, states;
    for (int i=0;i<256;++i) {
        auto e=i<2 ? scene.GetEntityByUUID(101+i) : scene.CreateEntityWithUUID(101+i,"reach");
        auto& transform=e.GetComponent<TransformComponent>();
        transform.Scale={1,1,1};
        transform.Translation={float(i)*3,0,0};
        auto& binding=i<2 ? e.GetComponent<MeshRendererComponent>() : e.AddComponent<MeshRendererComponent>();
        binding.Mesh=mesh;
        const auto path=std::to_string(i)+".hmat";
        binding.Materials[7]=path;
        MaterialDefinition mat;
        auto& tex=mat.Textures[0];
        tex.Image=std::to_string(i)+".tga";
        tex.Min=TextureFilter((i>>2)&1);
        tex.Mag=TextureFilter((i>>3)&1);
        tex.S=TextureWrap(i&1);
        tex.T=TextureWrap((i>>1)&1);
        tex.Coordinates.Offset.x=1;
        FileSystem::WriteFileAtomically(folder/"input.tga",[&](auto& out){
            const unsigned char header[]={0,0,2,0,0,0,0,0,0,0,0,0,2,0,2,0,32,40};
            out.write(reinterpret_cast<const char*>(header),18);
            for (int n=0;n<4;++n) {
                out.put(char(i)); out.put(char(n%2 ? 0 : 255)); out.put(char(255-i)); out.put(char(255));
            }
        });
        fixture.Assets->ImportTexture(folder/"input.tga",tex.Image,"");
        FileSystem::WriteFileAtomically(folder/path,[&](auto& out){out<<WriteMaterialText(mat);});
        q.Rays.push_back({{3.*i-.5,-.5,1},{0,0,-1},0,3,255,RayMode::Closest,{0,0,0}});
        if (i!=31 && i!=32 && i!=255) continue;
        q.Revision=scene.SealRenderScene();
        auto batch=backend.InspectRays(q);
        Wait(backend,batch,"reach");
        Check(batch->Metrics.Capacity==(i==31 ? 32 : 256) && batch->Metrics.Images==q.Rays.size() &&
              batch->Metrics.Samplers==16,"Wrong ray variant or lookup size");
        selected.clear(); states.clear();
        for (int j=0;j<=i;++j) {
            const auto& s=batch->Surfaces.at(j);
            selected.insert(s.Selection.x);
            states.insert(s.Selection.y);
            auto linear=[](double v){v/=255; return v<=.04045 ? v/12.92 : std::pow((v+.055)/1.055,2.4);};
            Check(batch->Resolve(j,*q.Revision).Instance.Draw.Identity==101u+j &&
                std::abs(s.Base.x-linear(255-j))<.001 && std::abs(s.Base.z-linear(j))<.001 &&
                s.Base.y==(j%2 ? 0.f : 1.f),"Divergent image or sampler read mismatch");
        }
        Check(selected.size()==q.Rays.size() && *selected.begin()==0 && *selected.rbegin()==unsigned(i) &&
              states.size()==16 && *states.rbegin()==15,"Sparse or end descriptor missing");
    }
    const auto good=q.Revision;
    auto mat=ReadMaterial(folder/"0.hmat");
    auto edit=[&](const char* reason) {
        FileSystem::WriteFileAtomically(folder/"0.hmat",[&](auto& out){out<<WriteMaterialText(mat);});
        fixture.Assets->Reload("0.hmat");
        q.Revision=scene.SealRenderScene();
        bool failed=false;
        const auto submitted=backend.Observe()->Snapshot().Submitted;
        try { backend.InspectRays(q); }
        catch (const std::invalid_argument& e) {
            failed=std::string(e.what()).find(reason)!=std::string::npos;
            std::cout<<"REJECT "<<e.what()<<std::endl;
        }
        Check(failed && backend.Observe()->Snapshot().Submitted==submitted,"Overflow reached submission");
    };
    mat.Textures[0].S=TextureWrap::MirroredRepeat;
    edit("samplers");
    mat.Textures[0].S=TextureWrap::Repeat;
    mat.Textures[4]=mat.Textures[0];
    mat.Textures[4].Image="front.tga";
    edit("images");
    q.Revision=good;
    auto retry=backend.InspectRays(q);
    Wait(backend,retry,"overflow-retry");
    Check(!retry->Metrics.BuiltInstances && !retry->Metrics.ImageUploads,"Damaged prior publication");
}

static void Population(MetalRendererAPI& backend, const std::filesystem::path& path)
{
    auto project = Project::LoadCandidate(path);
    Check(bool(project),"Missing Sponza project");
    auto scene = project->LoadScene(project->GetConfig().StartScene);
    RayRequest q;
    q.Revision=scene->SealRenderScene();
    q.Measure=true;
    std::cout<<"Sponza accepted instances="<<q.Revision->Instances.size()<<" geometries="<<q.Revision->Geometry.size()
             <<" materials="<<q.Revision->Materials.size()<<" images="<<q.Revision->Images.size()<<std::endl;
    bool mixed=false;
    for (const auto& item : q.Revision->Instances) for (const auto& m : item->Draw.Materials)
        mixed |= m->Alpha!=MaterialAlpha::Opaque || m->TransmissionFactor>0 || m->DiffuseTransmissionFactor>0;
    Check(mixed,"Expected mixed Sponza materials");
    q.Domain=RayDomain::GeometryOnly;
    for (int y=0; y<256; ++y) for (int x=0; x<512; ++x)
        q.Rays.push_back({{0,1.6,0},glm::normalize(glm::vec3(1,(y-127.5f)/200,(x-255.5f)/200)),.001f,200});
    std::vector<uint32_t> visibility;
    for (int pass=0; pass<9; ++pass) {
        if (pass==8) { q.Measure=false; q.MeasureCompaction=true; }
        if (pass==4) for (auto& ray : q.Rays) ray.Mode=RayMode::Visibility;
        auto result=backend.InspectRays(q);
        Wait(backend,result,pass==8 ? "compaction-survey" : pass>=4 ? "geometry-only-visibility" : "geometry-only-closest");
        const auto& m=result->Metrics;
        Check(m.Instances==q.Revision->Instances.size() && m.Primitives==q.Revision->Geometry.size() &&
              (pass ? (!m.UploadedBytes && !m.BuiltPrimitives && !m.BuiltInstances) :
                      (m.BuiltPrimitives==m.Primitives && m.BuiltInstances==1)) &&
              std::any_of(result->Results.begin(),result->Results.end(),[](const auto& h){return h.Key.w!=0;}),
              "Invalid geometry-only population");
        for (size_t i=0; i<q.Rays.size(); ++i) {
            const auto hit = result->Results[i].Key.w;
            if (!pass) visibility.push_back(hit);
            Check(hit==visibility[i],"Unstable closest or visibility result");
            if (pass<4 && hit) result->Resolve(i,*q.Revision);
        }
    }
    q.MeasureCompaction=false;
    q.Measure=true;
    q.Domain=RayDomain::Surface;
    for (auto& ray : q.Rays) {
        ray.Mode=RayMode::Closest;
        ray.Footprint={0,1.f/200,-1};
    }
    bool rejected=false;
    try { backend.InspectRays(q); }
    catch (const std::invalid_argument& e) {
        rejected=std::string(e.what()).find("visibility")!=std::string::npos;
    }
    Check(rejected,"Mixed Sponza visibility accepted");
    q.Domain=RayDomain::InspectGeometry;
    for (int pass=0; pass<7; ++pass) {
        if (pass==4) for (auto& ray : q.Rays) ray.Footprint={0,0,0};
        auto batch=backend.InspectRays(q);
        Wait(backend,batch,pass>=4 ? "geometry-surface-fixed" : "geometry-surface-cone");
        const auto& metrics=batch->Metrics;
        Check(metrics.Instances==q.Revision->Instances.size() && metrics.Images>=q.Revision->Images.size() &&
             metrics.Unsupported && !metrics.UploadedBytes && !metrics.BuiltPrimitives && !metrics.BuiltInstances &&
             (!pass || (!metrics.ImageUploads && !metrics.MaterialUploads && !metrics.MipWrites)),"Incomplete Sponza closure");
        for (size_t i=0;i<q.Rays.size();++i) {
            Check(batch->Results[i].Key.w==visibility[i],"Geometric surface hit mismatch");
            if (!visibility[i]) continue;
            const auto& s=batch->Surfaces[i];
            const auto hit=batch->Resolve(i,*q.Revision);
            Check(s.Selection.z==hit.OriginalTriangle && s.Identity.z==hit.Material.Slot &&
                  s.Identity.x==uint32_t(hit.Primitive.Slot) && s.Identity.y==uint32_t(hit.Primitive.Slot>>32) &&
                  std::abs(glm::length(glm::vec3(s.Geometric))-1)<1e-4 &&
                  std::abs(glm::length(glm::vec3(s.Normal))-1)<1e-4 && std::isfinite(s.BaseChart.z),
                  "Invalid geometric surface correspondence");
        }
    }
    // Change only an in-memory override on a known hit. Both revisions
    // resolve already accepted materials and share the original geometry.
    q.Measure=false;
    auto witness=backend.InspectRays(q);
    Wait(backend,witness,"overlap-witness");
    const auto lane=q.Rays.size()/2;
    const auto first=witness->Resolve(lane,*q.Revision);
    const auto& draw=first.Instance.Draw;
    auto& overrides=scene->GetEntityByUUID(draw.Identity).GetComponent<MeshRendererComponent>().Materials;
    for (const auto& [path,asset] : q.Revision->Materials) {
        if (asset.Value==draw.Materials.at(witness->Results[lane].Key.y)) continue;
        bool compatible=true;
        for (const auto& map : asset.Value->Textures)
            if (!map.Image.empty() && !(first.Primitive.Attributes & MeshUVSet(map.Coordinates.Set))) compatible=false;
        if (!compatible) continue;
        overrides[first.Primitive.Slot]=path;
        break;
    }
    RayRequest changed;
    changed.Revision=scene->SealRenderScene();
    changed.Domain=q.Domain;
    changed.Rays.push_back(q.Rays[lane]);
    const auto baseline=backend.GraphStats().Live;
    auto old=backend.InspectRays(q);
    auto newer=backend.InspectRays(changed);
    const auto overlap=backend.GraphStats().Live;
    const auto pending=backend.Observe()->Snapshot().InFlight;
    Wait(backend,old,"population-old-table");
    Wait(backend,newer,"population-new-table");
    auto before=old->Resolve(lane,*q.Revision);
    auto after=newer->Resolve(0,*changed.Revision);
    Check(before.Instance.Draw.Identity==after.Instance.Draw.Identity && before.Material.Slot!=after.Material.Slot &&
          old->Surfaces[lane].Identity.z==before.Material.Slot && newer->Surfaces[0].Identity.z==after.Material.Slot &&
          !newer->Metrics.ImageUploads && !newer->Metrics.BuiltPrimitives && !newer->Metrics.BuiltInstances,
          "Scene-scale replacement lost correspondence or duplicated shared resources");
    std::cout<<"PASS Sponza override pending="<<pending<<" idle="<<baseline<<" overlap="<<overlap
             <<" retired="<<backend.GraphStats().Live<<std::endl;
}
static int Run(const std::filesystem::path& directory)
{
    Resources::Configure({"Hazel/Resources",".",directory});
    Font::Initialize();
    {
        // The diagnostic queue gate is single-use per device.
        MetalRendererAPI geometry;
        Controlled(geometry,directory);
        geometry.ReleaseAcceleration();
        Check(!geometry.GraphStats().Live,"Retained geometry controls");
        geometry.Shutdown();
    }
    RenderCommand::Configure(RendererAPI::API::Metal);
    auto& backend = static_cast<MetalRendererAPI&>(RenderCommand::Backend());
    const auto device=backend.Observe()->Snapshot();
    std::cout<<"Ray limits argument_samplers="<<backend.Device()->NativeDevice()->maxArgumentBufferSamplerCount()
             <<" max_buffer="<<backend.Device()->NativeDevice()->maxBufferLength()<<" tracked="<<device.TrackedBudget
             <<" native="<<device.NativeBudget<<std::endl;
    Surfaces(backend,directory);
    Attributes(backend,directory);
    Reach(backend,directory);
    backend.ReleaseAcceleration();
    Check(!backend.GraphStats().Live,"Retained fixture resources");
    if (auto path=std::getenv("HAZEL_TEST_SPONZA_PROJECT")) Population(backend,path);
    backend.ReleaseAcceleration();
    auto epoch = backend.Device()->Registry().Device();
    Check(!epoch->LiveBytes && !epoch->StructureBytes,"Retained acceleration geometry");
    std::cout << "PASS pre-shutdown registry peak=" << backend.GraphStats().Peak
              << " live=" << epoch->LiveBytes << std::endl;
    RenderCommand::Shutdown();
    Font::Shutdown();
    Check(!epoch->LiveBytes && !epoch->StructureBytes,"Shutdown leak");
    std::cout << "PASS ray drain bytes=" << epoch->LiveBytes << std::endl;
    return 0;
}
}
