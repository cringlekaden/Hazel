#include "Hazel/Assets/Environment.h"
#include "ProjectTools.h"
#include "HazelSDK.h"
#include "Hazel/Utils/Process.h"
#include "Hazel/Core/BuildIdentity.h"
#include "Hazel/Core/FileSystem.h"
#include <random>
#include <algorithm>
#include <iomanip>
#include <sstream>
namespace Hazel
{
namespace
{
std::atomic<uint64_t> NextOperation{1};
spdlog::level::level_enum Severity(const std::string &text)
{
    // stderr is a source, not a severity. Recognize common compiler diagnostics only.
    if (text.find("error:") != std::string::npos || text.find("error C") != std::string::npos ||
        text.find("fatal error") != std::string::npos || text.find("error MSB") != std::string::npos ||
        text.rfind("ERROR:", 0) == 0)
        return spdlog::level::err;
    if (text.find("warning:") != std::string::npos || text.find("warning C") != std::string::npos)
        return spdlog::level::warn;
    return spdlog::level::info;
}
std::filesystem::path Artifact(const ToolRequest &request)
{
    if (!request.Artifact.empty())
        return request.Artifact;
    for (size_t index = 0; index + 1 < request.Arguments.size(); ++index)
        if (request.Arguments[index] == "--output")
            return std::filesystem::u8path(request.Arguments[index + 1]);
    return {};
}
struct ExportStage
{
    std::filesystem::path Path;
    ~ExportStage()
    {
        if (!Path.empty())
        {
            std::error_code error;
            std::filesystem::remove_all(Path, error);
        }
    }
};
bool Occupied(const std::filesystem::path &path)
{
    return std::filesystem::exists(std::filesystem::symlink_status(path));
}

} // namespace
ProjectTools::~ProjectTools()
{
    Shutdown();
}
bool ProjectTools::Start(ToolRequest request)
{
    if (Busy() || m_ShuttingDown)
        return false;
    m_Request = std::move(request);
    m_State = std::make_shared<JobState>();
    m_State->Console = m_Console;
    m_State->ID = NextOperation++;
    if (m_Console)
    {
        ConsoleOperation op;
        op.ID = m_State->ID;
        op.Generation = m_Request.Generation;
        op.Label = m_Request.Label;
        op.Project = m_Request.Project.generic_u8string();
        op.SDK = m_Request.SDK.generic_u8string();
        op.Python = m_Request.Python.generic_u8string();
        std::ostringstream arguments;
        for (const auto &arg : m_Request.Arguments)
            arguments << std::quoted(arg) << ' ';
        op.Command = arguments.str(); // Display argv boundaries; execution never parses this string.
        op.Stage = m_Request.NativeExecutable.empty() ? "Locating authoring tools" : "Locating native asset producer";
        op.Start = std::chrono::system_clock::now();
        op.ClockStart = std::chrono::steady_clock::now();
        m_Console->Begin(std::move(op));
    }
    try
    {
        m_Job = std::async(std::launch::async,
                           [request = m_Request, state = m_State] { return Work(request, state); });
    }
    catch (const std::exception &error)
    {
        if (m_Console)
            m_Console->Finish(m_State->ID, ToolOutcome::Failed, -1, error.what());
        return false;
    }
    return true;
}
void ProjectTools::Cancel()
{
    if (m_State)
        m_State->Cancelled = true;
}
bool ProjectTools::CanCancelExport() const
{
    return m_State && m_State->ExportCancel == ExportCancellation::Available;
}
void ProjectTools::CancelExport()
{
    if (m_State)
    {
        auto available = ExportCancellation::Available;
        m_State->ExportCancel.compare_exchange_strong(available, ExportCancellation::Requested);
    }
}
bool ProjectTools::Cancelling() const
{
    return m_State && (m_State->Cancelled || m_State->ExportCancel == ExportCancellation::Requested);
}
void ProjectTools::Finish(ToolReport &report)
{
    if (!m_Console)
        return;
    m_Console->Finish(report.Operation, report.Outcome, report.ExitCode, report.Output,
                      report.Success ? Artifact(report.Request).generic_u8string() : std::string{});
    m_Console->Append(ConsoleSource::Tool,
                      report.Success                              ? spdlog::level::info
                      : report.Outcome == ToolOutcome::Superseded ? spdlog::level::warn
                                                                  : spdlog::level::err,
                      report.Request.Label + " process: " + ConsoleModel::OutcomeName(report.Outcome),
                      report.Operation);
}
bool ProjectTools::Poll(ToolReport &report, const ToolOwner *owner)
{
    if (!m_Job.valid() || m_Job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return false;
    report = m_Job.get();
    const bool projectBound =
        !report.Request.Arguments.empty() &&
        (!report.Request.NativeExecutable.empty() || report.Request.Arguments[0] == "script-build" || report.Request.Arguments[0] == "editor-export" ||
         report.Request.Arguments[0] == "new-project" || report.Request.Arguments[0] == "authoring-preflight");
    if (owner && projectBound &&
        (owner->Generation != report.Request.Generation || owner->Project != report.Request.Project))
    {
        report.Success = false;
        report.Outcome = ToolOutcome::Superseded;
        report.Output += "\nThe project/session changed. No editor follow-up was applied; inspect the "
                         "original project snapshot.";
    }
    Finish(report);
    return true;
}
void ProjectTools::Shutdown()
{
    m_ShuttingDown = true;
    if (!m_Job.valid())
        return;
    Cancel();
    auto report = m_Job.get();
    // Teardown consumes completion data without executing any editor actions.
    Finish(report);
    m_State.reset();
}
std::filesystem::path ProjectTools::ImportTool(){return FileSystem::GetExecutablePath().parent_path()/("HazelProject"+BuildIdentity::Current().ExecutableSuffix);}
ToolReport ProjectTools::Execute(const ToolRequest &request,
                                 const std::function<void(const std::string &)> &output)
{
    auto state = std::make_shared<JobState>();
    return Work(request, state, output);
}
ToolReport ProjectTools::Work(const ToolRequest &request, const std::shared_ptr<JobState> &state,
                              const std::function<void(const std::string &)> &output)
{
    ToolReport report;
    report.Request = request;
    report.Operation = state->ID;
    const auto publish = [&](ConsoleSource source, spdlog::level::level_enum level, const std::string &text) {
        if (state->Console)
            state->Console->Append(source, level, text, state->ID);
    };
    const auto stage = [&](const std::string &text) {
        report.Stage = text;
        if (state->Console)
            state->Console->Stage(state->ID, text);
    };
    const auto cancelled = [&] { return state->Cancelled || state->ExportCancel == ExportCancellation::Requested; };
    std::string pending[2];
    const auto line = [&](int stream, std::string text) {
        if (!text.empty() && text.back() == '\r')
            text.pop_back();
        if (text.empty())
            return;
        if (text.rfind("[import] ",0)==0) stage(text.substr(9,480));
        if (text.rfind("[prepare] ",0)==0) stage(text.substr(10,480));
        if (text.rfind("[authoring] ", 0) == 0) stage(text.substr(12, 480));
        if (text == "[authoring-ready]") report.PrerequisitesReady = true;
        if (text == "[authoring-failure] tools")
            report.Recovery = request.AutomaticSDK ? ToolRecovery::InstallTools : ToolRecovery::AutomaticSDK;
        if (request.Setup == SetupOperation::None && text.rfind("+ ", 0) == 0)
            stage("Command: " +
                  text.substr(2, 480)); // Real canonical CLI child command, never guessed percentages.
        publish(stream ? ConsoleSource::Stderr : ConsoleSource::Stdout,
                stream && text.rfind("Hazel: ", 0) == 0 ? spdlog::level::err : Severity(text), text);
    };
    const auto chunks = [&](ProcessStream stream, const std::string &chunk) {
        if (output)
            output(chunk);
        auto &buffer = pending[static_cast<int>(stream)];
        buffer += chunk;
        size_t newline;
        while ((newline = buffer.find('\n')) != std::string::npos)
        {
            line(static_cast<int>(stream), buffer.substr(0, newline));
            buffer.erase(0, newline + 1);
        }
        // Bound an unterminated line, preserving UTF-8 boundaries across chunks.
        if (buffer.size() > 64 * 1024)
        {
            size_t cut = 64 * 1024;
            while (cut && (static_cast<unsigned char>(buffer[cut]) & 0xc0) == 0x80)
                --cut;
            line(static_cast<int>(stream), buffer.substr(0, cut) + " [continued long line]");
            buffer.erase(0, cut);
        }
    };
    try
    {
        if (cancelled())
        {
            report.Outcome = ToolOutcome::Cancelled;
            report.Output = "Cancelled before launch";
            return report;
        }
        if(!request.NativeExecutable.empty()) {
            stage("Validating native asset producer");
            if(!request.NativeExecutable.is_absolute()||!std::filesystem::is_regular_file(request.NativeExecutable))throw std::runtime_error("Native asset producer is missing beside Hazelnut; rebuild/stage matching editor tools");
            const bool environment=!request.Arguments.empty()&&request.Arguments[0]=="prepare-environment";
            auto contract=Process::Run(request.NativeExecutable,{environment?"--environment-contract":"--import-contract"},request.NativeExecutable.parent_path(),std::chrono::seconds(10));
            while(!contract.Output.empty()&&(contract.Output.back()=='\n'||contract.Output.back()=='\r'))contract.Output.pop_back();
            if(contract.ExitCode!=0||contract.Output!=(environment?std::string("HAZEL_ENVIRONMENT_PREPARE_CONTRACT=")+std::to_string(EnvironmentProducerContract):std::string("HAZEL_ASSET_IMPORT_CONTRACT=1")))throw std::runtime_error("Incompatible native asset producer; rebuild/stage matching editor tools");
            if(request.Arguments.empty())throw std::runtime_error("Native asset operation requires arguments");
            stage("Running "+request.Arguments.front());auto result=Process::RunStreams(request.NativeExecutable,request.Arguments,request.NativeExecutable.parent_path(),std::chrono::minutes(10),{chunks,cancelled});
            for(int stream=0;stream<2;++stream)if(!pending[stream].empty())line(stream,std::move(pending[stream]));
            report.ExitCode=result.ExitCode;report.Success=result.ExitCode==0&&!result.TimedOut&&!result.Cancelled;
            report.Outcome=result.Cancelled?ToolOutcome::Cancelled:result.TimedOut?ToolOutcome::TimedOut:report.Success?ToolOutcome::Succeeded:ToolOutcome::Failed;report.Output=result.Output;
            if(result.Cancelled)report.Output+="\nAsset process cancelled; accepted generations retained. Owned temporary stages are cleaned on retry.";
            if(result.TimedOut)report.Output+="\nAsset preparation/import exceeded its 10 minute bound; owned process terminated and accepted generation retained.";
            return report;
        }
        ExportStage exportStage;
        if (request.Setup == SetupOperation::Export)
        {
            stage("Checking package destination");
            const auto folder = request.Artifact.parent_path();
            if (!folder.is_absolute() || request.Artifact.filename().empty())
                throw std::runtime_error("Choose an absolute package destination.");
            if (Occupied(request.Artifact))
            {
                report.Recovery = ToolRecovery::ChangeDestination;
                throw std::runtime_error("A file or folder already exists at " + request.Artifact.generic_u8string());
            }
        }
        stage("Finding matching build tools");
        auto configuration = BuildIdentity::Current().ToolConfiguration();
        for (size_t i = 0; i + 1 < request.Arguments.size(); ++i)
            if (request.Arguments[i] == "--config") configuration = request.Arguments[i + 1];
        const auto sdk = request.AutomaticSDK
            ? HazelSDK::Discover()
            : HazelSDK::Validate(request.SDK, "Explicit override", configuration);
        report.SDK = sdk;
        publish(ConsoleSource::Tool, spdlog::level::info, sdk.Source + ": " + sdk.Diagnostic);
        if (!sdk && !request.Arguments.empty())
        {
            report.Recovery = request.AutomaticSDK ? ToolRecovery::InstallTools : ToolRecovery::AutomaticSDK;
            throw std::runtime_error(std::string("Tools ") + sdk.Status() + ": " + sdk.Diagnostic);
        }
        if (request.Setup == SetupOperation::Export && sdk.Installed)
            state->ExportCancel = ExportCancellation::Available;
        stage("Checking the interpreter");
        report.Python = Toolchain::DiscoverPython(
            request.Python, sdk.Root.is_absolute() ? sdk.Root : std::filesystem::path{});
        if (state->Console)
            state->Console->SetPython(state->ID, report.Python.Executable.generic_u8string(),
                                      report.Python.Source);
        report.Output = "Python: " + report.Python.Executable.generic_u8string() + " (" +
                        report.Python.Source + ", " + report.Python.Version + ")\n";
        publish(ConsoleSource::Tool, spdlog::level::info, report.Output);
        if (cancelled())
        {
            report.Outcome = ToolOutcome::Cancelled;
            report.Output += "Cancelled before tool launch";
            return report;
        }
        if (!report.Python)
        {
            report.Recovery = request.Python.empty() ? ToolRecovery::InstallPython : ToolRecovery::AutomaticPython;
            report.Output += report.Python.Error;
            publish(ConsoleSource::Tool, spdlog::level::err, report.Output);
            return report;
        }
        if (request.Arguments.empty())
        {
            report.Success = true;
            report.Outcome = ToolOutcome::Succeeded;
            report.ExitCode = 0;
            return report;
        }
        std::vector<std::string> args{"-X","utf8","-B","-u", (sdk.Root / "scripts/hazel.py").generic_u8string()};
        if (sdk.Installed)
        {
            args.push_back("--authoring-cache");
            args.push_back(request.Cache.generic_u8string());
        }
        args.insert(args.end(), request.Arguments.begin(), request.Arguments.end());
        if (request.Setup == SetupOperation::Export)
        {
            stage("Preparing the package destination");
            const auto folder = request.Artifact.parent_path();
            std::filesystem::create_directories(folder);
            std::random_device random;
            const auto temporary = folder / (".hazel-export-" + std::to_string(random()) + "-" + std::to_string(random()));
            if (!std::filesystem::create_directory(temporary))
                throw std::runtime_error("Couldn't reserve a private export directory.");
            exportStage.Path = temporary;
            for (size_t i = 0; i + 1 < args.size(); ++i)
                if (args[i] == "--output")
                    args[i + 1] = temporary.generic_u8string();
        }
        stage(request.Setup == SetupOperation::BuildScripts ? "Starting script build" :
              request.Setup == SetupOperation::Export ? "Starting export" : "Running " + request.Arguments.front());
        const auto result = Process::RunStreams(report.Python.Executable, args, sdk.Root,
                                                std::chrono::minutes(60), {chunks, cancelled});
        for (int stream = 0; stream < 2; ++stream)
            if (!pending[stream].empty())
                line(stream, std::move(pending[stream]));
        report.ExitCode = result.ExitCode;
        const auto exportCancel = state->ExportCancel.exchange(ExportCancellation::Unavailable);
        const bool exportCancelled = request.Setup == SetupOperation::Export &&
                                     (exportCancel == ExportCancellation::Requested || state->Cancelled);
        report.Success = result.ExitCode == 0 && !result.TimedOut && !result.Cancelled && !exportCancelled;
        report.Outcome = result.Cancelled || exportCancelled ? ToolOutcome::Cancelled
                         : result.TimedOut ? ToolOutcome::TimedOut
                         : report.Success  ? ToolOutcome::Succeeded
                                           : ToolOutcome::Failed;
        report.Output += result.Output;
        if (result.DroppedBytes)
            report.Output += "\n[Process report dropped " + std::to_string(result.DroppedBytes) +
                             " earlier bytes; Console retention is separately bounded.]";
        if (result.TimedOut)
            report.Output += "\nTool exceeded its 60 minute limit; owned process tree terminated.";
        if (report.Outcome == ToolOutcome::Cancelled)
            report.Output += "\nCancelled. The owned export stage was discarded if one was created.";
        if (report.Success && request.Setup == SetupOperation::Export)
        {
            report.Success = false;
            report.Outcome = ToolOutcome::Failed;
            stage("Publishing the game archive");
            const auto archive = exportStage.Path / request.Artifact.filename();
            if (!std::filesystem::is_regular_file(archive) || std::filesystem::file_size(archive) == 0)
                throw std::runtime_error("Packager did not produce the expected archive: " + archive.generic_u8string());
            try
            {
                FileSystem::PublishFileNew(archive, request.Artifact);
            }
            catch (...)
            {
                if (Occupied(request.Artifact)) report.Recovery = ToolRecovery::ChangeDestination;
                throw;
            }
            report.Success = true;
            report.Outcome = ToolOutcome::Succeeded;
            report.Output += "\nPublished " + request.Artifact.generic_u8string();
        }
        if (!report.Success)
            publish(ConsoleSource::Tool, spdlog::level::err,
                    request.Label + ": " + ConsoleModel::OutcomeName(report.Outcome) + " (exit " +
                        std::to_string(report.ExitCode) + ")");
    }
    catch (const std::exception &error)
    {
        report.Output += error.what();
        publish(ConsoleSource::Tool, spdlog::level::err, error.what());
    }
    return report;
}
} // namespace Hazel
