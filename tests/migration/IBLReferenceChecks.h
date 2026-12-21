#pragma once
#include "Hazel/Assets/ProjectAssets.h"
// Saved additive IBL cases use the same editor/player scene submission. The
// independent radiance oracle is available through the CPU reference CLI.
static void IBLReferenceChecks()
{
    const auto selected = FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT");
    if (selected.empty())
        throw std::runtime_error("IBL Reference requires an explicit maintained project selector");
    auto project = Project::LoadCandidate(selected);
    auto root = project->GetAssetRoot();
    auto conditions = YAML::Load(FileDocument::Read(root / "Reference/IBL_v1/conditions.yaml"));
    Check(conditions["Version"].as<unsigned>() == 1 &&
              conditions["Recipe"].as<std::string>() == IBLRecipe,
          "Frozen IBL recipe changed");
    for (auto item : conditions["Files"])
    {
        auto p = std::filesystem::u8path(item.first.as<std::string>());
        if (AssetHash(ReadAssetBytes(Project::ResolveOwnedAsset(root, p),
                                     LightingArtifactByteLimit)) != item.second.as<std::string>())
            throw std::runtime_error("Frozen IBL_v1 condition changed: " + p.generic_u8string());
    }
    RenderCommand::StateScope scope;
    for (auto name : {"DirectOnly", "IBLOnly", "Combined", "Photo", "AxesYaw90"})
    {
        auto entry = conditions["Cases"][name];
        auto path = std::filesystem::u8path(entry["Scene"].as<std::string>());
        Check(AssetHash(FileDocument::Read(root / path)) == entry["SceneHash"].as<std::string>(),
              "Frozen IBL scene bytes changed");
        auto authored = project->LoadScene(path);
        auto state = SceneSerializer(authored).CaptureAuthoredState();
        auto &env = authored->Presentation().Environment;
        Check(env.Yaw == entry["Yaw"].as<float>() && env.Gain == entry["Gain"].as<float>() &&
                  authored->Presentation().Exposure.CompensationStops == 0,
              "Frozen environment instance/exposure changed");
        for (unsigned scale : {1u, 2u})
        {
            if (scale == 2 && std::string(name) != "Combined")
                continue;
            FramebufferSpecification spec;
            spec.Width = 1280 * scale;
            spec.Height = 720 * scale;
            spec.Attachments = {FramebufferTextureFormat::RGBA32F,
                                FramebufferTextureFormat::RED_INTEGER,
                                FramebufferTextureFormat::DEPTH32F};
            auto target = Framebuffer::Create(spec);
            RuntimeSession runtime;
            runtime.Resize(1280, 720);
            runtime.ResizeFramebuffer(spec.Width, spec.Height);
            runtime.SetRenderTarget(target);
            runtime.Start(project, authored);
            runtime.SetInput({-100, -100}, false);
            auto prepare = [&] {
                target->Bind();
                auto raster = RenderCommand::GetRasterState();
                raster.ClipEnabled = false;
                raster.DepthTest = raster.DepthWrite = true;
                raster.PickingMask = raster.ColorMask = glm::bvec4(true);
                RenderCommand::SetRasterState(raster);
                target->Clear(authored->Presentation().Background);
                target->ClearAttachment(1, -1);
            };
            prepare();
            runtime.Update(0);
            const auto frame=FinishNativeTestFramebuffer(target);
            Check(runtime.GetError().empty(), "Saved IBL runtime rendering failed");
            double height = 20 * std::tan(std::acos(-1.) / 8);
            std::vector<glm::vec4> samples;
            auto point = [&](double x, double y) {
                return glm::ivec2((.5 + x / (height * 1280 / 720)) * spec.Width,
                                  (.5 + y / height) * spec.Height);
            };
            for (int row = 0; row < 3; ++row)
                for (int col = 0; col < 6; ++col)
                {
                    auto p = point(-3.75 + 1.5 * col, 1.7 - 1.5 * row);
                    Check(
                        target->ReadPixel(1, p.x, p.y) ==
                            int(uint32_t(runtime.GetScene()->GetEntityByUUID(10 + row * 6 + col))),
                        "IBL saved grid picking/framebuffer scale");
                    samples.push_back(target->ReadColorPixel(0, p.x, p.y));
                }
            auto capture=FileSystem::GetEnvironmentPath("HAZEL_IBL_CAPTURE");
            if(scale==1 && std::string(name)=="Photo" && !capture.empty()) {
                SaveNativeTestPPM(capture,*frame);
            }
            runtime.Stop();
            NavigationCamera camera(45, float(spec.Width) / spec.Height, .1f, 100);
            camera.SetViewportSize(spec.Width, spec.Height);
            camera.RestoreOrbit({0, 0, 0}, 0, 0, 10);
            authored->OnViewportResize(1280, 720);
            SceneRenderView view;
            prepare();
            authored->OnUpdateEditor(0, camera, &view, target);
            FinishNativeTestFramebuffer(target);
            Check(authored->RenderError().empty(), "Saved IBL editor rendering failed");
            size_t i = 0;
            for (int row = 0; row < 3; ++row)
                for (int col = 0; col < 6; ++col)
                {
                    auto p = point(-3.75 + 1.5 * col, 1.7 - 1.5 * row);
                    Check(glm::length(target->ReadColorPixel(0, p.x, p.y) - samples[i++]) < .002,
                          "Saved IBL editor/player divergence");
                }
            Check(SceneSerializer(authored).CaptureAuthoredState() == state,
                  "IBL runtime/editor altered authored content");
        }
        // Copy only native runtime closure into a disposable project. No HDR or
        // producer/cache executable is available there, even incidentally.
        auto detached =
            std::filesystem::temp_directory_path() / ("hazel-ibl-source-free-" + AssetKey(UUID()));
        std::filesystem::create_directories(detached / "Assets");
        struct Cleanup
        {
            std::filesystem::path Root;
            ~Cleanup()
            {
                std::error_code ec;
                std::filesystem::remove_all(Root, ec);
            }
        } cleanup{detached};
        auto closure = AuditSpriteAssets(root, {path});
        closure.push_back(path);
        for (auto &p : closure)
        {
            Check(p.extension() != ".hdr" && p.extension() != ".glb",
                  "Producer input entered prepared runtime closure");
            auto target = detached / "Assets" / p;
            std::filesystem::create_directories(target.parent_path());
            std::filesystem::copy_file(root / p, target,
                                       std::filesystem::copy_options::overwrite_existing);
        }
        auto relocated = CreateRef<Project>();
        relocated->GetConfig() = project->GetConfig();
        relocated->GetConfig().StartScene = path;
        auto descriptor = detached / "Reference.hproj";
        FileSystem::WriteNewFile(descriptor, ProjectSerializer(relocated).SerializeText());
        relocated = Project::LoadCandidate(descriptor);
        auto scene = relocated->LoadScene(path);
        RuntimeSession::Validate(scene, false);
        Check(AuditEnvironment(relocated->GetAssetRoot(), env.Asset).size() == 6,
              "Source-free prepared environment closure failed");
    }
    std::cout
        << "PASS: frozen IBL_v1 DirectOnly/IBLOnly/Combined/Photo/yaw saved content, editor/player "
           "equivalence, 2x picking and HDR/parser-free native dependency closure\n";
}
