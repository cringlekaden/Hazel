#include "hzpch.h"
#include "SkeletalAnimation.h"
#include "Hazel/Assets/AssetData.h"
#include <ozz/animation/runtime/blending_job.h>
#include <ozz/animation/runtime/ik_two_bone_job.h>
#include <ozz/base/maths/simd_quaternion.h>
#include <glm/gtc/quaternion.hpp>
#include <set>
#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/local_to_model_job.h>
#include <ozz/animation/runtime/sampling_job.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/base/io/archive.h>
#include <ozz/base/io/stream.h>
#include <ozz/base/maths/simd_math.h>
#include <ozz/base/maths/soa_transform.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/constants.hpp>
#include <stdexcept>

namespace Hazel
{
namespace
{
void Check(bool valid, const char *message)
{
    if (!valid)
        throw std::runtime_error(message);
}

struct Reader
{
    std::string_view Bytes;

    std::string_view Take(size_t count)
    {
        Check(count <= Bytes.size(), "Truncated skeletal artifact");
        auto result = Bytes.substr(0, count);
        Bytes.remove_prefix(count);
        return result;
    }
    unsigned UInt(unsigned count = 4)
    {
        unsigned value = 0;
        const auto bytes = Take(count);
        for (unsigned i = 0; i < count; ++i)
            value |= unsigned(uint8_t(bytes[i])) << (i * 8);
        return value;
    }
    float Float()
    {
        const auto bits = UInt();
        float value;
        std::memcpy(&value, &bits, sizeof(value));
        Check(std::isfinite(value), "Nonfinite skeletal value");
        return value;
    }
};

Reader ArchiveFields(std::string_view bytes, std::string_view tag, unsigned version)
{
    Reader reader{bytes};
    Check(reader.UInt(1) == ozz::kLittleEndian && reader.Take(tag.size()) == tag &&
        reader.UInt(1) == 0 && reader.UInt() == version, "Unsupported ozz archive encoding/version");
    return reader;
}

void CheckSkeleton(std::string_view bytes, unsigned tracks)
{
    auto reader = ArchiveFields(bytes, "ozz-skeleton", 2);
    Check(reader.UInt() == tracks, "ozz skeleton track count mismatch");
    const auto names = reader.Take(reader.UInt());
    Check(!names.empty() && names.back() == '\0' &&
        std::count(names.begin(), names.end(), '\0') == tracks, "Invalid ozz skeleton names");
    for (unsigned i = 0; i < tracks; ++i)
    {
        const auto parent = reader.UInt(2);
        Check(parent == 65535 || parent < i, "Invalid ozz skeleton parent");
    }
    for (unsigned i = 0; i < ((tracks + 3) / 4) * 40; ++i)
        reader.Float();
    Check(reader.Bytes.empty(), "Trailing ozz skeleton bytes");
}

void CheckAnimation(std::string_view bytes, unsigned tracks, float duration)
{
    auto reader = ArchiveFields(bytes, "ozz-animation", 7);
    Check(reader.Float() == duration && reader.UInt() == tracks, "ozz clip timing or track mismatch");
    const auto nameBytes = reader.UInt();
    const auto timeCount = reader.UInt();
    Check(timeCount >= 2 && timeCount <= 65535, "Invalid ozz timepoint count");
    unsigned counts[3];
    for (auto &count : counts)
        count = reader.UInt();
    for (int i = 0; i < 6; ++i)
        Check(reader.UInt() == 0, "Unexpected ozz seek iframe");
    reader.Take(nameBytes);
    std::vector<float> times(timeCount);
    for (unsigned i = 0; i < timeCount; ++i)
    {
        times[i] = reader.Float();
        Check(i ? times[i] > times[i - 1] : times[i] == 0, "Invalid ozz timepoint order");
    }
    Check(times.back() == 1, "Invalid ozz final timepoint");

    const unsigned padded = (tracks + 3) & ~3u;
    for (unsigned component = 0; component < 3; ++component)
    {
        const auto count = counts[component];
        const unsigned width = timeCount <= 255 ? 1 : 2;
        Check(count >= 2 * padded && count <= reader.Bytes.size() / (width + 8),
            "Invalid ozz key count");
        std::vector<unsigned> ratios(count);
        for (auto &ratio : ratios)
        {
            ratio = reader.UInt(width);
            Check(ratio < timeCount, "Invalid ozz key time index");
        }
        std::vector<unsigned> active(count, padded);
        unsigned previousRatio = 0;
        for (unsigned i = 0; i < count; ++i)
        {
            const auto previous = reader.UInt(2);
            if (i < padded)
            {
                Check(!previous && !ratios[i], "Invalid ozz track start");
                active[i] = i;
                continue;
            }
            Check(previous != 0 && previous <= i, "Invalid ozz key chain");
            const auto link = i - previous;
            Check(active[link] < padded && ratios[i] > ratios[link] && ratios[link] >= previousRatio &&
                (i >= 2 * padded || link == i - padded), "Invalid ozz key order");
            previousRatio = ratios[link];
            active[i] = active[link];
            active[link] = padded;
        }
        for (unsigned i = 0; i < count; ++i)
            Check(active[i] == padded || ratios[i] == timeCount - 1, "Invalid ozz track end");
        Check(reader.Float() == 1.f, "Invalid ozz iframe interval");
        if (component == 1)
            reader.Take(size_t(count) * 6);
        else
            for (size_t i = 0; i < size_t(count) * 3; ++i)
                Check((reader.UInt(2) & 0x7c00) != 0x7c00, "Nonfinite ozz vector key");
    }
    Check(reader.Bytes.empty(), "Trailing ozz animation bytes");
}

template <class T> void Load(std::string_view bytes, T &value)
{
    ozz::io::MemoryStream stream;
    Check(stream.Write(bytes.data(), bytes.size()) == bytes.size() &&
          stream.Seek(0, ozz::io::Stream::kSet) == 0, "Could not stage ozz archive");
    ozz::io::IArchive archive(&stream);
    archive >> value;
}
}

struct SkeletalAnimation::Data
{
    struct LocalConstants
    {
        unsigned Mask = 0;
        glm::vec3 Translation{}, Scale{1};
        glm::vec4 Rotation{0, 0, 0, 1};
    };
    struct Segment
    {
        float Start;
        ozz::animation::Animation Animation;
        std::vector<LocalConstants> Constants;
    };
    SkeletalClipInfo Info;
    std::string RigFingerprint;
    ozz::animation::Skeleton Skeleton;
    std::vector<Segment> Clips;
};

SkeletalAnimation::SkeletalAnimation(std::string_view bytes) : m_Data(std::make_unique<Data>())
{
    Reader reader{bytes};
    const auto header = reader.Take(8);
    Check(bytes.size() <= SkeletalPayloadLimit && (header == "HZSKEL01" || header == "HZSKEL02") &&
        reader.UInt() == 1700, "Unsupported skeletal artifact or ozz codec");
    auto &info = m_Data->Info;
    info.Duration = reader.Float();
    info.Tracks = reader.UInt();
    const auto jointCount = reader.UInt();
    const auto segments = reader.UInt();
    const auto nameSize = reader.UInt();
    Check(info.Duration > 0 && info.Tracks && info.Tracks <= SkeletalRigNodeLimit &&
        jointCount && jointCount <= info.Tracks && segments && segments <= 256 &&
        nameSize && nameSize <= 256, "Invalid skeletal artifact counts");
    info.Name = reader.Take(nameSize);
    std::vector<bool> bound(info.Tracks);
    for (unsigned i = 0; i < jointCount; ++i)
    {
        SkinJoint joint;
        joint.Track = reader.UInt();
        Check(joint.Track < info.Tracks && !bound[joint.Track], "Invalid skin joint mapping");
        bound[joint.Track] = true;
        for (auto column = 0; column < 4; ++column)
            for (auto row = 0; row < 4; ++row)
                joint.InverseBind[column][row] = reader.Float();
        const auto &m = joint.InverseBind;
        const float det = glm::determinant(glm::mat3(m));
        Check(m[0][3] == 0 && m[1][3] == 0 && m[2][3] == 0 && m[3][3] == 1 &&
            std::isfinite(det) && std::abs(det) > 1e-12f, "Invalid inverse bind transform");
        info.Joints.push_back(joint);
    }
    const auto skeleton = reader.Take(reader.UInt());
    CheckSkeleton(skeleton, info.Tracks);
    m_Data->RigFingerprint = AssetHash(skeleton);
    Load(skeleton, m_Data->Skeleton);
    for (unsigned i = 0; i < segments; ++i)
    {
        const auto start = reader.Float();
        const auto duration = reader.Float();
        Check((i ? start > m_Data->Clips.back().Start : start == 0) && start <= info.Duration &&
            duration > 0, "Invalid skeletal segment timing");
        if (i)
        {
            const auto &previous = m_Data->Clips.back();
            Check(start - previous.Start == previous.Animation.duration(), "Skeletal segment gap");
        }
        const auto clip = reader.Take(reader.UInt());
        CheckAnimation(clip, info.Tracks, duration);
        m_Data->Clips.push_back({start, {}, {}});
        auto &segment = m_Data->Clips.back();
        Load(clip, segment.Animation);
        if (header == "HZSKEL02")
        {
            segment.Constants.resize(info.Tracks);
            for (auto &local : segment.Constants)
            {
                local.Mask = reader.UInt(1);
                Check(local.Mask <= 7, "Invalid skeletal constant mask");
                if (local.Mask & 1)
                    for (int c = 0; c < 3; ++c) local.Translation[c] = reader.Float();
                if (local.Mask & 2)
                {
                    for (int c = 0; c < 4; ++c) local.Rotation[c] = reader.Float();
                    Check(std::abs(glm::dot(local.Rotation, local.Rotation) - 1) <= 0.0001f,
                        "Invalid skeletal constant rotation");
                }
                if (local.Mask & 4)
                    for (int c = 0; c < 3; ++c)
                    {
                        local.Scale[c] = reader.Float();
                        Check(std::abs(local.Scale[c]) >= 1e-6f, "Invalid skeletal constant scale");
                    }
            }
        }
    }
    const auto &last = m_Data->Clips.back();
    Check(reader.Bytes.empty() && (last.Start == info.Duration ||
        info.Duration - last.Start == last.Animation.duration()), "Invalid skeletal clip end");
}

SkeletalAnimation::~SkeletalAnimation() = default;
const SkeletalClipInfo &SkeletalAnimation::Info() const { return m_Data->Info; }
const std::string &SkeletalAnimation::RigFingerprint() const { return m_Data->RigFingerprint; }

std::string EncodeSkeletalLibrary(const std::vector<SkeletalClipPayload> &clips)
{
    Check(!clips.empty() && clips.size() <= 64, "Skeletal libraries support 1–64 clips");
    const bool remapped = std::any_of(clips.begin(), clips.end(), [](const auto &clip) {
        return !clip.SourceID.empty() && clip.SourceID != clip.ID;
    });
    std::string bytes = remapped ? "HZSLIB02" : "HZSLIB01";
    const auto appendInt = [&](uint32_t value) {
        for (unsigned i = 0; i < 4; ++i)
            bytes += char(value >> (i * 8));
    };
    appendInt(uint32_t(clips.size()));
    for (const auto &clip : clips)
    {
        const auto digest = ReadDigest(clip.ID);
        Check(bytes.size() + digest.size() * (remapped ? 2 : 1) + 4 + clip.Bytes.size() <= SkeletalPayloadLimit,
            "Skeletal library exceeds the native payload budget");
        bytes.append(reinterpret_cast<const char *>(digest.data()), digest.size());
        if (remapped)
        {
            const auto source = clip.SourceID.empty() ? digest : ReadDigest(clip.SourceID);
            bytes.append(reinterpret_cast<const char *>(source.data()), source.size());
        }
        appendInt(uint32_t(clip.Bytes.size()));
        bytes += clip.Bytes;
    }
    return bytes;
}

static SkeletalClipLibrary ReadLibrary(std::string_view bytes, std::vector<SkeletalClipPayload> *payloads)
{
    const bool remapped = bytes.substr(0, 8) == "HZSLIB02";
    if (!remapped && bytes.substr(0, 8) != "HZSLIB01")
    {
        const auto id = AssetHash(bytes);
        auto clip = std::make_shared<SkeletalAnimation>(bytes);
        if (payloads)
            payloads->push_back({id, std::string(bytes)});
        return {{id, std::move(clip)}};
    }
    Check(bytes.size() <= SkeletalPayloadLimit, "Skeletal library exceeds the native payload budget");
    Reader reader{bytes.substr(8)};
    const auto count = reader.UInt();
    Check(count && count <= 64, "Invalid skeletal library clip count");
    std::set<std::string> ids, sources;
    SkeletalClipLibrary clips;
    for (unsigned i = 0; i < count; ++i)
    {
        ContentDigest digest;
        const auto encoded = reader.Take(digest.size());
        std::memcpy(digest.data(), encoded.data(), digest.size());
        auto id = DigestText(digest);
        Check(ids.insert(id).second, "Skeletal library contains ambiguous identical clip identities");
        std::string source;
        if (remapped)
        {
            const auto raw = reader.Take(digest.size());
            std::memcpy(digest.data(), raw.data(), digest.size());
            source = DigestText(digest);
            Check(sources.insert(source).second, "Skeletal library contains ambiguous source curves");
        }
        const auto payload = reader.Take(reader.UInt());
        auto clip = std::make_shared<SkeletalAnimation>(payload);
        if (payloads)
            payloads->push_back({id, std::string(payload), source});
        if (!clips.empty())
        {
            const auto &base = *clips.front().Animation;
            Check(clip->RigFingerprint() == base.RigFingerprint(), "Skeletal library contains incompatible rigs");
            const auto &joints = clip->Info().Joints;
            Check(joints.size() == base.Info().Joints.size(), "Skeletal library skin binding differs by clip");
            for (size_t joint = 0; joint < joints.size(); ++joint)
                Check(joints[joint].Track == base.Info().Joints[joint].Track &&
                    joints[joint].InverseBind == base.Info().Joints[joint].InverseBind,
                    "Skeletal library inverse binds differ by clip");
        }
        clips.push_back({std::move(id), std::move(clip), std::move(source)});
    }
    Check(reader.Bytes.empty(), "Trailing skeletal library bytes");
    return clips;
}

SkeletalClipLibrary DecodeSkeletalLibrary(std::string_view bytes)
{
    return ReadLibrary(bytes, nullptr);
}

bool ReconcileSkeletalLibrary(const SkeletalClipLibrary &previous, const SkeletalClipLibrary &incoming,
                              std::string &candidate)
{
    Check(!incoming.empty() && !previous.empty() && previous.front().Animation->RigFingerprint() ==
          incoming.front().Animation->RigFingerprint(), "Reimport rejected: skeletal rig changed");
    const auto sourceID = [](const auto &clip) -> const std::string& {
        return clip.SourceID.empty() ? clip.ID : clip.SourceID;
    };
    std::vector<const SkeletalLibraryClip*> bindings(incoming.size(), nullptr);
    auto claim = [&](const auto &old, size_t index) {
        Check(!bindings[index], "Reimport conflict: multiple clips map to the same take");
        bindings[index] = &old;
    };
    std::vector<const SkeletalLibraryClip*> edited;
    for (const auto &old : previous)
    {
        const auto found = std::find_if(incoming.begin(), incoming.end(), [&](const auto &clip) {
            return sourceID(old) == sourceID(clip);
        });
        if (found != incoming.end())
            claim(old, size_t(found - incoming.begin()));
        else
            edited.push_back(&old);
    }
    for (const auto *old : edited)
    {
        const auto &name = old->Animation->Info().Name;
        const auto sameName = [&](const auto &clip) { return clip.Animation->Info().Name == name; };
        // "Clip N" can be a generated array index. It cannot establish correspondence.
        const bool ordinal = name.rfind("Clip ", 0) == 0 && name.size() > 5 &&
            name.find_first_not_of("0123456789", 5) == std::string::npos;
        if (ordinal || std::count_if(previous.begin(), previous.end(), sameName) != 1 ||
            std::count_if(incoming.begin(), incoming.end(), sameName) != 1)
            throw std::runtime_error("Reimport conflict: skeletal clip changed or disappeared: " + name +
                ". Give edited takes unique stable names, or import separately and rebind.");
        const auto found = std::find_if(incoming.begin(), incoming.end(), sameName);
        claim(*old, size_t(found - incoming.begin()));
    }
    std::set<std::string> ids;
    bool remapped = false;
    for (size_t i = 0; i < incoming.size(); ++i)
    {
        const auto &id = bindings[i] ? bindings[i]->ID : incoming[i].ID;
        Check(ids.insert(id).second, "Reimport conflict: new clip collides with an accepted binding ID");
        remapped |= id != incoming[i].ID;
    }
    if (remapped)
    {
        std::vector<SkeletalClipPayload> payloads;
        ReadLibrary(candidate, &payloads);
        for (size_t i = 0; i < bindings.size(); ++i)
        {
            payloads[i].SourceID = sourceID(incoming[i]);
            if (bindings[i])
                payloads[i].ID = bindings[i]->ID;
        }
        candidate = EncodeSkeletalLibrary(payloads);
    }
    return remapped;
}

SkeletalClipLibrary ReadStandaloneClips(const std::filesystem::path &file)
{
    const auto bytes = ReadAssetBytes(file, SkeletalPayloadLimit + 72);
    const std::string_view view(bytes), payload = view.size() >= 72 ? view.substr(72) : std::string_view{};
    Check(view.substr(0, 8) == "HZCLIP01" && !payload.empty() &&
        view.substr(8, 64) == AssetHash(payload), "Standalone skeletal clip digest or envelope is invalid");
    return DecodeSkeletalLibrary(payload);
}

class SkeletalLocalPose
{
public:
    std::vector<ozz::math::SoaTransform> Transforms;
};

static void BlendLocalPoses(const std::vector<ozz::math::SoaTransform>& previous,
                            const std::vector<ozz::math::SoaTransform>& current,
                            ozz::span<const ozz::math::SoaTransform> rest, float weight,
                            std::vector<ozz::math::SoaTransform>& output)
{
    ozz::animation::BlendingJob::Layer layers[2];
    layers[0].weight = 1 - weight;
    layers[0].transform = ozz::make_span(previous);
    layers[1].weight = weight;
    layers[1].transform = ozz::make_span(current);
    ozz::animation::BlendingJob blend;
    blend.layers = ozz::make_span(layers);
    blend.rest_pose = rest;
    blend.output = ozz::make_span(output);
    Check(blend.Run(), "ozz local pose blending failed");
}

int SkeletalAnimation::ParentTrack(unsigned track) const
{
    const auto parents = m_Data->Skeleton.joint_parents();
    return track < parents.size() ? parents[track] : -1;
}

std::vector<std::string_view> SkeletalAnimation::NodeKeys() const
{
    const auto names = m_Data->Skeleton.joint_names();
    return {names.begin(), names.end()};
}

std::optional<std::array<unsigned, 3>> SkeletalAnimation::ResolveReachChain(const TwoBoneReach& node) const
{
    const auto keys = NodeKeys();
    const auto parents = m_Data->Skeleton.joint_parents();
    std::array<unsigned, 3> chain{};
    for (size_t i = 0; i < chain.size(); ++i)
    {
        const auto joint = std::find(keys.begin(), keys.end(), node.Joints[i]);
        if (joint == keys.end()) return {};
        chain[i] = unsigned(joint - keys.begin());
        if (i && parents[chain[i]] != int(chain[i - 1])) return {};
    }
    return chain;
}

namespace
{
glm::dvec2 TurnXZ(glm::dvec2 value, double yaw)
{
    const auto c = std::cos(yaw), s = std::sin(yaw);
    return {c * value.x + s * value.y, -s * value.x + c * value.y};
}

// Binary composition also handles a tick spanning many complete cycles.
PlanarMotion Repeat(PlanarMotion cycle, double count)
{
    PlanarMotion result;
    while (count >= 1)
    {
        if (std::fmod(count, 2.) != 0)
            result = result.Compose(cycle);
        count = std::floor(count * .5);
        if (count >= 1)
            cycle = cycle.Compose(cycle);
    }
    return result;
}
}

PlanarMotion PlanarMotion::Compose(const PlanarMotion& right) const
{
    return {Translation + TurnXZ(right.Translation, Yaw), Yaw + right.Yaw};
}

PlanarMotion PlanarMotion::Inverse() const
{
    return {TurnXZ(-Translation, -Yaw), -Yaw};
}

struct SkeletalPlayback::Trajectory
{
    ClipRootMotion Settings;
    unsigned Track = 0;
    PlanarMotion OriginInverse, Cycle;
    std::vector<std::pair<double, double>> YawAnchors;
    std::optional<PlanarMotion> AtCurrentTime;
};

struct SkeletalPlayback::Scratch
{
    explicit Scratch(unsigned tracks)
        : Context(tracks), Locals((tracks + 3) / 4), Blended(Locals.size()), Models(tracks), Output(tracks) {}
    ozz::animation::SamplingJob::Context Context;
    std::vector<ozz::math::SoaTransform> Locals, Blended;
    std::vector<ozz::math::Float4x4> Models;
    std::vector<glm::mat4> Output;
};

SkeletalPlayback::SkeletalPlayback(std::shared_ptr<const SkeletalAnimation> asset)
    : m_Asset(std::move(asset)), m_Scratch(std::make_unique<Scratch>(Info().Tracks)) {}
SkeletalPlayback::~SkeletalPlayback() = default;

void SkeletalPlayback::SetRootMotion(const ClipRootMotion& settings)
{
    m_Trajectory.reset();
    if (settings.Node.empty())
        return;
    const auto names = m_Asset->NodeKeys();
    const auto root = std::find(names.begin(), names.end(), settings.Node);
    Check(root != names.end() && std::isfinite(settings.RigToActorYaw), "Invalid locomotion root or axis basis");

    auto trajectory = std::make_unique<Trajectory>();
    trajectory->Settings = settings;
    trajectory->Track = unsigned(root - names.begin());
    m_Trajectory = std::move(trajectory);
    const double savedTime = m_Time;
    try
    {
        Seek(0);
        m_Trajectory->OriginInverse = RawTrajectory().Inverse();
        auto& anchors = m_Trajectory->YawAnchors;
        // Cooked key times and segment boundaries define successive shortest-arc
        // yaw branches. The exact endpoint is sampled before wrapping to zero.
        for (const auto& segment : m_Asset->m_Data->Clips)
            for (const float ratio : segment.Animation.timepoints())
            {
                const double time = std::min(double(Info().Duration),
                    double(segment.Start) + double(segment.Animation.duration()) * ratio);
                if (!anchors.empty() && time <= anchors.back().first)
                    continue;
                m_Time = time;
                const auto raw = RawTrajectory();
                const double last = anchors.empty() ? raw.Yaw : anchors.back().second;
                anchors.emplace_back(time, last + std::remainder(raw.Yaw - last, glm::two_pi<double>()));
            }
        Seek(Info().Duration);
        m_Trajectory->Cycle = LocalTrajectory();
    }
    catch (...)
    {
        m_Trajectory.reset();
        Seek(savedTime);
        throw;
    }
    Seek(savedTime);
}

PlanarMotion SkeletalPlayback::RawTrajectory()
{
    SampleLocals();
    const auto& model = BuildModels(false)[m_Trajectory->Track];
    const auto right = glm::normalize(glm::dvec3(model[0]));
    const auto forward = glm::normalize(glm::dvec3(model[2]));
    // The closest planar rotation uses both horizontal basis columns. This
    // retains a heading when one column points vertically (e.g. a rig helper).
    const double sine = forward.x - right.z, cosine = right.x + forward.z;
    Check(std::isfinite(model[3].x) && std::isfinite(model[3].z) &&
          std::hypot(sine, cosine) > 1e-6, "Locomotion root has no finite planar heading");
    return {{model[3].x, model[3].z}, std::atan2(sine, cosine)};
}

PlanarMotion SkeletalPlayback::LocalTrajectory()
{
    auto& trajectory = *m_Trajectory;
    if (!trajectory.AtCurrentTime)
    {
        auto raw = RawTrajectory();
        const auto& anchors = trajectory.YawAnchors;
        const auto after = std::upper_bound(anchors.begin(), anchors.end(), m_Time,
            [](double time, const auto& anchor) { return time < anchor.first; });
        const auto reference = (after == anchors.begin() ? anchors.begin() : std::prev(after))->second;
        raw.Yaw = reference + std::remainder(raw.Yaw - reference, glm::two_pi<double>());
        trajectory.AtCurrentTime = raw.Compose(trajectory.OriginInverse);
    }
    return *trajectory.AtCurrentTime;
}

PlanarMotion SkeletalPlayback::InspectTrajectory()
{
    if (!m_Trajectory) return {};
    const auto value = LocalTrajectory();
    return {TurnXZ(value.Translation, m_Trajectory->Settings.RigToActorYaw), value.Yaw};
}

PlanarMotion SkeletalPlayback::AdvanceRoot(double seconds)
{
    if (!m_Trajectory || m_Trajectory->Settings.Policy != RootPolicy::Extract ||
        !(std::isfinite(m_Time + seconds) && seconds > 0))
    {
        Advance(seconds);
        return {};
    }
    const auto before = LocalTrajectory();
    const double wraps = m_Loop ? std::floor((m_Time + seconds) / double(Info().Duration)) : 0;
    Advance(seconds);
    const auto delta = before.Inverse().Compose(Repeat(m_Trajectory->Cycle, wraps)).Compose(LocalTrajectory());
    return {TurnXZ(delta.Translation, m_Trajectory->Settings.RigToActorYaw), delta.Yaw};
}

PlanarMotion SkeletalPlayback::AdvanceRootTo(double endpoint, double wraps)
{
    if (!m_Trajectory || m_Trajectory->Settings.Policy != RootPolicy::Extract)
    {
        Seek(endpoint);
        return {};
    }
    const auto before = LocalTrajectory();
    Seek(endpoint);
    const auto delta = before.Inverse().Compose(Repeat(m_Trajectory->Cycle, wraps)).Compose(LocalTrajectory());
    return {TurnXZ(delta.Translation, m_Trajectory->Settings.RigToActorYaw), delta.Yaw};
}

void SkeletalPlayback::Seek(double seconds)
{
    if (std::isfinite(seconds))
        m_Time = std::clamp(seconds, 0., double(Info().Duration));
    m_Scratch->Context.Invalidate();
    if (m_Trajectory) m_Trajectory->AtCurrentTime.reset();
}

void SkeletalPlayback::Advance(double seconds)
{
    const double time = m_Time + seconds;
    if (std::isfinite(time) && seconds > 0)
    {
        if (m_Trajectory) m_Trajectory->AtCurrentTime.reset();
        m_Time = m_Loop ? std::fmod(time, double(Info().Duration)) :
            std::min(time, double(Info().Duration));
    }
}

void SkeletalPlayback::Reset() { Seek(0); }
void SkeletalPlayback::Step() { Seek(m_Time + 1. / 60.); }

void SkeletalPlayback::SampleLocals()
{
    const auto &data = *m_Asset->m_Data;
    const auto segment = std::upper_bound(data.Clips.begin(), data.Clips.end(), m_Time,
        [](double time, const auto &clip) { return time < clip.Start; }) - 1;
    auto &scratch = *m_Scratch;
    ozz::animation::SamplingJob sample;
    sample.animation = &segment->Animation;
    sample.context = &scratch.Context;
    sample.ratio = float((m_Time - segment->Start) / segment->Animation.duration());
    sample.output = ozz::make_span(scratch.Locals);
    Check(sample.Run(), "ozz animation sampling failed");
    for (unsigned i = 0; i < segment->Constants.size(); ++i)
    {
        const auto &exact = segment->Constants[i];
        auto &local = scratch.Locals[i / 4];
        const auto set = [&](auto &lanes, float value) {
            lanes = ozz::math::SetI(lanes, ozz::math::simd_float4::Load1(value), int(i % 4));
        };
        if (exact.Mask & 1)
        {
            set(local.translation.x, exact.Translation.x);
            set(local.translation.y, exact.Translation.y);
            set(local.translation.z, exact.Translation.z);
        }
        if (exact.Mask & 2)
        {
            set(local.rotation.x, exact.Rotation.x);
            set(local.rotation.y, exact.Rotation.y);
            set(local.rotation.z, exact.Rotation.z);
            set(local.rotation.w, exact.Rotation.w);
        }
        if (exact.Mask & 4)
        {
            set(local.scale.x, exact.Scale.x);
            set(local.scale.y, exact.Scale.y);
            set(local.scale.z, exact.Scale.z);
        }
    }
}

void SkeletalPlayback::SampleResidual()
{
    if (!m_Trajectory || m_Trajectory->Settings.Policy == RootPolicy::KeepInPose)
    {
        SampleLocals();
        return;
    }
    // If the trajectory was cached by the fixed tick, the scratch pose may
    // belong to a separate sample or already have had its trajectory removed.
    const auto correction = LocalTrajectory().Inverse();
    SampleLocals();
    const float c = float(std::cos(correction.Yaw * .5)), s = float(std::sin(correction.Yaw * .5));
    const auto parents = m_Asset->m_Data->Skeleton.joint_parents();
    for (unsigned track = 0; track < unsigned(parents.size()); ++track)
    {
        if (parents[track] != ozz::animation::Skeleton::kNoParent)
            continue;
        const int lane = int(track % 4);
        auto& local = m_Scratch->Locals[track / 4];
        const auto get = [lane](auto lanes) {
            alignas(16) float values[4];
            ozz::math::StorePtrU(lanes, values);
            return values[lane];
        };
        const auto set = [lane](auto& lanes, float value) {
            lanes = ozz::math::SetI(lanes, ozz::math::simd_float4::Load1(value), lane);
        };
        const auto translation = correction.Translation +
            TurnXZ({get(local.translation.x), get(local.translation.z)}, correction.Yaw);
        set(local.translation.x, float(translation.x));
        set(local.translation.z, float(translation.y));
        const float x = get(local.rotation.x), y = get(local.rotation.y);
        const float z = get(local.rotation.z), w = get(local.rotation.w);
        set(local.rotation.x, c * x + s * z);
        set(local.rotation.y, c * y + s * w);
        set(local.rotation.z, c * z - s * x);
        set(local.rotation.w, c * w - s * y);
    }
}

const std::vector<glm::mat4> &SkeletalPlayback::BuildModels(bool blended)
{
    auto &scratch = *m_Scratch;
    ozz::animation::LocalToModelJob hierarchy;
    hierarchy.skeleton = &m_Asset->m_Data->Skeleton;
    hierarchy.input = ozz::make_span(blended ? scratch.Blended : scratch.Locals);
    hierarchy.output = ozz::make_span(scratch.Models);
    Check(hierarchy.Run(), "ozz local-to-model evaluation failed");
    for (unsigned i = 0; i < scratch.Output.size(); ++i)
        for (int c = 0; c < 4; ++c)
            ozz::math::StorePtrU(scratch.Models[i].cols[c], &scratch.Output[i][c].x);
    return scratch.Output;
}

const std::vector<glm::mat4> &SkeletalPlayback::Sample()
{
    SampleResidual();
    return BuildModels(false);
}

const std::vector<glm::mat4> &SkeletalPlayback::SampleBlend(SkeletalPlayback &destination, float weight)
{
    Check(m_Asset->RigFingerprint() == destination.m_Asset->RigFingerprint(),
        "Cannot blend incompatible skeletal rigs");
    Check(std::isfinite(weight) && weight >= 0 && weight <= 1, "Invalid skeletal blend weight");
    if (weight == 0) return Sample();
    if (weight == 1) return destination.Sample();
    SampleResidual();
    destination.SampleResidual();
    BlendLocalPoses(m_Scratch->Locals, destination.m_Scratch->Locals,
                    m_Asset->m_Data->Skeleton.joint_rest_poses(), weight, m_Scratch->Blended);
    return BuildModels(true);
}

void SkeletalPlayback::CopySnapshot(const SkeletalLocalPose& source, std::shared_ptr<SkeletalLocalPose>& result)
{
    if (!result) result = std::make_shared<SkeletalLocalPose>();
    result->Transforms = source.Transforms;
}

void SkeletalPlayback::BlendSnapshots(const SkeletalLocalPose& a, const SkeletalLocalPose& b, float weight,
                                      std::shared_ptr<SkeletalLocalPose>& result)
{
    if (!result) result = std::make_shared<SkeletalLocalPose>();
    result->Transforms.resize(a.Transforms.size());
    BlendLocalPoses(a.Transforms, b.Transforms, m_Asset->m_Data->Skeleton.joint_rest_poses(), weight, result->Transforms);
}

void SkeletalPlayback::CaptureLocalPose(std::shared_ptr<SkeletalLocalPose>& snapshot,
                                        SkeletalPlayback* destination, float weight)
{
    if (!snapshot) snapshot = std::make_shared<SkeletalLocalPose>();
    auto& transforms = snapshot->Transforms;
    transforms.resize(m_Scratch->Locals.size());
    if (destination && weight > 0)
    {
        Check(m_Asset->RigFingerprint() == destination->m_Asset->RigFingerprint(),
              "Cannot capture a pose from incompatible skeletal rigs");
        destination->SampleResidual();
        if (weight == 1)
        {
            transforms = destination->m_Scratch->Locals;
            return;
        }
        SampleResidual();
        BlendLocalPoses(m_Scratch->Locals, destination->m_Scratch->Locals,
                        m_Asset->m_Data->Skeleton.joint_rest_poses(), weight, transforms);
        return;
    }
    SampleResidual();
    transforms = m_Scratch->Locals;
}

const std::vector<glm::mat4>& SkeletalPlayback::SampleLocalPose(const SkeletalLocalPose& current,
                                                               const SkeletalLocalPose* previous, float alpha)
{
    if (!previous || alpha >= 1)
        m_Scratch->Blended = current.Transforms;
    else if (alpha <= 0)
        m_Scratch->Blended = previous->Transforms;
    else
        BlendLocalPoses(previous->Transforms, current.Transforms,
                        m_Asset->m_Data->Skeleton.joint_rest_poses(), alpha, m_Scratch->Blended);
    return BuildModels(true);
}

namespace
{
bool Finite(glm::vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool Similarity(const glm::mat4& matrix)
{
    for (const auto& column : {matrix[0], matrix[1], matrix[2], matrix[3]})
        if (!Finite(glm::vec3(column)) || !std::isfinite(column.w)) return false;
    const auto x = glm::vec3(matrix[0]), y = glm::vec3(matrix[1]), z = glm::vec3(matrix[2]);
    const float square = glm::dot(x, x), tolerance = square * .001f;
    return square > 1e-12f && square < 1e12f && glm::dot(glm::cross(x, y), z) > 0 &&
        std::abs(glm::dot(y, y) - square) <= tolerance && std::abs(glm::dot(z, z) - square) <= tolerance &&
        std::abs(glm::dot(x, y)) <= tolerance && std::abs(glm::dot(x, z)) <= tolerance &&
        std::abs(glm::dot(y, z)) <= tolerance;
}

glm::vec3 Perpendicular(glm::vec3 direction)
{
    const auto axis = std::abs(direction.y) < .8f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
    return glm::normalize(axis - direction * glm::dot(axis, direction));
}

bool CorrectJoint(std::vector<ozz::math::SoaTransform>& locals, unsigned track,
                  const ozz::math::SimdQuaternion& correction)
{
    auto& rotation = locals[track / 4].rotation;
    const auto lane = int(track % 4);
    const auto read = [lane](auto value) {
        float lanes[4];
        ozz::math::StorePtrU(value, lanes);
        return lanes[lane];
    };
    float q[4];
    ozz::math::StorePtrU(correction.xyzw, q);
    auto result = glm::quat(read(rotation.w), read(rotation.x), read(rotation.y), read(rotation.z)) *
        glm::quat(q[3], q[0], q[1], q[2]);
    const auto length = glm::length(result);
    if (!std::isfinite(length) || length < 1e-6f) return false;
    result /= length;
    const auto write = [lane](auto& values, float value) {
        values = ozz::math::SetI(values, ozz::math::simd_float4::Load1(value), lane);
    };
    write(rotation.x, result.x);
    write(rotation.y, result.y);
    write(rotation.z, result.z);
    write(rotation.w, result.w);
    return true;
}
}

void SkeletalPlayback::OffsetJoint(SkeletalLocalPose& pose, unsigned track, glm::vec3 modelDelta)
{
    const auto& models=SampleLocalPose(pose,nullptr,1);
    const int parent=m_Asset->ParentTrack(track);
    if (parent>=0 && !Similarity(models[unsigned(parent)])) return;
    const auto local=parent<0 ? modelDelta : glm::inverse(glm::mat3(models[unsigned(parent)]))*modelDelta;
    auto& t=pose.Transforms[track/4].translation;
    const int lane=int(track%4);
    const auto add=[lane](auto& v,float delta) {
        float lanes[4];
        ozz::math::StorePtrU(v,lanes);
        v=ozz::math::SetI(v,ozz::math::simd_float4::Load1(lanes[lane]+delta),lane);
    };
    add(t.x,local.x); add(t.y,local.y); add(t.z,local.z);
}

void SkeletalPlayback::AlignSole(SkeletalLocalPose& pose,unsigned track,const glm::mat4& animated,glm::vec3 normal,float weight)
{
    const auto& solved=SampleLocalPose(pose,nullptr,1)[track];
    if (!Similarity(solved) || !Similarity(animated) || weight<=0) return;
    // Preserve the animation's ankle orientation through the leg solve.
    glm::quat tilt(1,0,0,0);
    const auto axis=glm::cross(glm::vec3(0,1,0),normal);
    if (glm::length(axis)>1e-5f)
        tilt=glm::angleAxis(std::acos(glm::clamp(normal.y,-1.f,1.f)),glm::normalize(axis));
    const auto rotation=[](const glm::mat4& m) {
        return glm::quat_cast(glm::mat3(m)/glm::length(glm::vec3(m[0])));
    };
    const auto correction=glm::normalize(glm::inverse(rotation(solved))*tilt*rotation(animated));
    const auto q=glm::slerp(glm::quat(1,0,0,0),correction,weight);
    CorrectJoint(pose.Transforms,track,{ozz::math::simd_float4::Load(q.x,q.y,q.z,q.w)});
}

ReachDiagnostics SkeletalPlayback::ApplyReach(SkeletalLocalPose& pose, const TwoBoneReach& node, float weight,
                                              const std::array<unsigned, 3>& chain, const ReachInputs& inputs)
{
    ReachDiagnostics debug;
    const auto& models = SampleLocalPose(pose, nullptr, 1);
    const auto parent = m_Asset->m_Data->Skeleton.joint_parents()[chain[0]];
    if (parent >= 0 && !Similarity(models[unsigned(parent)]))
    {
        debug.Status = "Reach shoulder parent requires a finite, uniformly scaled, unmirrored transform";
        return debug;
    }
    for (size_t i = 0; i < chain.size(); ++i)
    {
        if (!Similarity(models[chain[i]]))
        {
            debug.Status = "Reach requires a finite, uniformly scaled, unmirrored joint chain";
            return debug;
        }
        debug.Original[i] = glm::vec3(models[chain[i]][3]);
    }
    debug.Solved = debug.Original;
    debug.HasLimb = true;
    if (!inputs.Target || !Finite(*inputs.Target) || !Finite(inputs.Pole) ||
        !std::isfinite(inputs.WorldUnitsPerModelUnit) || inputs.WorldUnitsPerModelUnit <= 0)
    {
        debug.Status = inputs.Error.empty() ? "Reach target or pole is missing or nonfinite" : inputs.Error;
        return debug;
    }
    debug.Target = *inputs.Target;
    debug.Pole = inputs.Pole;
    const auto target = debug.Target - debug.Original[0];
    const auto upper = debug.Original[1] - debug.Original[0];
    const auto lower = debug.Original[2] - debug.Original[1];
    const float a = glm::length(upper), b = glm::length(lower), distance = glm::length(target);
    debug.Residual = glm::length(debug.Target - debug.Original[2]) * inputs.WorldUnitsPerModelUnit;
    if (!std::isfinite(debug.Residual) || !std::isfinite(distance) || !std::isfinite(a + b) ||
        !std::isfinite(glm::length(inputs.Pole - debug.Original[0])))
    {
        debug.Residual = 0;
        debug.Status = "Reach input exceeds the finite working range";
        return debug;
    }
    debug.HasTarget = true;
    if (!std::isfinite(weight) || weight < 0 || weight > 1 ||
        !std::isfinite(node.MinAngle) || !std::isfinite(node.MaxAngle) ||
        node.MinAngle < 0 || node.MaxAngle > 180 || node.MinAngle > node.MaxAngle)
    {
        debug.Status = "Invalid reach weight or elbow limits";
        return debug;
    }
    if (weight == 0 || std::min(a, b) <= 1e-5f)
    {
        debug.Status = weight == 0 ? "Weight is zero" : "Reach chain has a zero-length segment";
        return debug;
    }

    const auto direction = distance > 1e-6f ? target / distance : upper / a;
    const auto pole = inputs.Pole - debug.Original[0];
    auto bend = pole - direction * glm::dot(direction, pole);
    bend = glm::length(bend) > 1e-4f * std::max(1.f, glm::length(pole)) ?
        glm::normalize(bend) : Perpendicular(direction);

    // The cross product points along the axis that opens the sampled elbow.
    auto axis = glm::cross(lower / b, upper / a);
    if (glm::length(axis) < .001f)
    {
        const auto along = upper / a;
        axis = glm::cross(along, bend);
        if (glm::length(axis) < .001f) axis = glm::cross(along, Perpendicular(along));
    }
    const auto midAxis = glm::normalize(glm::mat3(glm::inverse(models[chain[1]])) * axis);
    const auto distanceFor = [a, b](float degrees) {
        const float half = std::sin(glm::radians(degrees) * .5f);
        return std::sqrt((a - b) * (a - b) + 4 * a * b * half * half);
    };
    // Keep the solve clear of the folded and straight singularities.
    const float minimum = distanceFor(std::clamp(node.MinAngle, .2f, 179.8f));
    const float maximum = distanceFor(std::clamp(node.MaxAngle, .2f, 179.8f));
    const float soft = std::min(maximum - minimum, .02f * (a + b));
    const float softened = soft > 0 && distance > maximum - soft
        ? maximum - soft / (1.f + (distance - (maximum - soft)) / soft) : distance;
    const auto goal = debug.Original[0] + direction * std::clamp(softened, minimum, maximum);
    const auto simd = [](glm::vec3 vector) { return ozz::math::simd_float4::Load(vector.x, vector.y, vector.z, 0); };
    ozz::math::SimdQuaternion shoulder{}, elbow{};
    ozz::animation::IKTwoBoneJob solve;
    solve.target = simd(goal);
    solve.pole_vector = simd(bend);
    solve.mid_axis = simd(midAxis);
    solve.weight = weight;
    solve.start_joint = &m_Scratch->Models[chain[0]];
    solve.mid_joint = &m_Scratch->Models[chain[1]];
    solve.end_joint = &m_Scratch->Models[chain[2]];
    solve.start_joint_correction = &shoulder;
    solve.mid_joint_correction = &elbow;
    if (!solve.Run() || !CorrectJoint(m_Scratch->Blended, chain[0], shoulder) ||
        !CorrectJoint(m_Scratch->Blended, chain[1], elbow))
    {
        debug.Status = "Two-bone solver returned an invalid correction";
        return debug;
    }
    const auto& solved = BuildModels(true);
    for (const auto& matrix : solved)
        for (int column = 0; column < 4; ++column)
            if (!Finite(glm::vec3(matrix[column])) || !std::isfinite(matrix[column].w))
            {
                debug.Status = "Two-bone solver returned a nonfinite pose";
                return debug;
            }
    for (size_t i = 0; i < chain.size(); ++i)
        debug.Solved[i] = glm::vec3(solved[chain[i]][3]);
    const float residual = glm::length(debug.Target - debug.Solved[2]) * inputs.WorldUnitsPerModelUnit;
    if (!std::isfinite(residual) ||
        std::abs(glm::distance(debug.Solved[0], debug.Solved[1]) - a) > a * .002f ||
        std::abs(glm::distance(debug.Solved[1], debug.Solved[2]) - b) > b * .002f)
    {
        debug.Solved = debug.Original;
        debug.Status = "Reach correction exceeds the segment length tolerance";
        return debug;
    }
    pose.Transforms = m_Scratch->Blended;
    debug.Applied = true;
    debug.Residual = residual;
    debug.Status = weight < 1 ? "Weighted" : residual > .002f ? "Limited" : "Reached";
    return debug;
}

}
