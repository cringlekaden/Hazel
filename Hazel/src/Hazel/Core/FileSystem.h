// Adapted from TheCherno/Hazel 1feb705 for local ownership and native Linux/Windows portability.
#pragma once

#include "Hazel/Core/Buffer.h"
#include <filesystem>
#include <cstdio>
#include <functional>
#include <ostream>

namespace Hazel {
	enum class WriteMode { Replace, CreateNew };

	class FileSystem
	{
	public:
		static std::filesystem::path GetExecutablePath();
        static std::filesystem::path GetEnvironmentPath(const char* name);
        static std::filesystem::path GetUserDataDirectory();
		static void WriteNewFile(const std::filesystem::path& path, const std::string& contents);
        static Buffer ReadFileBinary(const std::filesystem::path& filepath);
        static void PublishFileNew(const std::filesystem::path& source, const std::filesystem::path& destination);
        // On success the returned name owns the actual displaced file. On failure
        // preserve the entire staging directory, including any partial transition.
        static std::filesystem::path ReplaceKeepingPrevious(const std::filesystem::path& staged,
                                                              const std::filesystem::path& destination);
        static void PublishDirectoryNew(const std::filesystem::path& source,const std::filesystem::path& destination);
		// Checked sibling-temporary write followed by replacement; no power-loss durability claim.
		static void WriteFileAtomically(const std::filesystem::path& filepath, const std::function<void(std::ostream&)>& writer, WriteMode mode = WriteMode::Replace);
        // The guard may throw after the exclusive sibling closes, immediately before publication.
        static void WriteChecked(const std::filesystem::path& path, const std::string& bytes,
                                 WriteMode mode, const std::function<void()>& beforePublish);
    private:
        static void Stage(const std::filesystem::path&, const std::function<void(std::ostream&)>&,
                          WriteMode, const std::function<void()>&);
		static std::FILE* OpenExclusiveOutput(const std::filesystem::path& path);
		static void ReplaceFile(const std::filesystem::path& source, const std::filesystem::path& destination, WriteMode mode);
	};

}
