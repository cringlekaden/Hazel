import Scene;
import Transforms;

public struct MeshVertex
{
    public float3 position : POSITION;
    public float3 normalOrPrevious : NORMAL;
    public float4 tangent : TANGENT;
    public float2 uv : TEXCOORD0;
    public float4 color : COLOR;
    public float2 uv1 : TEXCOORD1;
}

public float4 currentClip(float4x4 vp, ObjectData instance, MeshVertex vertex)
{
    return mul(vp, projectPoint(instance.model, vertex.position));
}

public float4 previousClip(MotionData history, MeshVertex vertex)
{
    return projectPoint(history.previousMVP,
        history.valid.x > 1.5 ? vertex.normalOrPrevious : vertex.position);
}
