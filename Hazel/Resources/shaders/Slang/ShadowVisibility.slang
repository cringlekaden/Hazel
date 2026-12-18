public struct Directional
{
    public float4x4 ShadowVP[4];
    public float4 ShadowSplits;
    public float4 ShadowEye;
    public float4 ShadowForward;
    public float4 ShadowParameters;
    public float4 ShadowRange;
    public float4 ShadowTexelDepth[4];
}
[[vk::binding(5,0)]] public ConstantBuffer<Directional> directional : register(b5);
public struct Spot
{
    public float4x4 SpotVP[4];
    public float4 SpotTiles[4];
    public int4 SpotLightIndices;
}
[[vk::binding(1,0)]] public ConstantBuffer<Spot> spot : register(b1);
public struct PointLight
{
    public float4 PointShadowParameters;
}
[[vk::binding(8,0)]] public ConstantBuffer<PointLight> pointLight : register(b8);
[[vk::binding(19,2)]] public Texture2D<float4> u_ShadowAtlas : register(t19);
[[vk::binding(20,2)]] public Texture2D<float4> u_SpotShadowAtlas : register(t20);
[[vk::binding(21,2)]] public Texture2D<float4> u_PointShadowAtlas : register(t21);

public float cascadeVisibility(int cascade,float3 position,float3 Ng,float3 L){
    float texel=directional.ShadowTexelDepth[cascade].x, inverseDepth=directional.ShadowTexelDepth[cascade].y;
    float cosine=dot(Ng,L);
    float bias=directional.ShadowRange.w==10?0:1;
    // Receiver offset uses actual geometry, never a mapped/smooth BRDF normal.
    float3 normal=cosine<0?-Ng:Ng;
    float3 offset=normal*(bias*directional.ShadowParameters.y*texel*sqrt(max(1-cosine*cosine,0)));
    float4x4 lightMatrix=directional.ShadowVP[cascade];
    float3 p=(mul(lightMatrix,float4(position+offset,1))).xyz*.5+.5;
    if(any((p < float3(0)))||any((p > float3(1))))return 1;
    int resolution=int(directional.ShadowParameters.x);
    int2 origin=int2(cascade%2,cascade/2)*resolution;
    float2 coordinate=p.xy*float(resolution)-.5;
    int2 centre=int2(floor(coordinate));float2 fraction=frac(coordinate);
    float3 right=normalize(lightMatrix[0].xyz);
    float3 up=normalize(lightMatrix[1].xyz);
    // Receiver-plane correction evaluates PCF taps on the geometric plane.
    // Bound grazing slopes to avoid singular offsets and unbounded light leaks.
    float denominator=abs(cosine)>.05?cosine:(cosine<0?-.05:.05);
    float2 slope=clamp(float2(dot(Ng,right),dot(Ng,up))/denominator,float2(-8),float2(8));
    float visibility=0;
    // Average nine bilinear comparison lookups with their shared 4x4 footprint.
    // The separable weights sum to one and remain continuous at texel boundaries.
    // Explicit comparisons keep Metal/OpenGL sampling identical without relying
    // on backend-specific hardware comparison samplers (16 depth fetches).
    for(int y=-1;y<=2;++y)for(int x=-1;x<=2;++x){
        int2 tap=clamp(centre+int2(x,y),int2(0),int2(resolution-1));
        float2 displacement=(float2(tap)+.5-p.xy*float(resolution))*texel;
        float receiver=p.z+dot(slope,displacement)*inverseDepth-bias*directional.ShadowParameters.z*texel*inverseDepth;
        float2 weight=float2(x==-1?1-fraction.x:x==2?fraction.x:1,y==-1?1-fraction.y:y==2?fraction.y:1)/3;
        visibility+=(receiver<=u_ShadowAtlas.Load(int3(origin+tap,0)).r?1:0)*weight.x*weight.y;
    }
    return visibility;
}
public float directionalVisibility(float3 position,float3 Ng,float3 L){
    if(directional.ShadowRange.z<.5)return 1;
    float depth=dot(position-directional.ShadowEye.xyz,directional.ShadowForward.xyz);
    if(depth<directional.ShadowRange.x||depth>=directional.ShadowRange.y)return 1;
    int cascade=depth>directional.ShadowSplits.z?3:depth>directional.ShadowSplits.y?2:depth>directional.ShadowSplits.x?1:0;
    float begin=cascade==0?directional.ShadowRange.x:directional.ShadowSplits[cascade-1];
    float end=directional.ShadowSplits[cascade];
    float blend=smoothstep(end-(end-begin)*directional.ShadowParameters.w,end,depth);
    float visibility=cascadeVisibility(cascade,position,Ng,L);
    if(blend>0)visibility=lerp(visibility,cascade==3?1:cascadeVisibility(cascade+1,position,Ng,L),blend);
    return visibility;
}
public float3 shadowInspection(float3 position,float3 Ng,float3 L){
    if(directional.ShadowRange.z<.5)return float3(1);
    float depth=dot(position-directional.ShadowEye.xyz,directional.ShadowForward.xyz);
    int cascade=depth>directional.ShadowSplits.z?3:depth>directional.ShadowSplits.y?2:depth>directional.ShadowSplits.x?1:0;
    float begin=cascade==0?directional.ShadowRange.x:directional.ShadowSplits[cascade-1],end=directional.ShadowSplits[cascade];
    float blend=smoothstep(end-(end-begin)*directional.ShadowParameters.w,end,depth);
    float scale=directional.ShadowTexelDepth[cascade].x;
    int mode=int(directional.ShadowRange.w);
    if(mode==1)return float3(directionalVisibility(position,Ng,L));
    if(mode==2){float3 colors[4]={float3(1,.15,.1),float3(.1,1,.15),float3(.1,.2,1),float3(1,.8,.1)};return lerp(colors[cascade],float3(1),blend*.6);}
    if(mode>=3&&mode<=6)return float3(cascadeVisibility(mode-3,position,Ng,L));
    if(mode==7||mode==10)return float3(cascadeVisibility(cascade,position,Ng,L),cascade==3?1:cascadeVisibility(cascade+1,position,Ng,L),blend);
    if(mode==8)return float3(directional.ShadowTexelDepth[cascade].x,cascade==3?directional.ShadowTexelDepth[cascade].x:directional.ShadowTexelDepth[cascade+1].x,depth);
    float cosine=dot(Ng,L);return float3(directional.ShadowParameters.y*scale*sqrt(max(1-cosine*cosine,0)),directional.ShadowParameters.z*scale,depth);
}
public float spotVisibility(int slot, float3 lightRelativePosition, float3 Ng, float3 L, float3 forward, float farDepth) {
    float4x4 lightMatrix = spot.SpotVP[slot];
    float4 tile = spot.SpotTiles[slot];
    int resolution = int(tile.y);
    float4 clip = mul(lightMatrix, float4(lightRelativePosition, 1));
    if (clip.w <= tile.z || clip.w >= farDepth) return 1;

    // World-space texel size grows linearly with axial distance. Offset towards
    // the light-facing side of the actual receiver plane.
    float texel = 2 * clip.w * tile.w / tile.y;
    float coneCosine = dot(-L, forward);
    float cosine = dot(Ng, L);
    float3 normal = cosine < 0 ? -Ng : Ng;
    float3 offset = normal * (.2 * texel * coneCosine * sqrt(max(1 - cosine * cosine, 0)));
    clip += mul(lightMatrix, float4(offset, 0));
    if (clip.w <= tile.z) return 1;
    float2 uv = clip.xy / clip.w * .5 + .5;
    if (any((uv < float2(0))) || any((uv > float2(1)))) return 1;

    float3 right = lightMatrix[0].xyz * tile.w;
    float3 up = lightMatrix[1].xyz * tile.w;
    float2 coordinate = uv * tile.y - .5;
    int2 centre = int2(floor(coordinate));
    float2 fraction = frac(coordinate);
    float2 planeSlope = float2(dot(normal, right), dot(normal, up));
    float centreDot = dot(normal, forward) + tile.w * dot(planeSlope, 2 * uv - 1);
    float grazingLimit = -.05 / max(coneCosine, .01);
    float rayStep = 2 * tile.w / tile.y;
    float slopeLimit = 8 * texel;
    float depthScale = farDepth / (farDepth - tile.z);
    float visibility = 0;
    // Each of 16 taps intersects a perspective ray with the geometric plane.
    // Bound the correction near grazing incidence and contain reads in this tile.
    int2 origin=int2(int(tile.x),0);
    for (int y = -1; y <= 2; ++y) for (int x = -1; x <= 2; ++x) {
        int2 tap = clamp(centre + int2(x, y), int2(0), int2(resolution - 1));
        float rayDelta = dot(planeSlope, float2(tap) - coordinate) * rayStep;
        float correction = -clip.w * rayDelta / min(centreDot + rayDelta, grazingLimit);
        float receiverDepth = max(tile.z, clip.w + clamp(correction, -slopeLimit, slopeLimit) - .05 * texel);
        float receiver = depthScale * (1 - tile.z / receiverDepth);
        float2 weight = float2(x == -1 ? 1 - fraction.x : x == 2 ? fraction.x : 1,
                           y == -1 ? 1 - fraction.y : y == 2 ? fraction.y : 1) / 3;
        visibility += (receiver <= u_SpotShadowAtlas.Load(int3(origin+tap,0)).r ? 1 : 0)
                      * weight.x * weight.y;
    }
    return lerp(1, visibility, smoothstep(tile.z, 2 * tile.z, clip.w));
}
public float pointFaceVisibility(int axis, float3 p, float3 normal, float cosine, float distanceToLight, float farDepth) {
    float4 map = pointLight.PointShadowParameters;
    int side = int(map.y);
    float signAxis = p[axis] < 0 ? -1 : 1;
    int face = 2 * axis + (signAxis < 0 ? 1 : 0);
    // Same RH look directions as FitPointShadows, with +Z up on the Y faces.
    float3 forward = float3(0);
    forward[axis] = signAxis;
    float3 up = axis == 1 ? float3(0, 0, 1) : float3(0, 1, 0);
    float3 right = cross(forward, up);
    float axial = abs(p[axis]);
    float stepSize = 2 / (map.y * map.w);
    float texel = axial * stepSize;
    float axisCosine = axial / distanceToLight;
    p += normal * (.2 * texel * axisCosine * sqrt(max(1 - cosine * cosine, 0)));
    axial = dot(p, forward);
    if (axial <= map.z) return 1;

    float2 ray = float2(dot(p, right), dot(p, up)) / axial;
    float2 coordinate = (ray * map.w * .5 + .5) * map.y - .5;
    int2 base = int2(floor(coordinate));
    float2 fraction = frac(coordinate);
    float2 planeSlope = float2(dot(normal, right), dot(normal, up));
    float planeDot = dot(normal, forward) + dot(planeSlope, ray);
    // Reciprocal axial depth on a plane is affine in the perspective ray.
    // Limit its slope only when the geometric plane is nearly edge-on.
    float inversePlaneDot = 1 / min(planeDot, -.01 / axisCosine);
    float biasedNearRatio = map.z / max(map.z, axial - .05 * texel);
    float depthScale = farDepth / (farDepth - map.z);
    int2 origin = int2(face % 3, face / 3) * side;
    float visibility = 0;
    for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) {
        int2 tap = clamp(base + int2(x, y), int2(0), int2(side - 1));
        float rayDelta = dot(planeSlope, float2(tap) - coordinate) * stepSize;
        float inverseDepthRatio = biasedNearRatio * (1 + rayDelta * inversePlaneDot);
        float receiver = clamp(depthScale * (1 - inverseDepthRatio), 0, 1);
        float2 weight = lerp(1 - fraction, fraction, float2(x, y));
        visibility += (receiver <= u_PointShadowAtlas.Load(int3(origin+tap,0)).r ? 1 : 0) * weight.x * weight.y;
    }
    return visibility;
}
public float pointVisibility(float3 p, float3 Ng, float3 L, float distanceSquared, float farDepth) {
    float distanceToLight = sqrt(distanceSquared);
    float nearDepth = pointLight.PointShadowParameters.z;
    if (distanceToLight <= 2 * nearDepth) return 1;

    float3 magnitude = abs(p);
    int dominant = magnitude.x >= magnitude.y && magnitude.x >= magnitude.z ? 0 :
        magnitude.y >= magnitude.z ? 1 : 2;
    float cosine = dot(Ng, L);
    float3 normal = cosine < 0 ? -Ng : Ng;
    float visibility = pointFaceVisibility(dominant, p, normal, cosine, distanceToLight, farDepth);
    // The same normalized weights apply from either side of a face tie.
    // At a corner all three axes can contribute. Most pixels only read four taps.
    float seamStart = 1 - 4 / pointLight.PointShadowParameters.y;
    float3 weights = smoothstep(float3(seamStart), float3(1), magnitude / magnitude[dominant]);
    weights[dominant] = 0;
    for (int axis = 0; axis < 3; ++axis) {
        if (weights[axis] > 0)
            visibility += weights[axis] * pointFaceVisibility(axis, p, normal, cosine, distanceToLight, farDepth);
    }
    return lerp(1, visibility / (1 + weights.x + weights.y + weights.z),
               smoothstep(2 * nearDepth, 4 * nearDepth, distanceToLight));
}
