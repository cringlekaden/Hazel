import AmbientVaryings;
import Resources;
import Scene;
import Surface;

[[vk::binding(4,0)]] StructuredBuffer<SceneMaterial> materials : register(t4);
[[vk::binding(6,0)]] ConstantBuffer<Selection> selection : register(b6);
ParameterBlock<SampledMaps<32>> baseMaps;

struct AmbientTarget { float4 encoded : SV_Target0; }

[shader("fragment")]
AmbientTarget ambientFS(AmbientVertex input, bool front : SV_IsFrontFace)
{
    AmbientTarget output = {};
    if (!rasterCoverage(materials, baseMaps, selection, input.uv, input.color)) discard;
    // The same cancellation threshold and double-sided orientation as forwardFS.
    const float tolerance = 8.0 * 1.1920928955078125e-7;
    if (!(dot(input.normal, input.normal) > tolerance*tolerance)) return output;
    float3 n = normalize(input.normal);
    if (materials[selection.indices.x].options.w > .5 && !front) n = -n;
    output.encoded = float4(n * .5 + .5, 1);
    return output;
}
