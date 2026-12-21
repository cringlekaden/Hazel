#pragma once
#include "Authoring/DocumentHistory.h"
#include "Panels/SceneHierarchyPanel.h"
#include "UI/CharacterFollow.h"
#include "UI/ScriptEntityPicker.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include <imgui_internal.h>

namespace Hazel
{
// Activate the real Properties controls in a private ImGui context. The probe's
// Entity field is reflected by the loaded test assembly. Never run its script.
static void EntityOwnershipChecks()
{
    struct RestoreUI
    {
        ImGuiContext* Host = ImGui::GetCurrentContext();
        ImGuiContext* Test = ImGui::CreateContext();
        ~RestoreUI() { ImGui::DestroyContext(Test); ImGui::SetCurrentContext(Host); }
    } ui;
    ImGui::SetCurrentContext(ui.Test);
    auto& io = ImGui::GetIO();
    io.IniFilename = io.LogFilename = nullptr;
    io.DisplaySize = {1280,4096};
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    PropertyUI::ApplyEditorStyle();

    auto doc = CreateRef<Scene>();
    doc->SetAssets(Project::GetActive()->GetAssets());
    auto owner = doc->CreateEntityWithUUID(10, "Menu");
    auto left = doc->CreateEntityWithUUID(100000042, "Settings");
    auto right = doc->CreateEntityWithUUID(200000042, "Settings");
    doc->Reparent(left, owner, TransformPolicy::KeepLocal);
    doc->Reparent(right, owner, TransformPolicy::KeepLocal);
    owner.AddComponent<ScriptComponent>().ClassName = "Migration.ScreenRetiringProbe";
    auto& fields = ScriptEngine::GetScriptFieldMap(owner);
    fields["Target"].Field = {ScriptFieldType::Entity,"Target"};
    fields["Target"].SetValue<uint64_t>(100000042);
    fields["Saved"].Field = {ScriptFieldType::Float,"Saved"};
    fields["Saved"].SetValue<float>(4.5f);
    Check(ScriptEntityPicker::Path(*doc,left) == ScriptEntityPicker::Path(*doc,right) &&
          ScriptEntityPicker::Identity(left) != ScriptEntityPicker::Identity(right) &&
          ScriptEntityPicker::Matches(ScriptEntityPicker::Identity(right),"200000042"),
          "Duplicate names or shared ID suffix hid a script target");
    DocumentHistory history;
    history.Bind(doc->GetIdentity());
    SceneHierarchyPanel panel(doc);
    panel.BindHistory(&history);
    const char* window = "Script ownership";
    auto id = ImHashStr(window);
    for (const auto& key : {std::to_string(doc->GetIdentity()),std::string("10"),std::string("Script"),
                            std::string("##component"),std::string("Target")})
        id = ImHashStr(key.c_str(),0,id);
    auto table = [&](const char* key) { return ImHashStr("##property",0,ImHashStr(key,0,id)); };
    auto frame = [&](ImGuiID activate = 0) {
        if (activate) ImGui::ActivateItem(activate);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({10,10});
        ImGui::SetNextWindowSize({320,3600});
        ImGui::Begin(window,nullptr,ImGuiWindowFlags_NoSavedSettings);
        panel.DrawAssetProperties(doc->GetEntityByUUID(10));
        ImGui::End();
        ImGui::EndFrame();
    };
    auto activate = [&](ImGuiID target) { frame(target); frame(); };
    auto choose = [&](uint64_t target) {
        activate(ImHashStr("##value",0,table("value")));
        auto popup = ImGui::FindWindowByName("##Combo_00");
        Check(popup && popup->Active, "Script entity picker did not open");
        activate(target ? ImHashStr("##pick",0,ImHashStr(std::to_string(target).c_str(),0,popup->ID))
                        : ImHashStr("None · explicit null",0,popup->ID));
    };
    auto value = [](Entity entity) {
        auto& map = ScriptEngine::GetScriptFieldMap(entity);
        Check(map.at("Saved").GetValue<float>() == 4.5f, "Picker lost a stored typed override");
        return map.at("Target").GetValue<uint64_t>();
    };
    auto current = [&] { return value(doc->GetEntityByUUID(10)); };
    frame();
    choose(100000042);
    Check(!history.Operations(), "Reselecting the script target dirtied history");
    choose(200000042);
    Check(current()==200000042 && history.Operations()==1 && history.Undo(*doc) &&
          current()==100000042 && history.Redo(*doc) && current()==200000042,
          "Picker did not edit the exact sibling in a single operation");
    const auto assigned = SceneSerializer(doc).CaptureAuthoredState();
    choose(0);
    Check(!current(), "Explicit null removed an override");
    activate(ImHashStr("Use C# default",0,table("default")));
    Check(!ScriptEngine::GetScriptFieldMap(doc->GetEntityByUUID(10)).count("Target") &&
          history.Undo(*doc) && !current() && history.Undo(*doc) &&
          SceneSerializer(doc).CaptureAuthoredState()==assigned,
          "Null and C# default did not round trip separately");

    auto reopened = CreateRef<Scene>();
    reopened->SetAssets(Project::GetActive()->GetAssets());
    Check(SceneSerializer(reopened).DeserializeText(SceneSerializer(doc).SerializeAuthoredSnapshot({},false),
          false,ResourceLoading::MetadataOnly) && value(reopened->GetEntityByUUID(10))==200000042,
          "Scene reload changed a duplicate-name binding");
    history.Clear();
    doc->GetEntityByUUID(10).GetComponent<ScriptComponent>().ClassName = "Missing.Menu";
    frame();
    activate(ImHashStr("Clear stored reference",0,id));
    Check(!current() && history.Undo(*doc) && current()==200000042,
          "Missing-class clear lost its stored binding or another override");
    history.Clear();
    auto group = doc->CreateEntity("Pages");
    doc->Reparent(group,doc->GetEntityByUUID(10),TransformPolicy::KeepLocal);
    right = doc->GetEntityByUUID(200000042);
    right.GetComponent<TagComponent>().Tag = "Options";
    doc->Reparent(right,group,TransformPolicy::KeepLocal);
    Check(ScriptEntityPicker::Path(*doc,right)=="Menu / Pages / Options" && current()==200000042,
          "Rename or reparent redirected the script binding");
    panel.RestoreHistorySelection(10);
    Check(panel.DuplicateSelected(), "Duplicate script owner failed");
    const auto clone = panel.GetSelectedEntity().GetUUID();
    const auto mapped = value(doc->GetEntityByUUID(clone));
    auto newTarget = doc->GetEntityByUUID(mapped);
    Check(newTarget && mapped!=200000042 && current()==200000042 && newTarget.GetName()=="Options",
          "Duplicate did not retain target identity");
    auto pages = doc->GetEntityByUUID(doc->GetRelationship(newTarget).Parent);
    Check(pages && doc->GetRelationship(pages).Parent==clone,
          "Duplicate did not remap an internal entity reference");
    panel.RestoreHistorySelection(mapped);
    const auto lifetime = doc->GetAuthoringLifetime(mapped);
    Check(panel.DeleteSelected() && !doc->GetEntityByUUID(mapped) && value(doc->GetEntityByUUID(clone))==mapped &&
          history.Undo(*doc) && doc->GetEntityByUUID(mapped) && doc->GetAuthoringLifetime(mapped)!=lifetime &&
          value(doc->GetEntityByUUID(clone))==mapped, "Delete or undo broke the stored UUID");
}

static void EditorOwnershipChecks()
{
    EntityOwnershipChecks();
    using CharacterFollow::Status;
    auto world = CreateRef<Scene>();
    world->SetAssets(Project::GetActive()->GetAssets());
    auto actor = world->CreateEntityWithUUID(2, "Actor");
    auto& controller = actor.AddComponent<CharacterControllerComponent>();
    controller.FollowWithPrimaryCamera = controller.OrbitFollowCamera = true;
    auto inspect = [&] { return CharacterFollow::Inspect(*world,2); };
    Check(inspect().State==Status::MissingPrimary, "Invented a follow camera");
    auto camera = world->CreateEntityWithUUID(1,"View");
    camera.AddComponent<CameraComponent>().Primary = true;
    camera.GetComponent<TransformComponent>().Translation = {0,1.5f,4};
    world->Reparent(camera,actor,TransformPolicy::KeepLocal);
    Check(inspect().State==Status::CameraParent, "Parented primary appeared eligible");
    world->Reparent(camera,{},TransformPolicy::KeepLocal);
    camera.AddComponent<CharacterControllerComponent>();
    Check(inspect().State==Status::CameraController, "Controller camera appeared eligible");
    camera.RemoveComponent<CharacterControllerComponent>();
    auto peer = world->CreateEntityWithUUID(3,"Actor");
    peer.GetComponent<TransformComponent>().Translation = {3,0,0};
    peer.AddComponent<CharacterControllerComponent>().FollowWithPrimaryCamera = true;
    auto loser = CharacterFollow::Inspect(*world,3);
    Check(loser.State==Status::OtherRequester && loser.Actor==2 && loser.Camera==1 &&
          inspect().State==Status::Eligible && !inspect().SweepTick, "Wrong Edit prediction");
    auto floor = world->CreateEntityWithUUID(11,"Floor");
    floor.GetComponent<TransformComponent>().Translation = {0,-.5f,0};
    floor.AddComponent<StaticCollider3DComponent>().HalfExtents = {10,.5f,10};
    auto wall = world->CreateEntityWithUUID(12,"Wall");
    wall.GetComponent<TransformComponent>().Translation = {0,1.4f,2};
    wall.AddComponent<StaticCollider3DComponent>().HalfExtents = {.6f,.6f,.2f};
    auto cutaway = world->CreateEntityWithUUID(13,"Cutaway");
    cutaway.AddComponent<CameraComponent>().Primary = false;
    world->OnSimulationStart();
    Check(inspect().State==Status::Simulating && !inspect().SweepTick, "Simulation claimed a pose");
    world->OnSimulationStop();
    world->OnRuntimeStart();
    Check(inspect().State==Status::Registered && !inspect().SweepTick, "Premature observation");
    // One fixed tick still presents the previous pose at zero interpolation.
    world->OnUpdateRuntime(1.f/60);
    world->OnUpdateRuntime(1.f/60);
    const auto pose = camera.GetComponent<TransformComponent>().Translation;
    auto live = inspect();
    Check(live.State==Status::Following && live.Actor==2 && live.Camera==1 && live.SweepTick &&
          live.Blocker==12 && pose.z<2 && CharacterFollow::Inspect(*world,3).State==Status::OtherRequester,
          "Wrong live actor, camera, or actual arm obstruction");
    Check(inspect().SweepTick==live.SweepTick && camera.GetComponent<TransformComponent>().Translation==pose,
          "Inspecting follow changed the pose or clock");
    Check(world->SwitchCamera(13) && inspect().Camera==1 && world->GetActiveCameraEntity()==cutaway,
          "Inspecting follow changed the gameplay cut or reported the active shot instead of the arm");
    wall.RemoveComponent<StaticCollider3DComponent>();
    Check(!inspect().SweepTick, "Retired blocker observation survived removal");
    world->OnUpdateRuntime(1.f/60);
    Check(inspect().SweepTick>live.SweepTick && !inspect().Blocker, "Unobstructed sweep missing");
    actor.GetComponent<CharacterControllerComponent>().OrbitFollowCamera = false;
    world->OnUpdateRuntime(1.f/60);
    Check(inspect().State==Status::Following && !inspect().SweepTick && !inspect().Blocker,
          "Follow without orbit incorrectly claimed an obstruction measurement");
    camera.GetComponent<CameraComponent>().Primary = false;
    Check(inspect().State==Status::ChangedPrimary, "Lost primary still reported following");
    camera.RemoveComponent<CameraComponent>();
    Check(inspect().State==Status::RemovedCamera, "Removed camera still reported following");
    actor.RemoveComponent<CharacterControllerComponent>();
    Check(inspect().State==Status::RemovedActor && !world->GetCharacterFollow().Actor,
          "Removed controller retained follow ownership");
    world->OnRuntimeStop();
    Check(!world->GetCharacterFollow().SweepTick,"Stop retained a stale sweep");
    std::cout << "PASS: Script entity identity and controller follow observations\n";
}
}
