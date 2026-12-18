#pragma once
#include "Hazel/Assets/AssetData.h"
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Project/RuntimeStorage.h"
#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace Hazel {
struct RuntimeStorageProbe {
    // Observe the uncached read path without taking a second writer lease.
    static std::string Inspect(const std::filesystem::path& root, const std::string& owner, const std::string& key) {
        RuntimeStorage reader;
        reader.Configure(root, owner, false);
        reader.CheckSlot(key);
        return reader.Inspect(key, false).Value;
    }
    static std::string Accepted(const RuntimeStorage& client, const std::string& slot) {
        return client.m_Records.at(slot).Value;
    }
};
}
namespace SaveProbe {
namespace fs = std::filesystem;
using Hazel::RuntimeStorage;
using Files = std::map<std::string, std::string>;

inline void Require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

// Include exact names, link topology and file identity. Never follow a link to take evidence.
inline Files Snapshot(const fs::path& root, const char* phase) {
    Files files;
    for (const auto& e : fs::recursive_directory_iterator(root)) {
        std::string value;
        if (e.is_symlink()) value = "link=" + fs::read_symlink(e.path()).generic_u8string();
        else if (e.is_directory()) value = "directory";
        else if (e.is_regular_file()) {
            const auto bytes = Hazel::FileDocument::Read(e.path());
            value = std::to_string(bytes.size()) + " sha256=" + Hazel::AssetHash(bytes) +
                    " links=" + std::to_string(e.hard_link_count());
        } else value = "special";
#ifndef _WIN32
        struct stat id{};
        Require(::lstat(e.path().c_str(), &id) == 0, "Cannot identify synthetic file");
        value += " id=" + std::to_string(id.st_dev) + "/" + std::to_string(id.st_ino);
#endif
        files.emplace(e.path().lexically_relative(root).generic_u8string(), value);
    }
    for (const auto& [name, value] : files) std::cout << phase << " " << name << " " << value << '\n';
    return files;
}

template<class Call> bool Attempt(const char* operation, Call call) {
    try {
        call();
        std::cout << operation << " accepted\n";
        return true;
    } catch (const std::exception& e) {
        std::cout << operation << " rejected " << e.what() << '\n';
        return false;
    }
}

struct Result {
    bool Accepted = false;
    std::string Value;
    bool Is(const std::string& expected) const { return Accepted && Value == expected; }
};

inline Result Read(const char* label, RuntimeStorage& storage, const std::string& key) {
    Result result;
    result.Accepted = Attempt(label, [&] { result.Value = storage.Read(key); });
    if (result.Accepted) {
        std::cout << "  " << key << " bytes=" << result.Value.size()
                  << " sha256=" << Hazel::AssetHash(result.Value);
        if (result.Value.size() < 40 && result.Value.find_first_of("\r\n") == std::string::npos)
            std::cout << " [" << result.Value << "]";
        std::cout << '\n';
    }
    return result;
}

inline Result Cold(const fs::path& root, const std::string& owner, const std::string& key) {
    Result result;
    std::cout << "fresh " << owner << "/" << key << ' ';
    result.Accepted = Attempt("Read", [&] { result.Value = Hazel::RuntimeStorageProbe::Inspect(root, owner, key); });
    if (result.Accepted) std::cout << "sha256=" << Hazel::AssetHash(result.Value) << std::endl;
    return result;
}

inline bool Write(RuntimeStorage& storage, const std::string& key, const std::string& value) {
    std::cout << key << " bytes=" << value.size() << ' ';
    return Attempt("Write", [&] { storage.Write(key, value); });
}
} // namespace SaveProbe
