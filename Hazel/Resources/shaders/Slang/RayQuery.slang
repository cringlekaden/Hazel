// Distances in region space on normalized rays, [minimum, maximum).
struct RayInput { float4 originMin; float4 directionMax; uint4 control; };
struct RayResult { uint4 key; float4 intersection; };
#ifdef HZ_PATH
import Reflection;
import PathSampling;
import Atmosphere;
import LightingMath;
StructuredBuffer<PathCamera> camera;
#else
StructuredBuffer<RayInput> rays;
#endif
// Zero/one for ordinary sections. Larger values point into the appended
// per-primitive group table of a single-sided ordered stamp section.
StructuredBuffer<uint> sides;
#ifdef HZ_REACH
uint stampGroup(uint side, uint primitive)
{
    if (side < 2) return 0;
    return sides[side + primitive];
}
#endif
#ifdef HZ_PATH
#ifdef HZ_GUIDES
RWStructuredBuffer<uint> failure;
#else
RWStructuredBuffer<float4> sums;
#endif
#else
#ifdef HZ_DIRECTIONAL
RWStructuredBuffer<uint> hits;
#else
RWStructuredBuffer<RayResult> hits;
#endif
#endif
RaytracingAccelerationStructure scene;

#ifdef HZ_REACH
import RaySurface;
import RayFootprint;
import Surface;
import Material;
StructuredBuffer<RaySection> sections;
#ifdef HZ_PATH
#ifdef HZ_GUIDES
StructuredBuffer<float4> reprojection; // current and previous clip columns, sampling controls
#else
StructuredBuffer<float4> previous;
#endif
#else
#ifdef HZ_DIRECTIONAL
RWStructuredBuffer<uint> surfaces;
#else
RWStructuredBuffer<RaySurface> surfaces;
#endif
#endif
ParameterBlock<RayTable> resources;
#endif

// Integer avalanche permutation. Candidate identity is local to the retained
// revision. Retries and traversal reordering must see the same trial.
uint mixCoverage(uint x)
{
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    return x ^ (x >> 16);
}
bool covered(float alpha,uint key,uint section,uint primitive,bool representative)
{
    if (representative) return alpha>=.5;
    uint bits=mixCoverage(mixCoverage(key ^ section) ^ primitive);
    return (float(bits>>9)+.5)*(1.0/8388608.0) < saturate(alpha);
}

#ifdef HZ_PATH
RayResult traceAccepted(RayInput input, out uint rowIndex, uint key, bool representative=false, uint2 emitter=uint2(0xffffffffu), uint2 source=uint2(0xffffffffu), uint omit=0xffffffffu)
#else
RayResult traceAccepted(RayInput input, out uint rowIndex, uint key, bool representative=false)
#endif
{
    rowIndex=0;
    RayDesc ray = {input.originMin.xyz, 0, input.directionMax.xyz, input.directionMax.w};
    RayResult result = (RayResult)0;
#ifdef HZ_REACH
    // First select the nearest accepted physical event. Only for a marked
    // closest hit, replay the same trials and take the last accepted stamp.
    // Binary visibility is simply the union of those same keyed trials.
    uint group=0;
    [loop] for (uint pass=0; pass<2; ++pass) {
#endif
        RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
        query.TraceRayInline(scene, RAY_FLAG_NONE, input.control.x, ray);
        bool visibility = input.control.y != 0;
#ifdef HZ_REACH
        RayFootprint cone = RayFootprint(asfloat(input.control.z),asfloat(input.control.w));
#endif
        while (query.Proceed())
        {
            float t = query.CandidateTriangleRayT();
            if (t < input.originMin.w || t >= input.directionMax.w) continue;
            uint section = query.CandidateInstanceID() + query.CandidateGeometryIndex();
#ifdef HZ_PATH
            if (section==omit) continue;
            // A straight segment cannot re-cross either planar endpoint.
            // Rounding near a zero plane can report either one as a blocker.
            if (section==source.x && query.CandidatePrimitiveIndex()==source.y) continue;
            if (section==emitter.x && query.CandidatePrimitiveIndex()==emitter.y) continue;
#endif
            uint side = sides[section];
            if (!query.CandidateTriangleFrontFace() && side != 1) continue;
#ifdef HZ_REACH
            uint primitive=query.CandidatePrimitiveIndex();
            if (group != 0 && (section != rowIndex || primitive <= result.key.z ||
                               stampGroup(side,primitive) != group)) continue;
#ifdef HZ_PATH
            // Continuations pass the previous face as emitter. Direct connections
            // pass it as source. Exclude the entire originating sheet event.
            if (side >= 2 && (section==source.x || section==emitter.x)) {
                uint g=stampGroup(side,primitive);
                uint endpoint=section==source.x ? source.y : emitter.y;
                if (g!=0 && stampGroup(side,endpoint)==g) continue;
            }
#endif
            RaySection row = sections[section];
            if ((row.source.w & 6) != 0) {
                HitTriangle h = hitTriangle(resources,row,query.CandidatePrimitiveIndex(),
                    query.CandidateTriangleBarycentrics(),cone,t,ray.Direction);
                SceneMaterial m = resources.records[NonUniformResourceIndex(row.source.y)][0];
                float4 chart;
                float opacity = rayBase(resources,row,m,h,chart).a;
                if ((row.source.w & 2) != 0) {
                    if (!passesMask(opacity,m.emissionCutoff.a,true)) continue;
                } else if (!covered(opacity,key,section,query.CandidatePrimitiveIndex(),representative)) continue;
            }
            if (group!=0) {
                // Never commit here. A commit prunes later source stamps at a
                // slightly greater t, making priority depend on traversal order.
                result.key.z=primitive;
                result.intersection=float4(t,query.CandidateTriangleBarycentrics(),1);
                continue;
            }
#endif
            query.CommitNonOpaqueTriangleHit();
            if (visibility) { query.Abort(); break; }
        }
#ifdef HZ_REACH
        if (group!=0) break;
#endif
        if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
        {
            result.key.w = 1;
#ifdef HZ_SOLAR
            result.intersection.x = query.CommittedRayT();
#endif
            if (!visibility)
            {
                result.key.xyz = uint3(query.CommittedInstanceIndex(), query.CommittedGeometryIndex(),
                                       query.CommittedPrimitiveIndex());
                rowIndex = query.CommittedInstanceID()+result.key.y;
#ifdef HZ_REACH
                group=stampGroup(sides[rowIndex],result.key.z);
#endif
                result.intersection = float4(query.CommittedRayT(), query.CommittedTriangleBarycentrics(),
                                             query.CommittedTriangleFrontFace() ? 1.0 : 0.0);
            }
        }
#ifdef HZ_REACH
        if (group==0) break;
    }
#endif
    return result;
}

#ifndef HZ_PATH
#ifdef HZ_DIRECTIONAL
Texture2D<float4> receiverPoint;
Texture2D<float4> receiverPlane;
#ifdef HZ_MIRROR
import Frames;
import Reflection;
import Scattering;
[vk::image_format("rgba16f")] RWTexture2D<float4> visibilityOut;
#else
[vk::image_format("r8")] RWTexture2D<float> visibilityOut;
#endif

// One FP32 step away from the oriented plane after projecting the scene
// uncertainty onto its normal. Resolve signed zero before changing the bits.
float outwardULP(float x, float n)
{
    if (n == 0) return x;
    if (x == 0) return asfloat(n < 0 ? 0x80000001u : 1u);
    return asfloat(asuint(x) + ((x < 0) == (n < 0) ? 1u : 0xffffffffu));
}

#ifdef HZ_MIRROR
// Private 1x full-rate screen. Red remains the independently enabled A2-H
// result. GBA are incoming linear RGB, before the forward receiver's weight.
// Negative values are reserved for the resolver. Black is a real estimate.
static const float3 mirrorMiss = float3(-1);
static const float3 mirrorUnavailable = float3(-2);
static const float3 mirrorPanel = float3(-3);

uint receiverPixels()
{
    uint w,h;
    receiverPoint.GetDimensions(w,h);
    return w*h;
}

// The previous atomic value is also the capacity check. Out-of-range
// counters identify a malformed dispatch or a missing host clear.
void countMirrorHit(uint index)
{
    uint old;
    InterlockedAdd(hits[index],1u,old);
    if (old>=(index==7u ? receiverPixels()*2u : receiverPixels())) surfaces[7]=1u;
}
void countMirrorSurface(uint index)
{
    uint old;
    InterlockedAdd(surfaces[index],1u,old);
    if (old>=receiverPixels()) surfaces[7]=1u;
}

float3 mirrorOrigin(float3 p, float3 n, float3 error)
{
    float3 o = p+n*dot(abs(n),error);
    return float3(outwardULP(o.x,n.x),outwardULP(o.y,n.y),outwardULP(o.z,n.z));
}

bool mirrorSimple(RaySurface s)
{
    return s.coat.x==0 && s.anisotropy.z==0 && s.film.x==0 && !any(s.sheen.rgb>0) &&
           s.diffuseTransmission.w==0 && s.transmission.x==0;
}

// One directional and at most one rectangle center. Evaluate the shared
// opaque BRDF towards the receiver. The rectangle uses one quadrature point,
// with a per-channel unit reflectance bound for unresolved glossy lobes.
// This approximation applies only to the secondary surface.
float3 mirrorLighting(RaySurface s, HitTriangle h, uint flags, float3 outgoing,
                      RayInput parameters, RayInput view, bool count)
{
    if (s.options.x>.5) return s.base.rgb;
    if (!mirrorSimple(s)) return mirrorUnavailable;
    Reflection b = reflectionFor(s,outgoing,flags,h);
    float3 radiance = s.emission.rgb;
    // Mean diffuse sky irradiance / pi from the accepted environment.
    radiance += asfloat(view.control.xyz)*s.parameters.z*b.diffuse*
                (1-fresnelSchlick(b.dielectric,b.edge,saturate(dot(b.n,outgoing))));
    float3 start = mirrorOrigin(h.position,b.ng,h.error);
    [loop] for (uint i=0; i<=parameters.control.y; ++i)
    {
        float3 light = parameters.directionMax.xyz;
        float3 incident = view.directionMax.xyz;
        float3 shadowDir = light;
        float limit = parameters.directionMax.w;
        float solidAngle = 1;
        bool shadow = true;
        if (i!=0)
        {
            RayInput panel = rays[2+i];
            float3 delta = panel.originMin.xyz-h.position;
            float d2 = dot(delta,delta);
            if (d2<=0) continue;
            light = delta*rsqrt(d2);
            float3 front = panel.directionMax.xyz;
            if (dot(front,light)>=0) continue;
            solidAngle = panel.originMin.w*(-dot(front,light))/d2;
            incident = asfloat(panel.control.xyz);
            shadow = panel.directionMax.w>.5;
            float3 end = mirrorOrigin(panel.originMin.xyz,front,parameters.originMin.xyz);
            float3 path = end-start;
            if (dot(path,light)<=0) continue;
            limit = length(path);
            shadowDir = path/limit;
        }
        float cosine = dot(b.ng,light);
        if (cosine<=0 || !any(incident>0)) continue;
        float3 response = evaluateScattering(b,light).f*(cosine*solidAngle);
        if (i!=0) response = saturate(response);
        if (!any(response>0)) continue;
        if (shadow)
        {
            if (dot(shadowDir,b.ng)<=0) continue;
            // Same fixed base mip policy as A2-H for binary visibility.
            RayInput query = RayInput(float4(start,0),float4(shadowDir,limit),uint4(255,1,asuint(-1.0f),0));
            uint index;
            RayResult blocker = traceAccepted(query,index,0);
            if (count) countMirrorHit(7);
            if (blocker.key.w!=0) continue;
        }
        radiance += incident*response;
    }
    if (!all(radiance>=0) || !all(radiance<=65504)) return mirrorUnavailable;
    return radiance;
}

float3 traceMirror(float4 p, float4 plane, float3 ng, RayInput parameters, bool count)
{
    if (p.w<1 || p.w>float(parameters.control.w))
    {
        if (count) countMirrorSurface(5);
        return mirrorUnavailable;
    }
    RaySection receiver = sections[uint(p.w)-1];
    if (plane.w<0 || plane.w>=float(receiver.identity.w))
    {
        if (count) countMirrorSurface(5);
        return mirrorUnavailable;
    }
    if ((receiver.source.w & 262u)!=0) return mirrorUnavailable; // mask, blend or panel
    RayInput view = rays[1];
    SceneMaterial m = resources.records[NonUniformResourceIndex(receiver.source.y)][0];
    if (m.options.x>.5 || ((uint(m.options.z)&2u)==0 && m.surface.y>view.originMin.w))
        return mirrorUnavailable;

    // Recover material attributes on the winning posed raster triangle. The
    // stored world point and oriented geometric plane still own the origin.
    float3 eye = view.originMin.xyz-p.xyz;
    float distance = length(eye);
    if (distance<=0 || dot(ng,eye)<=0) return mirrorUnavailable;
    float3 v = eye/distance;
    RayFootprint cone = RayFootprint(0,view.directionMax.w);
    uint primitive = uint(plane.w);
    HitTriangle a = hitTriangle(resources,receiver,primitive,float2(0),cone,distance,-v);
    float3 area = cross(a.edge1,a.edge2);
    float3 q = p.xyz-a.position;
    float2 uv = float2(dot(cross(q,a.edge2),area),dot(cross(a.edge1,q),area))/dot(area,area);
    if (!all(float3(uv,1-uv.x-uv.y)>=-.001))
    {
        if (count) countMirrorSurface(5);
        return mirrorUnavailable;
    }
    bool front = dot(area,ng)*((receiver.source.w&1u)!=0 ? -1 : 1)>0;
    HitTriangle h = hitTriangle(resources,receiver,primitive,uv,cone,distance,-v);
    RaySurface material = decodeSurface(resources,receiver,h,primitive,front);
    if (material.parameters.y>view.originMin.w || !mirrorSimple(material)) return mirrorUnavailable;
    if (count) countMirrorHit(3);
    float3 n = resolveShadingNormal(material.normal.xyz,ng,v);
    float3 direction = normalize(reflect(-v,n));
    if (dot(n,v)<=0 || dot(direction,ng)<0) return mirrorUnavailable;
    float3 origin = mirrorOrigin(p.xyz,ng,parameters.originMin.xyz);
    cone.width = cone.diameter(distance);
    RayInput input = RayInput(float4(origin,0),float4(direction,parameters.directionMax.w),
                               uint4(255,0,asuint(cone.width),asuint(cone.spread)));
    uint row;
    RayResult result = traceAccepted(input,row,0);
    if (count) countMirrorHit(4);
    if (result.key.w==0)
    {
        if (count) countMirrorSurface(1);
        return mirrorMiss;
    }
    RaySection section = sections[row];
    HitTriangle target = hitTriangle(resources,section,result.key.z,result.intersection.yz,
                                     cone,result.intersection.x,direction);
    if (count)
    {
        countMirrorHit(5);
        RayInput vp = rays[2];
        float4 pos = float4(target.position,1);
        float2 xy = float2(dot(vp.originMin,pos),dot(vp.directionMax,pos));
        float w = dot(asfloat(vp.control),pos);
        if (w<=0 || any(abs(xy)>w)) countMirrorHit(6);
    }
    // The analytic primary rectangle already owns this event. Both opaque
    // sides terminate the ray, including the dark rear and zero-radiance case.
    if ((section.source.w&256u)!=0)
    {
        if (count) countMirrorSurface(3);
        return mirrorPanel;
    }
    RaySurface s = decodeSurface(resources,section,target,result.key.z,result.intersection.w>.5);
    float3 value = mirrorLighting(s,target,section.source.w,-direction,parameters,view,count);
    if (count && value.x<0) countMirrorSurface(2);
    if (count && all(value==0)) countMirrorSurface(4);
    return value;
}
#endif

[numthreads(32,1,1)]
void inspectRays(uint lane : SV_DispatchThreadID)
{
    uint width,height;
    receiverPoint.GetDimensions(width,height);
    uint pixels = width*height;
    if (lane >= pixels) return;
    uint2 pixel = uint2(lane % width, lane / width);
    RayInput parameters = rays[0];
    float4 p = receiverPoint.Load(int3(pixel,0));
    float4 plane = receiverPlane.Load(int3(pixel,0));
    float visible = 1.0;
#ifdef HZ_SOLAR
    float blocker = 0;
#endif
#ifdef HZ_MIRROR
    float3 incoming = mirrorUnavailable;
#endif
    if (p.w != 0)
    {
        uint oldCount;
        bool count = parameters.originMin.w > 0;
        if (count) { InterlockedAdd(surfaces[0], 1u, oldCount); if(oldCount >= pixels) visible = 0; }
        float3 n = normalize(plane.xyz);
#ifdef HZ_MIRROR
        incoming = traceMirror(p,plane,n,parameters,count);
        if (parameters.control.x!=0 && dot(n,parameters.directionMax.xyz) > 0)
#else
        if (dot(n,parameters.directionMax.xyz) > 0)
#endif
        {
            float3 o = p.xyz + n * dot(abs(n),parameters.originMin.xyz);
            o = float3(outwardULP(o.x,n.x), outwardULP(o.y,n.y), outwardULP(o.z,n.z));
            // Visibility terminates on the first accepted event. Negative
            // cone width selects a fixed base mip for admitted cutouts.
#ifdef HZ_SOLAR
            // A 2D rank-one lattice in disk area and azimuth. A screen-space
            // interleaved phase distributes nearby rays across the emitter.
            uint step = parameters.control.z;
            float2 q = float2(pixel);
            float2 offset = frac(float2(dot(q,float2(.754877666,.569840291)),
                                        dot(q,float2(.438447187,-.323606798))) +
                                 float2(float(step*3242174889u),float(step*2447445414u)) / 4294967296.);
            float3 axis = parameters.directionMax.xyz;
            float3 seed = abs(axis.z) < .99 ? float3(0,0,1) : float3(0,1,0);
            float3 u = normalize(cross(seed,axis));
            float3 v = cross(axis,u);
            float diameter = asfloat(parameters.control.x);
            float s = sin(diameter * .00436332312999);
            float h = 2*s*s*offset.x;
            float phi = 6.28318530718*offset.y;
            float3 direction = axis*(1-h)+sqrt(h*(2-h))*(u*cos(phi)+v*sin(phi));
            RayInput input = RayInput(float4(o,0),float4(direction,parameters.directionMax.w),uint4(255,1,asuint(-1.0f),0));
#else
            RayInput input = RayInput(float4(o,0),parameters.directionMax,uint4(255,1,asuint(-1.0f),0));
#endif
            uint row;
            RayResult result = traceAccepted(input,row,0);
            if (result.key.w != 0) visible = 0.0;
#ifdef HZ_SOLAR
            if (result.key.w != 0) blocker = result.intersection.x;
            if (dot(direction,n)<=0) visible = 0.0;
#endif
            if (count)
            {
                { InterlockedAdd(hits[0], 1u, oldCount); if(oldCount >= pixels) visible = 0; }
                { InterlockedAdd(hits[1], 1u, oldCount); if(oldCount >= pixels) visible = 0; }
                if (result.key.w != 0) { InterlockedAdd(hits[2], 1u, oldCount); if(oldCount >= pixels) visible = 0; }
            }
        }
    }
#ifdef HZ_SOLAR
    surfaces[8+lane] = f32tof16(visible) | (f32tof16(blocker)<<16);
#endif
#ifdef HZ_MIRROR
    visibilityOut[pixel] = float4(visible,incoming);
#else
    visibilityOut[pixel] = visible;
#endif
}
#else
[numthreads(32,1,1)]
void inspectRays(uint lane : SV_DispatchThreadID)
{
    RayInput input = rays[lane];
    uint index;
    // Reuse spare bytes above the diagnostic mask and mode.
    uint key=(input.control.x>>8) | (input.control.y & 0xff000000u);
    input.control.xy &= 255u;
    RayResult result = traceAccepted(input,index,key);
#ifdef HZ_REACH
    RaySurface surface = {};
    if (result.key.w!=0 && input.control.y==0) {
        RayFootprint cone = RayFootprint(asfloat(input.control.z),asfloat(input.control.w));
        RaySection committed = sections[index];
        HitTriangle h = hitTriangle(resources,committed,result.key.z,result.intersection.yz,
                                    cone,result.intersection.x,input.directionMax.xyz);
        surface = decodeSurface(resources,committed,h,result.key.z,result.intersection.w > .5);
    }
    if (input.control.y != 2) surfaces[lane] = surface;
#endif
    hits[lane] = result;
}
#endif
#else
StructuredBuffer<LightWord> sources;
StructuredBuffer<SkyCell> sky;
#ifndef HZ_GUIDES
RWStructuredBuffer<uint> failure;
#endif
RWTexture2D<float4> meanImage;
#ifdef HZ_GUIDES
import Scattering;
RWTexture2D<float> projectedDepth;
RWTexture2D<float2> motion;
RWTexture2D<float4> worldNormal;
RWTexture2D<float4> diffuse;
RWTexture2D<float4> specular;
RWTexture2D<float> roughness;
RWTexture2D<float> guideScalar;
#endif

RayInput pathRay(float3 origin,float3 d,float bound,RayFootprint cone,bool shadow)
{
    return RayInput(float4(origin,1.17549435e-38),float4(d,bound),uint4(255,shadow?1:0,asuint(cone.width),asuint(cone.spread)));
}
static const float infinityBound=3.402823e38;
// Native triangle queries can miss a shared edge even inside a certified
// shell. Clip the unchanged line to its convex supporting half-spaces only
// when traversal fails to return the expected shell. Keep closer interior
// objects. Reject unresolved hits instead of leaking sky or outside emission.
RayResult convexExit(RaySection section,float3 origin,float3 d)
{
    RayResult result={};
    float bound=infinityBound;
    for (uint i=0;i<section.identity.w;++i) {
        HitTriangle h=hitTriangle(resources,section,i,float2(0),RayFootprint(0,0),0,d);
        float3 area=cross(h.edge1,h.edge2);
        float denom=dot(area,d);
        if (((section.source.w&1)!=0 ? -denom : denom)<=0) continue;
        float gap=dot(area,h.position-origin);
        // An inward offset on one face can put the origin within roundoff
        // of a different outgoing face at a sharp edge. Admit a zero-length
        // exit only inside its reconstructed plane error interval.
        if (gap/denom<0 && abs(gap)>dot(abs(area),h.error)) continue;
        float t=max(0,gap/denom);
        if (t>=bound) continue;
        float3 q=origin-h.position+t*d;
        float2 uv=float2(dot(cross(q,h.edge2),area),dot(cross(h.edge1,q),area))/dot(area,area);
        // Several triangles can share one support plane. Only a triangle
        // containing the crossing may tighten the interval.
        if (!all(uv>=-1e-4) || !(uv.x+uv.y<=1.0001)) continue;
        bound=t;
        result.key=uint4(0,0,i,1);
        result.intersection=float4(t,uv,0);
    }
    return result;
}

// At a projected silhouette the native query can report a back face
// to an exterior ray. Resolve that one certified convex interval from
// its supporting planes. Never infer an interior from an unmatched exit.
RayResult convexEntry(RaySection section,float3 origin,float3 d,out bool empty)
{
    RayResult result={};
    float enter=-infinityBound, leave=infinityBound;
    empty=false;
    for (uint i=0;i<section.identity.w;++i) {
        HitTriangle h=hitTriangle(resources,section,i,float2(0),RayFootprint(0,0),0,d);
        float3 area=cross(h.edge1,h.edge2);
        float3 outward=(section.source.w&1)!=0 ? -area : area;
        float denom=dot(outward,d), gap=dot(outward,h.position-origin);
        if (denom==0) {
            if (gap<0) empty=true;
            continue;
        }
        float t=gap/denom;
        if (denom>0) {
            leave=min(leave,t);
            continue;
        }
        if (t<enter) continue;
        float3 q=origin-h.position+t*d;
        float2 uv=float2(dot(cross(q,h.edge2),area),dot(cross(h.edge1,q),area))/dot(area,area);
        if (t>enter) result.key.w=0;
        enter=t;
        if (!all(uv>=-1e-4) || !(uv.x+uv.y<=1.0001)) continue;
        result.key=uint4(0,0,i,1);
        result.intersection=float4(t,uv,1);
    }
    empty=empty || leave<=max(0,enter);
    if (enter<=0) result.key.w=0;
    return result;
}

// Recovery for a bounded, embedded, oriented mesh. Project onto the plane
// perpendicular to the dominant ray axis after shearing the ray to zero.
// Load each endpoint identically on both faces. Half-open projected edges
// give a shared edge one owner irrespective of traversal or index order.
float edgeWeight(float2 a,float2 b)
{
    // Use identical operand order even on targets contracting products.
    bool reverse=a.x>b.x || (a.x==b.x && a.y>b.y);
    float2 p=reverse?b:a,q=reverse?a:b;
    float value=p.x*q.y-p.y*q.x;
    return reverse ? -value : value;
}

bool ownsEdge(float value,float2 edge)
{
    return value>0 || (value==0 && (edge.y>0 || (edge.y==0 && edge.x<0)));
}

RayResult shellCrossing(RaySection section,float3 origin,float3 d,bool entering,uint source)
{
    RayResult result={};
    uint z=abs(d.x)>abs(d.y)?0:1;
    if (abs(d.z)>abs(d[z])) z=2;
    uint x=(z+1)%3,y=(x+1)%3;
    float2 shear=float2(d[x],d[y])/d[z];
    uint stream=2*section.source.x;
    ByteAddressBuffer vertices=resources.streams[NonUniformResourceIndex(stream)];
    ByteAddressBuffer indices=resources.streams[NonUniformResourceIndex(stream+1)];
    float bound=infinityBound;
    for (uint i=0;i<section.identity.w;++i) {
        if (i==source) continue;
        uint3 ids=indices.Load3(4*(section.source.z+3*i));
        float3 a=mul(section.model,float4(asfloat(vertices.Load3(72*ids.x)),1)).xyz-origin;
        float3 b=mul(section.model,float4(asfloat(vertices.Load3(72*ids.y)),1)).xyz-origin;
        float3 c=mul(section.model,float4(asfloat(vertices.Load3(72*ids.z)),1)).xyz-origin;
        float2 u=float2(a[x],a[y])-a[z]*shear;
        float2 v=float2(b[x],b[y])-b[z]*shear;
        float2 w=float2(c[x],c[y])-c[z]*shear;
        float3 weights=float3(edgeWeight(v,w),edgeWeight(w,u),edgeWeight(u,v));
        float det=weights.x+weights.y+weights.z;
        if (det==0) continue;
        bool front=(det*d[z]<0)!=((section.source.w&1)!=0);
        if (front!=entering) continue;
        float orientation=det>0?1:-1;
        if (!ownsEdge(orientation*weights.x,orientation*(w-v)) ||
            !ownsEdge(orientation*weights.y,orientation*(u-w)) ||
            !ownsEdge(orientation*weights.z,orientation*(v-u))) continue;
        float t=dot(weights,float3(a[z],b[z],c[z]))/(det*d[z]);
        if (!(t>0 && t<bound)) continue;
        bound=t;
        result.key=uint4(0,0,i,1);
        result.intersection=float4(t,weights.yz/det,front?1:0);
    }
    return result;
}

// At a ridge the normal offset can already be outside the adjacent
// face. Only admit a coincident exit on a source neighbour whose finite
// triangle contains the previous event within its reconstruction error.
RayResult adjacentExit(RaySection section,float3 previousPoint,float3 d,uint source)
{
    RayResult result={};
    HitTriangle from=hitTriangle(resources,section,source,float2(0),RayFootprint(0,0),0,d);
    float nearest=infinityBound;
    for (uint i=0;i<section.identity.w;++i) {
        if (i==source) continue;
        HitTriangle h=hitTriangle(resources,section,i,float2(0),RayFootprint(0,0),0,d);
        float3 area=cross(h.edge1,h.edge2);
        if (dot(area,d)*((section.source.w&1)!=0 ? -1 : 1)<=0) continue;
        float3 q=previousPoint-h.position;
        float error=length(from.error+h.error);
        float gap=abs(dot(area,q))/length(area);
        if (gap>error || gap>=nearest) continue;
        float2 uv=float2(dot(cross(q,h.edge2),area),dot(cross(h.edge1,q),area))/dot(area,area);
        if (any(float3(uv,1-uv.x-uv.y)*length(area) <
            -error*float3(length(h.edge2),length(h.edge1),length(h.edge2-h.edge1)))) continue;
        // Match the CPU weld, including deliberately split UV/normal seams.
        // The expanded plane and edge tests alone could reach past a corner.
        uint stream=2*section.source.x;
        ByteAddressBuffer vertices=resources.streams[NonUniformResourceIndex(stream)];
        ByteAddressBuffer indices=resources.streams[NonUniformResourceIndex(stream+1)];
        uint3 a=indices.Load3(4*(section.source.z+3*source));
        uint3 b=indices.Load3(4*(section.source.z+3*i));
        bool shared=false;
        for (uint j=0;j<3;++j) for (uint k=0;k<3;++k)
            shared=shared || all(asfloat(vertices.Load3(72*a[j]))==asfloat(vertices.Load3(72*b[k])));
        if (!shared) continue;
        nearest=gap;
        uv=saturate(uv);
        result.key=uint4(0,0,i,1);
        result.intersection=float4(0,uv/max(1,uv.x+uv.y),0);
    }
    return result;
}

RayResult firstExit(RaySection section,float3 origin,float3 d,uint source,float3 previousPoint)
{
    if ((section.source.w&64)!=0) {
        RayResult crossing=shellCrossing(section,origin,d,false,source);
        if (crossing.key.w==0 && source<section.identity.w)
            crossing=adjacentExit(section,previousPoint,d,source);
        return crossing;
    }
    return convexExit(section,origin,d);
}

// Distances here exclude the numerical offsets used for traversal. In
// particular a coincident endpoint has unit throughput even for black glass.
float3 segmentTransmission(uint medium,float distance)
{
    if (medium==0 || distance<=0) return float3(1);
    uint material=sections[medium-1].source.y;
    float4 bulk=resources.records[NonUniformResourceIndex(material)][0].attenuation;
    return volumeAttenuation(bulk,distance);
}

// Approximate local Snell magnification plus an angular floor for the
// scattered lobe. Both strategies filter the same direction identically.
RayFootprint opticalCone(RayFootprint cone,Reflection b,float3 l)
{
    if (b.solid && b.eta!=1 && dot(b.ng,l)<0) {
        float3 h=normalize(b.eta*b.v+l);
        float ci=b.alpha>0 ? abs(dot(h,b.v)) : saturate(dot(b.ng,b.v));
        float ct=b.alpha>0 ? abs(dot(h,l)) : b.cosT;
        cone.width*=max(1,ct/max(ci,1e-5));
        cone.spread=min(3.141593,cone.spread*b.eta*max(1,ci/max(ct,1e-5)));
    }
    cone.spread=max(cone.spread,b.alpha);
    return cone;
}

// LightSampling::Build tags the reverse offset of a rectangle front.
// Its two triangles share a single selection mass and partition the area.
bool rectSection(uint first) { return (first & 0x80000000u)!=0; }
uint areaLeaf(uint first,uint primitive)
{
    return rectSection(first) ? (first & 0x7fffffffu) : first+primitive;
}
float areaPDF(PathCamera c,float3 offset,HitTriangle h,uint first,float pmf)
{
    if (!rectSection(first))
        return areaDensity(offset,h,c.clear.w==0 ? c.control.y : 0,pmf);
    // Twice a half-panel triangle's area is the entire panel area. Project
    // with a unit direction so a finite r^2 need not form an overflowing r^3.
    float d2=dot(offset,offset);
    if (!(d2>0) || !isfinite(d2)) return 0;
    float projected=abs(dot(offset*rsqrt(d2),cross(h.edge1,h.edge2)));
    if (!(projected>0)) return 0;
    float density=pmf*d2/projected;
    return isfinite(density) ? density : 0;
}

float3 directSample(PathCamera c,PathState p,Reflection b,HitTriangle h,uint token,uint primitive,inout uint visibility)
{
    uint count=c.control.y;
    if (count==0) return 0;
    Source light=sampleLight(lightContext(c,h.position,b,p.bounce),sources,p);
    if ((c.control.w & 4)!=0 && light.key.x>=2) return 0;
    float3 l=light.directionOuter.xyz, incident=light.incidentInner.xyz;
    float density=light.pmf;
    float3 endpoint=0;
    float3 shadowDir=l;
    float bound=infinityBound;
    float travel=0;
    bool delta=light.key.x<2;
    float2 u=float2(dimension(p,3),dimension(p,4));
    if (light.key.x==1) {
        float3 offset=light.positionRange.xyz-h.position;
        float d2=dot(offset,offset), r2=light.positionRange.w*light.positionRange.w;
        if (d2<=0 || d2>=r2) return 0;
        l=normalize(offset);
        travel=sqrt(d2);
        incident*=localAttenuation(d2,r2,l,light.directionOuter,light.incidentInner.w);
        endpoint=light.positionRange.xyz;
    } else if (light.key.x==2) {
        RaySection row=sections[light.key.y];
        if (rectSection(row.slots[4].w)) {
            // Recycle the high bit of the existing area sample. Retain the
            // actual triangle for endpoint exclusion in the visibility ray.
            light.key.z=u.x<.5 ? 0u : 1u;
            u.x=2*u.x-float(light.key.z);
        }
        float2 bary=sqrt(u.x)*float2(1-u.y,u.y);
        HitTriangle e=hitTriangle(resources,row,light.key.z,bary,p.cone,0,b.ng);
        float3 offset=e.position-h.position;
        density=areaPDF(c,offset,e,row.slots[4].w,light.pmf);
        if (density<=0) return 0;
        l=normalize(offset);
        float3 normal=normalize(cross(e.edge1,e.edge2))*((row.source.w&1)!=0?-1:1);
        bool front=dot(normal,l)<0;
        if (!front) {
            if (sides[light.key.y]!=1) return 0;
            normal=-normal;
        }
        travel=length(offset);
        RayFootprint footprint=b.optical ? opticalCone(p.cone,b,l) : p.cone;
        e.footprint=projectCone(footprint,travel,l,e.edge1,e.edge2);
        RaySurface emitter=decodeSurface(resources,row,e,light.key.z,front);
        if ((row.source.w&2)!=0 && !passesMask(emitter.base.a,emitter.parameters.w,true)) return 0;
        // Integrate endpoint presence once. The competing BSDF strategy
        // already sampled it in traversal. Both PDFs remain directional.
        incident=emitter.emission.rgb*(1-coatShare(emitter,-l));
        if ((row.source.w&4)!=0) incident*=saturate(emitter.base.a);
        endpoint=spawnPoint(e,normal);
    } else if (light.key.x==3) {
        l=skySample(c,sky,p,u);
        incident=skyValue(c,sky,l,light.pmf,density);
        shadowDir=l;
    }
    if (density<=0 || maximum(incident)<=0) return 0;
    bool through=dot(b.ng,l)<0;
    if (through && (!b.optical || b.alpha==0)) return 0;
    uint medium=b.solid && through ? (p.medium==0 ? token : 0) : p.medium;
    if (medium!=0 && travel==0) return 0;
    float3 side=through ? -b.ng : b.ng;
    float3 start=b.optical ? interfaceOrigin(h,side) : spawnPoint(h,side);
    if (travel>0) {
        float3 connection=endpoint-start;
        bound=length(connection);
        if (dot(connection,l)<=0) return 0;
        shadowDir=connection/bound;
    }
    if (dot(shadowDir,side)<=0) return 0;
    if (b.optical) p.cone=opticalCone(p.cone,b,l);
    ScatteringValue value=evaluateScattering(b,l);
    float3 f=value.f;
    if (maximum(f)<=0) return 0;
    uint unused;
    visibility++;
    uint2 emitterID=light.key.x==2 ? light.key.yz : uint2(0xffffffffu);
    if (traceAccepted(pathRay(start,shadowDir,bound,p.cone,true),unused,randomBits(p,12),false,emitterID,uint2(token-1,primitive)).key.w!=0) return 0;
    if (medium!=0) {
        // An infinite connection cannot remain in a bounded solid. A missed
        // shared edge must not create a straight link to an outside light.
        RayResult exitHit=firstExit(sections[medium-1],start,shadowDir,medium==token ? primitive : 0xffffffffu,h.position);
        if (exitHit.key.w==0 || exitHit.intersection.x<bound) return 0;
        incident*=segmentTransmission(medium,travel);
    }
    float w=delta?1:powerWeight(density,value.pdf);
    // Attribute after visibility. Source masking must leave the selection law,
    // competing PDF, random stream and ray work unchanged.
    uint sourceBit=light.key.x==0 ? 1 : light.key.x==1 ? (light.directionOuter.w<0 ? 2 : 4) :
                   light.key.x==2 ? 8 : 16;
    if (((c.control.w>>8)&sourceBit)==0) return 0;
    return f*incident*(abs(dot(b.ng,l))*w/density);
}

#ifdef HZ_GUIDES
float4 projectGuide(uint base,float4 x)
{
    return x.x*reprojection[base]+x.y*reprojection[base+1]+x.z*reprojection[base+2]+x.w*reprojection[base+3];
}
// A failed candidate still reaches the native scaler before CPU rejection.
// Initialize each failed lane, even if another lane set the status first.
// A split guide dispatch never owns the transport image.
void failedGuideLane(uint2 pixel, float mode, bool missingGuide, uint priorFailure)
{
    if (mode!=2) meanImage[pixel]=float4(0,0,0,priorFailure==0 ? 0 : 1);
    if (!missingGuide) return;
    projectedDepth[pixel]=1;
    motion[pixel]=0;
    worldNormal[pixel]=float4(0,0,1,1);
    diffuse[pixel]=float4(0,0,0,1);
    specular[pixel]=float4(0,0,0,1);
    roughness[pixel]=1;
    if (any(reprojection[9].xy>0)) guideScalar[pixel]=0;
}

void guide(uint2 pixel,float2 size,float4 point,float4 previousPoint,Reflection b,float linearRoughness,float scalar)
{
    float4 clip=projectGuide(0,point);
    float4 prior=projectGuide(4,previousPoint);
    bool skyPixel=point.w==0;
    projectedDepth[pixel]=skyPixel ? 1 : saturate(.5+.5*clip.z/clip.w);
    // Both projections are stable. Direction vectors exclude translation on sky misses.
    float2 delta=prior.w>0 ? prior.xy/prior.w-clip.xy/clip.w : float2(4,4);
    motion[pixel]=clamp(delta*float2(.5,-.5)*size,-2*size,2*size);
    worldNormal[pixel]=float4(b.n,1);
    // Use the same macro Fresnel and coat share as transport. A bare
    // Schlick estimate loses the film hue and hides the dielectric top layer.
    float cosine=saturate(dot(b.n,b.v));
    float3 reflected=b.optical ? reflectedColor(b,cosine) : baseFresnel(b,cosine);
    diffuse[pixel]=float4((1-b.coat)*b.diffuse,1);
    specular[pixel]=float4(lerp(reflected,float3(1),b.coat),1);
    roughness[pixel]=linearRoughness;
    // On a reset there is no history for subpixel edges. Let the scaler
    // filter the first frame before bypassing noise-free pixels.
    float3 flags=reprojection[9].xyz; // distance, strength, reset
    if (any(flags.xy>0)) guideScalar[pixel]=flags.y>0 && flags.z>0 ? 0 : scalar;
}
#endif

[numthreads(32,1,1)]
void integratePaths(uint lane : SV_DispatchThreadID)
{
    PathCamera c=camera[0];
    // Keep neighbouring primary rays in the same 32-lane group. Only
    // permute complete 8x4 groups. History stays local to the dispatch.
    if ((c.frame.x & 7)==0 && (c.frame.y & 3)==0) {
        uint tiles=c.frame.x/8;
        uint group=lane/32;
        lane=(group/tiles*4+(lane%32)/8)*c.frame.x+(group%tiles)*8+lane%8;
    }
#ifdef HZ_GUIDES
    uint2 pixel=uint2(lane%c.frame.x,lane/c.frame.x);
    float4 sampling=reprojection[8]; // jitter, scattering samples, 0 fused / 1 transport / 2 guides
    float2 uv=(float2(pixel)+.5+sampling.xy)/float2(c.frame.xy);
    float3 total=0;
    // One representative primary for guides. With fractional coverage each
    // scattering sample needs its own physical primary, even at shared jitter.
    bool fractional=(c.control.w&8)!=0;
    bool guideOnly=fractional && sampling.w!=1;
    uint primaryRow=0;
    RayResult primaryHit={};
    if (!fractional || guideOnly) primaryHit=traceAccepted(pathRay(c.origin.xyz,normalize(c.forward.xyz+(2*uv.x-1)*c.right.xyz+
        (1-2*uv.y)*c.up.xyz),infinityBound,RayFootprint(0,c.forward.w),false),primaryRow,0,true);
    for (uint pass=0;pass<uint(sampling.z)+uint(guideOnly);++pass) {
    bool representative=guideOnly && pass==0;
    uint sample=pass-uint(guideOnly && !representative);
#endif
    PathState p={};
    p.pixel=lane; p.sampleIndex=c.frame.z; p.seed=c.frame.w;
    p.throughput=1; p.discrete=true;
    p.medium=uint(c.origin.w); p.etaScale=1;
    p.cone=RayFootprint(0,c.forward.w);
#ifdef HZ_GUIDES
    p.sampleIndex+=sample;
#else
    uint2 globalXY=uint2(lane%c.frame.x,lane/c.frame.x)+c.window.zw;
    p.pixel=globalXY.y*c.window.x+globalXY.x;
    float2 uv=(float2(globalXY)+float2(dimension(p,0),dimension(p,1)))/float2(c.window.xy);
#endif
    float3 origin=c.origin.xyz;
    float3 d=normalize(c.forward.xyz+(2*uv.x-1)*c.right.xyz+(1-2*uv.y)*c.up.xyz);
#ifndef HZ_GUIDES
    if (c.lens.x>0) {
        // At bounce zero slots 480/481 are disjoint even modulo the retry stride.
        float radius=c.lens.x*sqrt(dimension(p,480));
        float angle=6.28318530718*dimension(p,481);
        float3 right=normalize(c.right.xyz);
        float3 up=normalize(c.up.xyz);
        float3 forward=normalize(cross(up,right));
        float3 offset=radius*(right*cos(angle)+up*sin(angle));
        origin+=offset;
        // Aim at the axial plane in camera-relative units. With this same pupil
        // point for film neighbours, the slope difference remains forward.w.
        d=normalize(d/dot(d,forward)-offset/c.lens.y);
    }
#endif
    uint2 lastFace=uint2(0xffffffffu);
    uint visibility=0, reflected=0, transmitted=0, clipped=0;
    for (;;) {
        uint row;
        bool primary=p.bounce==0;
#ifdef HZ_GUIDES
        RayResult hit=primaryHit;
        row=primaryRow;
        if (!primary || (fractional && !representative)) hit=traceAccepted(pathRay(origin,d,infinityBound,p.cone,false),row,randomBits(p,11),false,lastFace);
        bool writeGuide=primary && pass==0 && sampling.w!=1;
#else
        RayResult hit=traceAccepted(pathRay(origin,d,infinityBound,p.cone,false),row,randomBits(p,11),false,lastFace);
#endif
        // At an edge the native candidate may be a zero-distance hit on
        // the adjacent face, or it may have skipped a crossing. Resolve
        // that shell only, then merge with the nearest other geometry.
        if (hit.key.w!=0 && (sections[row].source.w&64)!=0 &&
            ((p.medium==row+1 && hit.intersection.w>.5) ||
             (p.medium==0 && hit.intersection.w==0))) {
            uint affected=row;
            RayResult crossing=shellCrossing(sections[row],origin,d,p.medium==0,
                lastFace.x==row ? lastFace.y : 0xffffffffu);
            bool guideRay=false;
#ifdef HZ_GUIDES
            guideRay=representative;
#endif
            hit=traceAccepted(pathRay(origin,d,infinityBound,p.cone,false),row,randomBits(p,11),
                              guideRay,lastFace,uint2(0xffffffffu),affected);
            if (crossing.key.w!=0 && (hit.key.w==0 || crossing.intersection.x<hit.intersection.x)) {
                hit=crossing;
                row=affected;
            }
            clipped=1;
        }
        if (p.medium!=0 && (hit.key.w==0 || row+1!=p.medium)) {
            RayResult boundary=firstExit(sections[p.medium-1],origin,d,
                lastFace.x+1==p.medium ? lastFace.y : 0xffffffffu,p.previous);
            if (boundary.key.w==0 || hit.key.w==0 || boundary.intersection.x<hit.intersection.x) {
                hit=boundary;
                row=p.medium-1;
                clipped=1;
            }
        }
        if (p.medium==0 && hit.key.w!=0 && hit.intersection.w==0 && (sections[row].source.w&80)==16) {
            bool empty;
            RayResult entry=convexEntry(sections[row],origin,d,empty);
            if (empty) {
                // Advance the exclusive lower bound past the spurious
                // candidate only. Preserve ray, footprint and coverage key.
                RayInput retry=pathRay(origin,d,infinityBound,p.cone,false);
                retry.originMin.w=asfloat(asuint(hit.intersection.x)+1);
#ifdef HZ_GUIDES
                hit=traceAccepted(retry,row,randomBits(p,11),representative,lastFace);
#else
                hit=traceAccepted(retry,row,randomBits(p,11),false,lastFace);
#endif
            } else if (entry.key.w!=0) hit=entry;
            clipped=1;
        }
        bool full=p.discrete || (c.control.w & 4)!=0;
        if (hit.key.w==0) {
            if (p.medium!=0) {
                uint ignored;
                InterlockedMax(failure[0],0xc0000000u | (lane+1),ignored);
#ifdef HZ_GUIDES
                failedGuideLane(pixel,sampling.w,writeGuide,ignored);
#else
                if (ignored==0) meanImage[uint2(lane%c.frame.x,lane/c.frame.x)]=0;
#endif
                return;
            }
#ifdef HZ_GUIDES
            if (writeGuide) {
                Reflection empty={};
                empty.n=-d;
                guide(pixel,float2(c.frame.xy),float4(d,0),float4(d,0),empty,1,reprojection[9].y);
                if (sampling.w==2) return;
                if (representative) break;
            }
#endif
            float pdf;
            float pmf=0;
            if (!full && (c.control.w&1)!=0)
                pmf=selectionPMF(lightContext(c,p.previous),sources,c.control.y-1);
            float3 le=skyValue(c,sky,d,pmf,pdf);
            if (primary && (c.control.w&2)==0) le=c.clear.rgb;
            if (!primary && (c.control.w&1)==0) le=0;
            // Only primary rays see the analytic disk. The directional
            // delta remains the sole solar source for transport and MIS.
            if (primary && (c.control.w & (1u<<16))!=0 && (c.control.w & (1u<<8))!=0) {
                float r=c.solarDisk.w;
                if (d.y>0 && length(d-c.solarDisk.xyz)<r)
                    p.radiance+=p.throughput*c.solarBeam.rgb/(3.14159265*r*r);
            }
            if ((c.control.w & (16u<<8))!=0) p.radiance+=p.throughput*le*(full?1:powerWeight(p.pdf,pdf));
            break;
        }
        RaySection section=sections[row];
        HitTriangle h=hitTriangle(resources,section,hit.key.z,hit.intersection.yz,p.cone,hit.intersection.x,d);
        RaySurface s=decodeSurface(resources,section,h,hit.key.z,hit.intersection.w>.5);
        bool entering=hit.intersection.w>.5;
        bool solid=(section.source.w&16)!=0;
        if (solid && p.medium!=(entering ? 0u : row+1)) {
            uint ignored;
            InterlockedMax(failure[0],0x80000000u | (lane+1),ignored);
#ifdef HZ_GUIDES
            failedGuideLane(pixel,sampling.w,writeGuide,ignored);
#else
            if (ignored==0) meanImage[uint2(lane%c.frame.x,lane/c.frame.x)]=0;
#endif
            return;
        }
#ifdef HZ_GUIDES
        if (writeGuide) {
            Reflection surface=reflectionFor(s,-d,section.source.w,h);
            // Strength 1 bypasses denoising. Never classify glass, coated
            // surfaces or an emitter with any scattering as noise-free.
            float scalar=0;
            if (reprojection[9].y>0 && !fractional && maximum(s.emission.rgb)>0 &&
                surface.f90==0 && maximum(surface.diffuse)==0 && !surface.optical &&
                surface.coat==0 && surface.sheenChance==0 && surface.film.weight==0)
                scalar=1;
            if (reprojection[9].x>0 && (!surface.optical || surface.reflectMass>0 || surface.metal>0)) {
                float3 mirror=reflect(d,surface.n);
                if (dot(mirror,surface.ng)>0) {
                    uint unused;
                    RayResult secondary=traceAccepted(pathRay(spawnPoint(h,surface.ng),mirror,infinityBound,
                        RayFootprint(h.footprint.diameter,max(p.cone.spread,surface.alpha)),false),unused,0,true);
                    if (secondary.key.w!=0) scalar=secondary.intersection.x;
                }
            }
            // The current primitive and barycentrics identify the same point
            // in the last reconstructed placement, independent of camera jitter.
            float4 priorPoint=float4(h.position,1);
            if ((section.source.w&128)!=0) {
                float3 local=h.localPoint;
                if ((section.source.w>>8)!=0)
                    local=previousLocal(resources,section,hit.key.z,hit.intersection.yz);
                priorPoint=projectGuide(10+4*row,float4(local,1));
            }
            guide(pixel,float2(c.frame.xy),float4(h.position,1),priorPoint,surface,s.parameters.y,scalar);
            if (sampling.w==2) return;
            if (representative) break;
        }
#endif
        if (primary && p.medium==0 && c.airSource.w>0) {
            float3 attenuation;
            float3 scattered=aerialSegment(c.solarDisk.xyz,c.solarBeam,c.airSource.rgb,
                d,length(h.position-origin),attenuation);
            if ((c.control.w & (16u<<8))!=0) p.radiance+=p.throughput*scattered;
            p.throughput*=attenuation;
        }
        if (p.medium!=0) {
            float3 previousPoint=primary ? c.origin.xyz : p.previous;
            // Ordinary exits and internal reflections already decoded the
            // current medium. Interior receivers still need its own record.
            float distance=length(h.position-previousPoint);
            if (distance>0) {
                if (p.medium==row+1) p.throughput*=volumeAttenuation(s.attenuation,distance);
                else p.throughput*=segmentTransmission(p.medium,distance);
            }
        }
        if ((c.control.w & (8u<<8))!=0 && maximum(s.emission.rgb)>0) {
            float pdf=0;
            if (!full) {
                float pmf=selectionPMF(lightContext(c,p.previous),sources,areaLeaf(section.slots[4].w,hit.key.z));
                pdf=areaPDF(c,h.position-p.previous,h,section.slots[4].w,pmf);
            }
            p.radiance+=p.throughput*s.emission.rgb*(1-coatShare(s,-d))*(full?1:powerWeight(p.pdf,pdf));
        }
        if (p.bounce>=c.control.x) break;
        Reflection b=reflectionFor(s,-d,section.source.w,h);
        if (b.axes.strength<0) {
            uint ignored;
            InterlockedMax(failure[0],lane+1,ignored);
#ifdef HZ_GUIDES
            failedGuideLane(pixel,sampling.w,false,ignored);
#else
            if (ignored==0) meanImage[uint2(lane%c.frame.x,lane/c.frame.x)]=0;
#endif
            return;
        }
#ifndef HZ_GUIDES
        if ((c.control.w&128)!=0 && c.control.y!=0) {
            LightContext ctx=lightContext(c,h.position,b,p.bounce);
            Source draw=sampleLight(ctx,sources,p);
            uint reverse=draw.leaf;
            if (draw.key.x==2) reverse=areaLeaf(sections[draw.key.y].slots[4].w,draw.key.z);
            if (draw.key.x==3) reverse=c.control.y-1;
            float evaluated=selectionPMF(ctx,sources,reverse);
            if (draw.key.x==3) {
                // Expand the final leaf into its conditional cube cells.
                uint index=skyIndex(c,sky,p);
                float mass=c.clear.w==0 ? sky[index].value.w : asfloat(sky[index].reserved.x);
                draw.leaf+=index;
                draw.pmf*=mass;
                evaluated*=mass;
            }
            p.radiance=float3(draw.leaf,draw.pmf,evaluated);
            break;
        }
#endif
        p.cone.width=h.footprint.diameter;
        // Shared outgoing footprint for both strategies, including cutouts.
        float incidentSpread=p.cone.spread;
        if (b.coat>0) p.cone.spread=max(p.cone.spread,b.coatAlpha);
        if (!b.optical || maximum(b.diffuse)>0 || b.alpha>0 || (b.coat>0 && b.coatAlpha>0)) {
            if (!b.optical || maximum(b.diffuse)>0) p.cone.spread=max(p.cone.spread,maximum(b.diffuse)>0 ? 1.0 : max(b.alpha,b.axes.alpha.x));
            p.radiance+=p.throughput*directSample(c,p,b,h,row+1,hit.key.z,visibility);
        }
        Scatter bs=sampleReflection(b,dimension(p,6),float2(dimension(p,7),dimension(p,8)));
        if ((bs.delta ? bs.mass : bs.pdf)<=0 || maximum(bs.weight)<=0) break;
        if (b.optical) {
            if (bs.delta) p.cone.spread=incidentSpread;
            p.cone=opticalCone(p.cone,b,bs.direction);
            if (bs.transmitted) {
                transmitted++;
                if (solid) {
                    p.medium=entering ? row+1 : 0;
                    p.etaScale/=b.eta*b.eta;
                }
            } else if (!bs.diffuse) reflected++;
        }
        p.throughput*=bs.weight;
        if (p.bounce+1>=c.environment.w) {
            float survival=clamp(maximum(p.throughput)*p.etaScale,.05,.95);
            if (dimension(p,9)>=survival) break;
            p.throughput/=survival;
        }
        origin=b.optical ? interfaceOrigin(h,bs.transmitted ? -b.ng : b.ng) : spawnPoint(h,b.ng);
        lastFace=uint2(row,hit.key.z);
        d=bs.direction;
        p.previous=h.position; p.pdf=bs.pdf; p.discrete=bs.delta;
        ++p.bounce;
    }
#ifdef HZ_GUIDES
        if (!representative) total+=p.radiance;
    }
    float3 sum=total/sampling.z;
    if (!all(isfinite(sum))) {
        uint ignored;
        InterlockedMax(failure[0],lane+1,ignored);
        meanImage[pixel]=float4(0,0,0,ignored==0 ? 0 : 1);
        return;
    }
    meanImage[pixel]=float4(sum,1);
#else
    float3 sum=p.radiance;
    if (c.frame.z!=0) sum+=previous[lane].rgb;
    // All counters fit exactly in 24 bits at the 16-event limit. Optical
    // events count accepted samples before roulette, bounce counts launches.
    sums[lane]=float4(sum,float((clipped<<23)+(transmitted<<18)+(reflected<<13)+visibility*256+p.bounce));
    if (!all(isfinite(sum))) {
        uint prior;
        InterlockedMax(failure[0],lane+1,prior);
        if (prior!=0) return; // The entire candidate is discarded on failure.
    }
    meanImage[uint2(lane%c.frame.x,lane/c.frame.x)]=float4(sum/float(c.frame.z+1),1);
#endif
}
#endif
