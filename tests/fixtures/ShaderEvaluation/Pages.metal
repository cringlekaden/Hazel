#include <metal_stdlib>
using namespace metal;
struct Page { array<texture2d<float>,2> images; array<sampler,2> states; };
struct Directory { device const Page* pages[2]; };
struct Flat { array<texture2d<float>,256> images; array<sampler,2> states; };
kernel void pagesCS(uint lane [[thread_position_in_grid]], constant Directory& directory [[buffer(0)]],
                     constant Flat& flat [[buffer(1)]], device float4* output [[buffer(2)]]) {
    uint i=lane%2;
    device const Page& p=*directory.pages[i];
    float2 uv=i ? float2(1.78125,.25) : float2(1.03125,.25);
    output[lane*2]=p.images[1].sample(p.states[0],uv,level(0));
    output[lane*2+1]=flat.images[255*i].sample(flat.states[1-i],uv,level(0));
}
