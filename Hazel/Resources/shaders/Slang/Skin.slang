// MeshVertex (104 B) to shared raster and ray stream (72 B). Preserve CPU operation order.
ByteAddressBuffer bind;
StructuredBuffer<float4> palette;
RWByteAddressBuffer outputStream;
StructuredBuffer<uint2> sizes;
[numthreads(64,1,1)]
void skinVertices(uint2 lane : SV_DispatchThreadID) {
    if (lane.x >= sizes[0].x) return;
    uint v=lane.x*104, o=(lane.x+lane.y*sizes[0].x)*72;
    float3 p=asfloat(bind.Load3(v));
    float3 n=asfloat(bind.Load3(v+12));
    float4 t=asfloat(bind.Load4(v+24));
    uint4 j=bind.Load4(v+72);
    float4 w=asfloat(bind.Load4(v+88));
    float3 x=0,y=0,z=0,b=0;
    [unroll] for (uint k=0;k<4;k++) {
        if(w[k]>0) {
            uint q=(lane.y*sizes[0].y+j[k])*4;
            x+=palette[q].xyz*w[k];
            y+=palette[q+1].xyz*w[k];
            z+=palette[q+2].xyz*w[k];
            b+=palette[q+3].xyz*w[k];
        }
    }
    float3 position=(x*p.x+y*p.y)+(z*p.z+b);
    float3 a=cross(y,z), c=cross(z,x), d=cross(x,y);
    float det=dot(x,a);
    if(isfinite(det) && abs(det)>1e-10) {
        float3 normal=normalize((a*n.x+c*n.y+d*n.z)/det);
        float3 tangent=x*t.x+y*t.y+z*t.z;
        tangent-=normal*dot(normal,tangent);
        if(dot(tangent,tangent)>1e-14) {
            n=normal;
            t=float4(normalize(tangent),det<0 ? -t.w:t.w);
        }
    }
    outputStream.Store3(o,asuint(position));
    outputStream.Store3(o+12,asuint(n));
    outputStream.Store4(o+24,asuint(t));
    outputStream.Store4(o+40,bind.Load4(v+40));
    outputStream.Store4(o+56,bind.Load4(v+56));
}
