// Link this fixture alone with the built libHazel.a. Interpose the platform
// call only in this executable, after the last comparison. Use a fresh cwd.
#include "Hazel/Core/FileDocument.h"
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <stdio.h>
#include <sys/resource.h>
#include <unistd.h>

namespace
{
using namespace Hazel;
namespace fs = std::filesystem;
std::string scenario;
unsigned exchanges = 0;

void Require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(scenario + " " + message);
}

void Write(const fs::path& path, const std::string& bytes)
{
    std::ofstream output(path, std::ios::binary);
    output << bytes;
    output.close();
    Require(bool(output), "external write failed");
}
}

extern "C" int renamex_np(const char* from, const char* to, unsigned int flags)
{
    if (flags != RENAME_SWAP) return renameatx_np(AT_FDCWD, from, AT_FDCWD, to, flags);
    ++exchanges;
    const auto mode = scenario;
    if (mode == "unsupported") { errno = ENOTSUP; return -1; }
    if (mode == "failure") { errno = EIO; return -1; }
    if (mode == "deleted") fs::remove(to);
    if (mode == "link")
    {
        fs::remove(to);
        fs::create_symlink(fs::absolute("other"), to);
    }
    if (mode == "in-place") Write(to, "BBBB");
    if (mode == "rename" || mode == "third" || mode == "ambiguous" || mode == "stop-after")
    {
        const auto stamp = fs::last_write_time(to);
        Write("external", "BBBB");
        fs::last_write_time("external", stamp);
        fs::rename("external", to);
    }
    if (mode == "stop-before") std::_Exit(71);
    const int result = renameatx_np(AT_FDCWD, from, AT_FDCWD, to, flags);
    if (result == 0)
    {
        if (mode == "stop-after") std::_Exit(72);
        if (mode == "ambiguous") { errno = EIO; return -1; }
        if (mode == "third") Write(to, "CCCC");
        if (mode == "vanished") fs::remove(to);
    }
    return result;
}

namespace
{
void Race(const std::string& mode)
{
    scenario = mode;
    exchanges = 0;
    const fs::path target = mode;
    const auto folder = fs::path(mode + ".hazel-recovery"), displaced = folder / "revision";
    Write(target, "DDDD");
    FileDocument file;
    file.Open(target);
    try { file.Save("AAAA"); }
    catch (const PublicationError& error)
    {
        Require(exchanges == 1 && file.Original() == "DDDD" &&
                std::string(error.what()).find(folder.string()) != std::string::npos, "no recovery");
        if (mode == "unsupported" || mode == "failure" || mode == "deleted")
        {
            Require(error.Reason == PublicationFailure::Uncertain && FileDocument::Read(displaced) == "AAAA" &&
                    (mode == "deleted" ? !fs::exists(target) : FileDocument::Read(target) == "DDDD"), "failed swap");
        }
        else if (mode == "vanished")
            Require(error.Reason == PublicationFailure::Superseded && !fs::exists(target) &&
                    FileDocument::Read(displaced) == "DDDD", "failed verification");
        else
        {
            Require(error.Reason == (mode == "ambiguous" ? PublicationFailure::Uncertain : PublicationFailure::Displaced),
                    "wrong result");
            Require(FileDocument::Read(target) == (mode == "third" ? "CCCC" : "AAAA"), "rollback");
            Require(mode == "link" ? fs::is_symlink(displaced) : FileDocument::Read(displaced) == "BBBB",
                    "lost competing content");
        }
        const auto previous = FileDocument::Read(displaced);
        try { file.Save("next"); }
        catch (const PublicationError&)
        {
            Require(exchanges == 1 && FileDocument::Read(displaced) == previous, "retry touched evidence");
            return;
        }
    }
    throw std::runtime_error(mode + " silently succeeded");
}
}

int main(int argc, char** argv)
{
    try
    {
        Require(fs::create_directory("publication"), "use a fresh disposable directory");
        fs::current_path("publication");
        if (argc == 2) { Race(argv[1]); return 1; }
        Write("other", "DDDD");
        for (auto mode : {"rename", "in-place", "third", "link", "ambiguous", "unsupported",
                          "failure", "deleted", "vanished"})
            Race(mode);

        // Limit the writer after opening D. Force a real short write/flush.
        scenario = "quota";
        Write("quota", "DDDD");
        FileDocument file;
        file.Open("quota");
        rlimit limit{};
        Require(getrlimit(RLIMIT_FSIZE, &limit) == 0, "getrlimit");
        limit.rlim_cur = 2;
        std::signal(SIGXFSZ, SIG_IGN);
        Require(setrlimit(RLIMIT_FSIZE, &limit) == 0, "setrlimit");
        bool failed = false;
        try { file.Save("AAAA"); }
        catch (const std::runtime_error&) { failed = true; }
        Require(failed && FileDocument::Read("quota") == "DDDD" && file.Original() == "DDDD" &&
                !fs::exists("quota.hazel-recovery"), "failed stage changed destination or leaked");
        std::cout << "PASS final interval, third writer, symlink, failures, uncertainty and quota\n";
        return 0;
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
