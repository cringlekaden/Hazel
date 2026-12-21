#version 460
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_samplerless_texture_functions : require
struct Record {
    vec4 position, uv, world, map, surface;
    ivec4 keys;
};
layout(set=1,binding=1,std430) readonly buffer Records { Record rows[]; };
layout(binding=0) uniform texture2D images[2];
layout(binding=2) uniform sampler states[2];
#define MAP(m) nonuniformEXT(sampler2D(images[nonuniformEXT(m.keys.x)], states[nonuniformEXT(m.keys.y)]))
vec2 coords(Record m, vec4 uv) {
    return (m.keys.z==0 ? uv.xy : uv.zw)*m.map.xy + m.map.zw;
}
#if defined(VERT)
layout(location=0) out vec4 uv;
layout(location=1) flat out uint instance;
layout(location=2) out float motion;
void main() {
    uint i = uint(gl_VertexIndex)/3;
    Record m=rows[i], p=rows[gl_VertexIndex%3];
    vec2 xy = p.position.xy*m.world.xy;
    gl_Position = vec4(xy.x*.5+float(i)-.5,xy.y,.5,1);
    uv = p.uv;
    instance = i;
    motion = xy.x - (p.position.x*m.world.x + m.world.w);
}
#elif defined(FRAG)
layout(location=0) in vec4 uv;
layout(location=1) flat in uint instance;
layout(location=2) in float motion;
layout(location=0) out vec4 hdr;
layout(location=1) out int id;
void main() {
    Record m = rows[instance];
    vec2 st = coords(m,uv);
    vec2 dx = dFdx(st), dy = dFdy(st);
    vec4 a = textureGrad(MAP(m),st,dx,dy);
    if(a.a < m.surface.x) discard;
    vec3 scale = vec3(m.world.xy,2);
    vec3 N = normalize(rows[2].map.xyz/scale);
    vec3 T = normalize(rows[2].world.xyz*scale);
    vec3 B = cross(N,T)*m.surface.z*m.surface.w;
    float basis = dot(cross(T,B),N);
    hdr = vec4(a.r + m.surface.y + .25*a.b,a.g,motion,basis*sign(dy.y));
    id = m.keys.w;
}
#else
layout(local_size_x=32) in;
layout(set=1,binding=2,std430) writeonly buffer Results { vec4 results[]; };
layout(set=1,binding=4) uniform texture2D color;
layout(set=1,binding=5) uniform itexture2D pick;
void main() {
    uint lane = gl_GlobalInvocationID.x;
    ivec2 p = ivec2(lane%16,lane/16);
    results[lane*3] = texelFetch(color,p,0);
    results[lane*3+1] = vec4(intBitsToFloat(texelFetch(pick,p,0).r),0,0,0);
    Record m = rows[lane%2];
    results[lane*3+2] = textureLod(MAP(m), coords(m,vec4(1.03125,.25,.390625,.125)),0);
}
#endif
