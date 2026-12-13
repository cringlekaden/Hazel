#include "Hazel/Core/Log.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include <Coral/GC.hpp>
#include <filesystem>
#include <iostream>
#include <random>

using namespace Hazel;
static void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
struct Fixture {
    std::filesystem::path Path=std::filesystem::temp_directory_path()/std::filesystem::u8path("hazel-coral-é-"+std::to_string(std::random_device{}()));
    Fixture() { Check(std::filesystem::create_directory(Path),"Fixture isolation failed"); }
    ~Fixture() { std::error_code error; std::filesystem::remove_all(Path,error); }
};

int main(int argc,char** argv) {
    try {
        Log::Init();
        Check(argc==3 || argc==4,"Usage: CoralSmoke Core.dll Fixture.dll [Game.dll]");
        Fixture fixture;
        auto settings=Resources::Defaults("CoralSmoke");
        settings.Root=fixture.Path;
#ifdef HZ_PLATFORM_WINDOWS
        // Exercise a portable override. CoreCLR still needs native absolute assembly paths.
        settings.DotnetRoot = std::filesystem::u8path(settings.DotnetRoot.generic_u8string());
#endif
        Resources::Configure(settings);
        const auto game=fixture.Path/std::filesystem::u8path("Fixture-é.dll");
        std::filesystem::create_directory(fixture.Path/"Scripts");
        std::filesystem::copy_file(std::filesystem::u8path(argv[1]), fixture.Path/"Scripts/Hazel-ScriptCore.dll");
        std::filesystem::copy_file(std::filesystem::u8path(argv[2]),game);
        ScriptEngine::Init(game);
        for (int i=0;i<32;++i) {
            auto type=ScriptEngine::GetEntityClass("Migration.Probe");
            Check(type && type->GetFields().at("Position").Type==ScriptFieldType::Vector3,"Missing vector field");
            if (!i) Check(type->InvokeStatic("VerifyWorkerGuard")==1,"Worker entered a scene API");
            Coral::GC::Collect();
            Check(type->InvokeStatic("VerifyLayout")==21,"Managed scalar, vector or GC check failed");
            bool caught=false;
            try { type->InvokeStatic("ThrowManaged"); }
            catch (const std::exception& e) { caught=std::string(e.what()).find("Managed fixture exception")!=std::string::npos; }
            Check(caught,"Managed exception lost");
            ScriptEngine::ReloadAssembly();
            Check(!type->IsValid() && !ScriptEngine::ReloadWarning(),"Collectible generation retained");
        }
        const bool dependencies = argc==4;
        if (dependencies) {
            const auto source = std::filesystem::absolute(std::filesystem::u8path(argv[3]));
            const auto project = fixture.Path/"Game.dll";
            std::filesystem::copy_file(source,project);
            auto before = ScriptEngine::GetEntityClass("Migration.Probe");
            bool rejected = false;
            try { ScriptEngine::Init(project); }
            catch (const std::exception& error) { rejected=std::string(error.what()).find("Newtonsoft.Json")!=std::string::npos; }
            Check(rejected && before->IsValid(),"A missing dependency retired the accepted generation");
            std::filesystem::copy_file(source.parent_path()/"Newtonsoft.Json.dll",fixture.Path/"Newtonsoft.Json.dll");
            ScriptEngine::Init(project);
            for (int i=1;i<=100;++i) {
                auto probe = ScriptEngine::GetEntityClass("DependencyProbe");
                Check(probe && probe->InvokeStatic("ExplicitContract")==1,"Explicit JSON contract failed");
                if (i % 10 == 0)
                    std::cout << "Generation " << i << " managed bytes " << probe->InvokeStatic("ManagedBytes") << '\n';
                ScriptEngine::ReloadAssembly();
                Check(!probe->IsValid() && !ScriptEngine::ReloadWarning(),"Explicit contract retained a generation");
            }
            Check(ScriptEngine::GetEntityClass("DependencyProbe")->InvokeStatic("ImplicitContract")==1,
                  "Ordinary execution of implicit JSON contract failed");
        } else {
            ScriptEngine::GetEntityClass("Migration.Probe")->InvokeStatic("Retain");
        }
        ScriptEngine::ReloadAssembly();
        Check(ScriptEngine::ReloadWarning(),"Retained generation was not detected");
        auto accepted=ScriptEngine::GetEntityClass(dependencies ? "DependencyProbe" : "Migration.Probe");
        bool blocked=false;
        try { ScriptEngine::ReloadAssembly(); } catch (const std::exception&) { blocked=true; }
        Check(blocked && accepted && accepted->IsValid() &&
              (dependencies ? accepted->InvokeStatic("ExplicitContract")==1 : accepted->InvokeStatic("VerifyLayout")==21),
              "Retention damaged accepted content");
        ScriptEngine::Shutdown();
        std::cout<<"PASS: collectible scripting, exception containment and retention lockout\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<"FAIL: "<<error.what()<<'\n';
        ScriptEngine::Shutdown();
        return 1;
    }
}
