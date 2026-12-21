// Isotropic filtering of the projected cone. Width is a diameter, not a
// radius. A negative width is the fixed LOD control, stored in spread.
public struct RayFootprint
{
    public float width, spread;
    public float diameter(float distance) { return max(0.0, width + distance * spread); }
}

public struct TriangleFootprint
{
    public float3 dual1, dual2;
    public float diameter, fixedLOD;
}

// Gradients of barycentric u,v on the plane, pulled back along the ray
// onto its perpendicular disk. This avoids an arbitrary axis at normal incidence.
public TriangleFootprint projectCone(RayFootprint cone, float distance, float3 direction,
                                      float3 edge1, float3 edge2)
{
    TriangleFootprint p = {};
    if (cone.width < 0) { p.fixedLOD = cone.spread; return p; }
    p.fixedLOD = -1;
    p.diameter = cone.diameter(distance);
    float3 area = cross(edge1,edge2);
    float3 reciprocal = area / max(dot(area,area),1e-38);
    float3 u = cross(edge2,reciprocal), v = cross(reciprocal,edge1);
    float3 n = normalize(area);
    float cosine = dot(n,direction);
    float3 projection = n / (cosine < 0 ? min(-1e-6,cosine) : max(1e-6,cosine));
    p.dual1 = u - projection * dot(u,direction);
    p.dual2 = v - projection * dot(v,direction);
    return p;
}

public float textureLOD(TriangleFootprint p, float2 edge1, float2 edge2, float2 size)
{
    if (p.fixedLOD >= 0) return p.fixedLOD;
    float3 x = (edge1.x*p.dual1 + edge2.x*p.dual2) * size.x;
    float3 y = (edge1.y*p.dual1 + edge2.y*p.dual2) * size.y;
    // Largest singular value of the disk -> texel Jacobian.
    float a = dot(x,x), b = dot(x,y), c = dot(y,y);
    float major = sqrt(0.5 * (a+c+length(float2(a-c,2*b))));
    return log2(max(1e-20,p.diameter * major));
}
