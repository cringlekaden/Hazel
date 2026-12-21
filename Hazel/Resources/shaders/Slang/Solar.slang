// 32 B statistics followed by one visibility / blocker-distance pair per native pixel.
RWStructuredBuffer<uint> samples;
StructuredBuffer<float4> view;
StructuredBuffer<uint4> before;
RWStructuredBuffer<uint4> history;
Texture2D<float4> point;
Texture2D<float4> plane;
#ifdef MIRROR
[vk::image_format("rgba16f")] RWTexture2D<float4> result;
#else
[vk::image_format("r8")] RWTexture2D<float> result;
#endif

uint encodeNormal(float3 n) {
    uint3 v=uint3(round(saturate(n*.5+.5)*1023));
    return v.x+(v.y<<10)+(v.z<<20);
}
float3 normalOf(uint v) {
    return float3(uint3(v,v>>10,v>>20)&1023u)*(2./1023.)-1.;
}
uint at(int2 p,uint width) { return p.y*width+p.x; }
bool inside(int2 p,int2 size) { return all(p>=0) && all(p<size); }
float clipW(float4 p) { return dot(view[4],p); }
float value(uint v) { return f16tof32(v&65535u); }
float age(uint v) { return float((v>>16)&63); }
float radius(uint v) { return float(v>>22)*.0625; }

// Changed bounds are projected in light space, independent of receiver motion.
// Include a cone margin that increases with distance to the far side of the box.
bool affected(float3 world) {
    float3 q=float3(dot(view[6].xyz,world),dot(view[7].xyz,world),dot(view[8].xyz,world));
    [loop] for(uint i=0;i<uint(view[5].w);++i) {
        float3 lo=view[9+i*2].xyz, hi=view[10+i*2].xyz;
        float r=max(0.f,hi.z-q.z)*.00468*view[7].w+.0001;
        if(q.z<=hi.z+.0001 && all(q.xy>=lo.xy-r) && all(q.xy<=hi.xy+r)) return true;
    }
    return false;
}

[numthreads(8,8,1)]
void temporalSun(uint3 id:SV_DispatchThreadID) {
    int2 size=int2(view[5].xy);
    int2 p=int2(id.xy);
    if(!inside(p,size)) return;
    uint index=at(p,size.x);
    float4 wp=point.Load(int3(p,0));
    if(wp.w==0) { history[index]=uint4(0,0,0,f32tof16(1.f)); return; }
    float4 world=float4(wp.xyz,1);
    float depth=clipW(world);
    float3 n=plane.Load(int3(p,0)).xyz;
    float observation=value(samples[8+index]);
    float sum=0, total=0, nearest=65504;
    // The raw neighborhood crosses wave boundaries. Binary second moment equals mean.
    [unroll] for(int y=-2;y<=2;++y) [unroll] for(int x=-2;x<=2;++x) {
        int2 t=p+int2(x,y);
        if(!inside(t,size)) continue;
        uint pair=samples[8+at(t,size.x)];
        float d=f16tof32(pair>>16);
        nearest=min(nearest,d>0 ? d : 65504.);
        sum+=value(pair);
        total+=1;
    }
    float mu=sum/total;
    float sigma=sqrt(max(0.f,mu*(1-mu)));
    float spread=nearest<65504 ? min(63.f,nearest*view[6].w/max(depth,.0001)) : 0;
    float mean=observation, count=1;
    bool changed=view[5].w>0 && affected(wp.xyz);
    if(view[5].z!=0 && !changed) {
        float3 prev=float3(dot(view[0],world),dot(view[1],world),dot(view[3],world));
        float2 uv=prev.xy/max(prev.z,.0001)*.5+.5;
        int2 dst=int2(floor(uv*size));
        if(prev.z>0 && inside(dst,size)) {
            uint4 prior=before[at(dst,size.x)];
            float deviation=abs(asfloat(prior.x)-prev.z);
            if (prior.z==asuint(wp.w) && deviation<.006*prev.z+.0001 && dot(normalOf(prior.y),n)>.985) {
                float h=value(prior.w);
                float extent=1.35*sigma+.30;
                float confidence=min(age(prior.w),23.);
                if (abs(mu-h)>.42+.6*sigma) confidence=min(confidence,1.);
                h=clamp(h,mu-extent,mu+extent);
                count=confidence+1;
                mean=lerp(h,observation,1./count);
                if(spread==0) spread=radius(prior.w);
            }
        }
    }
    history[index]=uint4(asuint(depth),encodeNormal(n) | (changed ? 0x40000000u : 0u),asuint(wp.w),
        f32tof16(mean)|(uint(count)<<16)|(uint(round(spread*16))<<22));
}

[numthreads(8,8,1)]
#ifdef MIRROR
void resolveMirrorSun(uint3 id:SV_DispatchThreadID)
#else
void resolveSun(uint3 id:SV_DispatchThreadID)
#endif
{
    int2 size=int2(view[5].xy), p=int2(id.xy);
    if(!inside(p,size)) return;
    uint index=at(p,size.x);
    uint4 center=history[index];
    float mean=value(center.w), count=age(center.w);
    float r=radius(center.w);
    float outV=mean;
    if(center.z!=0 && r>.25) {
        float kernel=clamp(r*.37,.15,count<5 ? 1.7 : 1.28);
        // Only a wide footprint disqualified by a caster edit needs the
        // larger support. The range and surface tests apply to every tap.
        bool wide=(center.y&0x40000000u)!=0 && r>=6;
        if(wide) kernel=clamp(r*.18,1.7,3.0);
        float inv=.5/(kernel*kernel);
        float3 n=normalOf(center.y);
        float sum=0, weights=0;
        [unroll] for(int y=-2;y<=2;++y) [unroll] for(int x=-2;x<=2;++x) {
            int2 t=p+int2(x,y);
            if(!inside(t,size)) continue;
            uint4 other=history[at(t,size.x)];
            if(other.z!=center.z || abs(asfloat(other.x)-asfloat(center.x))>.012*asfloat(center.x)+.0001 ||
               dot(n,normalOf(other.y))<.98) continue;
            float v=value(other.w);
            float w=exp(-float(x*x+y*y)*inv);
            sum+=w*v; weights+=w;
        }
        if(wide) {
            [loop] for(int y=-5;y<=5;++y) [loop] for(int x=-5;x<=5;++x) {
                if(abs(x)<=2 && abs(y)<=2) continue;
            int2 t=p+int2(x,y);
            if(!inside(t,size)) continue;
            uint4 other=history[at(t,size.x)];
            if(other.z!=center.z || abs(asfloat(other.x)-asfloat(center.x))>.012*asfloat(center.x)+.0001 ||
               dot(n,normalOf(other.y))<.98) continue;
            float v=value(other.w);
            float w=exp(-float(x*x+y*y)*inv);
            sum+=w*v; weights+=w;
        }
        }
        outV=sum/max(weights,.001);
    }
#ifdef MIRROR
    result[p]=float4(outV,result[p].yzw);
#else
    result[p]=outV;
#endif
}
