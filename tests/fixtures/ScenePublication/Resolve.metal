#include <metal_stdlib>
using namespace metal;

struct Input { uint4 bindings[4]; uint4 materials[2]; };
struct Page { device const uint* payload[2]; };

kernel void resolveBindings(device const Input& input [[buffer(0)]],
                            device uint4* work [[buffer(1)]],
                            uint i [[thread_position_in_grid]])
{
    const uint4 b = input.bindings[i];
    uint4 row = 0;
    if (b.y < 2) {
        const uint4 m = input.materials[b.y];
        if (b.z == m.x && m.y < 2)
            row = uint4(b.x, b.w, m.z, m.y);
    }
    work[i] = row;
}

kernel void consumeBindings(device const uint4* work [[buffer(1)]],
                            constant Page& page [[buffer(2)]],
                            device uint4* output [[buffer(3)]],
                            uint i [[thread_position_in_grid]])
{
    const uint4 row = work[i];
    output[i] = row.x ? uint4(row.xyz, *page.payload[row.w]) : uint4(0);
}
