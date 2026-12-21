#pragma once
#include <charconv>
#include <stdexcept>
#include <string_view>
#include <glm/glm.hpp>

namespace Hazel
{
class PathDenoiserUnavailable : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};
// Runtime-only controls, never serialized into project or scene data.
struct PathOptions
{
    bool Denoised=false;
    int Scale=0, Samples=0, Depth=4;
    static PathOptions Parse(std::string_view arg) {
        if (arg=="--path-trace") return {};
        if (arg=="--path-denoised") return {true};
        constexpr std::string_view prefix="--path-denoised=";
        if (arg.substr(0,prefix.size())==prefix) {
            auto next=arg.data()+prefix.size(),end=arg.data()+arg.size();
            unsigned values[3]{};
            for (int i=0;i<3;++i) {
                auto parsed=std::from_chars(next,end,values[i]);
                if (parsed.ec!=std::errc{} || (i<2 && (parsed.ptr==end || *parsed.ptr!=','))) break;
                if (i==2 && parsed.ptr==end && values[2]<=16) {
                    int scale=0;
                    for (unsigned percent:{50u,67u,75u,100u}) {
                        if (values[0]==percent) for (int samples=0;samples<3;++samples)
                            if (values[1]==(1u<<samples)) return {true,scale,samples,int(values[2])};
                        ++scale;
                    }
                }
                if (i<2) next=parsed.ptr+1;
            }
        }
        throw std::invalid_argument("Use --path-denoised=50,1,4 with scale 50/67/75/100, samples 1/2/4 and depth 0..16");
    }
    glm::uvec2 Input(glm::uvec2 output) const {
        const float ratios[]={.5f,2.f/3.f,.75f,1.f};
        return glm::max(glm::uvec2(1),glm::uvec2(glm::round(glm::vec2(output)*ratios[Scale])));
    }
};
}
