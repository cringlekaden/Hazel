// Direct_v1: single-scattering GGX, correlated Smith V, Schlick F, Lambert diffuse.
#type vertex
#version 450 core
layout(location=0) in vec3 a_Position;
layout(location=1) in vec3 a_Normal;
layout(location=2) in vec4 a_Tangent;
layout(location=3) in vec2 a_UV;
layout(location=4) in vec4 a_Color;
layout(location=5) in vec2 a_UV1;
layout(std140,binding=2) uniform View {mat4 u_VP;vec4 u_Eye;vec4 u_ToCamera;vec4 u_Light;vec4 u_Incident;};
layout(std140,binding=3) uniform Object {mat4 u_Model;mat4 u_NormalMatrix;ivec4 u_Identity;};
layout(location=0) out vec3 v_Position;
layout(location=1) out vec3 v_Normal;
layout(location=2) out vec4 v_Tangent;
layout(location=3) out vec4 v_UV;
layout(location=4) out vec4 v_Color;
void main(){vec4 world=u_Model*vec4(a_Position,1);v_Position=world.xyz;v_Normal=normalize(mat3(u_NormalMatrix)*a_Normal);vec3 t=mat3(u_Model)*a_Tangent.xyz;v_Tangent=vec4(normalize(t-v_Normal*dot(t,v_Normal)),a_Tangent.w*float(u_Identity.y));v_UV=vec4(a_UV,a_UV1);v_Color=a_Color;gl_Position=u_VP*world;}
#type fragment
#version 450 core
#ifdef HZ_METAL
#extension GL_EXT_samplerless_texture_functions : require
#define OPTICAL_IMAGE texture2D
#define OPTICAL_ID itexture2D
#else
#define OPTICAL_IMAGE sampler2D
#define OPTICAL_ID isampler2D
#endif
layout(location=0) in vec3 v_Position;
layout(location=1) in vec3 v_Normal;
layout(location=3) in vec4 v_UV;
layout(location=4) in vec4 v_Color;
layout(location=0) out vec4 o_Color;
layout(location=1) out int o_Entity;
layout(std140,binding=2) uniform View {mat4 u_VP;vec4 u_Eye;vec4 u_ToCamera;vec4 u_Light;vec4 u_Incident;};
layout(std140,binding=3) uniform Object {mat4 u_Model;mat4 u_NormalMatrix;ivec4 u_Identity;};
layout(std140,binding=4) uniform OpticalMaterial {
    vec4 u_Transmission; // factor, IOR, alpha cutoff (-1 for Opaque), mesh thickness
    vec4 u_CoordinatesX, u_CoordinatesY;
    vec4 u_BaseFactor;
    vec4 u_BaseCoordinatesX, u_BaseCoordinatesY;
    vec4 u_Attenuation; // Linear RGB at distance, world distance (zero disables absorption).
    vec4 u_ThicknessCoordinatesX, u_ThicknessCoordinatesY;
    vec4 u_Dispersion; // 20 / Abbe number and native IOR ceiling.
};
layout(std140,binding=6) uniform VolumeView {
    vec4 u_VolumeBackground; // Linear clear color and environment availability.
    vec4 u_VolumeRotationGain; // Cosine, sine, gain and maximum prefiltered mip.
};
layout(binding=0) uniform sampler2D u_TransmissionMap;
layout(binding=1) uniform OPTICAL_IMAGE u_OpticalBackground;
layout(binding=2) uniform OPTICAL_IMAGE u_OpticalDepth;
layout(binding=3) uniform OPTICAL_IMAGE u_OpticalSurface;
layout(binding=4) uniform OPTICAL_IMAGE u_OpticalNormalRoughness;
layout(binding=6) uniform OPTICAL_IMAGE u_OpticalDiffuseThroughput;
layout(binding=7) uniform OPTICAL_IMAGE u_OpticalFrontDepth;
layout(binding=8) uniform sampler2D u_OpticalBaseMap;
layout(binding=9) uniform OPTICAL_ID u_OpticalFrontIdentity;
layout(binding=10) uniform sampler2D u_ThicknessMap;
layout(binding=11) uniform samplerCube u_VolumeEnvironment;

void addTap(ivec2 p,float weight,float frontDepth,ivec2 extent,inout vec4 sum)
{
    if (any(lessThan(p,ivec2(0))) || any(greaterThanEqual(p,extent)))
        return;
    if (texelFetch(u_OpticalDepth,p,0).r > frontDepth)
        sum+=vec4(texelFetch(u_OpticalBackground,p,0).rgb*weight,weight);
}
void addBilinear(vec2 position,float frontDepth,ivec2 extent,inout vec4 sum)
{
    ivec2 p=ivec2(floor(position));
    vec2 f=fract(position);
    addTap(p,(1-f.x)*(1-f.y),frontDepth,extent,sum);
    addTap(p+ivec2(1,0),f.x*(1-f.y),frontDepth,extent,sum);
    addTap(p+ivec2(0,1),(1-f.x)*f.y,frontDepth,extent,sum);
    addTap(p+ivec2(1,1),f.x*f.y,frontDepth,extent,sum);
}
vec3 thinRadiance(ivec2 p,float depth,float roughness,float ior)
{
    ivec2 extent=textureSize(u_OpticalBackground,0);
    // Compact depth-aware approximation to the thin-wall transmission lobe.
    // The central ray remains undeviated; roughness only spreads its footprint.
    float radius=min(float(extent.y)*.04,64.0)*roughness*roughness*clamp(2*(ior-1),0,1);
    if (radius<.25)
        return texelFetch(u_OpticalBackground,p,0).rgb;
    const vec2 offsets[8]=vec2[8](vec2(.43,0),vec2(-.43,0),vec2(0,.43),vec2(0,-.43),
        vec2(.707,.707),vec2(-.707,.707),vec2(.707,-.707),vec2(-.707,-.707));
    vec4 sum=vec4(texelFetch(u_OpticalBackground,p,0).rgb*2,2);
    for (int i=0;i<8;++i)
        addBilinear(vec2(p)+offsets[i]*radius,depth,extent,sum);
    return sum.rgb/sum.w;
}
vec3 volumeFallback(vec3 direction,float roughness)
{
    if (u_VolumeBackground.a<.5)
        return u_VolumeBackground.rgb;
    float c=u_VolumeRotationGain.x,s=u_VolumeRotationGain.y;
    vec3 rotated=vec3(c*direction.x-s*direction.z,direction.y,s*direction.x+c*direction.z);
    return textureLod(u_VolumeEnvironment,rotated,roughness*u_VolumeRotationGain.w).rgb*u_VolumeRotationGain.z;
}
vec3 volumeRadiance(vec3 shadingNormal,float thickness,float roughness,float ior)
{
    vec3 incident=-normalize(u_Eye.w>.5?u_ToCamera.xyz:u_Eye.xyz-v_Position);
    vec3 inward=ior>1?refract(incident,shadingNormal,1/ior):incident;
    // A local slab estimates the projected exit. Convert the world-unit ray
    // to mesh space first so thickness responds to the full affine transform.
    vec3 meshRay=transpose(mat3(u_NormalMatrix))*inward;
    vec3 meshNormal=normalize(transpose(mat3(u_Model))*normalize(v_Normal));
    float depthPerWorldUnit=max(-dot(meshNormal,meshRay),.125*length(meshRay));
    float distance=thickness/depthPerWorldUnit;
    vec4 clip=u_VP*vec4(v_Position+distance*inward,1);
    ivec2 extent=textureSize(u_OpticalBackground,0);
    vec4 sum=vec4(0);
    if (clip.w>0 && !any(isinf(clip)) && !any(isnan(clip)))
    {
        vec3 ndc=clip.xyz/clip.w;
        if (all(lessThanEqual(abs(ndc),vec3(1))))
        {
            vec2 p=ior>1?(ndc.xy*.5+.5)*vec2(extent)-.5:gl_FragCoord.xy-.5;
            float depth=ndc.z*.5+.5;
            addBilinear(p,depth,extent,sum);
            float radius=min(float(extent.y)*.04,64.0)*roughness*roughness*clamp(2*(ior-1),0,1);
            if (radius>=.25)
            {
                addBilinear(p+vec2(radius,0),depth,extent,sum);
                addBilinear(p-vec2(radius,0),depth,extent,sum);
                addBilinear(p+vec2(0,radius),depth,extent,sum);
                addBilinear(p-vec2(0,radius),depth,extent,sum);
            }
        }
    }
    // The parallel slab returns to air along the original direction.
    vec3 radiance=sum.w>0?sum.rgb/sum.w:volumeFallback(incident,roughness);
    vec3 transmission=vec3(1);
    if (u_Attenuation.a>0)
    {
        float exponent=distance/u_Attenuation.a;
        for (int channel=0;channel<3;++channel)
        {
            float color=u_Attenuation[channel];
            if (color<1)
                transmission[channel]=color==0?0:exp(log(color)*exponent);
        }
    }
    return radiance*transmission;
}
vec3 volumeSpectrum(vec4 surface,float thickness,float ior)
{
    vec3 normal=normalize(surface.xyz);
    vec3 radiance=volumeRadiance(normal,thickness,surface.a,ior);
    if (u_Dispersion.x>0 && ior>1)
    {
        float spread=min(((ior-1)*.025)*u_Dispersion.x,u_Dispersion.y);
        float red=max(1,ior-spread);
        float blue=min(u_Dispersion.y,ior+spread);
        if (red<ior)
            radiance.r=volumeRadiance(normal,thickness,surface.a,red).r;
        if (blue>ior)
            radiance.b=volumeRadiance(normal,thickness,surface.a,blue).b;
    }
    return radiance;
}
vec2 opticalUV(vec4 rowX,vec4 rowY)
{
    vec2 chart=rowX.w>.5?v_UV.zw:v_UV.xy;
    return vec2(dot(rowX.xy,chart)+rowX.z,dot(rowY.xy,chart)+rowY.z);
}
void main()
{
    float amount=u_Transmission.x*texture(u_TransmissionMap,opticalUV(u_CoordinatesX,u_CoordinatesY)).r;
    vec4 base=u_BaseFactor*v_Color*texture(u_OpticalBaseMap,opticalUV(u_BaseCoordinatesX,u_BaseCoordinatesY));
    if (u_Transmission.z>=0 && base.a<u_Transmission.z)
        discard;
    if (u_Light.w>.5 && v_Position.y<=u_Incident.w)
        discard;
    ivec2 pixel=ivec2(gl_FragCoord.xy);
    float interfaceDepth=texelFetch(u_OpticalFrontDepth,pixel,0).r;
    // The forward and resolve vertex stages are identical. Allow rounding
    // through the packed 24-bit depth representation on OpenGL.
    if (interfaceDepth>=1 || abs(gl_FragCoord.z-interfaceDepth)>1.5e-7 ||
        texelFetch(u_OpticalFrontIdentity,pixel,0).r!=u_Identity.z)
        discard;
    vec3 reflected=texelFetch(u_OpticalSurface,pixel,0).rgb;
    vec4 diffuse=texelFetch(u_OpticalDiffuseThroughput,pixel,0);
    vec4 surface=texelFetch(u_OpticalNormalRoughness,pixel,0);
    vec3 transmitted=vec3(0);
    if (amount*diffuse.a>0)
    {
        float thickness=u_Transmission.w>0?
            u_Transmission.w*texture(u_ThicknessMap,opticalUV(u_ThicknessCoordinatesX,u_ThicknessCoordinatesY)).g:0;
        vec3 behind=thickness>0 ?
            volumeSpectrum(surface,thickness,u_Transmission.y) :
            thinRadiance(pixel,interfaceDepth,surface.a,u_Transmission.y);
        transmitted=behind*base.rgb*diffuse.a;
    }
    o_Color=vec4(reflected+mix(diffuse.rgb,transmitted,amount),1);
    o_Entity=u_Identity.x;
}
