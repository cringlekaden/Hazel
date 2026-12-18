// Synthetic player project shared only through an explicitly supplied fixture directory.
static void SaveSessionChecks(const Ref<Project>& project, const std::filesystem::path& directory,
                              const std::filesystem::path& output, const std::filesystem::path& module) {
    namespace fs = std::filesystem;
    Check(output.is_absolute() && fs::create_directory(output), "Supply a new player fixture path");
    auto& config = project->GetConfig();
    config.SaveNamespace = "SaveRehearsal";
    config.ScriptProject = "MigrationManagedFixture";
    config.ScriptModulePath = "MigrationManagedFixture.dll";
    config.StartScene = "Scenes/Start.hazel";
    auto source = Make("Score", "Migration.SaveStart"), next = Make("Next", "Migration.SaveNext");
    source->GetEntityByUUID(2).AddComponent<SpriteRendererComponent>();
    next->GetEntityByUUID(2).AddComponent<SpriteRendererComponent>();
    const auto assets = project->GetAssetRoot();
    SceneSerializer(source, assets).Serialize((assets / config.StartScene).generic_u8string());
    SceneSerializer(next, assets).Serialize((assets / "Scenes/Next.hazel").generic_u8string());
    const auto root = FileSystem::GetEnvironmentPath("HAZEL_SAVE_ROOT");
    const auto folder = root / config.SaveNamespace;
    Check(!fs::exists(folder), "Needs a disposable save root");
    RuntimeSession session;
    session.Resize(400,300);
    session.Start(project, source);
    RunRuntimeTick(session, .016f);
    Check(session.Storage().Read("score") == "2" && !session.Storage().IsPersistent() &&
          ScriptEngine::GetEntityScriptInstance(2)->GetFieldValue<bool>("Passed"), "Play transition");
    session.Stop();
    Check(!fs::exists(folder), "Play touched player data");
    session.SetPersistentStorage(true);
    bool rejected = false;
    try { session.Start(project, Make("Failure", "Migration.SaveFailedStart")); }
    catch (const ScriptInitializationError&) { rejected = true; }
    Check(rejected && !session.GetScene(), "Failed startup retained session");
    RuntimeStorage first;
    first.Configure(root,config.SaveNamespace,true);
    Check(first.Read("score").empty(), "Failed start published a score");
    rejected = false;
    try { session.Start(project,Make("Busy")); }
    catch (const std::runtime_error& error) { rejected=std::string(error.what()).find("busy")!=std::string::npos; }
    Check(rejected && !session.GetScene(), "Busy namespace did not stop startup");
    first.Clear();
    session.Start(project, Make("Retry"));
    Check(session.Storage().Read("score").empty(), "Retry after Play loaded progress");
    session.Stop();
    fs::create_directories(output / "Assets/Scenes");
    fs::copy_file(module, output / "Assets" / config.ScriptModulePath);
    for (auto scene : {"Scenes/Start.hazel", "Scenes/Next.hazel"})
        fs::copy_file(assets / scene, output / "Assets" / scene);
    Check(ProjectSerializer(project).Serialize(output / "Game.hproj"), "Player descriptor");
    std::cout << "PASS Play isolation, managed transition, failed startup, reacquisition " << directory << std::endl;
}
