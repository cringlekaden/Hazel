#include "SkeletalCook.h"
#include "ImportedSceneData.h"
#include <ozz/animation/offline/animation_builder.h>
#include <ozz/animation/offline/raw_animation.h>
#include <ozz/animation/offline/raw_skeleton.h>
#include <ozz/animation/offline/skeleton_builder.h>
#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/animation/runtime/sampling_job.h>
#include <ozz/base/maths/soa_transform.h>
#include <ozz/base/io/archive.h>
#include <ozz/base/io/stream.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <stdexcept>

namespace Hazel::Import
{
namespace
{
using namespace ozz::animation::offline;
void Check(bool valid, const char *message)
{
    if (!valid)
        throw std::runtime_error(message);
}
void UInt(std::string &bytes, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        bytes += char(value >> (8u * i));
}
void Float(std::string &bytes, float value)
{
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    UInt(bytes, bits);
}
template <class T> void Archive(std::string &bytes, const T &value)
{
    ozz::io::MemoryStream stream;
    ozz::io::OArchive archive(&stream, ozz::kLittleEndian);
    archive << value;
    const auto size = stream.Size();
    Check(size <= SkeletalPayloadLimit && bytes.size() + size + 4 <= SkeletalPayloadLimit,
        "Cooked ozz payload exceeds 8 MiB");
    UInt(bytes, uint32_t(size));
    const auto start = bytes.size();
    bytes.resize(start + size);
    Check(stream.Seek(0, ozz::io::Stream::kSet) == 0 &&
        stream.Read(bytes.data() + start, size) == size, "Could not write ozz payload");
}
glm::dvec4 Normalized(glm::dvec4 value)
{
    const double length = glm::length(value);
    Check(std::isfinite(length) && length > 1e-8, "Degenerate cubic rotation in skeletal clip");
    return value / length;
}

glm::dvec4 Evaluate(const SkeletalCurve &curve, double time)
{
    const auto &times = curve.Times;
    const bool cubic = curve.Interpolation == CurveInterpolation::Cubic;
    const auto value = [&](size_t index) { return curve.Values[cubic ? index * 3 + 1 : index]; };
    const auto end = std::upper_bound(times.begin(), times.end(), time);
    if (end == times.begin()) return value(0);
    const auto left = size_t(end - times.begin() - 1);
    if (end == times.end() || curve.Interpolation == CurveInterpolation::Step) return value(left);

    const auto right = left + 1;
    const double duration = double(times[right]) - times[left];
    const double t = (time - times[left]) / duration;
    auto a = value(left);
    auto b = value(right);
    const bool rotation = curve.Property == SkeletalProperty::Rotation;
    if (cubic)
    {
        const double t2 = t * t, t3 = t2 * t;
        auto result = (2*t3 - 3*t2 + 1)*a + (t3 - 2*t2 + t)*duration*curve.Values[left*3+2] +
                      (-2*t3 + 3*t2)*b + (t3 - t2)*duration*curve.Values[right*3];
        return rotation ? Normalized(result) : result;
    }
    if (!rotation)
        return glm::mix(a, b, t);
    const glm::dquat qa(a.w, a.x, a.y, a.z), qb(b.w, b.x, b.y, b.z);
    const auto q = glm::normalize(glm::slerp(qa, qb, t));
    return {q.x, q.y, q.z, q.w};
}

void Append(RawAnimation::JointTrack &track, SkeletalProperty property, float time, glm::dvec4 v)
{
    const ozz::math::Float3 xyz{float(v.x), float(v.y), float(v.z)};
    switch (property)
    {
    case SkeletalProperty::Translation: track.translations.push_back({time, xyz}); break;
    case SkeletalProperty::Scale: track.scales.push_back({time, xyz}); break;
    case SkeletalProperty::Rotation:
        track.rotations.push_back({time, {xyz.x, xyz.y, xyz.z, float(v.w)}});
        break;
    }
}

void Subdivide(const SkeletalCurve &curve, RawAnimation::JointTrack &track,
    float start, float a, float b, glm::dvec4 va, glm::dvec4 vb, unsigned depth, size_t &keys)
{
    const bool rotation = curve.Property == SkeletalProperty::Rotation;
    auto aligned = rotation && glm::dot(va, vb) < 0 ? -vb : vb;
    bool fits = true;
    for (const double t : {.25, .5, .75})
    {
        const auto source = Evaluate(curve, glm::mix(double(a), double(b), t));
        const auto approximation = glm::mix(va, aligned, t);
        const double error = rotation ?
            2 * std::acos(std::clamp(std::abs(glm::dot(source, Normalized(approximation))), 0., 1.)) :
            glm::length(source - approximation);
        fits &= error <= (rotation ? 0.000035 : 0.0000025);
    }
    if (fits)
    {
        Check(++keys <= 100000, "Skeletal spline conversion exceeds key budget");
        Append(track, curve.Property, b - start, vb);
        return;
    }
    const float center = float((double(a) + b) / 2);
    Check(depth < 16 && a < center && center < b &&
        a - start < center - start && center - start < b - start,
        "Skeletal curve exceeds the ozz interpolation fidelity limit");
    auto middle = Evaluate(curve, center);
    Subdivide(curve, track, start, a, center, va, middle, depth + 1, keys);
    Subdivide(curve, track, start, center, b, middle, vb, depth + 1, keys);
}

void VerifyCompression(const ozz::animation::Animation &animation, const RawAnimation &raw,
    const std::vector<SkeletalCurve> &curves, const std::vector<SkeletalRest> &rest,
    float start, float stop, const Cancel &cancel)
{
    std::set<float> sampleTimes{0, raw.duration};
    const auto addTimes = [&](const auto &keys) {
        for (size_t i = 0; i < keys.size(); ++i)
        {
            sampleTimes.insert(keys[i].time);
            if (i)
                for (const float fraction : {.25f, .5f, .75f})
                    sampleTimes.insert(glm::mix(keys[i-1].time, keys[i].time, fraction));
        }
    };
    for (const auto &track : raw.tracks)
    {
        addTimes(track.translations);
        addTimes(track.rotations);
        addTimes(track.scales);
    }
    Check(sampleTimes.size() <= 16384, "Skeletal compression verification exceeds sample budget");
    std::vector<const SkeletalCurve *> sources(rest.size() * 3);
    for (const auto &curve : curves)
        sources[curve.Track * 3 + unsigned(curve.Property)] = &curve;
    ozz::animation::SamplingJob::Context context(animation.num_tracks());
    std::vector<ozz::math::SoaTransform> locals(animation.num_soa_tracks());
    ozz::animation::SamplingJob sample;
    sample.animation = &animation;
    sample.context = &context;
    sample.output = ozz::make_span(locals);
    const auto lane = [](auto simd, unsigned index) {
        float values[4];
        ozz::math::StorePtrU(simd, values);
        return double(values[index]);
    };
    for (float time : sampleTimes)
    {
        CheckCancelled(cancel);
        sample.ratio = time / raw.duration;
        Check(sample.Run(), "ozz could not sample the newly compressed animation");
        for (unsigned i = 0; i < rest.size(); ++i)
        {
            const auto &local = locals[i / 4];
            const auto component = [&](auto simd) { return lane(simd, i % 4); };
            const glm::dvec4 actual[] = {
                {component(local.translation.x), component(local.translation.y), component(local.translation.z), 0},
                {component(local.rotation.x), component(local.rotation.y), component(local.rotation.z), component(local.rotation.w)},
                {component(local.scale.x), component(local.scale.y), component(local.scale.z), 0}
            };
            const auto &r = rest[i];
            const glm::dvec4 defaults[] = {
                {r.Translation, 0}, {r.Rotation.x, r.Rotation.y, r.Rotation.z, r.Rotation.w}, {r.Scale, 0}
            };
            for (unsigned property = 0; property < 3; ++property)
            {
                const auto &track = raw.tracks[i];
                const size_t count = property == 0 ? track.translations.size() :
                    property == 1 ? track.rotations.size() : track.scales.size();
                if (count == 1)
                    continue;
                const auto *curve = sources[i * 3 + property];
                const double sourceTime = !curve || curve->Interpolation == CurveInterpolation::Step || stop == start ?
                    start : std::min(double(stop), double(start) + time);
                const auto expected = curve ? Evaluate(*curve, sourceTime) : defaults[property];
                const auto error = property == unsigned(SkeletalProperty::Rotation) ?
                    2 * std::acos(std::clamp(std::abs(glm::dot(Normalized(actual[property]), expected)), 0., 1.)) :
                    glm::length(actual[property] - expected);
                if (!(error <= (property == unsigned(SkeletalProperty::Rotation) ? .00262 : .0008)) ||
                    (property == 2 && glm::any(glm::lessThan(glm::abs(glm::dvec3(actual[2])), glm::dvec3(1e-6)))))
                    throw std::runtime_error("ozz compression exceeds sampled pose tolerance or produces a singular scale at " +
                        r.ID + ", TRS property " + std::to_string(property) + ", time " + std::to_string(sourceTime));
            }
        }
    }
}
}

std::string CookSkeletalClip(const std::string &name, const std::vector<SkeletalRest> &rest,
    const std::vector<SkinJoint> &joints, const std::vector<SkeletalCurve> &curves,
    const std::function<bool()> &cancel)
{
    RawSkeleton rawSkeleton;
    std::vector<std::vector<unsigned>> children(rest.size());
    std::vector<unsigned> roots;
    for (unsigned i = 0; i < rest.size(); ++i)
    {
        const int parent = rest[i].Parent;
        (parent < 0 ? roots : children.at(size_t(parent))).push_back(i);
    }
    const auto populate = [&](auto &&self, auto &out, unsigned index) -> void {
        const auto &r = rest[index];
        out.name = r.ID.c_str();
        out.transform.translation = {r.Translation.x, r.Translation.y, r.Translation.z};
        out.transform.rotation = {r.Rotation.x, r.Rotation.y, r.Rotation.z, r.Rotation.w};
        out.transform.scale = {r.Scale.x, r.Scale.y, r.Scale.z};
        out.children.resize(children[index].size());
        for (unsigned i = 0; i < out.children.size(); ++i)
            self(self, out.children[i], children[index][i]);
    };
    rawSkeleton.roots.resize(roots.size());
    for (unsigned i = 0; i < roots.size(); ++i)
        populate(populate, rawSkeleton.roots[i], roots[i]);
    auto skeleton = SkeletonBuilder{}(rawSkeleton);
    Check(skeleton && size_t(skeleton->num_joints()) == rest.size(), "Could not construct ozz skeleton");
    for (unsigned i = 0; i < rest.size(); ++i)
        Check(rest[i].ID == skeleton->joint_names()[i], "Unexpected ozz skeleton traversal order");

    std::set<float> starts{0};
    float end = 0;
    for (const auto &curve : curves)
    {
        end = std::max(end, curve.Times.back());
        if (curve.Interpolation == CurveInterpolation::Step)
            starts.insert(curve.Times.begin() + 1, curve.Times.end());
    }
    Check(end > 0 && starts.size() <= 256, "Skeletal clip requires positive length and at most 255 step boundaries");
    std::string bytes = "HZSKEL02";
    UInt(bytes, 1700);
    Float(bytes, end);
    UInt(bytes, unsigned(rest.size()));
    UInt(bytes, unsigned(joints.size()));
    UInt(bytes, unsigned(starts.size()));
    UInt(bytes, unsigned(name.size()));
    bytes += name;
    for (const auto &joint : joints)
    {
        UInt(bytes, joint.Track);
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                Float(bytes, joint.InverseBind[c][r]);
    }
    Archive(bytes, *skeleton);
    size_t keys = 0;
    for (auto at = starts.begin(); at != starts.end(); ++at)
    {
        CheckCancelled(cancel);
        const float start = *at;
        const float stop = std::next(at) == starts.end() ? end : *std::next(at);
        RawAnimation raw;
        raw.duration = stop > start ? stop - start : 1.f;
        raw.tracks.resize(rest.size());
        for (const auto &curve : curves)
        {
            CheckCancelled(cancel);
            auto &track = raw.tracks[curve.Track];
            auto va = Evaluate(curve, start);
            Append(track, curve.Property, 0.f, va);
            if (curve.Interpolation == CurveInterpolation::Step || stop == start)
                continue;
            float a = start;
            for (auto key = std::upper_bound(curve.Times.begin(), curve.Times.end(), start);
                 a < stop; ++key)
            {
                const float b = key == curve.Times.end() ? stop : std::min(*key, stop);
                const auto vb = Evaluate(curve, b);
                Subdivide(curve, track, start, a, b, va, vb, 0, keys);
                a = b;
                va = vb;
                if (b == stop) break;
            }
        }
        for (unsigned i = 0; i < rest.size(); ++i)
        {
            auto &track = raw.tracks[i];
            const auto &r = rest[i];
            if (track.translations.empty()) Append(track, SkeletalProperty::Translation, 0, {r.Translation, 0});
            if (track.scales.empty()) Append(track, SkeletalProperty::Scale, 0, {r.Scale, 0});
            if (track.rotations.empty()) Append(track, SkeletalProperty::Rotation, 0,
                {r.Rotation.x, r.Rotation.y, r.Rotation.z, r.Rotation.w});
        }
        auto animation = AnimationBuilder{}(raw);
        Check(bool(animation), "Could not compress skeletal clip with ozz");
        // AnimationBuilder inserts a key at duration and multiplies by
        // 1/duration. The rounded product can be one float short of 1.
        // We own this mutable animation. ozz exposes only a const view.
        const auto times = animation->timepoints();
        if (!times.empty() && times.back() == std::nextafter(1.f, 0.f))
            const_cast<float&>(times.back()) = 1.f;
        VerifyCompression(*animation, raw, curves, rest, start, stop, cancel);
        Float(bytes, start);
        Float(bytes, raw.duration);
        Archive(bytes, *animation);
        // ozz uses quantized smallest-three rotations, including for constant
        // tracks. Preserve the exact local constant once per segment. Continuous
        // channels and hierarchy evaluation still run through the ozz jobs.
        for (const auto &track : raw.tracks)
        {
            unsigned mask = 0;
            if (track.translations.size() == 1) mask |= 1;
            if (track.rotations.size() == 1) mask |= 2;
            if (track.scales.size() == 1) mask |= 4;
            bytes += char(mask);
            if (mask & 1)
            {
                const auto &v = track.translations.front().value;
                for (float axis : {v.x, v.y, v.z}) Float(bytes, axis);
            }
            if (mask & 2)
            {
                const auto &q = track.rotations.front().value;
                for (float axis : {q.x, q.y, q.z, q.w}) Float(bytes, axis);
            }
            if (mask & 4)
            {
                const auto &v = track.scales.front().value;
                for (float axis : {v.x, v.y, v.z}) Float(bytes, axis);
            }
        }
        Check(bytes.size() <= SkeletalPayloadLimit, "Cooked skeletal artifact exceeds 8 MiB");
    }
    SkeletalAnimation checked(bytes);
    return bytes;
}
}
