#include "Hazel/Renderer/Scene/RenderRevision.h"
#include "Hazel.h"
#include "NativeFramebufferChecks.h"
#include "../macos/LoadedImages.h"
#include "Hazel/Scene/RuntimeSession.h"
#include "Hazel/Project/ProjectSerializer.h"
#include "Hazel/Events/ApplicationEvent.h"
#include "Hazel/Events/KeyEvent.h"
#include "Hazel/Events/MouseEvent.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "Hazel/Scene/Prefab.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include <GLFW/glfw3.h>
#include <yaml-cpp/yaml.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <limits>
#include <stdexcept>
using namespace Hazel;
static void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
class DestroyRequest : public ScriptableEntity {
public:
    static RuntimeSession* Session;
    static bool Rejected;
    void OnDestroy() override { Rejected = !Session->RequestSceneLoad("Scenes/Target.hazel"); }
};
RuntimeSession* DestroyRequest::Session = nullptr;
bool DestroyRequest::Rejected = false;
static Ref<Scene> Make(const char* name, const char* script = nullptr) {
    auto scene = CreateRef<Scene>();
    auto camera = scene->CreateEntityWithUUID(1, "Camera");
    camera.AddComponent<CameraComponent>().Camera.SetOrthographic(10, -10, 10);
    auto entity = scene->CreateEntityWithUUID(2, name);
    entity.AddComponent<Rigidbody2DComponent>().Type=Rigidbody2DComponent::BodyType::Dynamic;
    entity.AddComponent<BoxCollider2DComponent>();
    if (script) entity.AddComponent<ScriptComponent>().ClassName=script;
    return scene;
}
static void RunRuntimeTick(RuntimeSession& session, Timestep dt)
{
    auto target=MakeNativeTestFramebuffer(400,300);
    target->Bind();target->Clear({0,0,0,1});
    session.SetRenderTarget(target);
    try { session.Update(dt); }
    catch (...) { session.SetRenderTarget(nullptr);target->Cancel();throw; }
    session.SetRenderTarget(nullptr);
    target->Cancel();
}

#include "RuntimeAudioChecks.h"
#include "RenderingReferenceChecks.h"
#include "DirectReferenceChecks.h"
#include "IBLReferenceChecks.h"
#include "IBLQualityRenderingChecks.h"
#include "RenderingShowcaseChecks.h"
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Scripting/ScriptInitializationError.h"
#include "SaveSessionChecks.h"
#include "UIActionSessionChecks.h"
#include "UIScreenSessionChecks.h"
#include "UIValueSessionChecks.h"
#include "UIScrollSessionChecks.h"
#include "UIDropdownSessionChecks.h"
#include "UICompositionSessionChecks.h"
#include "UITextEntrySessionChecks.h"
#include "UIStyleSessionChecks.h"
#include "ManagedStringChecks.h"
#include "RuntimeFailureChecks.h"
#include "Hazel/Math/Math.h"
#include "IBLSurfaceChecks.h"
#include "IBLReferenceMath.h"
#include "IBLSurfaceReference.h"
#include "IBLSurfaceReferenceCLI.h"
#include "MultiscatteringChecks.h"
class SessionKeyProbe : public ScriptableEntity {
public:
    inline static int Presses = 0;
    void OnUpdate(Timestep) override {
        if (ScriptEngine::GetRuntimeSession()->WasGameplayKeyPressed(Key::K)) ++Presses;
    }
};
static void TransitionAdmissionChecks(const Ref<Project>& project)
{
    const auto root = project->GetAssetRoot();
    const auto reference = "Scenes/Retry.hazel";
    auto target = Make("Corrected", "Migration.SceneProbe");
    auto canvas = target->CreateEntityWithUUID(3, "Controls");
    canvas.AddComponent<UICanvasComponent>();
    auto button = target->CreateEntityWithUUID(4, "Retry");
    target->Reparent(button, canvas, TransformPolicy::KeepLocal);
    button.AddComponent<UIRectComponent>().FixedSize = {100, 40};
    auto& control = button.AddComponent<UIButtonComponent>();
    control.Action = "retry";
    SceneSerializer writer(target, root);
    const auto valid = writer.SerializeText();

    RuntimeSession session;
    session.Resize(400, 300);
    session.Start(project, Make("Previous", "Migration.SceneProbe"));
    auto previous = session.GetScene();
    auto instance = ScriptEngine::GetEntityScriptInstance(2);
    auto body = previous->GetEntityByUUID(2).GetComponent<Rigidbody2DComponent>().RuntimeBody;
    const auto identity = session.GetIdentity();
    auto request = [&](const std::string& text) {
        std::ofstream file(root / reference);
        file << text;
        file.close();
        Check(file.good(), "Could not write transition fixture");
        Check(session.RequestSceneLoad(reference), "Transition retry rejected");
        Check(!session.RequestSceneLoad("Scenes/Other.hazel"), "Conflicting request superseded first choice");
        RunRuntimeTick(session, .016f);
    };
    auto reject = [&](const std::string& text) {
        const auto updates = instance->GetFieldValue<int>("Updates");
        request(text);
        Check(session.GetScene() == previous && previous->IsRunning() && session.GetIdentity() == identity &&
              !session.HasScriptFault() && session.GetError().find(reference) != std::string::npos &&
              instance == ScriptEngine::GetEntityScriptInstance(2) && instance->IsValid() &&
              instance->GetFieldValue<int>("Updates") == updates + 1 && body &&
              previous->GetEntityByUUID(2).GetComponent<Rigidbody2DComponent>().RuntimeBody == body,
              "Failed preparation interrupted the live scene, script or body, or lost the destination error");
    };

    // The document reader owns the fresh configuration check. Public
    // validation must still catch a later edit with the same script flags.
    RuntimeSession::Validate(target, false, true);
    auto& rect = button.GetComponent<UIRectComponent>();
    const auto alignment = rect.ImageAlignment;
    rect.ImageAlignment.x = 2;
    bool caught = false;
    try { RuntimeSession::Validate(target, false, true); }
    catch (const std::exception& error) {
        caught = std::string(error.what()).find("alignment") != std::string::npos;
    }
    Check(caught, "Mutable UI configuration skipped during runtime validation");
    reject(writer.SerializeAuthoredSnapshot({}, false));
    Check(session.GetError().find("normalized alignment") != std::string::npos,
          "Invalid image alignment reached runtime preparation");
    rect.ImageAlignment = alignment;
    rect.Fit = GameUI::ImageFit::Contain;
    button.AddComponent<UINineSliceComponent>();
    reject(writer.SerializeAuthoredSnapshot({}, false));
    Check(session.GetError().find("requires Image Fit Stretch") != std::string::npos,
          "Document reader missed the nine-slice fit constraint");
    button.RemoveComponent<UINineSliceComponent>();
    rect.Fit = GameUI::ImageFit::Stretch;

    // Structurally valid, repairable in the editor, but no Slider configuration.
    control.Kind = GameUI::ControlKind::Slider;
    const auto broken = writer.SerializeAuthoredSnapshot({}, false);
    SceneSerializer editor(CreateRef<Scene>(), root, true);
    Check(editor.DeserializeText(broken) && !editor.Report().Problems.empty(),
          "Repairable control was not available to edit");
    reject(broken);
    control.Kind = GameUI::ControlKind::Button;
    auto actor = target->GetEntityByUUID(2);
    actor.GetComponent<ScriptComponent>().ClassName = "Migration.UnavailableTarget";
    reject(writer.SerializeText());
    actor.GetComponent<ScriptComponent>().ClassName = "Migration.SceneProbe";
    target->CreateEntityWithUUID(5, "Missing mesh").AddComponent<MeshRendererComponent>().Mesh = "Missing.hmesh";
    reject(writer.SerializeText());

    request(valid);
    auto admitted = ScriptEngine::GetEntityScriptInstance(2);
    Check(session.GetScene() && session.GetScene() != previous && session.GetScene()->FindEntityByName("Corrected") &&
          session.GetIdentity() == identity && session.GetError().empty() &&
          !previous->IsRunning() && !instance->IsValid() &&
          admitted && admitted->GetFieldValue<int>("Updates") == 1,
          "Repaired transition failed to retire the original scene or update the fresh target");
    session.Stop();
    auto original = project->GetConfig().StartScene;
    project->GetConfig().StartScene = reference;
    bool cancelled = false, configured = false;
    auto progress = [&](const std::string& stage) {
        if (!cancelled && stage == "Parse scene YAML") {
            cancelled = true;
            return false;
        }
        return true;
    };
    auto configure = [&] { configured = true; };
    Check(!session.StartPlayer(project, progress, configure) && cancelled && !configured && !session.GetScene(),
          "Entry cancellation crossed into startup");
    Check(session.StartPlayer(project, progress, configure) && configured && session.GetScene()->FindEntityByName("Corrected"),
          "Entry retry did not load the repaired target");
    Check(session.RequestSceneLoad("Scenes/Missing.hazel"), "Cannot queue request before Stop");
    session.Stop();
    Check(session.StartPlayer(project, progress, configure), "Restart failed");
    RunRuntimeTick(session, .016f);
    Check(session.GetScene() && session.GetError().empty(), "Stopped request escaped into new session");
    session.Stop();
    project->GetConfig().StartScene = original;
    std::cout << "PASS: entry cancellation, retry and Stop with pending replacement\n";
    std::cout << "PASS: repairable UI, missing script and mesh, uninterrupted source and same-path retry\n";
}

static void SolarSessionChecks(RuntimeSession& session, const Ref<Project>& project) {
    auto authored=Make("Dawn","Migration.SolarProbe");
    authored->CreateEntityWithUUID(3,"Helios").AddComponent<DirectionalLightComponent>();
    auto& display=authored->Presentation();
    display.SceneReferred=true;
    auto& sky=display.Daylight;
    sky.Linked=true;
    sky.Time=6.25f;
    sky.Sun=3;
    auto result=[] { return ScriptEngine::GetEntityScriptInstance(2)->GetFieldValue<int>("Result"); };
    for (unsigned i=0;i<2;++i) {
        session.Start(project,authored);
        auto live=session.GetScene();
        Check(live->GetAssets()==project->GetAssets() && !authored->GetAssets(),"Runtime asset owner escaped into source");
        Check(result()==1 && live->DaylightPlaying() && live->SolarTime()==.25 &&
            live->DaylightHaze()==1.75f && live->DaylightRate()==-120,"Managed daylight state or value guard");
        RunRuntimeTick(session,.25f);
        Check(result()==2 && !live->DaylightPlaying() && live->SolarTime()==23.75,"Managed reverse wrap or pause");
        RunRuntimeTick(session,.125f);
        Check(live->SolarTime()==23.75 && live->Presentation()==display,"Managed clock edited the start state");
        live->SetDaylightPlaying(true);
        live->SetPaused(true);
        RunRuntimeTick(session,.125f);
        Check(live->SolarTime()==23.75,"Paused simulation advanced");
        live->Step();
        RunRuntimeTick(session,.125f);
        RunRuntimeTick(session,.125f);
        auto a=live->SealRenderScene();
        auto b=live->SealRenderScene();
        Check(live->SolarTime()==23.5 && a->Environment && a->Environment==b->Environment &&
              a->SolarTime==b->SolarTime,"One step or repeated view seal advanced the clock incorrectly");
        session.Stop();
        Check(authored->SolarTime()==6.25 && !authored->DaylightPlaying(),"Play leaked into Edit");
    }
    for (bool manual:{true,false}) {
        sky.Linked=manual;
        sky.Manual=manual;
        session.Start(project,authored);
        Check(result()==-1,"Manual or independent scene accepted runtime clock changes");
        session.Stop();
    }
    std::cout<<"PASS: managed solar time, reverse wrap, rate, haze, pause, two restarts and rejected edits"<<std::endl;
}
static void SessionInputChecks(RuntimeSession& session, const Ref<Project>& project) {
    auto scene = Make("Key probe");
    scene->GetEntityByUUID(2).AddComponent<NativeScriptComponent>().Bind<SessionKeyProbe>();
    auto start = [&] { session.Start(project,scene); session.SetInput({10,10},true); };
    auto press = [&](bool repeat=false) {
        KeyPressedEvent key(Key::K,repeat);
        session.SubmitUIEvent(key,{10,10},true);
    };
    start();
    press();
    session.Stop(); // No tick or cancellation between enqueue and stop.
    start();
    RunRuntimeTick(session,.016f);
    Check(SessionKeyProbe::Presses==0,"Key edge crossed Stop / Start");
    press();
    RunRuntimeTick(session,.016f);
    Check(SessionKeyProbe::Presses==1,"Fresh press missing");
    RunRuntimeTick(session,.016f);
    press(true);
    RunRuntimeTick(session,.016f);
    press();
    WindowLostFocusEvent lost;
    session.SubmitUIEvent(lost,{},true);
    session.SetInput({},true);
    RunRuntimeTick(session,.016f);
    press();
    session.SetGameplayInputEnabled(false);
    RunRuntimeTick(session,.016f);
    session.SetGameplayInputEnabled(true);
    RunRuntimeTick(session,.016f);
    Check(SessionKeyProbe::Presses==1,"Press replayed after repeat, lost focus or menu capture");
    session.Stop();
    std::cout << "PASS: no stale key edge, one fresh delivery, repeat and cancellation\n";
}
#include "CameraShotChecks.h"
int main(int argc, char** argv) {
    const auto directory = std::filesystem::temp_directory_path() / std::filesystem::u8path("hazel-runtime space-é-"+std::to_string(std::random_device{}()));
    try {
        Log::Init();
        const std::string_view command=argc>1?argv[1]:"";
        if(argc==3 && command=="--multiscattering-reference"){MultiscatteringChecks(argv[2]);return 0;}
        if(command=="--ibl-reference-self-check"){
            SurfaceReferenceChecks();
            std::cout<<"PASS: independent FP64 reference self-checks\n";
            return 0;
        }
        if(command=="--ibl-reference" || command=="--ibl-reference-ndf" ||
            command=="--ibl-reference-sparse") return IBLSurfaceReferenceCLI(argc,argv);
        const bool saves = argc==5 && std::string_view(argv[3])=="--save-integrity";
        Check(saves||argc==3||(argc==4&&std::string(argv[3])=="--ibl-surface"), "Usage: RuntimeSessionSmoke Core.dll Fixture.dll [--ibl-surface]");
        std::filesystem::create_directories(directory/"Assets/Scenes");
        ApplicationSpecification spec; spec.Name="Runtime regression"; spec.EnableImGui=false;
        Application app(spec);
        glfwHideWindow(static_cast<GLFWwindow*>(app.GetWindow().GetNativeWindow()));
        auto project=Project::New(); project->GetConfig().AssetDirectory="Assets";
        project->GetConfig().ScriptModulePath="Fixture.dll";
        Check(Project::SaveActive(directory/"Runtime.hproj"),"Cannot save runtime fixture");
        auto resources=Resources::Get();
        resources.Root=directory/"Resources";
        std::filesystem::create_directories(resources.Root/"Scripts");
        std::filesystem::copy_file(std::filesystem::u8path(argv[1]),resources.Root/"Scripts/Hazel-ScriptCore.dll");
        std::filesystem::create_directories(resources.Root/"UI");
        std::filesystem::copy_file(Resources::Resolve("UI/Default.hstyle"),resources.Root/"UI/Default.hstyle");
        std::filesystem::copy(Resources::Resolve("shaders"),resources.Root/"shaders",std::filesystem::copy_options::recursive);
        std::filesystem::copy(Resources::Resolve("BRDF"),resources.Root/"BRDF",std::filesystem::copy_options::recursive);
        Resources::Configure(resources);
        if(argc==4){IBLSurfaceChecks();std::filesystem::remove_all(directory);return 0;}
        ScriptEngine::Init(std::filesystem::u8path(argv[2]));
        if (saves) {
            ManagedStringChecks(project,directory);
            UIActionSessionChecks(project,directory);
            SaveSessionChecks(project,directory,std::filesystem::u8path(argv[4]),std::filesystem::u8path(argv[2]));
            ScriptEngine::Shutdown();
            std::filesystem::remove_all(directory);
            return 0;
        }
        CameraShotChecks(project);
        RuntimeAudioChecks::Run(project);
        ScriptInitializationChecks(project);
        UIFlagFailureChecks(project);
        TargetStartFailureChecks(project,directory);
        TransitionAdmissionChecks(project);
        auto source=Make("Source", "Migration.TransitionOnCreate"), target=Make("Target", "Migration.SceneProbe");
        SceneSerializer(target,project->GetAssetRoot()).Serialize((directory/"Assets/Scenes/Target.hazel").generic_u8string());
        RuntimeSession session; session.Resize(800,400);
        SolarSessionChecks(session,project);
        SessionInputChecks(session,project);
        session.Start(project,source);
        session.SetAudioVolume(.25f);
        for(float invalid:{-1.f,1.01f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()}) {
            bool rejected=false;try{session.SetAudioVolume(invalid);}catch(const std::invalid_argument&){rejected=true;}
            Check(rejected&&session.GetAudioVolume()==.25f,"Rejected audio setting changed accepted session volume");
        }
        session.RequestExit();session.RequestExit();
        Check(session.ConsumeExitRequest()&&!session.ConsumeExitRequest(),"Runtime exit was not deferred/once-only");
        const auto identity=session.GetIdentity();
        auto retired=session.GetScene(); auto instance=ScriptEngine::GetEntityScriptInstance(2);
        auto scriptClass=instance->GetScriptClass();
        Check(retired!=source && retired->FindEntityByName("Source"),"Runtime did not copy authored scene");
        Check(instance->GetFieldValue<int>("Creates")==1,"OnCreate request did not return to callback");
        RunRuntimeTick(session,0.016f);
        Check(session.GetAudioVolume()==.25f && session.GetScene()!=retired && session.GetScene()->FindEntityByName("Target"),"OnCreate transition failed");
        Check(!retired->IsRunning() && !retired->GetEntityByUUID(2).GetComponent<Rigidbody2DComponent>().RuntimeBody && !instance->IsValid(),"Transition retained old scripts/physics");
        Check(ScriptEngine::GetEntityClass("Migration.TransitionOnCreate")==scriptClass,"Ordinary scene transition replaced script domain");
        Check(session.GetIdentity()==identity && ScriptEngine::GetSceneContext()==session.GetScene().get(),"Session identity/script scene context mismatch");
        auto current=session.GetScene(); auto currentInstance=ScriptEngine::GetEntityScriptInstance(2);
        const auto policy=project->GetConfig().Rendering;
        RuntimeRendererRequests incompatible;incompatible.TextureSlots=2;project->GetConfig().Rendering=incompatible;
        bool rejectedPolicy=false;try{session.Start(project,source);}catch(const std::exception&){rejectedPolicy=true;}
        Check(rejectedPolicy && session.GetScene()==current && current->IsRunning() &&
              ScriptEngine::GetEntityScriptInstance(2)==currentInstance && session.GetIdentity()==identity,
              "Unapplied project policy replaced a valid runtime session");
        project->GetConfig().Rendering=policy;
        void* body=current->GetEntityByUUID(2).GetComponent<Rigidbody2DComponent>().RuntimeBody;
        Check(session.RequestSceneLoad("Scenes/missing.hazel"),"Missing scene request was not deferred");
        RunRuntimeTick(session,0.016f);
        Check(session.GetScene()==current && current->IsRunning() && ScriptEngine::GetEntityScriptInstance(2)==currentInstance && body==current->GetEntityByUUID(2).GetComponent<Rigidbody2DComponent>().RuntimeBody && !session.GetError().empty(),"Failed transition damaged current session");
        std::ofstream(directory/"Assets/Scenes/Bad.hazel")<<"Scene: Bad\nEntities: [invalid]\n";
        session.RequestSceneLoad("Scenes/Bad.hazel"); RunRuntimeTick(session,0.016f);
        Check(session.GetScene()==current,"Corrupt scene replaced current scene");
        auto badPhysics=Make("Invalid shape");
        auto corrupt=YAML::Load(SceneSerializer(badPhysics,project->GetAssetRoot()).SerializeText());
        for(auto node:corrupt["Entities"])if(node["Entity"].as<uint64_t>()==2)node["BoxCollider2DComponent"]["Size"]=std::vector<float>{-1,1};
        YAML::Emitter invalid;invalid<<corrupt;
        std::ofstream(directory/"Assets/Scenes/InvalidPhysics.hazel")<<invalid.c_str();
        session.RequestSceneLoad("Scenes/InvalidPhysics.hazel");RunRuntimeTick(session,0.016f);
        Check(session.GetScene()==current && current->IsRunning(),"Invalid physics replaced/aborted current session");
        Check(!session.RequestSceneLoad("../outside.hazel") && !session.RequestSceneLoad("/tmp/outside.hazel"),"Transition accepted non-project path");
        session.SetInput({400,200},true); glm::vec2 mouse;
        Check(session.GetMouseWorldPosition(mouse) && glm::length(mouse)<1e-4f,"Viewport center mapping failed");
        session.SetInput({600,100},true);
        Check(session.GetMouseWorldPosition(mouse) && std::abs(mouse.x-5)<1e-4f && std::abs(mouse.y-2.5f)<1e-4f,"Viewport scale mapping failed");
        session.Resize(400,400); session.SetInput({300,100},true);
        Check(session.GetMouseWorldPosition(mouse) && std::abs(mouse.x-2.5f)<1e-4f,"Resized viewport mapping failed");
        session.SetInput({300,100},false); Check(!session.GetMouseWorldPosition(mouse),"Inactive viewport accepts clicks");
        // D1 through the real host/session ownership boundary, before another Update.
        auto canvas=current->CreateEntity("Ownership canvas");auto& uiCanvas=canvas.AddComponent<UICanvasComponent>();uiCanvas.ReferenceSize={400,400};uiCanvas.SafeInsets=glm::vec4(0);
        auto button=current->CreateEntity("Ownership button");current->Reparent(button,canvas,TransformPolicy::KeepLocal);button.AddComponent<UIRectComponent>().FixedSize={100,40};button.AddComponent<UIButtonComponent>().Action="activate";
        RunRuntimeTick(session,0); // Commit the queued runtime parent operation.
        auto queue=[&]{session.SetInput({20,20},true);GameUI::InputFrame f;f.Enabled=true;f.Mouse={20,20};current->UpdateUIInput(f);f.PointerPressed=f.PointerReleased=true;f.PressPosition=f.Mouse;current->UpdateUIInput(f);};
        GameUI::Action uiAction;queue();Check(current->ConsumeUIAction(button.GetUUID(),uiAction),"Ownership fixture did not activate before cancellation");queue();session.SetInput({20,20},false);
        Check(!current->ConsumeUIAction(0,uiAction),"Host ownership loss retained transferred UI activation");
        queue();WindowLostFocusEvent lost;session.SubmitUIEvent(lost,{20,20},false);
        Check(!current->ConsumeUIAction(0,uiAction)&&!current->IsUICapturingPointer()&&!session.IsInputEnabled()&&!session.GetMouseWorldPosition(mouse),"Window focus loss retained UI work/capture/input ownership");
        queue();session.ResizeFramebuffer(0,0);session.SetInput({20,20},true);
        Check(!current->ConsumeUIAction(0,uiAction)&&!session.IsInputEnabled()&&!session.IsGameplayInputEnabled(),"Framebuffer minimization retained UI work/input ownership");session.ResizeFramebuffer(400,400);
        queue();session.RequestSceneLoad("Scenes/Target.hazel");RunRuntimeTick(session,0);
        Check(session.GetScene()!=current&&!current->ConsumeUIAction(0,uiAction)&&!current->GetUIDiagnostics().Focus&&!session.GetScene()->ConsumeUIAction(0,uiAction),"Scene transition delivered retired UI work/focus");
        session.RequestSceneLoad("Scenes/Target.hazel"); session.Stop();
        Check(!session.RequestSceneLoad("Scenes/Target.hazel") && !ScriptEngine::GetRuntimeSession(),"Stopped session retained request binding");
        auto update=Make("Update", "Migration.TransitionOnUpdate");
        session.Start(project,update);
        auto updating=session.GetScene(); RunRuntimeTick(session,0.016f);
        Check(session.GetScene()==updating && ScriptEngine::GetEntityScriptInstance(2)->GetFieldValue<int>("Updates")==1,"Update request destroyed executing scene");
        RunRuntimeTick(session,0.016f); Check(session.GetScene()->FindEntityByName("Target"),"First conflicting request did not win");
        auto reloading = session.GetScene();
        auto oldReloadInstance = ScriptEngine::GetEntityScriptInstance(2);
        oldReloadInstance->SetFieldValue<float>("Speed", 19.0f);
        session.RequestSceneLoad("Scenes/Target.hazel");
        ScriptEngine::ReloadAssembly();
        Check(session.GetScene()==reloading && ScriptEngine::GetRuntimeSession()==&session &&
              ScriptEngine::GetEntityScriptInstance(2)->GetFieldValue<float>("Speed")==19.0f && !oldReloadInstance->IsValid(),
              "Assembly reload lost session binding/live fields or retained old handles");
        RunRuntimeTick(session,0.016f);
        Check(session.GetScene()!=reloading && ScriptEngine::GetEntityScriptInstance(2)->GetFieldValue<float>("Speed")==2.5f,
              "Pending transition was lost on reload or inherited retired live fields");
        for (int repeat=0;repeat<12;++repeat) {
            retired=session.GetScene(); instance=ScriptEngine::GetEntityScriptInstance(2);
            session.RequestSceneLoad("Scenes/Target.hazel"); RunRuntimeTick(session,0.016f);
            Check(!retired->IsRunning() && !retired->GetEntityByUUID(2).GetComponent<Rigidbody2DComponent>().RuntimeBody && !instance->IsValid(),"Repeated transition retained runtime owners");
        }
        session.Stop();
        auto native=Make("Native");native->GetEntityByUUID(2).AddComponent<NativeScriptComponent>().Bind<DestroyRequest>();
        DestroyRequest::Session=&session;session.Start(project,native);RunRuntimeTick(session,0.016f);session.Stop();
        Check(DestroyRequest::Rejected,"Shutdown callback scheduled retired work");
        session.Start(project,source); session.Stop(); session.Start(project,target); RunRuntimeTick(session,0.016f);
        Check(session.GetScene()->FindEntityByName("Target"),"Retired OnCreate request survived restart");
        session.Stop();
        auto motion=Make("Motion", "Migration.MotionCameraProbe");
        motion->GetEntityByUUID(2).GetComponent<Rigidbody2DComponent>().GravityScale=0;
        SceneSerializer(motion,project->GetAssetRoot()).Serialize((directory/"Assets/Scenes/Motion.hazel").generic_u8string());
        motion=project->LoadScene("Scenes/Motion.hazel");
        Check(motion->GetEntityByUUID(2).GetComponent<Rigidbody2DComponent>().GravityScale==0,"Authored gravity did not serialize");
        session.Resize(800,400);session.Start(project,motion);
        Check(ScriptEngine::GetEntityScriptInstance(2)->GetFieldValue<bool>("Passed"),"Managed motion/camera API failed");
        RunRuntimeTick(session,0.016f);
        const auto position=session.GetScene()->GetEntityByUUID(2).GetComponent<TransformComponent>().Translation;
        Check(std::abs(position.x-3.032f)<0.001f && std::abs(position.y-4)<0.001f,"Physics ignored teleport, velocity or zero gravity");
        session.Resize(400,800);
        Check(session.GetScene()->GetPrimaryCameraEntity().GetComponent<CameraComponent>().Camera.GetAspectRatio()==0.5f,"Camera aspect did not follow viewport resize");
        session.Stop();
        Check(motion->GetEntityByUUID(2).GetComponent<TransformComponent>().Translation.x==0 &&
              motion->GetPrimaryCameraEntity().GetComponent<CameraComponent>().Camera.GetOrthographicSize()==10,
              "Runtime motion/camera edits leaked into authored scene");
        ManagedStringChecks(project,directory);
        UIActionSessionChecks(project,directory);
        UIScreenSessionChecks(project);
        UIValueSessionChecks(project);UIScrollSessionChecks(project);UIDropdownSessionChecks(project);UICompositionSessionChecks(project);UITextEntrySessionChecks(project);UIStyleSessionChecks(project);
        RenderingReferenceChecks();
        DirectReferenceChecks();
        IBLReferenceChecks();
        IBLQualityRenderingChecks();
        RenderingShowcaseChecks();
        PrintLoadedNativeImages();
        ScriptEngine::Shutdown(); Check(!session.GetScene() && !ScriptEngine::GetRuntimeSession(),"Domain shutdown retained runtime session");
        std::cout<<"PASS: shared runtime OnCreate/OnUpdate transitions, failure recovery, first request wins, cancellation, authored copy, retained domain, retired observations/physics, repeated transitions and viewport input\n";
    } catch (const std::exception& error) { std::cerr<<"FAIL: "<<error.what()<<'\n'; std::error_code ignored; std::filesystem::remove_all(directory,ignored);return 1; }
    std::error_code ignored;std::filesystem::remove_all(directory,ignored);return 0;
}
