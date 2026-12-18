import Scene;
import Geometry;
import Transforms;

[[vk::binding(2,0)]] ConstantBuffer<ViewData> camera : register(b2);
[[vk::binding(3,0)]] ConstantBuffer<ObjectData> objectData : register(b3);

[shader("vertex")]
SurfaceVertexData surfaceVS(MeshVertex input)
{
    SurfaceVertexData output;
    output.position = rasterPosition(currentClip(camera.vp, objectData, input));
    output.world = projectPoint(objectData.model, input.position).xyz;
    output.normal = normalize(mul((float3x3)objectData.normal, input.normalOrPrevious));
    float3 axis = mul((float3x3)objectData.model, input.tangent.xyz);
    output.tangent = float4(normalize(axis - output.normal * dot(axis, output.normal)),
                            input.tangent.w * float(objectData.identity.y));
    output.uv = float4(input.uv, input.uv1);
    output.color = input.color;
    return output;
}
