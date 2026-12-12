#include "Hazel/Animation/SkeletalGraph.h"
#include "Hazel/Assets/ImportedAsset.h"

#include <cmath>
#include <chrono>
#include <iostream>
#include <fstream>
#include <iomanip>
#include <stdexcept>

static void SkeletalLocomotionChecks(int argc, char **argv)
{
    using namespace Hazel;
    if (argc != 3 && argc != 4)
        throw std::runtime_error("Expected asset root and the bound mesh path");
    const auto mesh = ReadMeshAsset(argv[1], argv[2]);
    const auto definition = ReadSkeletalGraph(std::filesystem::path(argv[1]) / "Locomotion.hskgraph");
    const auto compiled = CompileSkeletalGraph(definition, mesh.Geometry.Clips, [&](const auto &reference) {
        if (reference.extension() == ".hclips")
            return ReadStandaloneClips(std::filesystem::path(argv[1]) / reference);
        return ReadMeshAsset(argv[1], reference).Geometry.Clips;
    });
    SkeletalGraphPlayback first(compiled), second(compiled);
    Check(!first.SetFloat("Missing", 1, true) && !first.SetFloat("Speed", NAN, true),
        "Graph accepted a missing Float name or NaN");
    Check(first.SetFloat("Speed", 1.3f, true), "Cannot set Float Speed");
    first.Advance(1. / 60);
    auto in = first.Inspect();
    Check(in.Active == 0 && in.Transitioning && in.Destination == 1 &&
        in.Weight == 0 && in.DestinationTime == 0 && in.Managed, "Idle to Walk entry was not deterministic");
    first.Advance(.125);
    in = first.Inspect();
    Check(in.Weight == .5f && in.SourceTime == .125 && in.DestinationTime == .125,
        "Mid-fade times or weights disagree with the transition contract");

    SkeletalPlayback idle(compiled.Clips[0]), walk(compiled.Clips[1]);
    idle.Seek(.125);
    walk.Seek(.125);
    const auto expectedRoot = (idle.Sample().front()[3] + walk.Sample().front()[3]) * .5f;
    const auto pose = first.Sample();
    Check(glm::length(pose.front()[3] - expectedRoot) < 1e-5f, "Blend root differs from FP64 translation midpoint");
    Check(second.Inspect().Active == 0 && second.Inspect().Speed == 0 && second.Inspect().SourceTime == 0,
        "A second character inherited another instance's playback state");

    first.Advance(.125);
    first.SetFloat("Speed", 3.5f, true);
    first.Advance(1. / 60.);
    Check(first.Inspect().Active == 1 && first.Inspect().Destination == 2,
        "Walk to Run failed to resolve the separate clip");
    first.Advance(.25);
    Check(first.Inspect().Active == 2 && !first.Inspect().Transitioning, "Run was not entered");
    first.Reset();
    Check(first.Inspect().Active == 0 && first.Inspect().SourceTime == 0 &&
        !first.Inspect().Managed, "Reset did not restore its default parameter and clock");
    auto cut = compiled;
    cut.Definition.Transitions.front().Fade = 0;
    SkeletalGraphPlayback instant(std::move(cut));
    instant.SetFloat("Speed", 1.3f);
    Check(instant.Advance(1. / 60) && instant.Inspect().Active == 1 && instant.Inspect().SourceTime == 0,
        "Zero-duration transition did not flag a motion-history cut");
    if (argc == 4)
    {
        std::ofstream file(argv[3]);
        file << std::setprecision(10);
        const auto writePose = [&](unsigned clip, double time, const auto &models) {
            file << "P " << clip << ' ' << time << ' ' << models.size() << '\n';
            for (const auto &model : models)
            {
                for (int c = 0; c < 4; ++c)
                    for (int r = 0; r < 4; ++r)
                        file << model[c][r] << ' ';
                file << '\n';
            }
        };
        for (unsigned clip = 0; clip < compiled.Clips.size(); ++clip)
        {
            SkeletalPlayback player(compiled.Clips[clip]);
            for (unsigned phase = 0; phase <= 60; ++phase)
            {
                player.Seek(double(phase) * player.Info().Duration / 60);
                writePose(clip, player.Time(), player.Sample());
            }
        }
        writePose(3, .125, pose);
        if (!file) throw std::runtime_error("Could not write pose trace");
    }
    auto measure = [](auto action) {
        constexpr unsigned samples = 2400;
        const auto start = std::chrono::steady_clock::now();
        for (unsigned i = 0; i < samples; ++i) action(i);
        return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / samples;
    };
    volatile float sink = 0;
    const auto single = measure([&](unsigned) {
        idle.Advance(1. / 60.);
        sink = idle.Sample().back()[3].x;
    });
    const auto twoWay = measure([&](unsigned) {
        idle.Advance(1. / 60.);
        walk.Advance(1. / 60.);
        sink = idle.SampleBlend(walk, .5f).back()[3].x;
    });
    const auto &reference = walk.Sample();
    const auto deformation = measure([&](unsigned) {
        sink = DeformGeometry(mesh.Geometry, reference).Vertices.back().Position.x;
    });
    std::cout << "Tracks=" << idle.Info().Tracks << " vertices=" << mesh.Geometry.Vertices.size()
              << " single+FK_us=" << single << " twoSample+blend+FK_us=" << twoWay
              << " CPU_deformation_us=" << deformation << " sink=" << sink << '\n';
    std::cout << "PASS: typed Float, separate same-rig Run, deterministic entry, midpoint and two instances\n";
}
