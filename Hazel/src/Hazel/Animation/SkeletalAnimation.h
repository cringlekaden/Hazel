#pragma once

#include "SkeletalReach.h"
#include <glm/glm.hpp>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Hazel
{
inline constexpr unsigned SkeletalRigNodeLimit = 256;
inline constexpr size_t SkeletalPayloadLimit = 8 * 1024 * 1024;

struct SkinJoint
{
    unsigned Track = 0;
    glm::mat4 InverseBind{1};
};

struct SkeletalClipInfo
{
    std::string Name;
    float Duration = 0;
    unsigned Tracks = 0;
    std::vector<SkinJoint> Joints;
};

// The geometry asset guards the payload digest. This reader also checks the
// envelope and ozz archive allocation sizes before passing bytes to ozz.
class SkeletalAnimation
{
public:
    explicit SkeletalAnimation(std::string_view bytes);
    ~SkeletalAnimation();
    const SkeletalClipInfo &Info() const;
    const std::string &RigFingerprint() const;
    std::vector<std::string_view> NodeKeys() const;
    int ParentTrack(unsigned track) const;
    std::optional<std::array<unsigned, 3>> ResolveReachChain(const TwoBoneReach& node) const;

private:
    struct Data;
    std::unique_ptr<Data> m_Data;
    friend class SkeletalPlayback;
};

struct SkeletalLibraryClip
{
    std::string ID;
    std::shared_ptr<const SkeletalAnimation> Animation;
    std::string SourceID{}; // Empty when the stable ID is also the current curve digest.
};

using SkeletalClipLibrary = std::vector<SkeletalLibraryClip>;
struct SkeletalClipPayload
{
    std::string ID, Bytes;
    std::string SourceID{};
};
std::string EncodeSkeletalLibrary(const std::vector<SkeletalClipPayload> &clips);
bool ReconcileSkeletalLibrary(const SkeletalClipLibrary &previous, const SkeletalClipLibrary &incoming,
                              std::string &candidate);
SkeletalClipLibrary DecodeSkeletalLibrary(std::string_view bytes);
SkeletalClipLibrary ReadStandaloneClips(const std::filesystem::path &file);

enum class RootPolicy { InPlace, Extract, KeepInPose };

struct ClipRootMotion
{
    std::string Node;
    RootPolicy Policy = RootPolicy::InPlace;
    double RigToActorYaw = 0;
};

// Right-handed XZ metres and radians about +Y. Compose applies right first.
struct PlanarMotion
{
    glm::dvec2 Translation{0};
    double Yaw = 0;

    PlanarMotion Compose(const PlanarMotion& right) const;
    PlanarMotion Inverse() const;
};

class SkeletalLocalPose;

class SkeletalPlayback
{
public:
    explicit SkeletalPlayback(std::shared_ptr<const SkeletalAnimation> asset);
    ~SkeletalPlayback();
    void Seek(double seconds);
    void Advance(double seconds);
    void SetRootMotion(const ClipRootMotion& settings);
    PlanarMotion AdvanceRoot(double seconds);
    PlanarMotion AdvanceRootTo(double endpoint, double wraps);
    PlanarMotion InspectTrajectory();
    void Reset();
    void Step();
    void SetLoop(bool loop) { m_Loop = loop; }
    double Time() const { return m_Time; }
    const std::vector<glm::mat4> &Sample();
    const std::vector<glm::mat4> &SampleBlend(SkeletalPlayback &destination, float weight);
    static void CopySnapshot(const SkeletalLocalPose& source, std::shared_ptr<SkeletalLocalPose>& result);
    void BlendSnapshots(const SkeletalLocalPose& a, const SkeletalLocalPose& b, float weight,
                        std::shared_ptr<SkeletalLocalPose>& result);
    void CaptureLocalPose(std::shared_ptr<SkeletalLocalPose>& snapshot, SkeletalPlayback* destination, float weight);
    const std::vector<glm::mat4>& SampleLocalPose(const SkeletalLocalPose& current,
                                                const SkeletalLocalPose* previous, float alpha);
    const SkeletalClipInfo &Info() const { return m_Asset->Info(); }
    void OffsetJoint(SkeletalLocalPose& pose, unsigned track, glm::vec3 modelDelta);
    void AlignSole(SkeletalLocalPose& pose, unsigned track, const glm::mat4& animated, glm::vec3 normal, float weight);
    ReachDiagnostics ApplyReach(SkeletalLocalPose& pose, const TwoBoneReach& node, float weight,
                                 const std::array<unsigned, 3>& chain, const ReachInputs& inputs);

private:
    struct Scratch;
    struct Trajectory;
    void SampleLocals();
    void SampleResidual();
    PlanarMotion RawTrajectory();
    PlanarMotion LocalTrajectory();
    std::unique_ptr<Trajectory> m_Trajectory;
    const std::vector<glm::mat4> &BuildModels(bool blended);
    std::shared_ptr<const SkeletalAnimation> m_Asset;
    std::unique_ptr<Scratch> m_Scratch;
    double m_Time = 0;
    bool m_Loop = true;
};
}
