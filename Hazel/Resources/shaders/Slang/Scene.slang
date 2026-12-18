// Scene ABI 2. Matrices are GLM columns. Each pair of integer lanes
// stores one 64-bit identifier, low word first, without requiring int64.
public struct ObjectData
{
    public float4x4 model;
    public float4x4 normal;
    public int4 identity;
    public int4 epochEntity, instanceGeneration, geometryGeneration;
    public int4 topologyFormat, streams, offsets, counts;
}

public struct MotionData
{
    public float4x4 previousMVP;
    public float4 valid;
}

public struct MotionVertex
{
    public float4 position : SV_Position;
    public float4 uv : TEXCOORD0;
    public float4 color : TEXCOORD1;
    public float4 previous : TEXCOORD2;
    public float3 raster : TEXCOORD3;
}

public struct ViewData
{
    public float4x4 vp;
    public float4 eye, toCamera, lightDirection, incident;
}

public struct DepthVertex
{
    public float4 position : SV_Position;
    public float4 uv : TEXCOORD0;
    public float4 color : TEXCOORD1;
}

public struct SurfaceVertexData
{
    public float4 position : SV_Position;
    public float3 world : TEXCOORD0;
    public float3 normal : TEXCOORD1;
    public float4 tangent : TEXCOORD2;
    public float4 uv : TEXCOORD3;
    public float4 color : TEXCOORD4;
}
