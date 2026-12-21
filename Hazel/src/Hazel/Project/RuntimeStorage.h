#pragma once
#include "Hazel/Core/FileLease.h"
#include <filesystem>
#include <map>
#include <string>
#include <utility>

namespace Hazel {
// One runtime session owns its overlay. Editor Play never touches player data.
class RuntimeStorage {
public:
    static constexpr size_t MaximumPayload = 65536;
    static bool ValidName(const std::string& name);
    void Configure(std::filesystem::path root, std::string owner, bool persistent);
    void Clear();
    std::string Read(const std::string& slot) const; // Empty means no save. Invalid/corrupt data throws.
    void Write(const std::string& slot, const std::string& payload);
    bool IsPersistent() const { return m_Persistent; }
private:
    friend class RuntimeSession;
    friend struct RuntimeStorageProbe;
    struct Record {
        std::string Value, Identity, Digest;
        bool Observed = false, Blocked = false;
    };
    std::string ReadBindings();
    void BlockBindings();
    void WriteBindings(const std::string& payload);
    std::string Load(const std::string& key) const;
    void Store(const std::string& key, const std::string& payload);
    Record Inspect(const std::string& key, bool writing) const;
    void CheckOwners(const std::filesystem::path& target) const;
    // Avoid reparsing unchanged siblings. Never use this cache to authorize the target.
    using SiblingStamp = std::pair<std::filesystem::file_time_type, std::string>;
    mutable std::map<std::filesystem::path, SiblingStamp> m_Siblings;
    void CheckSlot(const std::string& slot) const;
    std::unique_ptr<FileLease> m_Lease;
    std::string m_LockID;
    std::filesystem::path m_Root;
    std::string m_Owner;
    bool m_Persistent = false;
    mutable std::map<std::string, Record> m_Records;
};
}
