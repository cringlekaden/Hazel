#include "LoadingUI.h"
#include "EditorBrand.h"
#include "Hazel/Core/Application.h"
#include "Hazel/Core/Log.h"
#include "Hazel/Core/OperationProgress.h"
#include <imgui.h>
namespace Hazel {
bool LoadingUI::Run(const std::string &operation,
                    const std::function<bool()> &work, bool cancellable) {
  if (m_Running)
    return work();
  // Direct service/test callers inside a frame retain their synchronous
  // contract. User document actions are dispatched by Guard after that frame.
  if (Application::Get().IsRenderingUI())
    return work();
  m_Running = true;
  m_Cancellable = cancellable;
  m_Cancelled = false;
  struct Reset {
    bool &Running, &Cancellable;
    ~Reset() { Running = Cancellable = false; }
  } reset{m_Running, m_Cancellable};
  m_Operation = operation;
  m_Stage.clear();
  m_Frames = 0;
  m_Start = m_StageStart = std::chrono::steady_clock::now();
  m_Presented = {};
  OperationProgress::Scope progress(
      [this](const auto &stage, size_t done, size_t total) {
        Report(stage, done, total);
      });
  auto finish = [&](bool success) {
    m_Cancellable = false;
    Report(m_Cancelled ? "Opening cancelled" : success ? "Ready" : "Operation failed — see Console", 1, 1);
    Log::GetCoreLogger()->log(spdlog::source_loc{"LoadingTime", 0, ""}, spdlog::level::info,
                   "Authoring load '{}' finished in {:.3f}s; {} progress frames",
                 operation,
                 std::chrono::duration<double>(
                     std::chrono::steady_clock::now() - m_Start)
                     .count(),
                 m_Frames);
    if (m_Cancelled) HZ_CORE_INFO("Opening cancelled before workspace commit");
  };
  Report("Preparing workspace", 0, 0);
  const bool result = !m_Cancelled && work();
  finish(result);
  return result;
}
void LoadingUI::Report(const std::string &stage, size_t done, size_t total) {
  const auto now = std::chrono::steady_clock::now();
  bool changed = stage != m_Stage;
  if (changed) {
    if (!m_Stage.empty())
      Log::GetCoreLogger()->log(spdlog::source_loc{"LoadingTime", 0, ""}, spdlog::level::info,
                   "Authoring phase '{}' {:.3f}s", m_Stage,
                   std::chrono::duration<double>(now - m_StageStart).count());
    m_StageStart = now;
    m_Stage = stage;
  }
  m_Done = done;
  m_Total = total;
  if (!changed && now - m_Presented < std::chrono::milliseconds(33))
    return;
  m_Presented = now;
  ++m_Frames;
  Application::Get().PresentProgress([&] {
    auto *viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(16.f/255, 25.f/255, 28.f/255, 1));
    ImGui::Begin("Loading workspace", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings);
    const float width = std::min(660.f, viewport->Size.x*.82f);
    const float left = (viewport->Size.x-width)*.5f;
    ImGui::SetCursorPos({left, std::max(0.f, (viewport->Size.y-width*262/1200)*.5f)});
    EditorBrand::Image(m_Banner, "Brand/hero.png", width);
    ImGui::SetCursorPosX(left + width*.072f);
    ImGui::BeginGroup();
    ImGui::TextColored({.216f,.902f,.635f,1}, "%s", m_Stage.c_str());
    ImGui::TextDisabled("%s", m_Operation.c_str());
    if (m_Total && m_Total > 1) {
      ImGui::PushStyleColor(ImGuiCol_PlotHistogram, {.216f,.902f,.635f,1});
      ImGui::ProgressBar(float(m_Done)/float(m_Total), {width*.85f, 3}, "");
      ImGui::PopStyleColor();
    }
    if (m_Cancellable) {
      if (m_Cancelled)
        ImGui::TextUnformatted("Finishing the current step before cancelling…");
      else if (ImGui::Button("Cancel opening"))
        Cancel();
    }
    ImGui::EndGroup();
    ImGui::PopStyleColor();
    ImGui::End();
  });
}
} // namespace Hazel
