#pragma once

#include "SpriteSheet.h"
#include <map>
#include <stdexcept>

namespace Hazel
{
struct SpriteGraphState
{
    SpriteID ID = 0;
    std::string Name;
    AnimationReference Clip;
};

struct SpriteGraphTransition
{
    SpriteID ID = 0, From = 0, To = 0;
    bool Equals = true;
};

struct SpriteGraphIssue
{
    SpriteID Subject = 0;
    std::string Message;
};

struct SpriteStateGraph
{
    static constexpr unsigned Version = 1;
    static constexpr SpriteID EntryNode = 0;

    std::string Parameter = "Switch";
    SpriteID Entry = 0;
    std::vector<SpriteGraphState> States;
    std::vector<SpriteGraphTransition> Transitions;

    const SpriteGraphState* Find(SpriteID id) const;
    std::vector<SpriteGraphIssue> Diagnose() const;
    void Validate() const;
    SpriteID NewID() const;
};

struct SpriteGraphLayout
{
    std::map<SpriteID, glm::vec2> Positions{{SpriteStateGraph::EntryNode, {20, 80}}};
    glm::vec2 Pan{0};
    float Zoom = 1;
};

class UnsupportedSpriteGraph : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

std::filesystem::path SpriteGraphReference(const std::filesystem::path& path);
SpriteStateGraph ReadSpriteGraphText(const std::string& text, SpriteGraphLayout* layout = nullptr);
SpriteStateGraph ReadSpriteGraph(const std::filesystem::path& root, const std::filesystem::path& reference);
std::string WriteSpriteGraphText(const SpriteStateGraph& graph, const SpriteGraphLayout& layout);

struct SpriteGraphInstance
{
    SpriteID Active = 0;
    bool Value = false, Running = false;

    void Reset(const SpriteStateGraph& graph, SpritePlayback& playback, bool run);
    bool SetBool(const SpriteStateGraph& graph, const std::string& parameter, bool value);
    // Returns true on entry to a destination. That update displays frame zero.
    bool Advance(const SpriteStateGraph& graph, const SpriteClip& clip, SpritePlayback& playback,
                 double timestep, double speed = 1);
};
}
