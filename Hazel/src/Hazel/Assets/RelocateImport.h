#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>

namespace Hazel
{
// Prepare the accepted manifest without publishing files. All references and
// replacement-byte keys use asset-root-relative paths before the relocation.
std::optional<std::string> RelocateImportReferences(
    const std::filesystem::path &root, const std::filesystem::path &manifest,
    const std::filesystem::path &from, const std::filesystem::path &to,
    const std::map<std::filesystem::path, std::string> &changed);
}
