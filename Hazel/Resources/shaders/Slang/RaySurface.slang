import RayFootprint;
import Geometry;
import Surface;
import Frames;
import Material;
import MaterialParameters;
import Scattering;

// Each stream pair and material points directly to a leased MetalScene slice.
// The Vulkan descriptor sets carry the corresponding buffer ranges.
public struct RayTable
{
    public Texture2D<float4> images[HZ_REACH];
    public SamplerState states[16];
#ifdef HZ_GUIDES
    public ByteAddressBuffer streams[3*HZ_REACH]; // current pairs, then prior pose vertices
#else
    public ByteAddressBuffer streams[2*HZ_REACH];
#endif
    public StructuredBuffer<SceneMaterial> records[HZ_REACH];
}
public struct RaySection
{
    public float4x4 model, normal;
    public uint4 source; // geometry, material, first index, flags
    public uint4 identity;
    public uint4 slots[5];
}
public struct RaySurface
{
    public float4 position, geometric, interpolated, tangent, bitangent, uv, color;
    public float4 base, normal, normalTexel, emission, parameters, baseChart;
    public uint4 selection, identity;
    public float4 options, specular, coat, coatNormal, anisotropy, sheen, film;
    public float4 diffuseTransmission, transmission, attenuation;
}
public struct HitTriangle
{
#ifdef HZ_GUIDES
    public float3 localPoint;
#endif
    public float3 position, edge1, edge2, n, error;
    public float4 tangent, uv, delta1, delta2, color;
    public TriangleFootprint footprint;
}

MeshVertex corner(ByteAddressBuffer stream, uint index, RaySection section)
{
    uint offset = index * 72;
    MeshVertex v;
    v.position = asfloat(stream.Load3(offset));
    v.normalOrPrevious = normalize(mul((float3x3)section.normal,asfloat(stream.Load3(offset+12))));
    float4 tangent = asfloat(stream.Load4(offset+24));
    float3 axis = mul((float3x3)section.model,tangent.xyz);
    v.tangent = float4(normalize(axis-v.normalOrPrevious*dot(axis,v.normalOrPrevious)),
                       ((section.source.w & 1) != 0) ? -tangent.w : tangent.w);
    v.uv = asfloat(stream.Load2(offset+40));
    v.color = asfloat(stream.Load4(offset+48));
    v.uv1 = asfloat(stream.Load2(offset+64));
    return v;
}

#ifdef HZ_GUIDES
public float3 previousLocal(RayTable table, RaySection section, uint primitive, float2 bary)
{
    uint3 indices=table.streams[NonUniformResourceIndex(2*section.source.x+1)].Load3(4*(section.source.z+3*primitive));
    ByteAddressBuffer prior=table.streams[NonUniformResourceIndex(2*HZ_REACH+(section.source.w>>8)-1)];
    float3 a=asfloat(prior.Load3(72*indices.x));
    float3 b=asfloat(prior.Load3(72*indices.y));
    float3 c=asfloat(prior.Load3(72*indices.z));
    return a+bary.x*(b-a)+bary.y*(c-a);
}
#endif

public HitTriangle hitTriangle(RayTable table, RaySection section, uint primitive, float2 bary,
                               RayFootprint cone, float distance, float3 direction)
{
    uint stream = 2*section.source.x;
    uint3 indices = table.streams[NonUniformResourceIndex(stream+1)].Load3(4*(section.source.z+3*primitive));
    ByteAddressBuffer vertices = table.streams[NonUniformResourceIndex(stream)];
    MeshVertex a = corner(vertices,indices.x,section);
    MeshVertex b = corner(vertices,indices.y,section);
    MeshVertex c = corner(vertices,indices.z,section);
    HitTriangle h;
#ifdef HZ_GUIDES
    h.localPoint = a.position+bary.x*(b.position-a.position)+bary.y*(c.position-a.position);
#endif
    h.edge1 = mul((float3x3)section.model,b.position-a.position);
    h.edge2 = mul((float3x3)section.model,c.position-a.position);
    h.position = mul(section.model,float4(a.position,1)).xyz + bary.x*h.edge1 + bary.y*h.edge2;
    // Bound translation, transformed absolute vertex and barycentric edges.
    float3 magnitude = abs(mul(section.model,float4(0,0,0,1)).xyz);
    float3 extent = abs(a.position)+abs(b.position-a.position)+abs(c.position-a.position);
    h.error = 9.53674316e-7 * (magnitude + mul(abs((float3x3)section.model),extent));
    h.footprint = projectCone(cone,distance,direction,h.edge1,h.edge2);
    float w = 1-bary.x-bary.y;
    h.n = w*a.normalOrPrevious + bary.x*b.normalOrPrevious + bary.y*c.normalOrPrevious;
    h.tangent = w*a.tangent + bary.x*b.tangent + bary.y*c.tangent;
    h.color = w*a.color + bary.x*b.color + bary.y*c.color;
    // Constant alpha at the inclusive MASK cutoff must stay exact even
    // when (1-u-v)+u+v rounds down. Likewise unit tint on lossless glass.
    if ((section.source.w & 58)!=0) {
        float4 affine=a.color+bary.x*(b.color-a.color)+bary.y*(c.color-a.color);
        h.color.a=affine.a;
        if ((section.source.w & 56)!=0) h.color.rgb=affine.rgb;
    }
    float4 uv = float4(a.uv,a.uv1);
    h.delta1 = float4(b.uv,b.uv1)-uv;
    h.delta2 = float4(c.uv,c.uv1)-uv;
    h.uv = uv + bary.x*h.delta1 + bary.y*h.delta2;
    return h;
}

struct Chart
{
    float2 uv, e1, e2;
}
Chart chartFor(SceneMaterial m, int role, HitTriangle h)
{
    float4 x, y;
    if (role < 17) { x = m.coordinates[2*role]; y = m.coordinates[2*role+1]; }
    else { x = m.opticalUV[2*(role-17)]; y = m.opticalUV[2*(role-17)+1]; }
    float2 uv = transformUV(x,y,h.uv);
    x.z = y.z = 0;
    return Chart(uv,transformUV(x,y,h.delta1),transformUV(x,y,h.delta2));
}

uint2 selectors(RaySection section, int role)
{
    uint pair = section.slots[role/4][role%4];
    return uint2(pair & 65535, pair >> 16);
}
float4 sampleRole(RayTable table, RaySection section, HitTriangle h, int role, Chart chart, out float lod)
{
    uint2 pair = selectors(section,role);
    lod = 0;
    if (pair.x == 65535) return float4(1); // Only for an unauthored role.
    Texture2D<float4> image = table.images[NonUniformResourceIndex(pair.x)];
    uint w, height;
    image.GetDimensions(w,height);
    lod = textureLOD(h.footprint,chart.e1,chart.e2,float2(w,height));
    return image.SampleLevel(table.states[NonUniformResourceIndex(pair.y)],chart.uv,lod);
}

public float4 rayBase(RayTable table, RaySection section, SceneMaterial m, HitTriangle h, out float4 chartLOD)
{
    Chart chart = chartFor(m,0,h);
    float lod;
    float4 texel = sampleRole(table,section,h,0,chart,lod);
    chartLOD = float4(chart.uv,lod,h.footprint.diameter);
    return evaluateBaseColor(m.base,h.color,texel);
}

public RaySurface decodeSurface(RayTable table, RaySection section, HitTriangle h, uint primitive, bool front)
{
    SceneMaterial m = table.records[NonUniformResourceIndex(section.source.y)][0];
    RaySurface s = {};
    float parity = ((section.source.w & 1) != 0) ? -1 : 1;
    float3 ng = parity * normalize(cross(h.edge1,h.edge2));
    float3 n = dot(h.n,h.n) > 9.094947e-13 ? normalize(h.n) : ng;
    bool collapsed;
    float3x3 basis = tangentBasis(n,h.tangent,collapsed);
    s.position = float4(h.position,1);
    s.geometric = float4(ng,front ? 1 : 0);
    s.interpolated = float4(n,m.options.w);
    s.tangent = float4(basis[0],h.tangent.w);
    s.bitangent = float4(basis[1],collapsed ? 1 : 0);
    s.uv = h.uv;
    s.color = h.color;
    s.base = rayBase(table,section,m,h,s.baseChart);
    uint maps = uint(m.options.z);
    s.selection = uint4(selectors(section,0),section.source.z/3+primitive,maps);
    s.identity = section.identity;
    s.options = m.options;
    float4 t[19];
    [ForceUnroll] for (int i=1; i<19; ++i) {
        float lod;
        t[i] = (i >= 17 || ((maps & (1u<<i)) != 0)) ? sampleRole(table,section,h,i,chartFor(m,i,h),lod) : float4(1);
    }
    bool reverse = m.options.w > .5 && !front;
    float side = reverse ? -1 : 1;
    float3 mapped = n;
    s.normalTexel = float4(t[2].xyz,m.surface.z);
    if ((maps & 4) != 0) {
        Chart normalChart = chartFor(m,2,h);
        float3x3 frame = (m.dielectric.z > .5 || collapsed)
            ? derivativeFrame(basis,h.edge1,h.edge2,normalChart.e1,normalChart.e2) : basis;
        mapped = mappedNormal(n,frame,t[2].xyz,m.surface.z);
    }
    s.normal = float4(side*mapped,m.dielectric.x);
    s.parameters = float4(metallicRoughness(m.surface.xy,t[1]),lerp(1.0,t[3].r,m.surface.w),m.emissionCutoff.a);
    s.emission = float4(emittedRadiance(m.emissionCutoff.rgb,t[4].rgb),m.emission.a);
    s.specular = weightedColor(m.specular,t[6].rgb,t[5].a);
    s.coat = float4(m.clearcoat.x*t[7].r,m.clearcoat.y*t[8].g,m.clearcoat.zw);
    float3 coat = side*n;
    if ((maps & (1<<9)) != 0) {
        Chart coatChart = chartFor(m,9,h);
        float3x3 frame = (m.clearcoat.w > .5 || collapsed)
            ? derivativeFrame(basis,h.edge1,h.edge2,coatChart.e1,coatChart.e2) : basis;
        coat = decodeCoatNormal(coat,frame,t[9].xyz,m.clearcoat.z,reverse);
    }
    s.coatNormal = float4(coat,0);
    float3 axis = ((maps & (1<<10)) != 0) ? anisotropyParameters(m.anisotropy.x,t[10].rgb) : float3(1,0,m.anisotropy.x);
    float2 rot = m.anisotropy.yz;
    s.anisotropy = float4(mul(axis.xy,float2x2(rot.x,rot.y,-rot.y,rot.x)),axis.z,m.anisotropy.w);
    s.diffuseTransmission = weightedColor(m.diffuseTransmission,t[12].rgb,t[11].a);
    s.sheen = sheenParameters(m.sheen,t[13].rgb,t[14].a);
    Reflectance r = metallicReflectance(s.base.rgb,s.parameters.x,m.dielectric.x,s.specular,
                                          m.dielectric.w > .5 || (maps & (3<<5)) != 0);
    ThinFilm film = filmParameters(m.iridescence,t[15].r,t[16].g,(maps & (1<<16)) != 0,r.dielectricF0,s.base.rgb);
    s.film = float4(film.weight,film.ior,film.thickness,0);
    s.transmission = float4(transmissionWeight(m.transmission.x,t[17]),m.transmission.y,
                            volumeThickness(m.transmission.z,t[18]),m.transmission.w);
    s.attenuation = m.attenuation;
    return s;
}
