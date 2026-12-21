import Resources;
import Scene;
import Surface;

[[vk::binding(3,0)]] ConstantBuffer<ObjectData> objectData : register(b3);
[[vk::binding(4,0)]] StructuredBuffer<SceneMaterial> materials : register(t4);
[[vk::binding(5,0)]] ConstantBuffer<MotionData> motion : register(b5);
[[vk::binding(6,0)]] ConstantBuffer<Selection> selection : register(b6);
ParameterBlock<SampledMaps<32>> baseMaps;

struct Targets
{
    float4 color : SV_Target0;
    int entity : SV_Target1;
}

[shader("fragment")]
Targets motionFS(MotionVertex input, uint triangleID : SV_PrimitiveID)
{
    float3 n = normalize(cross(ddx(input.previous.xyz),ddy(input.previous.xyz)));
    if (!rasterCoverage(materials, baseMaps, selection, input.uv, input.color)) discard;

    float3 previous = input.previous.xyz / max(input.previous.w, 1e-10) * 0.5 + 0.5;
    float valid = fmod(motion.valid.x, 2.0) * float(input.previous.w > 0);
    Targets output;
    output.entity = objectData.identity.x;
    output.color = float4(previous, valid);
    if (motion.valid.y > 0.5)
    {
        float2 current = input.raster.xy / input.raster.z * 0.5 + 0.5 - motion.valid.zw;
        output.color.xy = valid > 0.5 ? previous.xy - current : float2(0);
    }
    if (motion.valid.z == 23.0 && motion.valid.w == 30.0) output.color = float4(input.previous.xyz,float(objectData.instanceGeneration.x));
    if (motion.valid.z == 23.0 && motion.valid.w == 29.0) output.color = float4(n,float(selection.indices.w));
    if (motion.valid.z == 23.0 && motion.valid.w == 28.0)
        output.color = float4(input.previous.xyz,float(objectData.identity.w + selection.indices.w));
    if (motion.valid.z == 23.0 && motion.valid.w == 27.0)
        output.color = float4(n,float(triangleID));
    return output;
}
