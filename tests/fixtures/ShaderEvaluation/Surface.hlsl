// Qualification projection. One source for Slang and DXC.
#ifdef __SLANG__
import Coordinates;
#else
#include "Coordinates.slang"
#endif
struct Record {
    float4 position; // local vertex
    float4 uv;       // UV0 | UV1
    float4 world;    // scale.xy, translation.z, previous translation.x
    float4 map;      // UV scale, offset
    float4 surface;  // cutoff, emission, tangent sign, determinant sign
    int4 keys;       // texture, sampler, UV set, signed pick
};
#ifdef DIRECT_METAL
struct Maps { Texture2D<float4> images[2]; SamplerState states[2]; };
ParameterBlock<Maps> maps;
#define IMAGES maps.images
#define STATES maps.states
StructuredBuffer<Record> rows;
RWStructuredBuffer<float4> results;
RaytracingAccelerationStructure scene;
Texture2D<float4> color;
Texture2D<int> pick;
#else
[[vk::binding(0,0)]] Texture2D<float4> images[2];
[[vk::binding(2,0)]] SamplerState states[2];
#define IMAGES images
#define STATES states
[[vk::binding(1,1)]] StructuredBuffer<Record> rows;
[[vk::binding(2,1)]] RWStructuredBuffer<float4> results;
[[vk::binding(3,1)]] RaytracingAccelerationStructure scene;
[[vk::binding(4,1)]] Texture2D<float4> color;
[[vk::binding(5,1)]] Texture2D<int> pick;
#endif

float2 coords(Record m, float4 uv) {
    return transformUV(uv,m.keys.z,m.map);
}
float4 lookup(Record m, float4 uv, float lod) {
    return IMAGES[NonUniformResourceIndex(m.keys.x)].SampleLevel(
        STATES[NonUniformResourceIndex(m.keys.y)], coords(m,uv),lod);
}
struct Varying {
    float4 position : SV_Position;
    float4 uv : TEXCOORD0;
    nointerpolation uint instance : TEXCOORD1;
    float motion : TEXCOORD2;
};
Varying drawVS(uint v : SV_VertexID) {
    uint i = v/3;
    Record m = rows[i], p = rows[v%3];
    float2 xy = p.position.xy * m.world.xy;
    Varying o;
    o.position = float4(xy.x*.5 + float(i)-.5,xy.y,.5,1);
    o.instance = i;
    o.uv = p.uv;
    o.motion = xy.x - (p.position.x * m.world.x + m.world.w);
    return o;
}
struct Targets { float4 hdr : SV_Target0; int id : SV_Target1; };
Targets drawFS(Varying f) {
    Record m = rows[f.instance];
    float2 uv = coords(m, f.uv);
    float2 dx = ddx(uv), dy = ddy(uv);
    float4 a = IMAGES[NonUniformResourceIndex(m.keys.x)].SampleGrad(
        STATES[NonUniformResourceIndex(m.keys.y)],uv,dx,dy);
    if(a.a < m.surface.x) discard;
    float3 scale = float3(m.world.xy,2);
    float3 N = normalize(rows[2].map.xyz/scale);
    float3 T = normalize(rows[2].world.xyz*scale);
    float3 B = cross(N,T)*m.surface.z*m.surface.w;
    float basis = dot(cross(T,B),N);
    Targets o;
    o.hdr = float4(a.r + m.surface.y + .25*a.b,a.g, f.motion,basis*sign(dy.y));
    o.id = m.keys.w;
    return o;
}
[numthreads(32,1,1)]
void consumeCS(uint lane : SV_DispatchThreadID) {
    int3 p = int3(lane%16,lane/16,0);
    results[lane*3] = color.Load(p);
    results[lane*3+1] = float4(asfloat(pick.Load(p)),0,0,0);
    Record m = rows[lane%2];
    results[lane*3+2] = lookup(m,float4(1.03125,.25,.390625,.125),0);
}
[numthreads(8,1,1)]
void traceCS(uint lane : SV_DispatchThreadID) {
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
    float x = lane==2 ? 2 : (lane==1 || lane==4 ? .375 : -.375);
    RayDesc ray = { float3(x,-.75,1), .01, float3(0,0,-1), lane==3 ? 1.5 : 4.0 };
    q.TraceRayInline(scene, lane==6 ? RAY_FLAG_CULL_BACK_FACING_TRIANGLES :
        (lane==7 ? RAY_FLAG_CULL_FRONT_FACING_TRIANGLES : RAY_FLAG_NONE), lane==5 ? 1 : 255, ray);
    uint rejected = 0, beforeCommit = 0;
    float4 texel = 0;
    while(q.Proceed()) {
        uint j = q.CandidateInstanceIndex();
        float2 b = q.CandidateTriangleBarycentrics();
        float4 uv = rows[0].uv*(1-b.x-b.y)+rows[1].uv*b.x+rows[2].uv*b.y;
        Record m = rows[j];
        float4 a = lookup(m,uv,1);
        if(a.a < m.surface.x) { rejected |= 1u<<j; continue; }
        beforeCommit = rejected;
        texel = a;
        q.CommitNonOpaqueTriangleHit();
        if(lane==4) { q.Abort(); break; }
    }
    float4 hit = float4(-1,-1,0,0);
    if(q.CommittedStatus()==COMMITTED_TRIANGLE_HIT)
        hit = float4(q.CommittedInstanceIndex(),q.CommittedPrimitiveIndex(),q.CommittedTriangleBarycentrics());
    results[384+lane*3] = hit;
    results[385+lane*3] = texel;
    results[386+lane*3] = float4(rejected,beforeCommit,0,0);
}
