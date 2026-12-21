import Material;
import Resources;

// SceneMaterial v2. First 720 bytes hold the active forward factors and charts.
public struct SceneMaterial
{
    public float4 base;
    public float4 emissionCutoff;
    public float4 surface;
    public float4 options;
    public float4 dielectric;
    public float4 coordinates[34];
    public float4 specular, anisotropy, clearcoat, diffuseTransmission, sheen, iridescence;
    public float4 opticalUV[4];
    public float4 transmission, attenuation, emission;
    public int4 revision;
    public int4 roles[19];
}

public float2 transformUV(float4 x, float4 y, float4 uv)
{
    if (y.w < 0.5) return uv.xy;
    float2 p = x.w > 0.5 ? uv.zw : uv.xy;
    return float2(dot(x.xy, p) + x.z, dot(y.xy, p) + y.z);
}

public struct Selection
{
    public int4 indices; // row, image, sampler, original primitive
    public int4 slotMaterial, generationInstance, materialPrevious;
    public int4 range; // first index, count, attributes, vertex stride
}

// Raster derivatives are implicit. A ray consumer must supply its own footprint.
public bool rasterCoverage(StructuredBuffer<SceneMaterial> materials, SampledMaps<32> maps,
                           Selection selection, float4 uv, float4 color)
{
    int4 i = selection.indices;
    // The selection is draw-uniform. Opaque coverage does not depend on
    // texture alpha. Keep the large cold portion of the row in device memory.
    if (materials[i.x].options.y <= 0.5) return true;
    float2 chart = transformUV(materials[i.x].coordinates[0], materials[i.x].coordinates[1], uv);
    float4 texel = maps.images[i.y].Sample(maps.states[i.z], chart);
    float4 baseColor = evaluateBaseColor(materials[i.x].base, color, texel);
    return passesMask(baseColor.a, materials[i.x].emissionCutoff.a, true);
}
