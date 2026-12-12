#pragma once
#include "Hazel/Events/KeyEvent.h"
#include "Hazel/Scripting/ScriptEngine.h"

// Exercise the shipped managed scripts, character, follow camera, and landing surfaces.
static int ExhibitionWalkChecks(const std::filesystem::path &output, const std::filesystem::path &descriptor)
{
    using namespace Hazel;
    Log::Init();
    auto spec = Specification(output);
    spec.Resources.Root = FileSystem::GetEnvironmentPath("HAZEL_RESOURCES");
    spec.RendererMode = RendererInitialization::Drawing;
    Application app(spec);
    auto *window = static_cast<GLFWwindow *>(app.GetWindow().GetNativeWindow());
    glfwShowWindow(window);
    glfwFocusWindow(window);
    glfwPollEvents();
    auto project = Project::LoadCandidate(descriptor);
    auto scene = project->LoadScene(project->GetConfig().StartScene);
    ScriptEngine::Init(Project::ResolveAssetPath(project->GetAssetRoot(), project->GetConfig().ScriptModulePath));
    Project::SetActive(project);
    FramebufferSpecification fs;
    fs.Width = 320;
    fs.Height = 180;
    fs.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
                      FramebufferTextureFormat::DEPTH32F};
    auto target = Framebuffer::Create(fs);
    target->ConfigureSceneReconstruction();
    RuntimeSession session;
    session.Resize(fs.Width, fs.Height);
    auto start = [&]() {
        session.Start(project, scene);
        session.SetRenderTarget(target);
        session.SetInput({160, 90}, true);
    };
    std::ofstream footage;
    if (const char* path = std::getenv("HAZEL_EXHIBITION_CAPTURE"))
    {
        footage.open(path, std::ios::binary);
        Check(footage.is_open(), "Cannot open exhibition capture");
    }
    auto step = [&](std::initializer_list<KeyCode> presses) {
        if (!Input::IsFocused())
            glfwFocusWindow(window);
        glfwPollEvents();
        session.SetInput({160, 90}, true);
        Check(Input::IsFocused(), "Native exhibition input window lost focus");
        Check(session.IsGameplayInputEnabled(), "Runtime UI is consuming exhibition gameplay input");
        for (auto key : presses)
        {
            KeyPressedEvent event(key);
            session.SubmitUIEvent(event, {160, 90}, true);
        }
        target->Bind();
        target->Clear({0, 0, 0, 1});
        target->ClearAttachment(1, -1);
        session.Update(1.f / 30);
        target->Unbind();
        auto image = target->Submit();
        Check(bool(image), "Exhibition framebuffer busy");
        auto deadline = Clock::now() + std::chrono::seconds(20);
        while (!image->Completed && Clock::now() < deadline)
            target->Poll();
        Check(image->Completed && image->Error.empty(), "Exhibition readback failed");
        Check(session.GetScene()->RenderError().empty(), "Exhibition renderer error");
        if (footage.is_open())
        {
            Check(image->Color.size() == size_t(fs.Width) * fs.Height, "Missing exhibition color samples");
            footage.write(reinterpret_cast<const char*>(image->Color.data()), image->Color.size() * sizeof(glm::vec4));
            Check(bool(footage), "Cannot write exhibition capture");
        }
    };
    start();
    auto live = session.GetScene();
    auto actor = live->FindEntityByName("Visitor"), camera = live->GetPrimaryCameraEntity();
    const auto origin = glm::vec3(live->GetWorldTransform(actor)[3]);
    for (int i = 0; i < 8; ++i)
        step({});
    for (int i = 0; i < 18; ++i)
        step({Key::W, Key::LeftShift});
    auto pos = glm::vec3(live->GetWorldTransform(actor)[3]);
    std::cout << "Walk start z=" << origin.z << " end z=" << pos.z << std::endl;
    Check(pos.z < origin.z - .75f, "Managed forward input did not move visitor");
    Check(live->GetWorldTransform(camera)[3].z < origin.z + 3.0f, "Follow camera did not track visitor");
    step({Key::Space});
    float peak = pos.y;
    for (int i = 0; i < 40; ++i)
    {
        step({});
        peak = std::max(peak, live->GetWorldTransform(actor)[3].y);
    }
    Scene::CharacterMotion motion;
    Check(live->GetCharacterMotion(actor, motion) && motion.LandTick > motion.JumpTick && peak > pos.y + .2f,
          "Visitor jump and landing failed");
    for (int i = 0; i < 12; ++i)
        step({Key::Right});
    Check(std::abs(camera.GetComponent<TransformComponent>().Rotation.y) > .3f,
          "Follow camera orbit did not respond");
    step({Key::R});
    step({});
    Check(glm::distance(glm::vec3(live->GetWorldTransform(actor)[3]), origin) < .15f, "Visitor restart failed");
    session.Stop();
    // Start a second copy at the motion study to test proximity and interaction.
    const glm::vec3 at(28.8f, 0, 10.2f);
    scene->FindEntityByName("Visitor").GetComponent<TransformComponent>().Translation = at;
    scene->GetPrimaryCameraEntity().GetComponent<TransformComponent>().Translation =
        at + glm::vec3(0, 2.55f, 3.5f);
    start();
    auto rotor = session.GetScene()->FindEntityByName("Brushed metal turntable");
    auto yaw = [&]() { return rotor.GetComponent<TransformComponent>().Rotation.y; };
    auto initial = yaw();
    for (int i = 0; i < 6; ++i)
        step({});
    Check(yaw() > initial + .05f, "Proximity turntable did not start");
    step({Key::E});
    auto paused = yaw();
    step({});
    Check(yaw() == paused, "Turntable did not pause");
    step({Key::E});
    Check(yaw() > paused, "Turntable did not resume");
    session.Stop();
    ScriptEngine::Shutdown();
    std::cout << "PASS managed walk, run, jump/landing, restart, orbit/follow and turntable interaction\n";
    return 0;
}
