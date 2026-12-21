#pragma once
#include "Hazel/Utils/Toolchain.h"
#include "ConsoleModel.h"
#include "BuildSettings.h"
#include "HazelSDK.h"
#include <atomic>
#include <future>
#include <functional>
namespace Hazel
{
enum class ToolCompletion
{
    None,
    ReloadScripts,
    RefreshImportedAssets,
    PublishTexture,
    ApplyReflectionBake
};
enum class SetupOperation { None, BuildScripts, Export };
enum class ToolRecovery { Retry, InstallTools, InstallPython, AutomaticSDK, AutomaticPython, ChangeDestination };
struct ToolRequest
{
    std::filesystem::path Python, SDK, Project;
    std::vector<std::string> Arguments;
    std::string Label;
    uint64_t Generation = 0;
    ToolCompletion Completion = ToolCompletion::None;
    std::filesystem::path Artifact{};
    std::filesystem::path NativeExecutable{}; // direct structured native argv; no scripting SDK/Python discovery
    std::filesystem::path Cache{};
    bool AutomaticSDK = false;
    SetupOperation Setup = SetupOperation::None;
    std::string PackageName{};
    ReviewAction Review = ReviewAction::None;
    std::filesystem::path StagedModule{};
};
struct ToolOwner
{
    uint64_t Generation = 0;
    std::filesystem::path Project;
};
struct ToolReport
{
    bool Success = false;
    PythonSelection Python;
    std::string Output;
    uint64_t Operation = 0;
    ToolOutcome Outcome = ToolOutcome::Failed;
    int ExitCode = -1;
    ToolRequest Request;
    SDKSelection SDK;
    ToolRecovery Recovery = ToolRecovery::Retry;
    bool PrerequisitesReady = false;
    bool ActivationFailed = false;
    std::string Stage;
    std::shared_ptr<const BuildReview> Review;
};
// Owner polls immutable reports. Workers capture only request/data, never editor closures.
class ProjectTools
{
  public:
    ~ProjectTools();
    void SetConsole(std::shared_ptr<ConsoleModel> console)
    {
        m_Console = std::move(console);
    }
    bool Start(ToolRequest request);
    bool Poll(ToolReport &report, const ToolOwner *owner = nullptr);
    void Shutdown(); // Out-of-band teardown cancels owned children and joins; no follow-up application.
    void Cancel();
    uint64_t Operation() const { return m_State ? m_State->ID : 0; }
    bool CanCancelExport() const;
    void CancelExport();
    bool Cancelling() const;
    bool Busy() const
    {
        return m_Job.valid();
    }
    const ToolRequest &Request() const
    {
        return m_Request;
    }
    static std::filesystem::path ImportTool(); // staged sibling, same canonical product layout
    static ToolReport Execute(const ToolRequest &request,
                              const std::function<void(const std::string &)> &output = {});

  private:
    enum class ExportCancellation { Unavailable, Available, Requested };
    struct JobState
    {
        std::atomic<bool> Cancelled{false};
        std::atomic<ExportCancellation> ExportCancel{ExportCancellation::Unavailable};
        std::shared_ptr<ConsoleModel> Console;
        uint64_t ID = 0;
    };
    static ToolReport Work(const ToolRequest &request, const std::shared_ptr<JobState> &state,
                           const std::function<void(const std::string &)> &output = {});
    // Only the editor may separate process collection from publication. A
    // compilation alone cannot publish a successful activation or its artifact.
    friend class AuthoringPanel;
    bool Collect(ToolReport &report, const ToolOwner *owner);
    void Finish(const ToolReport &report);
    std::shared_ptr<ConsoleModel> m_Console;
    std::shared_ptr<JobState> m_State;
    ToolRequest m_Request;
    std::future<ToolReport> m_Job;
    bool m_ShuttingDown = false;
};
} // namespace Hazel
