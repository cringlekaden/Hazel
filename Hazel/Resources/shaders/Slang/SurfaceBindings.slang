import Resources;
import Scene;
import Surface;

// Raster-only translation. Each lane holds two independent 8-bit indices.
// Logical IDs remain in SceneMaterial and never index a physical page.
public struct MapSelection { public int4 slots[5]; }
[[vk::binding(2,0)]] public ConstantBuffer<ViewData> camera : register(b2);
[[vk::binding(3,0)]] public ConstantBuffer<ObjectData> objectData : register(b3);
[[vk::binding(4,0)]] public StructuredBuffer<SceneMaterial> materials : register(t4);
[[vk::binding(9,0)]] public ConstantBuffer<Selection> selection : register(b9);
[[vk::binding(10,0)]] public ConstantBuffer<MapSelection> remap : register(b10);
public ParameterBlock<SampledMaps<32>> mapsPage;

public int2 mapIndices(int role)
{
    int pair = remap.slots[role / 4][role % 4];
    return int2(pair & 255, pair >> 8);
}

public float4 sampleMap(int slot, float2 chart)
{
    int2 pair = mapIndices(slot);
    return mapsPage.images[pair.x].Sample(mapsPage.states[pair.y], chart);
}

public float2 materialUV(int slot, float4 uv)
{
    int row = selection.indices.x;
    if (materials[row].dielectric.y < .5) return uv.xy;
    return transformUV(materials[row].coordinates[2*slot], materials[row].coordinates[2*slot+1], uv);
}

public float2 materialGradient(int slot, float4 derivative)
{
    int row = selection.indices.x;
    float4 x = materials[row].coordinates[2*slot], y = materials[row].coordinates[2*slot+1];
    if (y.w < .5) return derivative.xy;
    float2 d = x.w > .5 ? derivative.zw : derivative.xy;
    return float2(dot(x.xy,d), dot(y.xy,d));
}

public float4 materialSample(int slot, float4 uv, float4 dx, float4 dy, bool explicitGradient = false)
{
    if (!explicitGradient && (materials[selection.indices.x].dielectric.y < .5 ||
                              materials[selection.indices.x].coordinates[2*slot+1].w < .5))
        return sampleMap(slot, uv.xy);
    int2 pair = mapIndices(slot);
    return mapsPage.images[pair.x].SampleGrad(mapsPage.states[pair.y], materialUV(slot,uv),
                                              materialGradient(slot,dx), materialGradient(slot,dy));
}
