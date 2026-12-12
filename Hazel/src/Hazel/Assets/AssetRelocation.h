#pragma once
#include <filesystem>
#include "Hazel/Core/FileLease.h"

namespace Hazel
{
std::unique_ptr<FileLease> AcquireAssetRelocationLease(const std::filesystem::path& assetRoot);
void RelocateAsset(const std::filesystem::path& assetRoot, const std::filesystem::path& from,
                   const std::filesystem::path& to, const std::filesystem::path& projectFile = {});
bool RecoverAssetRelocation(const std::filesystem::path& assetRoot);
}
