#pragma once
#include "Hazel/Animation/SkeletalGraph.h"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

namespace Hazel
{
// All geometry, including pointer distances, stays in the node editor's canvas space.
// A layout pass runs only when the topology or the bounds of a card change.
struct StateLanes
{
    struct Card
    {
        ImVec2 Min{}, Max{};
        bool Visible() const { return Max.x > Min.x && Max.y > Min.y; }
        ImVec2 Center() const { return {(Min.x + Max.x)*.5f, (Min.y + Max.y)*.5f}; }
        bool Contains(ImVec2 p) const { return Visible() && p.x >= Min.x && p.x <= Max.x && p.y >= Min.y && p.y <= Max.y; }
        // Slab test with a small gutter for the stroke.
        bool Crossed(ImVec2 a, ImVec2 b) const
        {
            float lo = 0, hi = 1;
            auto test = [&](float start, float d, float low, float high) {
                if (std::abs(d) < .001f) return start > low && start < high;
                float t0 = (low-start)/d, t1 = (high-start)/d;
                lo = std::max(lo, std::min(t0,t1));
                hi = std::min(hi, std::max(t0,t1));
                return lo < hi;
            };
            return Visible() && test(a.x,b.x-a.x,Min.x-5,Max.x+5) && test(a.y,b.y-a.y,Min.y-5,Max.y+5);
        }
        ImVec2 Boundary(ImVec2 from, ImVec2 to) const
        {
            const float dx = to.x-from.x, dy = to.y-from.y;
            float t = 1;
            if (std::abs(dx) > .001f) t = std::min(t, ((dx>0 ? Max.x : Min.x)-from.x)/dx);
            if (std::abs(dy) > .001f) t = std::min(t, ((dy>0 ? Max.y : Min.y)-from.y)/dy);
            return {from.x+t*dx, from.y+t*dy};
        }
    };
    struct Path
    {
        std::string ID;
        unsigned From = 0, To = 0;
        float Slot = 0, Span = 0;
        std::vector<ImVec2> Points;
    };
    std::vector<Card> Cards;
    std::vector<Path> Paths;
    bool Dirty = true;

    // Only visible bodies occupy a slot. A supporting clip is a motion,
    // never a separate card. These are defaults for missing positions and
    // explicit Arrange, independent of state names or transition count.
    static glm::vec2 InitialPosition(unsigned slot, unsigned count)
    {
        if (count==3)
            return slot==2 ? glm::vec2(240,200) : glm::vec2(480*slot,0);
        const unsigned columns = std::max(2u,unsigned(std::ceil(std::sqrt(float(count)))));
        return {360.f*(slot%columns),200.f*(slot/columns)};
    }

    void Reset(const SkeletalGraph& graph)
    {
        // Thresholds, fades and other rule data do not affect lane geometry.
        // Positions and membership are checked separately when placing cards.
        if (Cards.size()==graph.States.size() && Paths.size()==graph.Transitions.size() &&
            std::equal(Paths.begin(),Paths.end(),graph.Transitions.begin(),[](const auto& path,const auto& edge) {
                return path.From==edge.From && path.To==edge.To && path.ID==edge.ID;
            })) return;
        Dirty = true;
        Cards.assign(graph.States.size(), {});
        Paths.resize(graph.Transitions.size());
        std::map<std::pair<unsigned,unsigned>,std::vector<size_t>> pairs;
        for (size_t i=0; i<Paths.size(); ++i)
        {
            const auto& edge = graph.Transitions[i];
            Paths[i].ID = edge.ID;
            Paths[i].From = edge.From;
            Paths[i].To = edge.To;
            pairs[std::minmax(edge.From,edge.To)].push_back(i);
        }
        for (auto& pair : pairs)
        {
            auto& lanes = pair.second;
            std::sort(lanes.begin(), lanes.end(), [&](size_t a, size_t b) {
                const auto& x = graph.Transitions[a];
                const auto& y = graph.Transitions[b];
                return x.From != y.From ? x.From < y.From : x.ID < y.ID;
            });
            const float span = .5f * float(lanes.size()-1);
            for (size_t i=0; i<lanes.size(); ++i)
            {
                auto& path = Paths[lanes[i]];
                path.Slot = float(i) - span;
                path.Span = span;
            }
        }
    }
    void Place(unsigned index, ImVec2 p, ImVec2 size)
    {
        auto& card = Cards[index];
        Card next{p, {p.x+size.x, p.y+size.y}};
        Dirty |= card.Min.x != p.x || card.Min.y != p.y || card.Max.x != next.Max.x || card.Max.y != next.Max.y;
        card = next;
    }
    int At(ImVec2 mouse) const
    {
        for (size_t i=Cards.size(); i>0; --i)
            if (Cards[i-1].Contains(mouse)) return int(i-1);
        return -1;
    }
    static float Distance(ImVec2 a, ImVec2 b)
    {
        const float x = b.x-a.x, y = b.y-a.y;
        return std::sqrt(x*x+y*y);
    }
    int Pick(ImVec2 mouse, float radius) const
    {
        if (At(mouse) >= 0) return -1;
        int hit = -1;
        float best = radius * radius;
        for (size_t i=0; i<Paths.size(); ++i)
        {
            const auto& line = Paths[i].Points;
            for (size_t j=1; j<line.size(); ++j)
            {
                const auto a = line[j-1], b = line[j];
                const float x = mouse.x-a.x, y = mouse.y-a.y, dx = b.x-a.x, dy = b.y-a.y;
                const float t = std::clamp((x*dx+y*dy)/std::max(.0001f,dx*dx+dy*dy),0.f,1.f);
                const float d = (x-t*dx)*(x-t*dx) + (y-t*dy)*(y-t*dy);
                if (d < best) { best = d; hit = int(i); }
            }
        }
        return hit;
    }

    void Route()
    {
        if (!Dirty) return;
        Dirty = false;
        for (auto& path : Paths) RoutePath(path);
    }

    Path Draft(unsigned from,unsigned to) const
    {
        Path draft;
        draft.From = from;
        draft.To = to;
        for (const auto& path : Paths)
            if (std::minmax(from,to)==std::minmax(path.From,path.To))
                draft.Span = std::max(draft.Span,path.Span+1);
        draft.Slot = from<to ? -draft.Span : draft.Span;
        RoutePath(draft);
        return draft;
    }

private:
    void RoutePath(Path& path) const
    {
        auto& line = path.Points;
        line.clear();
        if (path.From >= Cards.size() || path.To >= Cards.size() || path.From == path.To) return;
        const auto& source = Cards[path.From];
        const auto& target = Cards[path.To];
        if (!source.Visible() || !target.Visible()) return;
        const auto a = source.Center(), b = target.Center();
        const float dx = b.x-a.x, dy = b.y-a.y;
        const float distance = std::max(.001f, Distance(a,b));
        const float height = std::min(source.Max.y-source.Min.y,target.Max.y-target.Min.y);
        const float offset = path.Slot * std::min(height*(14.f/48.f),height*.37f/std::max(1.f,path.Span));
        const float scale = path.From < path.To ? offset : -offset;
        const float x = -dy*scale/distance, y = dx*scale/distance;
        const ImVec2 u{a.x+x,a.y+y}, v{b.x+x,b.y+y};
        // Prefer one straight segment. Opposite directions share a canonical normal.
        line = {source.Boundary(u,v), target.Boundary(v,u)};
        auto obstacles = [&](ImVec2 s, ImVec2 t) {
            int count = 0;
            for (size_t i=0; i<Cards.size(); ++i)
                if (i!=path.From && i!=path.To && Cards[i].Crossed(s,t)) ++count;
            return count;
        };
        const bool overlap = source.Min.x < target.Max.x && source.Max.x > target.Min.x &&
                             source.Min.y < target.Max.y && source.Max.y > target.Min.y;
        if (!overlap && Distance(line.front(),line.back()) > 14.f && !obstacles(line.front(),line.back())) return;

        // Evaluate a small number of doglegs around the obstructing cards. A
        // route cannot change authored positions, even for overlapping cards.
        Card extent{{std::min(source.Min.x,target.Min.x),std::min(source.Min.y,target.Min.y)},
                    {std::max(source.Max.x,target.Max.x),std::max(source.Max.y,target.Max.y)}};
        for (size_t i=0; i<Cards.size(); ++i)
            if (Cards[i].Crossed(u,v))
            {
                extent.Min.x = std::min(extent.Min.x,Cards[i].Min.x);
                extent.Min.y = std::min(extent.Min.y,Cards[i].Min.y);
                extent.Max.x = std::max(extent.Max.x,Cards[i].Max.x);
                extent.Max.y = std::max(extent.Max.y,Cards[i].Max.y);
            }
        float best = 1e30f;
        int blocked = INT_MAX;
        auto bend = [&](std::initializer_list<ImVec2> points) {
            int hits = 0;
            float cost = 0;
            auto prior = *points.begin();
            for (auto it=points.begin()+1; it!=points.end(); ++it)
            {
                hits += obstacles(prior,*it);
                if (hits>blocked) return;
                cost += Distance(prior,*it);
                prior = *it;
            }
            if (hits > blocked || (hits == blocked && cost >= best)) return;
            best = cost;
            blocked = hits;
            line.assign(points);
        };
        const float gap = 23.f + std::abs(offset) + offset*.65f;
        if (overlap)
        {
            // Even coincident cards have distinct, exposed outer edges.
            // Leave the union on the left and right so the tips stay visible.
            const bool left = dx>0 || (dx==0 && path.From<path.To);
            const float start = left ? source.Min.x : source.Max.x, end = left ? target.Max.x : target.Min.x;
            const float x0 = start+(left ? -gap : gap), x1 = end+(left ? gap : -gap);
            for (float h : {extent.Min.y-gap,extent.Max.y+gap})
                bend({{start,a.y+offset},{x0,a.y+offset},{x0,h},{x1,h},{x1,b.y+offset},{end,b.y+offset}});
            return;
        }
        auto twoCorners = [&](ImVec2 p,ImVec2 q) {
            if (Distance(p,q)>=10.f)
                bend({source.Boundary(u,p),p,q,target.Boundary(v,q)});
        };
        for (float h : {extent.Min.y-gap, extent.Max.y+gap})
            twoCorners({a.x+offset,h}, {b.x+offset,h});
        for (float w : {extent.Min.x-gap, extent.Max.x+gap})
            twoCorners({w,a.y+offset}, {w,b.y+offset});
        if (!blocked) return;

        // A full row and column can obstruct both simple detours. Try
        // the gutters immediately beside each endpoint before giving up.
        const float gutter = 24.f+offset;
        auto around = [&](const Card& s,const Card& t,bool reverse)
        {
            for (float h : {s.Min.y-gutter,s.Max.y+gutter})
                for (float w : {t.Min.x-gutter,t.Max.x+gutter})
                {
                    const ImVec2 p{s.Center().x+offset,h}, q{w,t.Center().y+offset};
                    if (std::abs(p.x-w)<8 || std::abs(q.y-h)<8) continue;
                    if (reverse) bend({source.Boundary(u,q),q,{w,h},p,target.Boundary(v,p)});
                    else bend({source.Boundary(u,p),p,{w,h},q,target.Boundary(v,q)});
                }
        };
        around(source,target,false);
        around(target,source,true);
    }
};
}
