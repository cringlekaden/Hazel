import Scene;
import Transforms;
import Geometry;

[[vk::binding(2,0)]] ConstantBuffer<ViewData> view : register(b2);
[[vk::binding(3,0)]] ConstantBuffer<ObjectData> objectData : register(b3);

[shader("vertex")]
DepthVertex depthVS(MeshVertex input)
{
    DepthVertex output;
    output.position = rasterPosition(currentClip(view.vp, objectData, input));
    output.uv = float4(input.uv, input.uv1);
    output.color = input.color;
    return output;
}
