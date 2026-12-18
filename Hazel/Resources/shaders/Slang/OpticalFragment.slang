import Scene;
import Material;
import Surface;
import SurfaceBindings;

public struct Volume
{
    public float4 VolumeBackground;
    public float4 VolumeRotationGain;
}
[[vk::binding(6,0)]] public ConstantBuffer<Volume> volume : register(b6);
[[vk::binding(1,2)]] public Texture2D<float4> u_OpticalBackground : register(t1);
[[vk::binding(2,2)]] public Texture2D<float4> u_OpticalDepth : register(t2);
[[vk::binding(3,2)]] public Texture2D<float4> u_OpticalSurface : register(t3);
[[vk::binding(4,2)]] public Texture2D<float4> u_OpticalNormalRoughness : register(t4);
[[vk::binding(6,2)]] public Texture2D<float4> u_OpticalDiffuseThroughput : register(t6);
[[vk::binding(7,2)]] public Texture2D<float4> u_OpticalFrontDepth : register(t7);
[[vk::binding(9,2)]] public Texture2D<int4> u_OpticalFrontIdentity : register(t9);
[[vk::binding(11,2)]] public TextureCube<float4> u_VolumeEnvironment : register(t11);
[[vk::binding(11,3)]] public SamplerState u_VolumeEnvironmentSampler : register(s11);

int2 extentOfBackground()
{
    uint w,h;
    u_OpticalBackground.GetDimensions(w,h);
    return int2(w,h);
}

void addTap(int2 p,float weight,float frontDepth,int2 extent,inout float4 sum)
{
    if (any((p < int2(0))) || any((p >= extent)))
        return;
    if (u_OpticalDepth.Load(int3(p,0)).r > frontDepth)
        sum+=float4(u_OpticalBackground.Load(int3(p,0)).rgb*weight,weight);
}
void addBilinear(float2 position,float frontDepth,int2 extent,inout float4 sum)
{
    int2 p=int2(floor(position));
    float2 f=frac(position);
    addTap(p,(1-f.x)*(1-f.y),frontDepth,extent,sum);
    addTap(p+int2(1,0),f.x*(1-f.y),frontDepth,extent,sum);
    addTap(p+int2(0,1),(1-f.x)*f.y,frontDepth,extent,sum);
    addTap(p+int2(1,1),f.x*f.y,frontDepth,extent,sum);
}
float3 thinRadiance(int2 p,float depth,float roughness,float ior)
{
    int2 extent=extentOfBackground();
    // Compact depth-aware approximation to the thin-wall transmission lobe.
    // The central ray remains undeviated; roughness only spreads its footprint.
    float radius=min(float(extent.y)*.04,64.0)*roughness*roughness*clamp(2*(ior-1),0,1);
    if (radius<.25)
        return u_OpticalBackground.Load(int3(p,0)).rgb;
    const float2 offsets[8]={float2(.43,0),float2(-.43,0),float2(0,.43),float2(0,-.43),
        float2(.707,.707),float2(-.707,.707),float2(.707,-.707),float2(-.707,-.707)};
    float4 sum=float4(u_OpticalBackground.Load(int3(p,0)).rgb*2,2);
    for (int i=0;i<8;++i)
        addBilinear(float2(p)+offsets[i]*radius,depth,extent,sum);
    return sum.rgb/sum.w;
}
float3 volumeFallback(float3 direction,float roughness)
{
    if (volume.VolumeBackground.a<.5)
        return volume.VolumeBackground.rgb;
    float c=volume.VolumeRotationGain.x,s=volume.VolumeRotationGain.y;
    float3 rotated=float3(c*direction.x-s*direction.z,direction.y,s*direction.x+c*direction.z);
    return u_VolumeEnvironment.SampleLevel(u_VolumeEnvironmentSampler,rotated,roughness*volume.VolumeRotationGain.w).rgb*volume.VolumeRotationGain.z;
}
float3 volumeRadiance(SurfaceVertexData input,float3 shadingNormal,float thickness,float roughness,float ior)
{
    float3 incident=-normalize(camera.eye.w>.5?camera.toCamera.xyz:camera.eye.xyz-input.world);
    float3 inward=ior>1?refract(incident,shadingNormal,1/ior):incident;
    // A local slab estimates the projected exit. Convert the world-unit ray
    // to mesh space first so thickness responds to the full affine transform.
    float3 meshRay=mul(inward,(float3x3)objectData.normal);
    float3 meshNormal=normalize(mul(normalize(input.normal),(float3x3)objectData.model));
    float depthPerWorldUnit=max(-dot(meshNormal,meshRay),.125*length(meshRay));
    float distance=thickness/depthPerWorldUnit;
    float4 clip=mul(camera.vp,float4(input.world+distance*inward,1));
    int2 extent=extentOfBackground();
    float4 sum=float4(0);
    if (clip.w>0 && !any(isinf(clip)) && !any(isnan(clip)))
    {
        float3 ndc=clip.xyz/clip.w;
        if (all((abs(ndc) <= float3(1))))
        {
            float2 p=ior>1?(ndc.xy*.5+.5)*float2(extent)-.5:input.position.xy-.5;
            float depth=ndc.z*.5+.5;
            addBilinear(p,depth,extent,sum);
            float radius=min(float(extent.y)*.04,64.0)*roughness*roughness*clamp(2*(ior-1),0,1);
            if (radius>=.25)
            {
                addBilinear(p+float2(radius,0),depth,extent,sum);
                addBilinear(p-float2(radius,0),depth,extent,sum);
                addBilinear(p+float2(0,radius),depth,extent,sum);
                addBilinear(p-float2(0,radius),depth,extent,sum);
            }
        }
    }
    // The parallel slab returns to air along the original direction.
    float3 radiance=sum.w>0?sum.rgb/sum.w:volumeFallback(incident,roughness);
    return radiance * volumeAttenuation(materials[selection.indices.x].attenuation, distance);
}
float3 volumeSpectrum(SurfaceVertexData input,float4 surface,float thickness,float ior)
{
    float3 normal=normalize(surface.xyz);
    float3 radiance=volumeRadiance(input,normal,thickness,surface.a,ior);
    if (materials[selection.indices.x].transmission.w>0 && ior>1)
    {
        float spread=min(((ior-1)*.025)*materials[selection.indices.x].transmission.w,maxIOR);
        float red=max(1,ior-spread);
        float blue=min(maxIOR,ior+spread);
        if (red<ior)
            radiance.r=volumeRadiance(input,normal,thickness,surface.a,red).r;
        if (blue>ior)
            radiance.b=volumeRadiance(input,normal,thickness,surface.a,blue).b;
    }
    return radiance;
}

struct OpticalTargets
{
    float4 color : SV_Target0;
    int entity : SV_Target1;
}

[shader("fragment")]
OpticalTargets opticalFS(SurfaceVertexData input)
{
    int row = selection.indices.x;
    float4 optical = materials[row].transmission;
    float amount = transmissionWeight(optical.x, sampleMap(17,transformUV(materials[row].opticalUV[0],
                                     materials[row].opticalUV[1],input.uv)));
    float4 base = evaluateBaseColor(materials[row].base,input.color,sampleMap(0,materialUV(0,input.uv)));
    if (!passesMask(base.a, materials[row].emissionCutoff.a, materials[row].options.y > .5)) discard;
    if (camera.lightDirection.w>.5 && input.world.y<=camera.incident.w)
        discard;
    int2 pixel=int2(input.position.xy);
    float interfaceDepth=u_OpticalFrontDepth.Load(int3(pixel,0)).r;
    if (interfaceDepth>=1 || abs(input.position.z-interfaceDepth)>1.5e-7 ||
        u_OpticalFrontIdentity.Load(int3(pixel,0)).r!=objectData.identity.z)
        discard;
    float3 reflected=u_OpticalSurface.Load(int3(pixel,0)).rgb;
    float4 diffuse=u_OpticalDiffuseThroughput.Load(int3(pixel,0));
    float4 surface=u_OpticalNormalRoughness.Load(int3(pixel,0));
    float3 transmitted=float3(0);
    if (amount*diffuse.a>0)
    {
        float thickness = optical.z > 0 ? volumeThickness(optical.z, sampleMap(18,
            transformUV(materials[row].opticalUV[2],materials[row].opticalUV[3],input.uv))) : 0;
        float3 behind=thickness>0 ?
            volumeSpectrum(input,surface,thickness,optical.y) :
            thinRadiance(pixel,interfaceDepth,surface.a,optical.y);
        transmitted=behind*base.rgb*diffuse.a;
    }
    OpticalTargets output;
    output.color = float4(reflected+lerp(diffuse.rgb,transmitted,amount),1);
    output.entity = objectData.identity.x;
    return output;
}
