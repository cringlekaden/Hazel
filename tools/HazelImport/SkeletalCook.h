#pragma once
#include "Hazel/Animation/SkeletalAnimation.h"
#include <glm/gtc/quaternion.hpp>
#include <functional>

namespace Hazel::Import
{
enum class SkeletalProperty { Translation, Rotation, Scale };
enum class CurveInterpolation { Step, Linear, Cubic };
struct SkeletalCurve
{
    unsigned Track;
    SkeletalProperty Property;
    CurveInterpolation Interpolation;
    std::vector<float> Times;
    std::vector<glm::dvec4> Values;
};
struct SkeletalRest
{
    std::string ID;
    glm::vec3 Translation, Scale;
    glm::quat Rotation;
    int Parent;
};
std::string CookSkeletalClip(const std::string &name, const std::vector<SkeletalRest> &rest,
    const std::vector<SkinJoint> &joints, const std::vector<SkeletalCurve> &curves,
    const std::function<bool()> &cancel);
}
