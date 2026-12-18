#pragma once
#include "DeviceRegistry.h"
#include <string>
#include <vector>

namespace Hazel::GPU
{
enum class Operation { Graphics, Compute, Transfer, Readback, External, Build, Refit, Trace, ASProperties };
enum class Stage { Transfer, Compute, Vertex, Fragment, Attachment, External, Acceleration };
enum class Usage { Copy, Storage, Sample, Attachment, Resolve, Vertex, Index, External, Acceleration, BuildInput, InstanceDescriptors, Scratch, CompactedSize };
enum class Access { Read, Write, ReadWrite };
enum class Load { None, Load, Clear, Discard };
enum class Store { None, Store, Discard, Resolve, StoreResolve };
enum class Aspect { Buffer, Color, Depth, Stencil, Sampler, PrimitiveAS, InstanceAS };
enum class Hazard { RAW, WAR, WAW, Explicit };
enum class Origin { Produced, Host, Queue, Missing };
using Index = uint32_t;
constexpr Index Invalid = UINT32_MAX;

// One aspect per physical image plane in the first compiler. Byte offsets
// for buffers, mip intervals within each selected array layer for images.
struct Range
{
    uint64_t First = 0, Count = 0;
    Index Layer = 0, Layers = 1;
    Aspect Plane = Aspect::Buffer;
};
struct Receipt;
struct Resource
{
    Lease Storage;
    Origin Ready = Origin::Missing;
    uint64_t Extent = 0; // bytes or mip count
    Index Format = 0, Samples = 1, Layers = 1;
    Aspect Plane = Aspect::Buffer;
    std::shared_ptr<const Receipt> Producer{};
    uint64_t Initialized = 0; // zero means entire import
    std::vector<Index> References{};
    // Primitive acceleration inputs may occupy slices of different pages.
    // Without explicit ranges each input must be read in full.
    std::vector<Range> GeometryRanges{};
};
struct Use
{
    Index ResourceIndex;
    Range Region;
    Access Mode;
    Stage Pipeline;
    Usage Intent;
    Index Format = 0, Samples = 1;
    Load Begin = Load::None;
    Store End = Store::None;
    Index Resolve = Invalid;
};
struct Pass
{
    std::string Name;
    Operation Op;
    std::vector<Use> Uses;
    std::vector<Index> After{};
    bool Observable = false;
};
struct Dependency
{
    Index From, To, ResourceIndex;
    Hazard Type;
    Stage Source, Destination;
    Range Region;
};
struct Lifetime { Index First = Invalid, Last = 0; };
struct Output { Index ResourceIndex; Range Region; };
struct Plan
{
    std::vector<Resource> Resources;
    std::vector<Pass> Passes;
    std::vector<Output> Outputs;
    std::vector<Lifetime> Lifetimes;
    std::vector<Dependency> Edges;
};
struct Graph
{
    std::vector<Resource> Resources;
    std::vector<Pass> Passes;
    std::vector<Output> Outputs;
    Plan Compile(const std::shared_ptr<Epoch>& device, uint64_t submitted) &&;
};

// Installed in the native slot before commit. Event and feedback have
// independent delivery. Failure invalidates every descendant on this queue.
struct Receipt
{
    std::shared_ptr<Epoch> Device;
    uint64_t Serial = 0;
    std::atomic<bool> Feedback{false};
    void Report(bool success)
    {
        if (!success) Device->Failed = true;
        Feedback = true;
    }
    bool Retired(uint64_t completed) const { return Serial && completed >= Serial && Feedback; }
    bool Valid(uint64_t completed) const { return Retired(completed) && !Device->Failed; }
};
}
