#include <cstdlib>
#ifdef __APPLE__
#include <malloc/malloc.h>
#endif
#include <filesystem>
#include <Coral/HostInstance.hpp>
#include <Coral/GC.hpp>
#include <iostream>
#include <string>

int main(int argc, char** argv)
{
    if (argc != 3) return 2;
    const auto directory = std::filesystem::absolute(argv[1]);
    const int cycles = std::stoi(argv[2]);
    bool failed = false;
    Coral::HostSettings settings;
    settings.CoralDirectory = directory.string();
    const auto* root = std::getenv("DOTNET_ROOT");
    if (!root || !*root) { std::cerr << "Set DOTNET_ROOT to the pinned SDK directory\n"; return 2; }
    settings.DotnetRoot = root;
    settings.ExceptionCallback = [&](std::string_view message) {
        std::cerr << message << '\n';
        failed = true;
    };
    Coral::HostInstance host;
    if (cycles < 1 || host.Initialize(settings) != Coral::CoralInitStatus::Success) return 2;
    for (int i = 0; i < cycles && !failed; ++i)
    {
        // Never reuse a slot until its previous occupant was verified dead.
        auto context = host.CreateAssemblyLoadContext("Game", directory.string());
        const auto id = context.GetContextId();
        {
            auto& core = context.LoadAssembly((directory / "Hazel-ScriptCore.dll").string());
            auto& game = context.LoadAssembly((directory / "Game.dll").string());
            if (core.GetLoadStatus() != Coral::AssemblyLoadStatus::Success ||
                game.GetLoadStatus() != Coral::AssemblyLoadStatus::Success) failed = true;
            else
            {
                auto object = game.GetLocalType("Probe").CreateInstance();
                int mode = 1;
                if (object.InvokeMethod<int>("Run", mode) != 1) failed = true;
                object.Destroy();
            }
        }
        host.UnloadAssemblyLoadContext(context);
        // Diagnostic only. Dynamic methods can require a second finalization pass.
        for (int pass = 0; pass < 2 && !host.IsAssemblyLoadContextCollected(id).value_or(false); ++pass)
        {
            Coral::GC::Collect();
            Coral::GC::WaitForPendingFinalizers();
            Coral::GC::Collect();
        }
        if (!host.IsAssemblyLoadContextCollected(id).value_or(false)) failed = true;
#ifdef __APPLE__
        if ((i + 1) % 50 == 0)
        {
            malloc_statistics_t stats{};
            malloc_zone_statistics(nullptr, &stats);
            std::cout << "generation=" << i + 1 << " blocks=" << stats.blocks_in_use
                      << " bytes=" << stats.size_in_use << std::endl;
        }
#endif
        if (failed) std::cerr << "Failed at generation " << i << '\n';
    }
    host.Shutdown();
    return failed ? 1 : 0;
}
