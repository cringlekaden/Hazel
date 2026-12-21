#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace Hazel
{
// Display projection of the planner's local report. The editor never determines
// asset reachability, serializes the portable selection or computes plan IDs.
struct BuildReview
{
    struct File
    {
        std::string Source, Destination, Root, Kind, Reason, Change, Digest;
        uint64_t Bytes = 0;
        bool Ambiguous = false;
    };

    std::string ID;
    bool Legacy = false, Saved = false;
    uint64_t Bytes = 0;
    size_t Included = 0, Added = 0, Changed = 0, Removed = 0, Ambiguous = 0;
    std::vector<File> Files;
    std::set<std::string> Include, Exclude;
    std::vector<std::string> Blockers;
    static std::shared_ptr<const BuildReview> Load(const std::filesystem::path &file);
};

enum class ReviewAction { None, Refresh, Save };
struct BuildSettings
{
    std::shared_ptr<const BuildReview> Review;
    std::set<std::string> Include, Exclude;
    std::string Path, Search, Descriptor, SDK, Python;
    uint64_t Epoch = 0;
    bool Stale = false, Editing = false, Refilter = true;
    int Filter = 0, Selected = -1;
    std::vector<int> Matches;

    void Choose(const std::string &file, bool include)
    {
        (include ? Exclude : Include).erase(file);
        (include ? Include : Exclude).insert(file);
        Stale = Editing = true;
    }
};
} // namespace Hazel
