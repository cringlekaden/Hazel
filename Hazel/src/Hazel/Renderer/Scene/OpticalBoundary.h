#pragma once
#include "SceneSubmission.h"
#include <stdexcept>

namespace Hazel
{
// Intent is independent of alpha and local texture weights. A nonzero
// thickness factor requests validation, never proof of an interior.
enum class OpticalIntent { Surface, ThinSheet, RequiresClosedShell };
inline OpticalIntent OpticalIntentFor(const MaterialDefinition& m)
{
    if (m.ThicknessFactor>0) return OpticalIntent::RequiresClosedShell;
    return m.TransmissionFactor>0 ? OpticalIntent::ThinSheet : OpticalIntent::Surface;
}
inline bool UnsupportedVisibility(const MaterialDefinition& m)
{
    return OpticalIntentFor(m)!=OpticalIntent::Surface || m.DiffuseTransmissionFactor>0 ||
           m.HasVolumeProperties() || m.Dispersion>0;
}

// Local to a pinned revision. One instance can contain several shells.
// A shell may span material sections. Zero is reserved for no interior.
struct MediumIdentity
{
    RenderHandle<RenderMesh> Instance;
    uint32_t Shell = 0;
    bool operator==(const MediumIdentity& b) const { return Instance==b.Instance && Shell==b.Shell; }
};
struct OpticalBoundary
{
    enum class Crossing { None, Enter, Exit };
    OpticalIntent Intent;
    Crossing OnTransmission;
    MediumIdentity Interior;
    MediumIdentity Exterior;
    float MaterialIOR;
    float IncidentIOR() const { return OnTransmission==Crossing::Exit ? MaterialIOR : 1.f; }
    float TargetIOR() const { return OnTransmission==Crossing::Enter ? MaterialIOR : 1.f; }
    glm::vec3 AttenuationColor;
    float AttenuationDistance; // World units along the actual segment.
};

// Pass the original geometric front flag, never a face-forward shading normal.
// Only an independent topology/medium validator may supply a shell ID.
inline OpticalBoundary DescribeBoundary(const RenderMesh& draw,size_t section,bool front,
                                        uint32_t validatedShell=0)
{
    const auto& m=*draw.Materials.at(section);
    const auto intent=OpticalIntentFor(m);
    if ((intent==OpticalIntent::RequiresClosedShell)!=bool(validatedShell))
        throw std::invalid_argument("Optical intent and validated shell disagree");
    using Crossing=OpticalBoundary::Crossing;
    return {intent,validatedShell ? (front ? Crossing::Enter : Crossing::Exit) : Crossing::None,
            validatedShell ? MediumIdentity{draw.Instance,validatedShell} : MediumIdentity{},{},
            m.IndexOfRefraction,m.AttenuationColor,m.AttenuationDistance};
}
}
