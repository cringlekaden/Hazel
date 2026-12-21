#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Assets/ImportedAssetAudit.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Project/ApplicationImage.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Core/Log.h"
#include "Hazel/Core/Resources.h"
#include <iostream>
#include <fstream>
#include <chrono>
#include <iomanip>
#include <map>
#include <set>
#ifdef HZ_PLATFORM_WINDOWS
#include "Platform/Windows/WindowsCommandLine.h"
#endif

namespace
{
namespace fs = std::filesystem;
using Names = std::set<std::string>;
using Table = std::map<std::string, Names>;

void WriteTable(std::ostream& output, const Table& table)
{
    const auto writeName = [&](const std::string& name) {
        for (unsigned char c : name)
            if (c < 32)
                throw std::runtime_error("Control character in asset reference or script name");
        output << std::quoted(name);
    };
    output << '{';
    bool first = true;
    for (const auto& [key, values] : table)
    {
        if (!first) output << ',';
        first = false;
        writeName(key);
        output << ":[";
        for (auto it = values.begin(); it != values.end(); ++it)
        {
            if (it != values.begin()) output << ',';
            writeName(*it);
        }
        output << ']';
    }
    output << '}';
}

// The normal audit consumes a complete inventory. Selection starts with only
// the requested roots. Keep their reasons separate even when they share data.
void WriteClosure(const fs::path& assets, const std::vector<fs::path>& roots,
                  const Names& application, const fs::path& destination)
{
    struct Audit
    {
        Names Scripts;
        std::vector<fs::path> Dependencies;
    };
    std::map<fs::path, Audit> cache;
    Table dependencies, scripts;
    dependencies["$project"] = application;
    for (const auto& root : roots)
    {
        const auto name = root.generic_u8string();
        if (name == "$project")
            throw std::runtime_error("Reserved asset inventory key: " + name);
        auto& files = dependencies[name];
        auto& classes = scripts[name];
        std::set<fs::path> pending{root}, visited;
        while (!pending.empty())
        {
            const auto file = *pending.begin();
            pending.erase(pending.begin());
            if (!visited.insert(file).second)
                continue;
            auto [entry, fresh] = cache.try_emplace(file);
            auto& audit = entry->second;
            if (fresh)
            {
                try
                {
                    if (!fs::is_regular_file(Hazel::Project::ResolveOwnedAsset(assets, file)))
                        throw std::runtime_error("Missing asset or expected a regular file");
                    audit.Dependencies = Hazel::AuditSpriteAssets(assets, {file}, &audit.Scripts);
                }
                catch (const std::exception& error)
                {
                    throw std::runtime_error(name + " requires " + file.generic_u8string() + ": " + error.what());
                }
            }
            classes.insert(audit.Scripts.begin(), audit.Scripts.end());
            for (const auto& dependency : audit.Dependencies)
            {
                if (dependency != root)
                    files.insert(dependency.generic_u8string());
                // Resource audits resolve their own files. A prefab introduces
                // another scene document, an import its whole accepted set.
                if (dependency.extension() == ".hprefab" || dependency.extension() == ".himport")
                    pending.insert(dependency);
            }
        }
    }
    Hazel::FileSystem::WriteFileAtomically(destination, [&](std::ostream& output) {
        output << "{\"version\":1,\"dependencies\":";
        WriteTable(output, dependencies);
        output << ",\"scripts\":";
        WriteTable(output, scripts);
        output << "}\n";
    }, Hazel::WriteMode::CreateNew);
}
}

int main(int argc,char** argv) {
    try {
        Hazel::Log::Init();
        std::vector<std::string> arguments;
#ifdef HZ_PLATFORM_WINDOWS
        arguments=Hazel::WindowsCommandLineUTF8();
#else
        for(int i=0;i<argc;++i)arguments.emplace_back(argv[i]);
#endif
        if (arguments.size() == 5 && arguments[1] == "--icon") {
            const auto image = Hazel::ReadApplicationImage(std::filesystem::u8path(arguments[2]),
                                                           std::filesystem::u8path(arguments[3]), true);
            for (unsigned size : {16u, 32u, 48u, 64u, 128u, 256u, 512u, 1024u}) {
                auto level = Hazel::ResizeApplicationImage(image, size, size);
                std::ofstream output(std::filesystem::u8path(arguments[4]) / std::to_string(size), std::ios::binary);
                output.write(reinterpret_cast<const char*>(level.Pixels.data()), std::streamsize(level.Pixels.size()));
                output.close();
                if (!output) throw std::runtime_error("Failed to stage application icon");
            }
            return 0;
        }
        if(arguments.size()==3 && arguments[1]=="--engine-fonts") {
            const auto root=std::filesystem::u8path(arguments[2]);const auto& family=Hazel::DefaultFontFamily();
            (void)Hazel::InspectFontFamily(root,family);
            for(unsigned i=0;i<4;++i) {
                try{Hazel::Font::ValidateFile(Hazel::Project::ResolveOwnedAsset(root,family.Faces[i].File));}
                catch(const std::exception& error){throw std::runtime_error(std::string("Engine Open Sans / ")+Hazel::FontStyleName(Hazel::FontStyle(i))+": "+error.what());}
            }
            (void)Hazel::ReadUIStyle(root/"UI/Default.hstyle");
            std::cout<<"PASS: engine family faces, notices and builtin style closure\n";return 0;
        }
        const bool stats = arguments.size() >= 4 && arguments.back() == "--stats";
        if (stats)
            arguments.pop_back();
        const auto started = std::chrono::steady_clock::now();
        std::filesystem::path closure;
        if (arguments.size() >= 5 && arguments[arguments.size() - 2] == "--closure")
        {
            closure = std::filesystem::u8path(arguments.back());
            if (closure.empty()) throw std::runtime_error("Missing closure output path");
            arguments.resize(arguments.size() - 2);
        }
        Names application;
        if(arguments.size()!=3 && arguments.size()!=5)throw std::runtime_error("Usage: SpriteAssetAudit Assets-root inventory.txt [--project descriptor.hproj] [--closure output.json] [--stats]");
        if(arguments.size()==5) {
            if(arguments[3]!="--project")throw std::runtime_error("Expected --project descriptor.hproj");
            Hazel::DocumentLoadReport report;
            auto project=Hazel::Project::LoadCandidate(std::filesystem::u8path(arguments[4]),&report);
            if(!project)throw std::runtime_error(report.Error);
            if(std::filesystem::weakly_canonical(project->GetAssetRoot())!=std::filesystem::weakly_canonical(std::filesystem::u8path(arguments[1])))
                throw std::runtime_error("Project asset root changed during export validation");
            const auto& app = project->GetConfig().Application;
            auto require = [&](const std::filesystem::path& reference, bool icon) {
                if (reference.empty()) return;
                Hazel::ReadApplicationImage(project->GetAssetRoot(), reference, icon);
                if (closure.empty())
                    std::cout << "DEPENDENCY " << reference.generic_u8string() << '\n';
                else
                    application.insert(reference.generic_u8string());
            };
            require(app.Icon, true);
            require(app.SplashImage, false);
        }
        // CPU tools share the normal resource-root boundary. The caller supplies
        // HAZEL_RESOURCES; use its inventory directory for transient tool data.
        Hazel::ApplicationResourceSpecification resources;
        resources.UserData=std::filesystem::absolute(std::filesystem::u8path(arguments[2])).parent_path();
        Hazel::Resources::Configure(Hazel::Resources::Defaults("SpriteAssetAudit",resources));
        const auto root=std::filesystem::u8path(arguments[1]);
        std::ifstream input(std::filesystem::u8path(arguments[2]),std::ios::binary);if(!input)throw std::runtime_error("Cannot read asset inventory");
        std::vector<std::filesystem::path> files;std::string line;
        while(std::getline(input,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();if(!line.empty())files.push_back(std::filesystem::u8path(line));}
        if(input.bad())throw std::runtime_error("Cannot read complete asset inventory");
        if (stats)
            std::cerr << "AUDIT setup " << files.size() << " inventory files in "
                      << std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count()
                      << " s" << std::endl;
        if (!closure.empty())
        {
            WriteClosure(root, files, application, closure);
            return 0;
        }
        std::set<std::string> scripts;
        for(auto& dependency:Hazel::AuditSpriteAssets(root,files,&scripts,stats ? &std::cerr : nullptr))std::cout<<"DEPENDENCY "<<dependency.generic_u8string()<<'\n';
        for(const auto& name:scripts)std::cout<<"SCRIPT_REQUIRED "<<name<<'\n';
        std::cout<<"PASS: native sprite/animation/font-family dependency closure\n";return 0;
    }catch(const std::exception& error){std::cerr<<"Sprite asset audit: "<<error.what()<<'\n';return 1;}
}
