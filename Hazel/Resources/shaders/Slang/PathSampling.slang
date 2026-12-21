import Reflection;
import LightingMath;
import Scattering;
import RaySurface;
import RayFootprint;

public struct PathCamera
{
    public float4 origin, forward, right, up;
    public uint4 frame; // width, height, sample index, seed
    public uint4 control; // max scattering events, light count, cube side, flags
    public float4 environment; // cos, sin, gain, roulette start
    public float4 clear;
    public float4 solarDisk, solarBeam, airSource;
#ifndef HZ_GUIDES
    public uint4 window; // full width and height, top-left origin
    public float4 lens; // pupil radius and axial focus (m), reserved, reserved
#endif
}
public struct LightWord
{
    public uint4 fields;
}
public struct LightContext
{
    public float3 point;
    public uint count, rootSize;
    public float3 ng, n, view;
    public float alpha2;
    public bool primary;
}
public struct Source
{
    public float4 positionRange, incidentInner, directionOuter;
    public float pmf;
    public uint leaf;
    public uint4 key; // 0 directional, 1 local, 2 area, 3 environment
}
public struct SkyCell
{
    public float4 value; // RGB, texel probability
    public float threshold;
    public uint alias;
    public uint2 reserved;
}
public struct PathState
{
    public uint pixel, sampleIndex, bounce, seed;
    public float3 throughput, radiance, previous;
    public float pdf;
    public bool discrete;
    public uint medium; // retained section row + 1, exterior = 0
    public float etaScale; // roulette only
    public RayFootprint cone;
}
// PCG4D. One counter per (pixel, sample, seed, bounce*16 + dimension).
uint counterBits(PathState p, uint dimensionIndex)
{
    uint4 v = uint4(p.pixel,p.sampleIndex,p.seed,dimensionIndex)*1664525u+1013904223u;
    v.x+=v.y*v.w; v.y+=v.z*v.x; v.z+=v.x*v.y; v.w+=v.y*v.z;
    v ^= v>>16;
    v.x+=v.y*v.w; v.y+=v.z*v.x; v.z+=v.x*v.y; v.w+=v.y*v.z;
    return v.x;
}
public uint randomBits(PathState p,uint purpose)
{
    return counterBits(p,p.bounce*16+purpose);
}
// Weighted sequence 2. Preserve the legacy range 0..271 for up to 16
// scattering events. Each alias level owns a column and a threshold.
// Slots 6/7 select sky cells, 8 is reserved for the local conditional.
// Retries advance by 512, disjoint from all other slots and bounces.
public uint weightedBits(PathState p,uint slot)
{
    uint x=counterBits(p,288+10*p.bounce+slot);
    // Bijective avalanche before modulo reduction (same as coverage).
    x^=x>>16; x*=0x7feb352du;
    x^=x>>15; x*=0x846ca68bu;
    return x^(x>>16);
}
public uint weightedIndex(PathState p,uint slot,uint count)
{
    uint minimum=(0u-count)%count;
    uint bits=weightedBits(p,slot);
    while (bits<minimum) {
        slot+=512;
        bits=weightedBits(p,slot);
    }
    return bits%count;
}
public float dimension(PathState p, uint purpose)
{
    return (float(randomBits(p,purpose)>>9)+.5)*(1.0/8388608.0);
}
// Reject the incomplete interval of uint32 values. Keep retries outside
// all other dimensions and all supported bounces.
public uint choose(PathState p, uint purpose, uint count)
{
    uint threshold=(0u-count)%count;
    uint value=randomBits(p,purpose);
    while (value<threshold) {
        purpose+=512;
        value=randomBits(p,purpose);
    }
    return value%count;
}
// Only the primary delta conditional changes. Continuous reverse densities
// need the previous point, never a normal reconstructed at the emitter.
public LightContext lightContext(PathCamera c,float3 point)
{
    LightContext ctx={};
    ctx.point=point;
    ctx.count=c.control.y;
    ctx.rootSize=uint(c.clear.w);
    return ctx;
}
public LightContext lightContext(PathCamera c,float3 point,Reflection b,uint bounce)
{
    LightContext ctx=lightContext(c,point);
    ctx.primary=bounce==0;
    ctx.ng=b.ng;
    ctx.n=b.n;
    ctx.view=b.v;
    ctx.alpha2=b.alpha*b.alpha;
    return ctx;
}
// Bounded importance only. Keep every point and spot reachable, including
// those with zero proxy. Saturation here never modifies emitted radiance.
uint localTickets(LightContext ctx,StructuredBuffer<LightWord> table,uint i)
{
    float4 pos=asfloat(table[i].fields);
    float3 delta=pos.xyz-ctx.point;
    float d2=dot(delta,delta);
    if (!(d2>0 && d2<pos.w*pos.w)) return 1;
    float3 l=normalize(delta);
    float4 flux=asfloat(table[i+1].fields);
    float a=localAttenuation(d2,pos.w*pos.w,l,asfloat(table[i+2].fields),flux.w);
    float3 h=l+ctx.view;
    float cosH=dot(h,h)>0 ? saturate(dot(ctx.n,normalize(h))) : 0;
    float align=ctx.alpha2/max(1.e-8,1-cosH*cosH+ctx.alpha2);
    float proxy=maximum(flux.rgb)*a*abs(dot(l,ctx.ng))*(1+64*align*align);
    return 1+uint(4096*saturate(proxy));
}
// A nonzero local descriptor identifies a bounded range of stable leaf IDs.
// When evaluating, retain the supplied leaf. When sampling, replace the
// global conditional without changing its class or reusing its dimensions.
float localMass(LightContext ctx,StructuredBuffer<LightWord> table,uint descriptor,
                inout uint id,bool draw,PathState p)
{
    uint4 range=table[descriptor].fields;
    uint tickets[32];
    uint total=0;
    [loop] for (uint i=0;i<range.y;++i) {
        tickets[i]=localTickets(ctx,table,table[range.x+i].fields.y);
        total+=tickets[i];
    }
    if (draw) {
        uint pick=weightedIndex(p,8,total);
        id=range.x;
        [loop] while (pick>=tickets[id-range.x]) {
            pick-=tickets[id-range.x];
            ++id;
        }
    }
    return asfloat(range.z)*float(tickets[id-range.x])/float(total);
}
public float selectionPMF(LightContext ctx,StructuredBuffer<LightWord> table,uint id)
{
    if (ctx.rootSize==0) return 1.0/ctx.count;
    uint4 key=table[id].fields;
    if (ctx.primary && key.x==1 && key.z!=0) {
        PathState unused={};
        return localMass(ctx,table,key.z,id,false,unused);
    }
    return asfloat(key.w);
}
public Source sampleLight(LightContext ctx,StructuredBuffer<LightWord> table,PathState p)
{
    uint id=0;
    if (ctx.rootSize==0) id=choose(p,2,ctx.count);
    else {
        uint base=ctx.count,n=ctx.rootSize;
        // Independent counter keys per level. The threshold uses all 32 bits.
        [loop] for (uint level=0;level<3;++level) {
            uint column=base+weightedIndex(p,2*level,n);
            uint4 bin=table[column].fields;
            if (weightedBits(p,2*level+1)>=bin.x) bin=table[bin.y].fields;
            id=bin.z;
            if (bin.w==0) break;
            base=id;
            n=bin.w;
        }
    }
    Source s={};
    s.key=table[id].fields;
    s.pmf=ctx.rootSize==0 ? 1.0/ctx.count : asfloat(s.key.w);
    if (ctx.primary && s.key.x==1 && s.key.z!=0) {
        s.pmf=localMass(ctx,table,s.key.z,id,true,p);
        s.key=table[id].fields;
    }
    s.leaf=id;
    if (s.key.x<2) {
        uint i=s.key.y;
        s.positionRange=asfloat(table[i].fields);
        s.incidentInner=asfloat(table[i+1].fields);
        s.directionOuter=asfloat(table[i+2].fields);
    }
    return s;
}
public float powerWeight(float a,float b)
{
    if (a<=0) return 0;
    float scale = max(a,b);
    a/=scale; b/=scale;
    return a*a/(a*a+b*b);
}
public float3 spawnPoint(HitTriangle h,float3 n)
{
    return h.position+n*dot(abs(n),h.error);
}
// Round the existing error-bound offset one ULP farther on the chosen
// geometric side. A sign transition at exactly zero needs special care.
public float3 interfaceOrigin(HitTriangle h,float3 n)
{
    float3 point=spawnPoint(h,n);
    [ForceUnroll] for (int i=0;i<3;++i) {
        if (n[i]==0) continue;
        if (abs(point[i])<1.17549435e-38) point[i]=sign(n[i])*1.17549435e-38;
        else point[i]=asfloat(asuint(point[i])+((point[i]>0)==(n[i]>0) ? 1u : 0xffffffffu));
    }
    return point;
}
public float areaDensity(float3 offset, HitTriangle h, uint count,float pmf)
{
    float3 twiceArea = cross(h.edge1,h.edge2);
    float d2 = dot(offset,offset), projected = abs(dot(offset,twiceArea));
    if (projected<=0) return 0;
    return count!=0 ? 2*d2*sqrt(d2)/(count*projected) : (2*pmf*d2)*sqrt(d2)/projected;
}
float3 yaw(float3 d,float c,float s) { return float3(c*d.x-s*d.z,d.y,s*d.x+c*d.z); }
public uint skyIndex(PathCamera c,StructuredBuffer<SkyCell> sky,PathState p)
{
    uint side=c.control.z;
    uint count=6*side*side;
    uint i=c.clear.w==0 ? choose(p,10,count) : weightedIndex(p,6,count);
    float coin=c.clear.w==0 ? dimension(p,5) : (float(weightedBits(p,7)>>9)+.5)/8388608.0;
    if (coin>=sky[i].threshold) i=sky[i].alias;
    return i;
}
public float3 skySample(PathCamera c,StructuredBuffer<SkyCell> sky,PathState p,float2 jitter)
{
    uint side=c.control.z;
    uint i=skyIndex(c,sky,p);
    float2 uv=2*(float2(i%side,(i/side)%side)+jitter)/side-1;
    uint f=i/(side*side);
    float a=uv.x,b=uv.y;
    float3 d=f==0?float3(1,-b,-a):f==1?float3(-1,-b,a):f==2?float3(a,1,b):
             f==3?float3(a,-1,-b):f==4?float3(a,-b,1):float3(-a,-b,-1);
    return normalize(yaw(d,c.environment.x,-c.environment.y));
}
// Reconstruct the linked, low resolution sky continuously on either side
// of cube edges. Do not filter the proposal: sampling is still uniform in
// the chosen cell, and reverse densities use that exact discrete mass.
void skyFace(float3 d,out uint f,out float2 ab)
{
    float3 a=abs(d);
    if (a.x>=max(a.y,a.z)) {
        f=d.x>0?0:1; ab=float2(d.x>0?-d.z:d.z,-d.y)/a.x;
    } else if (a.y>=a.z) {
        f=d.y>0?2:3; ab=float2(d.x,d.y>0?d.z:-d.z)/a.y;
    } else {
        f=d.z>0?4:5; ab=float2(d.z>0?d.x:-d.x,-d.y)/a.z;
    }
}
float3 skyTap(StructuredBuffer<SkyCell> sky,uint side,uint f,int2 cell)
{
    if (any(cell<0) || any(cell>=int(side))) {
        float2 uv=2*(float2(cell)+.5)/side-1;
        float a=uv.x,b=uv.y;
        float3 d=f==0?float3(1,-b,-a):f==1?float3(-1,-b,a):f==2?float3(a,1,b):
                 f==3?float3(a,-1,-b):f==4?float3(a,-b,1):float3(-a,-b,-1);
        skyFace(d,f,uv);
        cell=clamp(int2((uv*.5+.5)*side),int2(0),int2(side-1));
    }
    return sky[(f*side+uint(cell.y))*side+uint(cell.x)].value.rgb;
}
public float3 skyValue(PathCamera c,StructuredBuffer<SkyCell> sky,float3 direction,float pmf,out float pdf)
{
    pdf=0;
    uint side=c.control.z;
    if (side==0) return 0;
    float3 d=yaw(direction,c.environment.x,c.environment.y);
    uint f;
    float2 ab;
    skyFace(d,f,ab);
    uint2 cell=min(uint2((ab*.5+.5)*side),uint2(side-1));
    SkyCell entry=sky[(f*side+cell.y)*side+cell.x];
    float4 value=entry.value;
    float q=1+dot(ab,ab);
    if ((c.control.w & 1)!=0) {
        float mass=c.clear.w==0 ? value.w : asfloat(entry.reserved.x);
        float numerator=mass*side*side*q*sqrt(q);
        pdf=c.clear.w==0 ? numerator/(4*c.control.y) : numerator*(.25*pmf);
    }
    if ((c.control.w & (1u<<17))!=0) {
        float2 xy=(ab*.5+.5)*side-.5;
        int2 base=int2(floor(xy));
        float2 t=frac(xy);
        float3 top=lerp(skyTap(sky,side,f,base),skyTap(sky,side,f,base+int2(1,0)),t.x);
        float3 bottom=lerp(skyTap(sky,side,f,base+int2(0,1)),skyTap(sky,side,f,base+int2(1,1)),t.x);
        return lerp(top,bottom,t.y)*c.environment.z;
    }
    return value.rgb*c.environment.z;
}
