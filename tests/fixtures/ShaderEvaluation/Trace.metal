#include <metal_stdlib>
using namespace metal;
using namespace metal::raytracing;
struct Record { float4 position, uv, world, map, surface; int4 keys; };
struct Maps { array<texture2d<float>,2> images; array<sampler,2> states; };
kernel void traceCS(uint lane [[thread_position_in_grid]],
                    constant Maps& maps [[buffer(0)]], device const Record* rows [[buffer(1)]],
                    device float4* results [[buffer(2)]], instance_acceleration_structure scene [[buffer(3)]]) {
    intersection_query<triangle_data,instancing> q;
    intersection_params flags;
    flags.force_opacity(forced_opacity::non_opaque);
    if (lane == 6) flags.set_triangle_cull_mode(triangle_cull_mode::back);
    if (lane == 7) flags.set_triangle_cull_mode(triangle_cull_mode::front);
    float x = lane==2 ? 2 : (lane==1 || lane==4 ? .375 : -.375);
    q.reset(ray(float3(x,-.75,1), float3(0,0,-1), .01, lane==3 ? 1.5 : 4.), scene, lane==5 ? 1 : 255, flags);
    uint rejected = 0, beforeCommit = 0;
    float4 texel = 0;
    while(q.next()) {
        uint j = q.get_candidate_instance_id();
        float2 b = q.get_candidate_triangle_barycentric_coord();
        float4 uv = rows[0].uv*(1-b.x-b.y)+rows[1].uv*b.x+rows[2].uv*b.y;
        Record m = rows[j];
        float2 st = (m.keys.z == 0 ? uv.xy : uv.zw)*m.map.xy + m.map.zw;
        float4 a = maps.images[m.keys.x].sample(maps.states[m.keys.y],st,level(1));
        if(a.a < m.surface.x) { rejected |= 1u<<j; continue; }
        beforeCommit = rejected;
        texel = a;
        q.commit_triangle_intersection();
        if(lane==4) { q.abort(); break; }
    }
    float4 hit = float4(-1,-1,0,0);
    if(q.get_committed_intersection_type()==intersection_type::triangle)
        hit = float4(q.get_committed_instance_id(),q.get_committed_primitive_id(),q.get_committed_triangle_barycentric_coord());
    results[384+lane*3] = hit;
    results[385+lane*3] = texel;
    results[386+lane*3] = float4(rejected,beforeCommit,0,0);
}
