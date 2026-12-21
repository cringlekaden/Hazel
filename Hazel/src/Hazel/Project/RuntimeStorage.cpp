#include "hzpch.h"
#include "RuntimeStorage.h"
#include "SaveNames.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Core/DocumentSchema.h"
#include "Hazel/Utils/UTF8.h"
#include "Hazel/Assets/AssetData.h"
#ifndef HZ_PLATFORM_WINDOWS
#include <sys/stat.h>
#endif
#include <yaml-cpp/yaml.h>

namespace Hazel {
#ifdef HZ_SAVE_TEST_HOOKS
// Defined only in the dedicated storage regression executable.
extern void SavePublicationProbe(const std::filesystem::path&, bool published);
#endif
bool RuntimeStorage::ValidName(const std::string& name) {
    auto stem=name.substr(0,name.find('.'));
    std::transform(stem.begin(),stem.end(),stem.begin(),[](unsigned char c){return char(std::toupper(c));});
    if(stem=="CON" || stem=="PRN" || stem=="AUX" || stem=="NUL" || (stem.size()==4 && (stem.substr(0,3)=="COM" || stem.substr(0,3)=="LPT") && stem[3]>='1' && stem[3]<='9'))return false;
    return !name.empty() && name.back()!='.'  && name.size()<=96 && name!="." && name!=".." &&
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.")==std::string::npos;
}

namespace {
namespace fs = std::filesystem;
constexpr auto Bindings = "@ui-bindings"; // Invalid public key and no slot- prefix on disk.
constexpr auto Legacy = "engine-ui-bindings";
constexpr auto Writers = "@hazel-writers";

using SaveNames::Entries;
using SaveNames::Fold;

// Classify before opening. Absence is the only non-error alternative to the requested type.
std::string Identity(const fs::path& path, bool directory = false) {
    const auto status = fs::symlink_status(path);
    if (status.type() == fs::file_type::not_found) return {};
    if (directory ? !fs::is_directory(status) : !fs::is_regular_file(status) || fs::hard_link_count(path) != 1)
        throw std::runtime_error("Unsafe save path. Preserve the original and check links: " + path.generic_u8string());
#ifdef HZ_PLATFORM_WINDOWS
    BY_HANDLE_FILE_INFORMATION info{};
    auto handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE |
        FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot identify save entry");
    const bool ok = GetFileInformationByHandle(handle, &info);
    CloseHandle(handle);
    if (!ok || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("Cannot use a redirected save entry");
    return std::to_string(info.dwVolumeSerialNumber) + "/" + std::to_string(info.nFileIndexHigh) +
           "/" + std::to_string(info.nFileIndexLow);
#else
    struct stat info{};
    if (::lstat(path.c_str(), &info)) throw std::system_error(errno, std::generic_category(), "Identify save");
    return std::to_string(info.st_dev) + "/" + std::to_string(info.st_ino);
#endif
}

std::string Entry(const fs::path& path, bool directory, bool writing) {
    Entries entries;
    const auto name = path.filename().u8string();
    for (const auto& item : fs::directory_iterator(path.parent_path()))
        entries.Add(item.path().filename().u8string(), name);
    auto id = Identity(path, directory);
    entries.Check(name, !id.empty(), writing);
    return id;
}

fs::path Lock(const fs::path& root, const std::string& owner) {
    return root / Writers / (Fold(owner) + ".lock");
}

void CheckPayload(const std::string& value) {
    if (value.empty() || value.size() > RuntimeStorage::MaximumPayload || value.find('\0') != std::string::npos)
        throw std::invalid_argument("Save payload must be 1–65536 UTF-8 bytes without NUL");
    UTF8::Validate(value);
}

YAML::Node Envelope(const std::string& bytes) {
    UTF8::Validate(bytes);
    auto docs = YAML::LoadAll(bytes);
    if (docs.size() != 1) throw std::runtime_error("Expected one save envelope");
    const auto& node = docs.front();
    DocumentSchema::Structure(node);
    DocumentSchema::Keys(node, {"Version","Owner","Slot","Payload"}, "Save");
    return node;
}

std::string Decode(const std::string& bytes, const std::string& owner, const std::string& key) {
    const auto node = Envelope(bytes);
    const int version = node["Version"].as<int>();
    if (version != 1)
        throw std::runtime_error("Unsupported save version " + std::to_string(version) + ". Use a compatible game build.");
    if (!node["Owner"].IsScalar() || !node["Slot"].IsScalar() ||
        node["Owner"].Scalar() != owner || node["Slot"].Scalar() != key)
        throw std::runtime_error("Save owner or slot mismatch. Preserve the original file.");
    if (!node["Payload"].IsScalar()) throw std::runtime_error("Missing save payload");
    auto value = node["Payload"].Scalar();
    CheckPayload(value);
    return value;
}
}

void RuntimeStorage::Configure(fs::path root, std::string owner, bool persistent) {
    Clear();
    if (!owner.empty() && !ValidName(owner)) throw std::invalid_argument("Invalid project save namespace");
    if (persistent && !owner.empty()) {
        root = fs::absolute(root);
        fs::create_directories(root);
        Identity(root, true);
        root = fs::canonical(root);
        const auto lock = Lock(root, owner);
        if (Entry(root / Writers, true, true).empty()) fs::create_directory(root / Writers);
        if (Entry(root / Writers, true, true).empty()) throw std::runtime_error("Missing save lock directory");
        Entry(lock, false, true);
        auto lease = FileLease::Try(lock);
        if (!lease) throw std::runtime_error("Save namespace " + owner + " is busy. Close the other game instance and retry.");
        m_LockID = Entry(lock, false, true);
        if (m_LockID.empty()) throw std::runtime_error("Missing save lock. Restart the game.");
        m_Lease = std::move(lease);
    }
    m_Root = std::move(root);
    m_Owner = std::move(owner);
    m_Persistent = persistent;
}

void RuntimeStorage::Clear() {
    m_Records.clear();
    m_Siblings.clear();
    m_Lease.reset();
    m_LockID.clear();
    m_Root.clear();
    m_Owner.clear();
    m_Persistent = false;
}

void RuntimeStorage::CheckSlot(const std::string& slot) const {
    if (!ValidName(slot) || m_Owner.empty())
        throw std::invalid_argument("Saving requires a project SaveNamespace and a portable slot name");
}

namespace {
fs::path Target(const fs::path& folder, const std::string& key) {
    return folder / ((key == Bindings ? "" : "slot-") + key + ".save");
}
}

// Older writers could create Keeper/slot-other.save with Owner: keeper.
// A different slot must not grant ownership over that mixed history.
void RuntimeStorage::CheckOwners(const fs::path& target) const {
    decltype(m_Siblings) next;
    for (const auto& item : fs::directory_iterator(target.parent_path())) {
        const auto& path = item.path();
        if (path == target) continue;
        const auto name = Fold(path.filename().u8string());
        if (name != "@ui-bindings.save" && (name.size() <= 10 || name.compare(0, 5, "slot-") ||
                                            name.compare(name.size() - 5, 5, ".save"))) continue;
        const auto id = Identity(path);
        if (id.empty()) throw std::runtime_error("Save inventory changed. Reload first.");
        const SiblingStamp stamp{item.last_write_time(), id + "/" + std::to_string(item.file_size())};
        auto old = m_Siblings.find(path);
        if (old == m_Siblings.end() || old->second != stamp) {
            // A damaged sibling cannot authorize any change to itself. Only use an
            // unambiguous owner field as positive evidence of a mixed directory.
            const auto bytes = ReadAssetBytes(path, MaximumPayload * 8 + 4096);
            YAML::Node envelope;
            try { envelope = Envelope(bytes); }
            catch (const std::invalid_argument&) {
                // Invalid text in the retired slot cannot be used as controls either.
                if (name == "slot-engine-ui-bindings.save") continue;
                throw;
            }
            catch (const std::runtime_error&) {
                // An ambiguous legacy key is never a writable game slot.
                if (name == "slot-engine-ui-bindings.save") continue;
                throw std::runtime_error("Cannot establish save owner. Preserve " + path.filename().u8string());
            }
            const auto owner = envelope["Owner"];
            if (!owner.IsScalar() || owner.Scalar() != m_Owner)
                throw std::runtime_error("Conflicting save owner in " + path.filename().u8string() +
                                         ". Preserve the directory and check the project namespace.");
        }
        next.emplace(path, stamp);
    }
    m_Siblings.swap(next);
}

RuntimeStorage::Record RuntimeStorage::Inspect(const std::string& key, bool writing) const {
    const auto dir = m_Root / m_Owner;
    if (Identity(m_Root, true).empty()) throw std::runtime_error("Save root disappeared. Restart the game.");
    if (writing) {
        if (!m_Lease || Entry(m_Root / Writers, true, true).empty() ||
            Entry(Lock(m_Root, m_Owner), false, true) != m_LockID)
            throw std::runtime_error("Save lock changed. Restart the game.");
    }
    const auto folder = Entry(dir, true, writing);
    if (folder.empty()) return {{}, {}, {}, true};
    const auto path = Target(dir, key);
    const auto id = Entry(path, false, writing);
    if (writing) CheckOwners(path);

    if (id.empty()) {
        if (!writing) Entry(dir, true, true); // Do not report absence under another spelling.
        return {{}, {}, {}, true};
    }
    auto bytes = ReadAssetBytes(path, MaximumPayload * 8 + 4096);
    auto value = Decode(bytes, m_Owner, key);
    if (Identity(path) != id) throw std::runtime_error("Save changed during read. Reload progress.");
    return {std::move(value), folder + "/" + id, AssetHash(bytes), true};
}

std::string RuntimeStorage::Load(const std::string& key) const {
    auto& accepted = m_Records[key];
    if (m_Persistent) {
        accepted.Blocked = true;
        try { accepted = Inspect(key, false); }
        catch (const std::exception& error) {
            throw std::runtime_error("Cannot read " + m_Owner + "/" + key + ". Preserve the file. " + error.what());
        }
    }
    return accepted.Value;
}

std::string RuntimeStorage::Read(const std::string& slot) const {
    CheckSlot(slot);
    return Load(slot);
}

void RuntimeStorage::Write(const std::string& slot, const std::string& payload) {
    CheckSlot(slot);
    if (Fold(slot) == Legacy)
        throw std::runtime_error("Cannot write " + m_Owner + "/" + slot +
                                 ". The legacy name engine-ui-bindings is reserved. Preserve the original and choose another slot.");
    Store(slot, payload);
}

void RuntimeStorage::Store(const std::string& key, const std::string& payload) {
    CheckPayload(payload);
    auto& accepted = m_Records[key];
    if (!m_Persistent) {
        accepted.Value = payload;
        return;
    }
    const auto label = m_Owner + "/" + key;
    if (accepted.Blocked)
        throw std::runtime_error(key == Bindings ? "Check the private controls file and restart before saving again." :
                                 "Reload " + label + " before saving again.");
    YAML::Emitter out;
    out << YAML::BeginMap << YAML::Key << "Version" << YAML::Value << 1
        << YAML::Key << "Owner" << YAML::Value << m_Owner << YAML::Key << "Slot" << YAML::Value << key
        << YAML::Key << "Payload" << YAML::Value << payload << YAML::EndMap;
    if (!out.good()) throw std::runtime_error(out.GetLastError());
    const std::string bytes(out.c_str(), out.size());
    if (Decode(bytes, m_Owner, key) != payload) throw std::runtime_error("Save cannot round trip as UTF-8");
    const auto digest = AssetHash(bytes);
    const auto dir = m_Root / m_Owner;
    const auto path = Target(dir, key);
    try {
        const auto prior = Inspect(key, true);
        auto changed = [&](const Record& other) {
            return other.Identity != prior.Identity || other.Digest != prior.Digest;
        };
        if (accepted.Observed && changed(accepted))
            throw std::runtime_error("Progress changed since the last read. Reload before saving.");
        if (prior.Identity.empty() && !fs::exists(dir)) {
            if (!fs::create_directory(dir)) throw std::runtime_error("Save directory appeared. Reload first.");
        }
        // Cooperating clients cannot enter here. A foreign process could still race rename.
        FileSystem::WriteChecked(path, bytes, prior.Identity.empty() ? WriteMode::CreateNew : WriteMode::Replace, [&] {
#ifdef HZ_SAVE_TEST_HOOKS
            SavePublicationProbe(path, false);
#endif
            if (changed(Inspect(key, true)))
                throw std::runtime_error("Progress changed during save. Reload before saving.");
        });
    } catch (const std::exception& error) {
        accepted.Blocked = true;
        throw std::runtime_error("Cannot save " + label + ". Reload before retrying. " + error.what());
    }
    // Native publication completed. Only a verified read can now advance the session.
    accepted.Blocked = true;
    for (int attempt = 0; attempt != 2; ++attempt) {
        try {
#ifdef HZ_SAVE_TEST_HOOKS
            SavePublicationProbe(path, true);
#endif
            auto disk = Inspect(key, false);
            if (disk.Value == payload && disk.Digest == digest) {
                accepted = std::move(disk);
                return;
            }
        } catch (const std::exception&) {}
    }
    throw std::runtime_error(label + " was published but could not be confirmed. Reload and check progress before retrying.");
}

std::string RuntimeStorage::ReadBindings() {
    const auto value = Load(Bindings);
    if (!value.empty() || !m_Persistent) return value;
    const auto dir = m_Root / m_Owner;
    if (!Entry(dir, true, false).empty())
        for (const auto& item : fs::directory_iterator(dir))
            if (Fold(item.path().filename().u8string()) == "slot-engine-ui-bindings.save")
                throw std::runtime_error("Legacy engine-ui-bindings may be game progress. It was preserved and cannot restore controls automatically. Reapply bindings to save them separately.");
    return {};
}

void RuntimeStorage::BlockBindings() { m_Records[Bindings].Blocked = true; }
void RuntimeStorage::WriteBindings(const std::string& payload) {
    if (m_Owner.empty()) throw std::runtime_error("Configure a save namespace before saving controls");
    Store(Bindings, payload);
}
}
