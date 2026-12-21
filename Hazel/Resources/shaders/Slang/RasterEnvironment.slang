import ForwardInputs;
import Scattering;
import RasterEnergy;

public float3 environmentDirection(float3 d){float c=environment.EnvRotationGain.x,s=environment.EnvRotationGain.y;return float3(c*d.x-s*d.z,d.y,s*d.x+c*d.z);}
public float3 globalCosine(float3 direction){
    return u_Irradiance.SampleLevel(u_IrradianceSampler,direction,0).rgb;
}
public float3 specularLevel(float3 direction,float level){
    // At r=1, normalized GGX with V=N is exactly the cosine kernel E/pi.
    // Reconstruct that signal from its dense irradiance representation instead
    // of the 4x4 specular tail. Preserve the existing split-sum lookup direction,
    // lobe, HDR energy and LUT; no new bake, extra blur or lighting model.
    if(level>=environment.EnvRotationGain.w)return globalCosine(direction)/PI;
    return u_Specular.SampleLevel(u_SpecularSampler,direction,level).rgb;
}
// The influence box is contained by the proxy, and the capture lies inside both.
public float3 probeDirection(float3 relativePosition, float3 direction, float3 center, float3 halfSize)
{
    float3 exitFace = select(direction > 0, center + halfSize, center - halfSize);
    float3 speed = abs(direction);
    float3 span = max((exitFace - relativePosition) * sign(direction), float3(0));
    float distance = 1e30;
    // Compare before dividing to avoid division by zero and overflow even
    // when the nearest face is almost parallel to the outgoing ray.
    for (int axis = 0; axis < 3; ++axis)
        if (span[axis] < distance * speed[axis])
            distance = span[axis] / speed[axis];
    float3 projected = relativePosition + distance * direction;
    return dot(projected, projected) > 1e-12 ? projected : direction;
}
public float3 probeCosine(int slot, float3 direction)
{
    return (slot == 0 ? u_ProbeCosine0.SampleLevel(u_ProbeCosine0Sampler, direction, 0).rgb :
                        u_ProbeCosine1.SampleLevel(u_ProbeCosine1Sampler, direction, 0).rgb) / PI;
}
public float3 probeSpecularLevel(int slot, float3 direction, float level)
{
    return slot == 0 ? u_ProbeSpecular0.SampleLevel(u_ProbeSpecular0Sampler, direction, level).rgb :
                       u_ProbeSpecular1.SampleLevel(u_ProbeSpecular1Sampler, direction, level).rgb;
}
public float3 probePrefilter(int slot, float3 direction, float roughness, float lastLevel)
{
    float lod = roughness * lastLevel, level = floor(lod);
    if (level >= lastLevel)
        return probeCosine(slot, direction);
    float3 lower = probeSpecularLevel(slot, direction, level);
    float3 upper = level + 1 >= lastLevel ? probeCosine(slot, direction) :
                                        probeSpecularLevel(slot, direction, level + 1);
    return lerp(lower, upper, frac(lod));
}
public float4 sampleProbe(float3 positionWS, int slot, float3 direction, float3 wideA, float3 wideB, float roughness)
{
    float4 capture = environment.ReflectionProbes[slot];
    float4 influence = environment.ReflectionProbes[slot + 1];
    float3 position = positionWS - capture.xyz;
    float3 margin = influence.xyz - abs(position);
    float weight = smoothstep(0, capture.w, min(min(margin.x, margin.y), margin.z));
    if (weight <= 0)
        return float4(0);
    float3 corrected = probeDirection(position, direction, environment.ReflectionProbes[slot + 2].xyz,
                                    environment.ReflectionProbes[slot + 3].xyz);
    float3 radiance = probePrefilter(slot, corrected, roughness, influence.w);
    if (dot(wideA, wideA) > 0)
    {
        float3 center = environment.ReflectionProbes[slot + 2].xyz, extent = environment.ReflectionProbes[slot + 3].xyz;
        float3 tapA = probeDirection(position, wideA, center, extent);
        float3 tapB = probeDirection(position, wideB, center, extent);
        radiance = .5*radiance + .25*(probePrefilter(slot, tapA, roughness, influence.w) +
                                     probePrefilter(slot, tapB, roughness, influence.w));
    }
    return float4(radiance * weight, weight);
}
public float3 globalSpecularRadiance(float3 worldReflection,float roughness)
{
    // Apple's GL 4.1 sampler quantizes fractional mip LOD.
    float lod=roughness*environment.EnvRotationGain.w,level=floor(lod);
    float3 reflection=environmentDirection(worldReflection);
    return lerp(specularLevel(reflection,level),
        specularLevel(reflection,min(level+1,environment.EnvRotationGain.w)),frac(lod));
}
public float3 coatIndirect(float3 positionWS, ClearcoatLighting coat,float3 V,float globalGain,float ao)
{
    if (coat.noView<=0)
        return float3(0);
    float3 direction=reflect(-V,coat.normal);
    float4 local=float4(0);
    if(environment.EnvOptions.w>0)
        local=sampleProbe(positionWS, 0,direction,float3(0),float3(0),coat.roughness);
    if(environment.EnvOptions.w>1)
        local+=sampleProbe(positionWS, 4,direction,float3(0),float3(0),coat.roughness);
    float3 radiance=local.rgb/max(1,local.w);
    if(globalGain>0 && local.w<1)
        radiance+=globalSpecularRadiance(direction,coat.roughness)*globalGain*(1-local.w);
    float3 multiple=float3(0);
    if(globalGain>0)
    {
        float missing=max(1-coat.table.x-coat.table.y,0);
        multiple=globalCosine(environmentDirection(coat.normal))/PI *
            (coat.multipleFresnel*missing*globalGain);
    }
    return (radiance*(.04*coat.table.x+coat.table.y)+multiple)*(coat.weight*ao);
}
