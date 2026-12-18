#pragma once
#include "RenderRevision.h"
#include "OpticalBoundary.h"
#include <atomic>
#include <stdexcept>

namespace Hazel
{
enum class RayMode { Closest, Visibility };
// Surface applies binary MASK and stochastic BLEND. InspectGeometry decodes the first
// geometric intersection on either side, including unsupported optical layers.
enum class RayDomain { Opaque, GeometryOnly, Surface, InspectGeometry };
struct RayFootprint
{
    // World diameter and diameter growth per unit distance. Nonnegative
    // FixedLOD overrides both for numerical controls. Supply a cone otherwise.
    float Width = 0, Spread = 0, FixedLOD = -1;
    RayFootprint Advanced(float distance) const { return {Width+distance*Spread,Spread,FixedLOD}; }
};
struct SceneRay
{
    glm::dvec3 Origin{};
    glm::vec3 Direction{0,0,-1}; // Unit length. Distances are [Min, Max).
    float Min = 0, Max = 1;
    uint8_t Mask = 255;
    RayMode Mode = RayMode::Closest;
    RayFootprint Footprint{};
    // Caller-supplied random counter. Share for paired tests, vary per
    // independent connection. Independent of batch order and early exits.
    uint32_t CoverageKey = 0x9e3779b9u;
};
struct PathRequest;
struct PathImage;
struct RayRequest
{
    Ref<const RenderRevision> Revision;
    std::vector<SceneRay> Rays;
    RayDomain Domain = RayDomain::Opaque;
    glm::dvec3 RegionOrigin{};
    std::vector<uint8_t> InstanceMasks; // Empty means all bits, otherwise revision order.
    Ref<const std::atomic<bool>> Cancel;
    Ref<const PathRequest> Path;
    bool Measure = false, MeasureCompaction = false;
};
struct RayMetrics
{
    uint64_t Primitives = 0, Instances = 0, Triangles = 0, BuiltPrimitives = 0, BuiltInstances = 0;
    uint64_t RefitPrimitives = 0, DeformedBytes = 0, PriorVertexBytes = 0;
    double DeformUS = 0;
    uint64_t RefitInstances = 0, DescriptorUpload = 0, PriorTransformBytes = 0;
    double LightPreparationUS = 0;
    uint64_t PrimitiveBytes = 0, InstanceBytes = 0, ScratchBytes = 0, GeometryBytes = 0, UploadedBytes = 0;
    uint64_t CompactPrimitiveBytes = 0, LiveStructures = 0, Edges = 0, Barriers = 0;
    uint64_t Capacity = 0, Images = 0, Samplers = 0, Materials = 0, Sections = 0, Unsupported = 0;
    uint64_t TableBytes = 0, SectionBytes = 0, MaterialBytes = 0, MaterialUploads = 0, ImageUploads = 0;
    uint64_t SumBytes = 0, MeanBytes = 0;
    uint64_t ImageBytes = 0, ResidentBytes = 0, MipWrites = 0;
    double PipelineUS = 0, GuideUS = 0, ReconstructionUS = 0;
    double PrepareUS = 0, RegisterUS = 0, CompileUS = 0, EncodeUS = 0, PrimitiveUS = 0, InstanceUS = 0, QueryUS = 0;
};
// Native ordinals are local to this batch's retained revision. Visibility exposes
// only the boolean. The current region maps one native geometry per section.
struct RayHit
{
    glm::uvec4 Key{}; // instance, section, triangle in section, hit
    glm::vec4 Intersection{}; // distance, barycentrics for vertices 1 and 2, front
};
static_assert(sizeof(RayHit)==32 && offsetof(RayHit,Intersection)==16);
// Surface readback only for closest hits. Position is relative to RegionOrigin.
// Geometric and interpolated normals preserve the authored front. Mapped
// normal faces the incident side on double-sided surfaces.
struct RaySurface
{
    glm::vec4 Position, Geometric, Interpolated, Tangent, Bitangent, UV, Color;
    glm::vec4 Base, Normal, NormalTexel, Emission, Parameters; // metal, roughness, AO, cutoff
    glm::vec4 BaseChart; // transformed UV, requested LOD, propagated diameter
    glm::uvec4 Selection; // base image, sampler, canonical triangle, active maps
    glm::uvec4 Identity; // original slot (low/high), material slot, visibility unsupported
    glm::vec4 Options, Specular, Coat, CoatNormal, Anisotropy, Sheen, Film;
    glm::vec4 DiffuseTransmission, Transmission, Attenuation;
};
static_assert(sizeof(RaySurface)==400 && offsetof(RaySurface,Selection)==208 &&
              offsetof(RaySurface,Attenuation)==384);
struct RayCorrespondence
{
    Ref<const RenderRevision> Revision; // Pin every referenced CPU record.
    const RenderInstance& Instance;
    const MeshPrimitive& Primitive;
    uint32_t OriginalTriangle;
    AcceptedRecord Material;
    const MaterialDefinition& OverrideOrDefault;
    uint32_t Section;
    bool GeometricFront;
    OpticalBoundary Boundary(uint32_t validatedShell=0) const
    {
        return DescribeBoundary(Instance.Draw,Section,GeometricFront,validatedShell);
    }
};
struct RayBatch
{
    Ref<const RenderRevision> Revision;
    RayDomain Domain{};
    RayMetrics Metrics;
    Ref<const PathImage> Image;
    glm::dvec3 RegionOrigin{};
    std::vector<RayHit> Results;
    std::vector<RaySurface> Surfaces;
    std::vector<RayMode> Modes;
    bool Complete = false, Cancelled = false;
    std::string Error;
    RayCorrespondence Resolve(size_t lane, const RenderRevision& expected) const
    {
        if (!Complete || Cancelled || !Error.empty() || Revision.get() != &expected || Modes.at(lane) != RayMode::Closest)
            throw std::invalid_argument("Stale or unavailable closest hit");
        const auto& key = Results.at(lane).Key;
        if (key.w != 1) throw std::invalid_argument("Cannot resolve a miss");
        const auto& item = *expected.Instances.at(key.x);
        const auto& draw = item.Draw;
        const auto& part = draw.Geometry->Geometry.Primitives.at(key.y);
        if (key.z >= part.IndexCount/3 || expected.Resolve(draw.Instance) != &item)
            throw std::out_of_range("Invalid native hit correspondence");
        return {Revision,item,part,part.FirstIndex/3+key.z,draw.Bindings.at(key.y),
                *draw.Materials.at(key.y),key.y,Results.at(lane).Intersection.w>.5f};
    }
};
}
