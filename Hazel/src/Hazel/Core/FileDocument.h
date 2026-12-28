#pragma once
#include <filesystem>
#include <functional>
#include <string>
#include <stdexcept>
namespace Hazel
{
// Only a normal return advances the accepted bytes. An error after installation
// leaves the caller's previous comparison state intact, even if disk now differs.
enum class PublicationFailure { Conflict, Displaced, Superseded, Uncertain };
class PublicationError : public std::runtime_error
{
public:
    PublicationError(PublicationFailure reason, const std::string& message)
        : std::runtime_error(message), Reason(reason) {}
    PublicationFailure Reason;
};

// CPU file ownership: accepted bytes, conflict checks, original recovery copy.
// A staged Open owns a candidate instance; failed Open never replaces the owner.
class FileDocument
{
public:
    void Open(const std::filesystem::path& path, bool preserveOriginal = false);
    void Check() const;
    // Binary owners enforce their own reader limits. Check dependencies once
    // staging has finished, before the final destination comparison and exchange.
    static void ReplaceBinary(const std::filesystem::path& path, const std::string& expected,
                              const std::string& contents, const std::function<void()>& checkDependencies);
    void Create(const std::filesystem::path& path, std::string contents);
    void Save(const std::string& contents, const std::filesystem::path& recoveryRoot = {});
    const std::string& Original() const { return m_Bytes; }
    const std::filesystem::path& Path() const { return m_Path; }
    const std::filesystem::path& Backup() const { return m_Backup; }
    bool NeedsBackup() const { return m_PreserveOriginal; }
    void PreserveOriginal() { m_PreserveOriginal=true; }
    static constexpr size_t MaximumBytes = 64 * 1024 * 1024;
    // Check the final buffer, including format headers, quoting and trailing bytes.
    static void Admit(size_t bytes, size_t limit = MaximumBytes);
    static std::string Read(const std::filesystem::path& path);
private:
    std::filesystem::path m_Path, m_Backup;
    std::string m_Bytes;
    bool m_PreserveOriginal = false;
};
}
