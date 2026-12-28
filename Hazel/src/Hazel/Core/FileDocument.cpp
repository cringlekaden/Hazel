#include "hzpch.h"
#include "FileDocument.h"
#include "FileSystem.h"
#include "UUID.h"
#include "OperationProgress.h"
#include <array>
#include <fstream>
#include <chrono>

namespace Hazel
{
void FileDocument::Admit(size_t bytes, size_t limit)
{
    if (bytes > limit)
        throw std::runtime_error("Encoded document needs " + std::to_string(bytes) +
                                 " bytes. The reader allows " + std::to_string(limit) +
                                 " bytes. Shorten paths or text, or split the document and retry.");
}

std::string FileDocument::Read(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) throw std::runtime_error("Missing/unreadable document: " + path.generic_u8string());
    const auto size=input.tellg();
    if (size < 0 || size > static_cast<std::streamoff>(MaximumBytes)) throw std::runtime_error("Document exceeds the 64 MiB supported limit");
    std::string bytes(static_cast<size_t>(size), '\0');
    input.seekg(0);
    if (!bytes.empty() && !input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
        throw std::runtime_error("Cannot read complete document: " + path.generic_u8string());
    return bytes;
}
void FileDocument::Open(const std::filesystem::path& path, bool preserveOriginal)
{
    auto bytes=Read(path);
    m_Path=std::filesystem::absolute(path).lexically_normal();
    m_Bytes=std::move(bytes);m_Backup.clear();m_PreserveOriginal=preserveOriginal;
}
namespace
{
namespace fs = std::filesystem;

// Compare exact bytes without allocating a second document-sized buffer.
// A symlink, unexpected object or unverifiable read never authorizes deletion.
bool Matches(const fs::path& path, const std::string& expected)
{
    std::error_code error;
    if (!fs::is_regular_file(fs::symlink_status(path, error)) || fs::file_size(path, error) != expected.size())
        return false;
    std::ifstream input(path, std::ios::binary);
    std::array<char, 64 * 1024> buffer;
    for (size_t offset = 0; offset < expected.size();)
    {
        const auto count = std::min(buffer.size(), expected.size() - offset);
        if (!input.read(buffer.data(), static_cast<std::streamsize>(count)) ||
            expected.compare(offset, count, buffer.data(), count) != 0)
            return false;
        offset += count;
    }
    return input && input.peek() == std::char_traits<char>::eof() && !input.bad();
}

void CheckExpected(const fs::path& path, const std::string& expected)
{
    if (!Matches(path, expected))
        throw PublicationError(PublicationFailure::Conflict, "Document changed on disk: " + path.generic_u8string() +
                               ". Missing, different or unreadable. Review the destination before retrying.");
}

void Publish(const fs::path& path, const std::string& contents, const std::string* expected,
             const std::function<void()>& checkDependencies = {})
{
    auto folder = path;
    folder += ".hazel-recovery";
    const auto staged = folder / "revision";
    const auto recovery = " Check " + path.generic_u8string() + " and " + folder.generic_u8string() +
        ". Wait for writers to finish and copy both before retrying.";
    if (!fs::create_directory(folder))
        throw PublicationError(PublicationFailure::Conflict, "Save already in progress or recovery pending." + recovery);

    bool written = false;
    try
    {
        FileSystem::WriteNewFile(staged, contents);
        written = true;
        OperationProgress::Report("Checking staged document");
        if (checkDependencies) checkDependencies();
        if (expected)
            CheckExpected(path, *expected);
        else if (fs::exists(fs::symlink_status(path)))
            throw PublicationError(PublicationFailure::Conflict, "A file appeared at " + path.generic_u8string() +
                                   ". Choose another name.");
    }
    catch (...)
    {
        std::error_code error;
        if (written) fs::remove(staged, error);
        if (!fs::remove(folder, error))
            throw PublicationError(PublicationFailure::Uncertain, "Could not clean up an incomplete save." + recovery);
        throw;
    }

    // From here on the staged name can contain someone else's file, even
    // when an operation throws. Never hand it back to temporary cleanup.
    try
    {
        fs::path previous;
        if (expected)
            previous = FileSystem::ReplaceKeepingPrevious(staged, path);
        else
            FileSystem::PublishFileNew(staged, path);
        OperationProgress::Report("Verifying published document");
        if (expected && !Matches(previous, *expected))
            throw PublicationError(PublicationFailure::Displaced,
                "Document changed on disk: " + path.generic_u8string() +
                ". Published, but the displaced file needs review. Keep both versions. Recovery file: " +
                previous.generic_u8string());
        if (!Matches(path, contents))
            throw PublicationError(PublicationFailure::Superseded,
                "Published, but the destination changed or could not be verified." + recovery);
        if (expected && !fs::remove(previous))
            throw std::runtime_error("Missing recovery file after verification");
        if (!fs::remove(folder))
            throw std::runtime_error("Missing recovery directory after verification");
    }
    catch (const PublicationError&) { throw; }
    catch (const std::exception& error)
    {
        throw PublicationError(PublicationFailure::Uncertain,
            "Publication or cleanup could not be confirmed. " + std::string(error.what()) + "." + recovery);
    }
    catch (...)
    {
        throw PublicationError(PublicationFailure::Uncertain, "Publication was interrupted." + recovery);
    }
}
}

void FileDocument::ReplaceBinary(const std::filesystem::path& path, const std::string& expected,
                                 const std::string& contents, const std::function<void()>& checkDependencies)
{
    CheckExpected(path, expected);
    Publish(path, contents, &expected, checkDependencies);
}

void FileDocument::Check() const
{
    CheckExpected(m_Path, m_Bytes);
}

void FileDocument::Create(const std::filesystem::path& path, std::string contents)
{
    Admit(contents.size());
    auto target = std::filesystem::absolute(path).lexically_normal();
    Publish(target, contents, nullptr);
    m_Path = std::move(target);
    m_Bytes = std::move(contents);
    m_Backup.clear();
    m_PreserveOriginal = false;
}

void FileDocument::Save(const std::string& contents, const std::filesystem::path& recoveryRoot)
{
    Check();
    Admit(contents.size());
    if (m_PreserveOriginal && m_Backup.empty())
    {
        if (recoveryRoot.empty()) throw std::runtime_error("Recovery location required before replacing original data");
        std::filesystem::create_directories(recoveryRoot);
        // Bounded history: 20 originals / 128 MiB. Originals are never source files.
        std::vector<std::filesystem::directory_entry> copies;
        uintmax_t bytes=0;
        for (const auto& entry : std::filesystem::directory_iterator(recoveryRoot))
            if (entry.is_regular_file() && entry.path().extension()==".original")
            { copies.push_back(entry); bytes+=entry.file_size(); }
        std::sort(copies.begin(),copies.end(),[](const auto& a,const auto& b){return a.last_write_time()<b.last_write_time();});
        auto count=copies.size();
        for (const auto& entry : copies)
        {
            if (count<20 && bytes+m_Bytes.size()<=128*1024*1024) break;
            bytes-=entry.file_size();std::filesystem::remove(entry.path());
            auto metadata=entry.path();metadata+=".path";std::filesystem::remove(metadata);
            --count;
        }
        auto backup=recoveryRoot/(std::to_string(static_cast<uint64_t>(UUID()))+".original");
        FileSystem::WriteFileAtomically(backup,[&](auto& out){out<<m_Bytes;},WriteMode::CreateNew);
        uint64_t fingerprint=14695981039346656037ull;
        for(unsigned char byte:m_Bytes){fingerprint^=byte;fingerprint*=1099511628211ull;}
        auto metadata=backup;metadata+=".path";
        FileSystem::WriteFileAtomically(metadata,[&](auto& out){out<<m_Path.generic_u8string()<<"\nBytes: "<<m_Bytes.size()<<"\nSaved at: "
            <<std::chrono::system_clock::to_time_t(std::chrono::system_clock::now())<<"\nFNV-1a-64: "<<std::hex<<fingerprint;},WriteMode::CreateNew);
        m_Backup=std::move(backup);
    }
    m_Bytes.reserve(contents.size()); // Complete any allocation before committing.
    Publish(m_Path, contents, &m_Bytes);
    m_Bytes = contents;
    m_PreserveOriginal = false;
}
}
