#pragma once
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Core/OperationProgress.h"

static void FilePublicationChecks(const std::filesystem::path& root)
{
    using namespace Hazel;
    namespace fs = std::filesystem;
    const auto path = root / "scene.hazel", folder = root / "scene.hazel.hazel-recovery";
    const auto before = "Checking staged document", after = "Verifying published document";
    const std::string draft = "AAAA";
    FileDocument::Admit(FileDocument::MaximumBytes);
    bool rejected = false;
    try { FileDocument::Admit(FileDocument::MaximumBytes + 1); }
    catch (const std::runtime_error&) { rejected = true; }
    Check(rejected, "One byte over the document limit");
    FileDocument file;
    file.Create(path, "DDDD");
    Check(file.Original() == "DDDD" && FileDocument::Read(path) == "DDDD", "Exclusive creation");
    auto publish = [&](const std::string& bytes) {
        FileSystem::WriteFileAtomically(path, [&](auto& out) { out << bytes; });
    };
    auto expect = [&](PublicationFailure failure, auto action) {
        try { action(); }
        catch (const PublicationError& error)
        {
            Check(error.Reason == failure && file.Original() == "DDDD" && draft == "AAAA", "Wrong publication state");
            if (fs::exists(folder))
                Check(std::string(error.what()).find(folder.generic_u8string()) != std::string::npos, "Missing recovery path");
            return;
        }
        throw std::runtime_error("Unsafe publication succeeded");
    };
    expect(PublicationFailure::Conflict, [&] { file.Create(path, draft); });
    publish("BBBB");
    expect(PublicationFailure::Conflict, [&] { file.Save(draft); });
    Check(FileDocument::Read(path) == "BBBB" && !fs::exists(folder), "Already stale");
    publish("DDDD");
    for (int mode : {0, 1, 2})
    {
        const auto time = fs::last_write_time(path);
        OperationProgress::Scope writer([&](const std::string& step, size_t, size_t) {
            if (step != before) return;
            Check(FileDocument::Read(folder / "revision") == draft, "Not staged");
            if (mode) fs::remove(path);
            if (mode != 1)
            {
                publish("BBBB");
                fs::last_write_time(path, time);
            }
        });
        expect(PublicationFailure::Conflict, [&] { file.Save(draft); });
        Check(!fs::exists(folder) && (mode == 1 ? !fs::exists(path) : FileDocument::Read(path) == "BBBB"),
              "Changed, deleted or recreated while staged");
        publish("DDDD");
    }
    {
        fs::remove(path);
        OperationProgress::Scope writer([&](const std::string& step, size_t, size_t) {
            if (step == before) publish("BBBB");
        });
        expect(PublicationFailure::Conflict, [&] { file.Create(path, draft); });
        Check(FileDocument::Read(path) == "BBBB", "Creation race");
        publish("DDDD");
    }
    for (int mode : {0, 1, 2, 3})
    {
        bool fired = false;
        {
            OperationProgress::Scope interrupt([&](const std::string& step, size_t, size_t) {
                if (step != (mode ? after : before)) return;
                fired = true;
                if (mode < 2) throw std::runtime_error("cancelled");
                if (mode == 2) publish("BBBB");
                if (mode == 3) FileSystem::WriteNewFile(folder / "keep", "sentinel");
            });
            if (mode == 0)
            {
                try { file.Save(draft); }
                catch (const std::runtime_error& error) { Check(std::string(error.what()) == "cancelled", "Cancellation"); }
            }
            else expect(mode == 2 ? PublicationFailure::Superseded : PublicationFailure::Uncertain,
                        [&] { file.Save(draft); });
        }
        Check(fired && file.Original() == "DDDD" && fs::exists(folder) == (mode != 0), "Wrong cancellation state");
        Check(FileDocument::Read(path) == (mode == 0 ? "DDDD" : mode == 2 ? "BBBB" : "AAAA"), "Rollback");
        if (mode == 3) Check(FileDocument::Read(folder / "keep") == "sentinel", "Unowned cleanup");
        publish("DDDD");
        if (mode)
        {
            expect(PublicationFailure::Conflict, [&] { file.Save(draft); });
            fs::rename(folder, root / ("review-" + std::to_string(mode)));
        }
    }
    file.PreserveOriginal();
    file.Save(draft, root / "originals");
    const auto backup = file.Backup();
    file.Save("CCCC", root / "originals");
    Check(!fs::exists(folder) && file.Backup() == backup && FileDocument::Read(backup) == "DDDD" &&
          file.Original() == "CCCC" && FileDocument::Read(path) == "CCCC", "Save, retry, cleanup and original");
    std::cout << "PASS checked publication, conflict, cancellation, cleanup and retry\n";
}
