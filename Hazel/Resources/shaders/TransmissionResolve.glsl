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
layout(location=3) in vec4 v_UV;
layout(location=4) in vec4 v_Color;
layout(location=0) out vec4 o_Color;
layout(location=1) out int o_Entity;
layout(std140,binding=2) uniform View {mat4 u_VP;vec4 u_Eye;vec4 u_ToCamera;vec4 u_Light;vec4 u_Incident;};
layout(std140,binding=3) uniform Object {mat4 u_Model;mat4 u_NormalMatrix;ivec4 u_Identity;};
layout(std140,binding=4) uniform OpticalMaterial {
    vec4 u_Transmission; // factor, IOR, alpha cutoff (-1 for Opaque)
    vec4 u_CoordinatesX, u_CoordinatesY;
    vec4 u_BaseFactor;
    vec4 u_BaseCoordinatesX, u_BaseCoordinatesY;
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
    float roughness=texelFetch(u_OpticalNormalRoughness,pixel,0).a;
    vec3 transmitted=vec3(0);
    if (amount*diffuse.a>0)
        transmitted=thinRadiance(pixel,interfaceDepth,roughness,u_Transmission.y)*base.rgb*diffuse.a;
    o_Color=vec4(reflected+mix(diffuse.rgb,transmitted,amount),1);
    o_Entity=u_Identity.x;
}
