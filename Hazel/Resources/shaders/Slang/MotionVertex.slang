import Geometry;
import Scene;
import Transforms;

[[vk::binding(2,0)]] ConstantBuffer<ViewData> view : register(b2);
[[vk::binding(3,0)]] ConstantBuffer<ObjectData> objectData : register(b3);
[[vk::binding(5,0)]] ConstantBuffer<MotionData> motion : register(b5);

[shader("vertex")]
MotionVertex motionVS(MeshVertex input)
{
    MotionVertex output;
    float4 clip = currentClip(view.vp, objectData, input);
    output.position = rasterPosition(clip);
    output.raster = clip.xyw;
    output.previous = previousClip(motion, input);
    if (motion.valid.z == 23.0) output.previous = projectPoint(objectData.model, input.position);
    output.uv = float4(input.uv, input.uv1);
    output.color = input.color;
    return output;
}
