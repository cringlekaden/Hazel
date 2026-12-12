#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace Hazel
{
// Return the suffix (or ".") when the reference starts with this directory
// entry. Alternate case/Unicode spellings must identify the same native entry.
std::optional<std::filesystem::path> RelocationSuffix(const std::filesystem::path& root,
    const std::filesystem::path& reference, const std::filesystem::path& source);

// Prepare updated bytes for a project document. The operation has no filesystem
// side effects. Both ends of the relocation are relative to the asset root.
std::optional<std::string> RelocateDocumentReferences(const std::filesystem::path& absoluteFile,
    const std::filesystem::path& from, const std::filesystem::path& to,
    const std::filesystem::path& fileReference = {}, const std::filesystem::path& assetRoot = {});
}
