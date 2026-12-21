#pragma once
#include "Hazel/Animation/SkeletalGraph.h"
#include <algorithm>
#include <array>
#include <utility>
#include <string>
#include <vector>

namespace Hazel
{
// A proposal owns no document data. Only the selected skeleton's keys can be applied.
// Imported labels can suggest a joint, but are neither identifiers nor hierarchy evidence.
struct FootMapping
{
    using Keys = std::array<std::string, 7>;
    inline static constexpr std::array<const char*, 7> Labels{
        "Pelvis", "Left hip", "Left knee", "Left ankle", "Right hip", "Right knee", "Right ankle"};
    struct Joint
    {
        std::string Key, Label;
        int Parent;
    };
    std::vector<Joint> Joints;
    Keys Initial, Choice;
    std::array<unsigned, 7> Matches{};
    std::array<bool, 7> Manual{};
    static Keys Read(const SkeletalGraph::FootSettings& settings)
    {
        const auto& left = settings.Legs[0].Joints;
        const auto& right = settings.Legs[1].Joints;
        return {settings.Pelvis, left[0], left[1], left[2], right[0], right[1], right[2]};
    }
    void Write(SkeletalGraph::FootSettings& settings) const
    {
        settings.Pelvis = Choice[0];
        for (size_t i = 0; i < 6; ++i)
            settings.Legs[i / 3].Joints[i % 3] = Choice[i + 1];
    }
    static FootMapping Propose(std::vector<Joint> joints, const SkeletalGraph::FootSettings& settings)
    {
        constexpr const char* humanoid[] = {"Hips", "LeftUpLeg", "LeftLeg", "LeftFoot",
                                            "RightUpLeg", "RightLeg", "RightFoot"};
        constexpr const char* def[] = {"DEF-hips", "DEF-thigh.L", "DEF-shin.L", "DEF-foot.L",
                                       "DEF-thigh.R", "DEF-shin.R", "DEF-foot.R"};
        FootMapping map;
        map.Joints = std::move(joints);
        map.Choice = map.Initial = Read(settings);
        for (size_t i = 0; i < 7; ++i)
        {
            const auto mixamo = std::string("mixamorig:") + humanoid[i];
            const Joint* suggestion = nullptr;
            for (const auto& candidate : map.Joints)
            {
                if (candidate.Label != def[i] && candidate.Label != humanoid[i] && candidate.Label != mixamo)
                    continue;
                ++map.Matches[i];
                suggestion = &candidate;
            }
            if (map.Matches[i] == 1 && map.Initial[i].empty()) map.Choice[i] = suggestion->Key;
        }
        return map;
    }
    int Index(const std::string& key) const
    {
        const auto it = std::find_if(Joints.begin(), Joints.end(), [&](const auto& j) { return j.Key == key; });
        return it == Joints.end() ? -1 : int(it - Joints.begin());
    }
    // Same structural requirements as the compiled post-contact operation.
    std::string Problem(size_t i) const
    {
        const int index = Index(Choice[i]);
        if (index < 0) return std::string(Labels[i]) + " needs a joint from this rig.";
        if (!i) return {};
        // Both paths can be locally valid while sharing a knee or ankle with the other leg.
        const size_t opposite = i <= 3 ? 4 : 1;
        for (size_t j = opposite; j < opposite + 3; ++j)
            if (Choice[i] == Choice[j])
                return std::string(Labels[i]) + " cannot also be " + Labels[j] + ".";
        if (i == 1 || i == 4)
        {
            const int pelvis = Index(Choice[0]);
            int ancestor = Joints[index].Parent;
            for (size_t n = 0; ancestor >= 0 && size_t(ancestor) < Joints.size() && n < Joints.size(); ++n)
            {
                if (ancestor == pelvis) return {};
                ancestor = Joints[ancestor].Parent;
            }
            return std::string(Labels[i]) + " must descend from the pelvis.";
        }
        if (Joints[index].Parent < 0 || Joints[index].Parent != Index(Choice[i - 1]))
            return std::string(Labels[i]) + " must be a direct child of " + Labels[i - 1] + ".";
        return {};
    }
    std::string Error() const
    {
        for (size_t i = 0; i < 7; ++i)
            if (auto problem = Problem(i); !problem.empty()) return problem;
        return {};
    }
    const char* Status(size_t i) const
    {
        if (Choice[i].empty()) return Matches[i] > 1 ? "Ambiguous" : "Missing";
        if (!Problem(i).empty()) return "Invalid";
        if (Manual[i]) return "Chosen";
        return Initial[i].empty() ? "Matched" : "Preserved";
    }
};
}
