// Offscreen raster only. Keep the unmodified clip coordinates for reprojection.
public float4 rasterPosition(float4 clip)
{
    clip.z = (clip.z + clip.w) * 0.5;
    clip.y = -clip.y;
    return clip;
}

public float4 projectPoint(float4x4 transform, float3 point)
{
    return mul(transform, float4(point, 1));
}
