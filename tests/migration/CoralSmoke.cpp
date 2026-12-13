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
        Check(argc==3,"Usage: CoralSmoke Core.dll Fixture.dll");
        Fixture fixture;
        auto settings=Resources::Defaults("CoralSmoke");
        settings.Root=fixture.Path;
        Resources::Configure(settings);
        const auto game=fixture.Path/std::filesystem::u8path("Fixture-é.dll");
        std::filesystem::create_directory(fixture.Path/"Scripts");
        std::filesystem::copy_file(std::filesystem::u8path(argv[1]), fixture.Path/"Scripts/Hazel-ScriptCore.dll");
        std::filesystem::copy_file(std::filesystem::u8path(argv[2]),game);
        ScriptEngine::Init(game);
        for (int i=0;i<32;++i) {
            auto type=ScriptEngine::GetEntityClass("Migration.Probe");
            Check(type && type->GetFields().at("Position").Type==ScriptFieldType::Vector3,"Missing vector field");
            Coral::GC::Collect();
            Check(type->InvokeStatic("VerifyLayout")==21,"Managed scalar, vector or GC check failed");
            bool caught=false;
            try { type->InvokeStatic("ThrowManaged"); }
            catch (const std::exception& e) { caught=std::string(e.what()).find("Managed fixture exception")!=std::string::npos; }
            Check(caught,"Managed exception lost");
            ScriptEngine::ReloadAssembly();
            Check(!type->IsValid() && !ScriptEngine::ReloadWarning(),"Collectible generation retained");
        }
        auto type=ScriptEngine::GetEntityClass("Migration.Probe");
        type->InvokeStatic("Retain");
        ScriptEngine::ReloadAssembly();
        Check(ScriptEngine::ReloadWarning(),"Process subscription was not detected");
        auto accepted=ScriptEngine::GetEntityClass("Migration.Probe");
        bool blocked=false;
        try { ScriptEngine::ReloadAssembly(); } catch (const std::exception&) { blocked=true; }
        Check(blocked && accepted->IsValid() && accepted->InvokeStatic("VerifyLayout")==21,"Retention damaged accepted content");
        ScriptEngine::Shutdown();
        std::cout<<"PASS: collectible scripting, exception containment and retention lockout\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<"FAIL: "<<error.what()<<'\n';
        ScriptEngine::Shutdown();
        return 1;
    }
}
