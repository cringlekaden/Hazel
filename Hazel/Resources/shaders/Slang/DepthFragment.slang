import Resources;
import Scene;
import Surface;

[[vk::binding(4,0)]] StructuredBuffer<SceneMaterial> materials : register(t4);
[[vk::binding(6,0)]] ConstantBuffer<Selection> selection : register(b6);
ParameterBlock<SampledMaps<32>> baseMaps;

[shader("fragment")]
void depthFS(DepthVertex input)
{
    if (!rasterCoverage(materials, baseMaps, selection, input.uv, input.color)) discard;
}
