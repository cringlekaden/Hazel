import AmbientVaryings;
import Scene;
import Transforms;
import Geometry;

[[vk::binding(2,0)]] ConstantBuffer<ViewData> view : register(b2);
[[vk::binding(3,0)]] ConstantBuffer<ObjectData> objectData : register(b3);

[shader("vertex")]
AmbientVertex ambientVS(MeshVertex input)
{
    AmbientVertex output;
    output.position = rasterPosition(currentClip(view.vp, objectData, input));
    output.uv = float4(input.uv, input.uv1);
    output.color = input.color;
    // Match surfaceVS on the current rigid or deformed stream, before interpolation.
    output.normal = normalize(mul((float3x3)objectData.normal, input.normalOrPrevious));
    return output;
}
