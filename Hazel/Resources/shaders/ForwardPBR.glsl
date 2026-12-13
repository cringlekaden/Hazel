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
layout(constant_id=2) const bool hzAnisotropy = true;
layout(constant_id=1) const bool hzClearcoat = true;
layout(constant_id=3) const bool hzDiffuseTransmission = true;
layout(constant_id=4) const bool hzSheen = true;
layout(constant_id=5) const bool hzIridescence = true;
layout(constant_id=6) const bool hzCenterGuides = false;
layout(constant_id=0) const bool hzCoverageKill = true;
#else
const bool hzCenterGuides = false;
const bool hzCoverageKill = true;
#endif
#ifndef HZ_METAL
#ifndef HZ_FORWARD_MAPS
// Standalone compilation of the unspecialized source for shader tooling.
#define HZ_FORWARD_MAPS 2047
#define HZ_FORWARD_CLEARCOAT 1
#define HZ_FORWARD_ANISOTROPY 1
#define HZ_FORWARD_DIFFUSE_TRANSMISSION 0
#define HZ_FORWARD_SHEEN 0
#define HZ_FORWARD_IRIDESCENCE 0
#define HZ_BASE_BINDING 0
#define HZ_METAL_ROUGH_BINDING 1
#define HZ_NORMAL_BINDING 2
#define HZ_OCCLUSION_BINDING 3
#define HZ_EMISSIVE_BINDING 4
#define HZ_SPECULAR_WEIGHT_BINDING 9
#define HZ_SPECULAR_COLOR_BINDING 15
#define HZ_CLEARCOAT_WEIGHT_BINDING 5
#define HZ_CLEARCOAT_ROUGHNESS_BINDING 11
#define HZ_CLEARCOAT_NORMAL_BINDING 12
#define HZ_ANISOTROPY_BINDING 14
#endif
const bool hzAnisotropy = HZ_FORWARD_ANISOTROPY != 0;
const bool hzClearcoat = HZ_FORWARD_CLEARCOAT != 0;
const bool hzDiffuseTransmission = HZ_FORWARD_DIFFUSE_TRANSMISSION != 0;
const bool hzSheen = HZ_FORWARD_SHEEN != 0;
const bool hzIridescence = HZ_FORWARD_IRIDESCENCE != 0;
#endif
layout(location=0) in vec3 v_Position;
layout(location=1) in vec3 v_Normal;
layout(location=2) in vec4 v_Tangent;
layout(location=3) in vec4 v_UV;
layout(location=4) in vec4 v_Color;
layout(location=0) out vec4 o_Color;
layout(location=1) out int o_Entity;
layout(location=2) out vec4 o_ReflectionNormals;
layout(location=3) out vec4 o_ReflectionWeight;
layout(location=4) out vec4 o_ReflectionFallback;
layout(std140,binding=2) uniform View {mat4 u_VP;vec4 u_Eye;vec4 u_ToCamera;vec4 u_Light;vec4 u_Incident;};
layout(std140,binding=3) uniform Object {mat4 u_Model;mat4 u_NormalMatrix;ivec4 u_Identity;};
layout(std140,binding=4) uniform ForwardMaterial {vec4 u_BaseFactor;vec4 u_EmissionCutoff;vec4 u_Surface;vec4 u_Options;vec4 u_Dielectric;vec4 u_TextureCoordinates[34];vec4 u_SpecularFactors;vec4 u_Anisotropy;vec4 u_Clearcoat;vec4 u_DiffuseTransmission;vec4 u_Sheen;vec4 u_Iridescence;};
layout(std140,binding=7) uniform LocalLights {vec4 u_LocalMeta;vec4 u_LocalLights[960];};
layout(std140,binding=5) uniform DirectionalShadows {
    mat4 u_ShadowVP[4];vec4 u_ShadowSplits;vec4 u_ShadowEye;vec4 u_ShadowForward;
    vec4 u_ShadowParameters;vec4 u_ShadowRange;vec4 u_ShadowTexelDepth[4];
};
#ifdef HZ_METAL
layout(binding=19) uniform texture2D u_ShadowAtlas;
#else
layout(binding=10) uniform sampler2D u_ShadowAtlas;
layout(std140,binding=8) uniform OpenGLForwardLighting {
    vec4 u_DirectionalSpotOrigins;
    vec4 u_PointOriginCosineMip;
};
#endif
layout(std140,binding=1) uniform SpotShadows {
    mat4 u_SpotVP[4];
    vec4 u_SpotTiles[4];
    ivec4 u_SpotLightIndices;
};
#ifdef HZ_METAL
layout(binding=20) uniform texture2D u_SpotShadowAtlas;
#else
#define u_SpotShadowAtlas u_ShadowAtlas
#endif
layout(std140,binding=0) uniform PointShadows {vec4 u_PointShadowParameters;};
#ifdef HZ_METAL
layout(binding=21) uniform texture2D u_PointShadowAtlas;
#else
#define u_PointShadowAtlas u_ShadowAtlas
#endif
#ifdef HZ_METAL
layout(binding=18) uniform utexture2D u_LightTiles;
#endif
#ifdef HZ_METAL
layout(binding=5) uniform samplerCube u_Irradiance;
#endif
layout(binding=6) uniform samplerCube u_Specular;
layout(binding=7) uniform sampler2D u_BRDF;
#ifdef HZ_METAL
layout(binding=17) uniform texture2D u_ScreenAO;
#endif
#ifdef HZ_METAL
layout(binding=13) uniform samplerCube u_ProbeSpecular0;
layout(binding=14) uniform samplerCube u_ProbeSpecular1;
layout(binding=22) uniform samplerCube u_ProbeCosine0;
layout(binding=16) uniform samplerCube u_ProbeCosine1;
#else
layout(binding=8) uniform samplerCubeArray u_LightingCosines;
layout(binding=13) uniform samplerCubeArray u_LocalSpecular;
#endif
layout(std140,binding=6) uniform Environment {mat4 u_InverseVP;vec4 u_EnvRotationGain;vec4 u_EnvOptions;vec4 u_ReflectionProbes[8];};
vec3 environmentDirection(vec3 d){float c=u_EnvRotationGain.x,s=u_EnvRotationGain.y;return vec3(c*d.x-s*d.z,d.y,s*d.x+c*d.z);}
vec2 materialUV(int slot){
    if(u_Dielectric.y<.5) return v_UV.xy;
    vec4 rowX=u_TextureCoordinates[2*slot],rowY=u_TextureCoordinates[2*slot+1];
    if(rowY.w<.5) return v_UV.xy;
    vec2 uv=rowX.w>.5?v_UV.zw:v_UV.xy;
    return vec2(dot(rowX.xy,uv)+rowX.z,dot(rowY.xy,uv)+rowY.z);
}
vec4 materialSample(sampler2D image,int slot,vec4 uvDx,vec4 uvDy){
    if(u_Dielectric.y<.5) return texture(image,v_UV.xy);
    vec4 rowX=u_TextureCoordinates[2*slot],rowY=u_TextureCoordinates[2*slot+1];
    if(rowY.w<.5) return texture(image,v_UV.xy);
    vec2 dx=rowX.w>.5?uvDx.zw:uvDx.xy,dy=rowX.w>.5?uvDy.zw:uvDy.xy;
    return textureGrad(image,materialUV(slot),vec2(dot(rowX.xy,dx),dot(rowY.xy,dx)),
                       vec2(dot(rowX.xy,dy),dot(rowY.xy,dy)));
}
vec2 materialGradient(int slot,vec4 derivative){
    vec4 rowX=u_TextureCoordinates[2*slot],rowY=u_TextureCoordinates[2*slot+1];
    if(rowY.w<.5) return derivative.xy;
    vec2 delta=rowX.w>.5?derivative.zw:derivative.xy;
    return vec2(dot(rowX.xy,delta),dot(rowY.xy,delta));
}
vec4 coatSample(sampler2D image,int slot,vec4 uvDx,vec4 uvDy){
    return textureGrad(image,materialUV(slot),materialGradient(slot,uvDx),materialGradient(slot,uvDy));
}
const float PI=3.141592653589793;
vec3 globalCosine(vec3 direction){
#ifdef HZ_METAL
    return textureLod(u_Irradiance,direction,0).rgb;
#else
    return textureLod(u_LightingCosines,vec4(direction,0),u_PointOriginCosineMip.z).rgb;
#endif
}
vec3 specularLevel(vec3 direction,float level){
    // At r=1, normalized GGX with V=N is exactly the cosine kernel E/pi.
    // Reconstruct that signal from its dense irradiance representation instead
    // of the 4x4 specular tail. Preserve the existing split-sum lookup direction,
    // lobe, HDR energy and LUT; no new bake, extra blur or lighting model.
    if(level>=u_EnvRotationGain.w)return globalCosine(direction)/PI;
    return textureLod(u_Specular,direction,level).rgb;
}
// The influence box is contained by the proxy, and the capture lies inside both.
vec3 probeDirection(vec3 relativePosition, vec3 direction, vec3 center, vec3 halfSize)
{
    vec3 exitFace = mix(center - halfSize, center + halfSize, greaterThan(direction, vec3(0)));
    vec3 speed = abs(direction);
    vec3 span = max((exitFace - relativePosition) * sign(direction), vec3(0));
    float distance = 1e30;
    // Compare before dividing to avoid division by zero and overflow even
    // when the nearest face is almost parallel to the outgoing ray.
    for (int axis = 0; axis < 3; ++axis)
        if (span[axis] < distance * speed[axis])
            distance = span[axis] / speed[axis];
    vec3 projected = relativePosition + distance * direction;
    return dot(projected, projected) > 1e-12 ? projected : direction;
}
vec3 probeCosine(int slot, vec3 direction)
{
#ifdef HZ_METAL
    return (slot == 0 ? textureLod(u_ProbeCosine0, direction, 0).rgb :
                        textureLod(u_ProbeCosine1, direction, 0).rgb) / PI;
#else
    float mip = u_ReflectionProbes[slot + 2].w;
    return textureLod(u_LightingCosines, vec4(direction, float(1 + slot / 4)), mip).rgb / PI;
#endif
}
vec3 probeSpecularLevel(int slot, vec3 direction, float level)
{
#ifdef HZ_METAL
    return slot == 0 ? textureLod(u_ProbeSpecular0, direction, level).rgb :
                       textureLod(u_ProbeSpecular1, direction, level).rgb;
#else
    float offset = u_ReflectionProbes[slot + 3].w;
    return textureLod(u_LocalSpecular, vec4(direction, float(slot / 4)), level + offset).rgb;
#endif
}
vec3 probePrefilter(int slot, vec3 direction, float roughness, float lastLevel)
{
    float lod = roughness * lastLevel, level = floor(lod);
    if (level >= lastLevel)
        return probeCosine(slot, direction);
    vec3 lower = probeSpecularLevel(slot, direction, level);
    vec3 upper = level + 1 >= lastLevel ? probeCosine(slot, direction) :
                                        probeSpecularLevel(slot, direction, level + 1);
    return mix(lower, upper, fract(lod));
}
vec4 sampleProbe(int slot, vec3 direction, vec3 wideA, vec3 wideB, float roughness)
{
    vec4 capture = u_ReflectionProbes[slot];
    vec4 influence = u_ReflectionProbes[slot + 1];
    vec3 position = v_Position - capture.xyz;
    vec3 margin = influence.xyz - abs(position);
    float weight = smoothstep(0, capture.w, min(min(margin.x, margin.y), margin.z));
    if (weight <= 0)
        return vec4(0);
    vec3 corrected = probeDirection(position, direction, u_ReflectionProbes[slot + 2].xyz,
                                    u_ReflectionProbes[slot + 3].xyz);
    vec3 radiance = probePrefilter(slot, corrected, roughness, influence.w);
    if (dot(wideA, wideA) > 0)
    {
        vec3 center = u_ReflectionProbes[slot + 2].xyz, extent = u_ReflectionProbes[slot + 3].xyz;
        vec3 tapA = probeDirection(position, wideA, center, extent);
        vec3 tapB = probeDirection(position, wideB, center, extent);
        radiance = .5*radiance + .25*(probePrefilter(slot, tapA, roughness, influence.w) +
                                     probePrefilter(slot, tapB, roughness, influence.w));
    }
    return vec4(radiance * weight, weight);
}
vec3 resolveShadingNormal(vec3 N,vec3 Ng,vec3 V){
    // Raster coverage belongs to the geometric surface. Interpolated/mapped
    // normals must not turn a visible sample into a back-facing BRDF or send
    // its mirror direction beneath that surface. Rotate only as far toward Ng
    // as the geometric reflection horizon requires, in the original N/Ng plane.
    float a=dot(Ng,V),c=dot(N,Ng);
    if(a<=0||(c>0&&dot(reflect(-V,N),Ng)>=0))return N;
    vec3 tangent=N-Ng*c;
    if(dot(tangent,tangent)<1e-12)return Ng;
    tangent=normalize(tangent);
    // For N(theta)=Ng*cos(theta)+T*sin(theta), R.Ng =
    // a*cos(2*theta)+b*sin(2*theta). Solve its first zero with stable
    // half angles (including b=0 and grazing a); no atan-axis ambiguity.
    float b=dot(tangent,V),h=length(vec2(a,b)),co,si;
    if(b<=0){co=sqrt(.5*(1-b/h));si=a/(2*h*co);}
    else{si=sqrt(.5*(1+b/h));co=a/(2*h*si);}
    return normalize(Ng*co+tangent*si);
}
// Chiang et al. 2019, applied only to material-normal deviation from
// the continuous authored surface. It is identity for unmapped normals.
float surfaceVisibility(vec3 surfaceNormal,vec3 N,vec3 L){
    float cosine=dot(surfaceNormal,L);
    if(cosine<=0)return 0;
    float projected=dot(N,L)*dot(surfaceNormal,N);
    if(cosine>=projected)return 1;
    float g=cosine/projected;
    return g*(1+g*(1-g));
}
// Multiscattering_v2: reciprocal Kulla-Conty plus scalar complementary diffuse.
// RG is RuntimeBRDF_v2 A/B; BA holds matching cosine-weighted means.
vec4 sampleBRDF(float nv,float rough){
    vec2 size=vec2(textureSize(u_BRDF,0));
    vec2 coordinate=vec2(sqrt(sqrt(nv)),(max(rough,.045)-.045)/.955);
    return textureLod(u_BRDF,(coordinate*(size.x-1)+.5)/size,0);
}
struct AnisotropicLobe
{
    vec3 tangent, bitangent;
    vec2 alpha;
    float strength;
};
AnisotropicLobe anisotropicFrame(vec3 normal, vec3 axis, vec3 axis90, float roughness, float strength)
{
    vec3 tangent = axis - normal*dot(normal,axis);
    if (dot(tangent,tangent) < 1e-12)
        tangent = cross(axis90,normal);
    tangent = normalize(tangent);
    float ab = roughness*roughness;
    return AnisotropicLobe(tangent,cross(normal,tangent),vec2(mix(ab,1,strength*strength),ab),strength);
}
vec4 anisotropicEnergyTile(ivec2 tile, vec2 view)
{
    int index = tile.y * 16 + tile.x;
    vec2 origin = vec2((index % 8) * 32, 256 + (index / 8) * 16);
    return textureLod(u_BRDF,(origin+view+.5)/vec2(textureSize(u_BRDF,0)),0);
}
vec4 baseEnergyTable(vec3 v, float nv, float roughness, AnisotropicLobe lobe)
{
    if (!hzAnisotropy || lobe.strength <= 0)
        return sampleBRDF(nv,roughness);
    vec2 axes = abs(vec2(dot(lobe.tangent,v),dot(lobe.bitangent,v)));
    float phi = axes.x+axes.y > 0 ? atan(axes.y,max(axes.x,1e-10)) : 0;
    vec2 view = vec2(sqrt(sqrt(nv))*31,phi*(30/PI));
    vec2 material = vec2((roughness-.045)/.955,lobe.strength)*15;
    ivec2 lo = ivec2(material), hi = min(lo+1,ivec2(15));
    vec2 weight = fract(material);
    return mix(mix(anisotropicEnergyTile(lo,view),anisotropicEnergyTile(ivec2(hi.x,lo.y),view),weight.x),
               mix(anisotropicEnergyTile(ivec2(lo.x,hi.y),view),anisotropicEnergyTile(hi,view),weight.x),weight.y);
}

struct ThinFilm
{
    float weight, ior, thickness;
    vec3 dielectricF0, metalF0;
};
vec3 fresnelSchlick(vec3 f0,float f90,float cosine)
{
    return f0+(f90-f0)*pow(1-cosine,5);
}
vec3 filmSensitivity(float pathNm,vec3 phaseShift)
{
    // Gaussian fits to the eye's spectral response (Belcour and Barla).
    // Frequencies are in inverse meters. Integrate in Fourier space.
    float phase=2*PI*pathNm*1e-9;
    vec3 variance=vec3(4.3278e9,9.3046e9,6.6121e9);
    vec3 amplitude=vec3(5.4856e-13,4.4201e-13,5.2481e-13)*sqrt(2*PI*variance);
    vec3 xyz=amplitude*cos(phase*vec3(1.6810e6,1.7953e6,2.2084e6)+phaseShift)*
             exp(-phase*phase*variance);
    xyz.x+=9.7470e-14*sqrt(2*PI*4.5282e9)*cos(phase*2.2399e6+phaseShift.x)*
           exp(-4.5282e9*phase*phase);
    const mat3 toLinearRGB=mat3(3.2404542,-.9692660,.0556434,
                               -1.5371385,1.8760108,-.2040259,
                               -.4985314,.0415560,1.0572252);
    return toLinearRGB*(xyz/1.0685e-7);
}
vec3 thinFilmReflectance(ThinFilm film,vec3 substrateF0,float cosine)
{
    // Bring the film interface continuously to air for sub-30 nm layers.
    float eta=mix(1,film.ior,smoothstep(0,30,film.thickness));
    float etaInv=1/eta;
    float insideCosine=sqrt(max(1-(1-cosine*cosine)*etaInv*etaInv,0));
    float ratio=(1-etaInv)/(1+etaInv);
    float first=eta>1?mix(ratio*ratio,1,pow(1-cosine,5)):0;
    vec3 root=sqrt(clamp(substrateF0,0,.9999));
    vec3 substrate=(1+root)/(1-root);
    vec3 relative=substrate*etaInv;
    vec3 interfaceF0=(relative-1)/(relative+1);
    vec3 second=mix(interfaceF0*interfaceF0,vec3(1),pow(1-insideCosine,5));
    vec3 phaseShift=mix(vec3(PI),vec3(0),lessThan(substrate,vec3(eta)));
    vec3 product=min(vec3(first)*second,vec3(.9999));
    float entry=1-first;
    vec3 internal=entry*entry*second/(1-product);
    vec3 rgb=first+internal;
    float pathNm=2*eta*(film.thickness*insideCosine);
    // The spectral envelope is negligible here. Avoid sending an unbounded
    // imported optical thickness into the trigonometric argument.
    if(pathNm<10000 && first>0 && entry>0)
    {
        vec3 rootProduct=sqrt(product);
        vec3 harmonic=(internal-entry)*rootProduct;
        rgb+=2*harmonic*filmSensitivity(pathNm,phaseShift);
        rgb+=2*harmonic*rootProduct*filmSensitivity(2*pathNm,2*phaseShift);
    }
    return clamp(rgb,0,1);
}
vec3 filmFresnel(ThinFilm film,vec3 f0,float f90,float metal,float cosine)
{
    vec3 plain=fresnelSchlick(f0,f90,cosine);
    if(!hzIridescence || film.weight<=0) return plain;
    vec3 coated;
    if(metal<=0) coated=thinFilmReflectance(film,film.dielectricF0,cosine);
    else if(metal>=1) coated=thinFilmReflectance(film,film.metalF0,cosine);
    else coated=mix(thinFilmReflectance(film,film.dielectricF0,cosine),
                    thinFilmReflectance(film,film.metalF0,cosine),metal);
    return mix(plain,coated,film.weight);
}
vec3 filmEquivalentF0(ThinFilm film,vec3 f0,float f90,float grazing,float metal,float nv)
{
    // The split-sum tables integrate Schlick. Fit a temporary F0 to the
    // colored Fresnel at the view angle, away from the singular grazing limit.
    float cosine=max(nv,.1);
    float g=pow(1-cosine,5);
    return clamp((filmFresnel(film,f0,f90,metal,cosine)-g*grazing)/(1-g),0,1);
}

float ellipticalGGX(vec3 N,vec3 V,vec3 L,vec3 H,float nv,float nl,AnisotropicLobe lobe)
{
    vec3 h = vec3(dot(lobe.tangent,H),dot(lobe.bitangent,H),max(dot(N,H),0));
    vec3 scaledH = vec3(h.xy/lobe.alpha,h.z);
    float q = dot(scaledH,scaledH);
    float distribution = 1/(PI*lobe.alpha.x*lobe.alpha.y*q*q);
    vec3 scaledV = vec3(lobe.alpha*vec2(dot(lobe.tangent,V),dot(lobe.bitangent,V)),nv);
    vec3 scaledL = vec3(lobe.alpha*vec2(dot(lobe.tangent,L),dot(lobe.bitangent,L)),nl);
    float visibility = .5/(nl*length(scaledV)+nv*length(scaledL));
    return distribution*visibility;
}
struct SurfaceEnergy {
    vec4 table;
    vec3 multipleFresnel;
    float missingView;
    float missingAverage;
    float diffuseK;
    vec2 diffuseAB;
    float diffuseScale;
    float diffuseShape;
    float diffuseAverage;
};
SurfaceEnergy surfaceEnergy(vec3 f0,float f90,bool customSpecular,vec4 table){
    SurfaceEnergy energy;
    energy.table=table;
    energy.missingView=max(1-table.x-table.y,0);
    energy.missingAverage=max(1-table.z-table.w,0);
    float average=1-energy.missingAverage;
    vec3 f=f0+(f90-f0)/21;
    // Algebraically equivalent denominator avoids subtracting near-equal values.
    vec3 denominator=(1-f)+f*average;
    for(int c=0;c<3;++c)
        energy.multipleFresnel[c]=denominator[c]>0?f[c]*f[c]*average/denominator[c]:1;
    float maximum=max(f0.x,max(f0.y,f0.z)),fm=maximum+(1-maximum)/21;
    if(customSpecular){
        // q = (1-F0)*A + (1-F90)*B + (1-C)*missing. Using nonnegative
        // terms keeps the reciprocal diffuse lobe stable near a perfect mirror.
        fm=maximum+(f90-maximum)/21;
        float meanDenominator=(1-fm)+fm*average;
        energy.diffuseK=meanDenominator>0?(1-fm)*(1+fm*average)/meanDenominator:0;
        energy.diffuseAB=vec2(1-maximum,1-f90);
        energy.diffuseScale=1;
        energy.diffuseShape=dot(energy.diffuseAB,table.xy)+energy.diffuseK*energy.missingView;
        energy.diffuseAverage=dot(energy.diffuseAB,table.zw)+energy.diffuseK*energy.missingAverage;
        return energy;
    }
    energy.diffuseAB=vec2(1,0);
    // Factor (1-F0max) out of q and qbar. Diffuse tends continuously to zero
    // without dividing by a vanishing residual at the perfect-reflector limit.
    float k=maximum<1?(20.0/21)*(1+fm*average)/((1-fm)+fm*average):0;
    energy.diffuseK=k;
    energy.diffuseScale=1-maximum;
    energy.diffuseShape=table.x+k*energy.missingView;
    energy.diffuseAverage=table.z+k*energy.missingAverage;
    return energy;
}
float ggxGeometry(float a2,vec3 N,vec3 H,float nv,float nl)
{
    float nh=clamp(dot(N,H),0,1);
    // Retain small tangent energy at very narrow polished highlights.
    vec3 tangentH=cross(N,H);float f=dot(tangentH,tangentH)+a2*nh*nh;float D=a2/(PI*f*f);
    float visibility=.5/(nl*sqrt(nv*nv*(1-a2)+a2)+nv*sqrt(nl*nl*(1-a2)+a2));
    return D*visibility;
}
vec3 direct(vec3 base,float metal,float rough,vec3 f0,float f90,vec3 N,vec3 V,vec3 L,SurfaceEnergy energy,AnisotropicLobe lobe,ThinFilm film,bool singleScatterOnly,float diffuseTransmission,out vec3 diffuseTerm){
    diffuseTerm=vec3(0);
    float nl=clamp(dot(N,L),0,1),nv=clamp(dot(N,V),0,1);if(nl<=0||nv<=0)return vec3(0);
    vec3 sum=V+L;if(dot(sum,sum)<1e-12)return vec3(0);vec3 H=normalize(sum);
    float a=pow(max(rough,.045),2);
    float geometry=hzAnisotropy && lobe.strength>0 ? ellipticalGGX(N,V,L,H,nv,nl,lobe) :
                                                     ggxGeometry(a*a,N,H,nv,nl);
    vec3 single=geometry*filmFresnel(film,f0,f90,metal,clamp(dot(V,H),0,1));
    if(singleScatterOnly)return single*nl;
    vec2 lightAB=baseEnergyTable(L,nl,rough,lobe).rg;
    float missingLight=max(1-lightAB.x-lightAB.y,0);
    float diffuseLight=dot(energy.diffuseAB,lightAB)+energy.diffuseK*missingLight;
    // When average missing energy is exactly zero, both deficits vanish and
    // the analytic compensation limit is zero. No roughness/view threshold.
    vec3 multiple=energy.missingAverage>0?
        energy.multipleFresnel*(energy.missingView*missingLight/(PI*energy.missingAverage)):vec3(0);
    float diffuse=energy.diffuseAverage>0?
        energy.diffuseScale*energy.diffuseShape*diffuseLight/(PI*energy.diffuseAverage):0;
    vec3 diffuseBRDF=(1-metal)*base*diffuse;
    if(hzDiffuseTransmission)
        diffuseBRDF*=1-diffuseTransmission;
    diffuseTerm=diffuseBRDF*nl;
    return (diffuseBRDF+single+multiple)*nl;
}

// Charlie distribution and correlated masking by Conty Estevez and Kulla.
float sheenFit(float x,float a)
{
    float t=(1-a)*(1-a);
    vec4 c=mix(vec4(21.5473,3.82987,.19823,-1.97760),
               vec4(25.3245,3.32435,.16801,-1.27393),t);
    return c.x/(1+c.y*pow(x,c.z))+c.w*x+mix(-4.32054,-4.85967,t);
}
float sheenLambda(float cosine,float alpha)
{
    return exp(cosine<.5?sheenFit(cosine,alpha):2*sheenFit(.5,alpha)-sheenFit(1-cosine,alpha));
}
vec3 sheenIntegral(float cosine,float roughness)
{
    vec2 size=vec2(textureSize(u_BRDF,0));
    vec2 position=vec2(sqrt(clamp((cosine-.001)/.999,0,1))*23,
                       clamp((roughness-.045)/.955,0,1)*15+size.y-16);
    vec3 moment=textureLod(u_BRDF,(position+.5)/size,0).rgb;
    return vec3(moment.x,moment.y*2-1,moment.z);
}
float sheenStrength(vec3 color)
{
    return max(max(color.r,color.g),color.b);
}
float sheenBaseTransmission(vec3 color,vec3 N,vec3 V,float roughness)
{
    return 1-sheenStrength(color)*sheenIntegral(dot(N,V),roughness).x;
}
vec3 layerSheenDirect(vec3 reflected,inout vec3 diffuse,vec3 color,float roughness,vec3 N,vec3 V,vec3 L)
{
    float nl=clamp(dot(N,L),0,1),nv=clamp(dot(N,V),0,1);
    if(nl<=0 || nv<=0 || sheenStrength(color)<=0) return reflected;
    vec3 halfVector=V+L;
    if(dot(halfVector,halfVector)<1e-12) return reflected;
    float alpha=roughness*roughness;
    vec3 tangentH=cross(N,normalize(halfVector));
    float D=(2+1/alpha)*pow(clamp(dot(tangentH,tangentH),0,1),.5/alpha)/(2*PI);
    float lobe=D/(4*max(nv,1e-4)*(1+sheenLambda(nv,alpha)+sheenLambda(nl,alpha)));
    float transmission=min(sheenBaseTransmission(color,N,V,roughness),
                           sheenBaseTransmission(color,N,L,roughness));
    diffuse*=transmission;
    return reflected*transmission+color*lobe;
}

struct ClearcoatLighting {
    vec3 normal;
    float weight;
    float roughness;
    float noView;
    vec4 table;
    float averageMissing;
    float multipleFresnel;
    float viewTransmission;
};
vec3 backDiffuse(vec3 color,float amount,float metal,float rough,vec3 N,vec3 L,
                 SurfaceEnergy energy,AnisotropicLobe lobe)
{
    float nl=clamp(dot(N,-L),0,1);
    if(nl<=0 || energy.diffuseAverage<=0)
        return vec3(0);
    vec2 ab=baseEnergyTable(-L,nl,rough,lobe).rg;
    float incident=dot(energy.diffuseAB,ab)+energy.diffuseK*max(1-ab.x-ab.y,0);
    float residual=energy.diffuseScale*energy.diffuseShape*incident/(PI*energy.diffuseAverage);
    return (1-metal)*amount*color*(residual*nl);
}
float coatReflectance(vec2 table,float multipleFresnel)
{
    return .04*table.x+table.y+multipleFresnel*max(1-table.x-table.y,0);
}
ClearcoatLighting prepareClearcoat(vec3 normal,vec3 view,float weight,float roughness)
{
    ClearcoatLighting coat;
    coat.normal=normal;
    coat.weight=weight;
    coat.roughness=max(roughness,.045);
    coat.noView=clamp(dot(normal,view),0,1);
    coat.table=sampleBRDF(coat.noView,coat.roughness);
    coat.averageMissing=max(1-coat.table.z-coat.table.w,0);
    float average=1-coat.averageMissing;
    const float meanFresnel=.04+.96/21;
    coat.multipleFresnel=meanFresnel*meanFresnel*average/(1-meanFresnel+meanFresnel*average);
    coat.viewTransmission=1-coat.weight*coatReflectance(coat.table.xy,coat.multipleFresnel);
    return coat;
}
vec3 integrateCoatDirect(vec3 base,vec3 lightRadiance,ClearcoatLighting coat,vec3 V,vec3 L,out float baseTransmission)
{
    float nl=clamp(dot(coat.normal,L),0,1);
    vec2 lightTable=sampleBRDF(nl,coat.roughness).rg;
    float lightTransmission=1-coat.weight*coatReflectance(lightTable,coat.multipleFresnel);
    vec3 reflected=vec3(0);
    vec3 halfway=V+L;
    if(nl>0 && coat.noView>0 && dot(halfway,halfway)>1e-12)
    {
        float alpha=coat.roughness*coat.roughness;
        vec3 H=normalize(halfway);
        reflected=ggxGeometry(alpha*alpha,coat.normal,H,coat.noView,nl)*
                  fresnelSchlick(vec3(.04),1,clamp(dot(V,H),0,1));
        if(coat.averageMissing>0)
        {
            float viewMissing=max(1-coat.table.x-coat.table.y,0);
            float lightMissing=max(1-lightTable.x-lightTable.y,0);
            reflected+=coat.multipleFresnel*(viewMissing*lightMissing/(PI*coat.averageMissing));
        }
    }
    baseTransmission=coat.viewTransmission*lightTransmission;
    return base*baseTransmission+lightRadiance*(reflected*(coat.weight*nl));
}
vec3 globalSpecularRadiance(vec3 worldReflection,float roughness)
{
    // Apple's GL 4.1 sampler quantizes fractional mip LOD.
    float lod=roughness*u_EnvRotationGain.w,level=floor(lod);
    vec3 reflection=environmentDirection(worldReflection);
    return mix(specularLevel(reflection,level),
        specularLevel(reflection,min(level+1,u_EnvRotationGain.w)),fract(lod));
}
vec3 coatIndirect(ClearcoatLighting coat,vec3 V,float globalGain,float ao)
{
    if (coat.noView<=0)
        return vec3(0);
    vec3 direction=reflect(-V,coat.normal);
    vec4 local=vec4(0);
    if(u_EnvOptions.w>0)
        local=sampleProbe(0,direction,vec3(0),vec3(0),coat.roughness);
    if(u_EnvOptions.w>1)
        local+=sampleProbe(4,direction,vec3(0),vec3(0),coat.roughness);
    vec3 radiance=local.rgb/max(1,local.w);
    if(globalGain>0 && local.w<1)
        radiance+=globalSpecularRadiance(direction,coat.roughness)*globalGain*(1-local.w);
    vec3 multiple=vec3(0);
    if(globalGain>0)
    {
        float missing=max(1-coat.table.x-coat.table.y,0);
        multiple=globalCosine(environmentDirection(coat.normal))/PI *
            (coat.multipleFresnel*missing*globalGain);
    }
    return (radiance*(.04*coat.table.x+coat.table.y)+multiple)*(coat.weight*ao);
}
float cascadeVisibility(int cascade,vec3 position,vec3 Ng,vec3 L){
    float texel=u_ShadowTexelDepth[cascade].x, inverseDepth=u_ShadowTexelDepth[cascade].y;
    float cosine=dot(Ng,L);
    float bias=u_ShadowRange.w==10?0:1;
    // Receiver offset uses actual geometry, never a mapped/smooth BRDF normal.
    vec3 normal=cosine<0?-Ng:Ng;
    vec3 offset=normal*(bias*u_ShadowParameters.y*texel*sqrt(max(1-cosine*cosine,0)));
    mat4 matrix=u_ShadowVP[cascade];
    vec3 p=(matrix*vec4(position+offset,1)).xyz*.5+.5;
    if(any(lessThan(p,vec3(0)))||any(greaterThan(p,vec3(1))))return 1;
    int resolution=int(u_ShadowParameters.x);
    ivec2 origin=ivec2(cascade%2,cascade/2)*resolution;
#ifndef HZ_METAL
    origin+=ivec2(u_DirectionalSpotOrigins.xy);
#endif
    vec2 coordinate=p.xy*float(resolution)-.5;
    ivec2 centre=ivec2(floor(coordinate));vec2 fraction=fract(coordinate);
    vec3 right=normalize(vec3(matrix[0][0],matrix[1][0],matrix[2][0]));
    vec3 up=normalize(vec3(matrix[0][1],matrix[1][1],matrix[2][1]));
    // Receiver-plane correction evaluates PCF taps on the geometric plane.
    // Bound grazing slopes to avoid singular offsets and unbounded light leaks.
    float denominator=abs(cosine)>.05?cosine:(cosine<0?-.05:.05);
    vec2 slope=clamp(vec2(dot(Ng,right),dot(Ng,up))/denominator,vec2(-8),vec2(8));
    float visibility=0;
    // Average nine bilinear comparison lookups with their shared 4x4 footprint.
    // The separable weights sum to one and remain continuous at texel boundaries.
    // Explicit comparisons keep Metal/OpenGL sampling identical without relying
    // on backend-specific hardware comparison samplers (16 depth fetches).
    for(int y=-1;y<=2;++y)for(int x=-1;x<=2;++x){
        ivec2 tap=clamp(centre+ivec2(x,y),ivec2(0),ivec2(resolution-1));
        vec2 displacement=(vec2(tap)+.5-p.xy*float(resolution))*texel;
        float receiver=p.z+dot(slope,displacement)*inverseDepth-bias*u_ShadowParameters.z*texel*inverseDepth;
        vec2 weight=vec2(x==-1?1-fraction.x:x==2?fraction.x:1,y==-1?1-fraction.y:y==2?fraction.y:1)/3;
        visibility+=(receiver<=texelFetch(u_ShadowAtlas,origin+tap,0).r?1:0)*weight.x*weight.y;
    }
    return visibility;
}
float directionalVisibility(vec3 position,vec3 Ng,vec3 L){
    if(u_ShadowRange.z<.5)return 1;
    float depth=dot(position-u_ShadowEye.xyz,u_ShadowForward.xyz);
    if(depth<u_ShadowRange.x||depth>=u_ShadowRange.y)return 1;
    int cascade=depth>u_ShadowSplits.z?3:depth>u_ShadowSplits.y?2:depth>u_ShadowSplits.x?1:0;
    float begin=cascade==0?u_ShadowRange.x:u_ShadowSplits[cascade-1];
    float end=u_ShadowSplits[cascade];
    float blend=smoothstep(end-(end-begin)*u_ShadowParameters.w,end,depth);
    float visibility=cascadeVisibility(cascade,position,Ng,L);
    if(blend>0)visibility=mix(visibility,cascade==3?1:cascadeVisibility(cascade+1,position,Ng,L),blend);
    return visibility;
}
vec3 shadowInspection(vec3 position,vec3 Ng,vec3 L){
    if(u_ShadowRange.z<.5)return vec3(1);
    float depth=dot(position-u_ShadowEye.xyz,u_ShadowForward.xyz);
    int cascade=depth>u_ShadowSplits.z?3:depth>u_ShadowSplits.y?2:depth>u_ShadowSplits.x?1:0;
    float begin=cascade==0?u_ShadowRange.x:u_ShadowSplits[cascade-1],end=u_ShadowSplits[cascade];
    float blend=smoothstep(end-(end-begin)*u_ShadowParameters.w,end,depth);
    float scale=u_ShadowTexelDepth[cascade].x;
    int mode=int(u_ShadowRange.w);
    if(mode==1)return vec3(directionalVisibility(position,Ng,L));
    if(mode==2){vec3 colors[4]=vec3[](vec3(1,.15,.1),vec3(.1,1,.15),vec3(.1,.2,1),vec3(1,.8,.1));return mix(colors[cascade],vec3(1),blend*.6);}
    if(mode>=3&&mode<=6)return vec3(cascadeVisibility(mode-3,position,Ng,L));
    if(mode==7||mode==10)return vec3(cascadeVisibility(cascade,position,Ng,L),cascade==3?1:cascadeVisibility(cascade+1,position,Ng,L),blend);
    if(mode==8)return vec3(u_ShadowTexelDepth[cascade].x,cascade==3?u_ShadowTexelDepth[cascade].x:u_ShadowTexelDepth[cascade+1].x,depth);
    float cosine=dot(Ng,L);return vec3(u_ShadowParameters.y*scale*sqrt(max(1-cosine*cosine,0)),u_ShadowParameters.z*scale,depth);
}
float spotVisibility(int slot, vec3 lightRelativePosition, vec3 Ng, vec3 L, vec3 forward, float farDepth) {
    mat4 matrix = u_SpotVP[slot];
    vec4 tile = u_SpotTiles[slot];
    int resolution = int(tile.y);
    vec4 clip = matrix * vec4(lightRelativePosition, 1);
    if (clip.w <= tile.z || clip.w >= farDepth) return 1;

    // World-space texel size grows linearly with axial distance. Offset towards
    // the light-facing side of the actual receiver plane.
    float texel = 2 * clip.w * tile.w / tile.y;
    float coneCosine = dot(-L, forward);
    float cosine = dot(Ng, L);
    vec3 normal = cosine < 0 ? -Ng : Ng;
    vec3 offset = normal * (.2 * texel * coneCosine * sqrt(max(1 - cosine * cosine, 0)));
    clip += matrix * vec4(offset, 0);
    if (clip.w <= tile.z) return 1;
    vec2 uv = clip.xy / clip.w * .5 + .5;
    if (any(lessThan(uv, vec2(0))) || any(greaterThan(uv, vec2(1)))) return 1;

    vec3 right = vec3(matrix[0][0], matrix[1][0], matrix[2][0]) * tile.w;
    vec3 up = vec3(matrix[0][1], matrix[1][1], matrix[2][1]) * tile.w;
    vec2 coordinate = uv * tile.y - .5;
    ivec2 centre = ivec2(floor(coordinate));
    vec2 fraction = fract(coordinate);
    vec2 planeSlope = vec2(dot(normal, right), dot(normal, up));
    float centreDot = dot(normal, forward) + tile.w * dot(planeSlope, 2 * uv - 1);
    float grazingLimit = -.05 / max(coneCosine, .01);
    float rayStep = 2 * tile.w / tile.y;
    float slopeLimit = 8 * texel;
    float depthScale = farDepth / (farDepth - tile.z);
    float visibility = 0;
    // Each of 16 taps intersects a perspective ray with the geometric plane.
    // Bound the correction near grazing incidence and contain reads in this tile.
    ivec2 origin=ivec2(int(tile.x),0);
#ifndef HZ_METAL
    origin+=ivec2(u_DirectionalSpotOrigins.zw);
#endif
    for (int y = -1; y <= 2; ++y) for (int x = -1; x <= 2; ++x) {
        ivec2 tap = clamp(centre + ivec2(x, y), ivec2(0), ivec2(resolution - 1));
        float rayDelta = dot(planeSlope, vec2(tap) - coordinate) * rayStep;
        float correction = -clip.w * rayDelta / min(centreDot + rayDelta, grazingLimit);
        float receiverDepth = max(tile.z, clip.w + clamp(correction, -slopeLimit, slopeLimit) - .05 * texel);
        float receiver = depthScale * (1 - tile.z / receiverDepth);
        vec2 weight = vec2(x == -1 ? 1 - fraction.x : x == 2 ? fraction.x : 1,
                           y == -1 ? 1 - fraction.y : y == 2 ? fraction.y : 1) / 3;
        visibility += (receiver <= texelFetch(u_SpotShadowAtlas, origin + tap, 0).r ? 1 : 0)
                      * weight.x * weight.y;
    }
    return mix(1, visibility, smoothstep(tile.z, 2 * tile.z, clip.w));
}
float pointFaceVisibility(int axis, vec3 p, vec3 normal, float cosine, float distanceToLight, float farDepth) {
    vec4 map = u_PointShadowParameters;
    int side = int(map.y);
    float signAxis = p[axis] < 0 ? -1 : 1;
    int face = 2 * axis + (signAxis < 0 ? 1 : 0);
    // Same RH look directions as FitPointShadows, with +Z up on the Y faces.
    vec3 forward = vec3(0);
    forward[axis] = signAxis;
    vec3 up = axis == 1 ? vec3(0, 0, 1) : vec3(0, 1, 0);
    vec3 right = cross(forward, up);
    float axial = abs(p[axis]);
    float stepSize = 2 / (map.y * map.w);
    float texel = axial * stepSize;
    float axisCosine = axial / distanceToLight;
    p += normal * (.2 * texel * axisCosine * sqrt(max(1 - cosine * cosine, 0)));
    axial = dot(p, forward);
    if (axial <= map.z) return 1;

    vec2 ray = vec2(dot(p, right), dot(p, up)) / axial;
    vec2 coordinate = (ray * map.w * .5 + .5) * map.y - .5;
    ivec2 base = ivec2(floor(coordinate));
    vec2 fraction = fract(coordinate);
    vec2 planeSlope = vec2(dot(normal, right), dot(normal, up));
    float planeDot = dot(normal, forward) + dot(planeSlope, ray);
    // Reciprocal axial depth on a plane is affine in the perspective ray.
    // Limit its slope only when the geometric plane is nearly edge-on.
    float inversePlaneDot = 1 / min(planeDot, -.01 / axisCosine);
    float biasedNearRatio = map.z / max(map.z, axial - .05 * texel);
    float depthScale = farDepth / (farDepth - map.z);
    ivec2 origin = ivec2(face % 3, face / 3) * side;
#ifndef HZ_METAL
    origin+=ivec2(u_PointOriginCosineMip.xy);
#endif
    float visibility = 0;
    for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) {
        ivec2 tap = clamp(base + ivec2(x, y), ivec2(0), ivec2(side - 1));
        float rayDelta = dot(planeSlope, vec2(tap) - coordinate) * stepSize;
        float inverseDepthRatio = biasedNearRatio * (1 + rayDelta * inversePlaneDot);
        float receiver = clamp(depthScale * (1 - inverseDepthRatio), 0, 1);
        vec2 weight = mix(1 - fraction, fraction, vec2(x, y));
        visibility += (receiver <= texelFetch(u_PointShadowAtlas, origin + tap, 0).r ? 1 : 0) * weight.x * weight.y;
    }
    return visibility;
}
float pointVisibility(vec3 p, vec3 Ng, vec3 L, float distanceSquared, float farDepth) {
    float distanceToLight = sqrt(distanceSquared);
    float nearDepth = u_PointShadowParameters.z;
    if (distanceToLight <= 2 * nearDepth) return 1;

    vec3 magnitude = abs(p);
    int dominant = magnitude.x >= magnitude.y && magnitude.x >= magnitude.z ? 0 :
        magnitude.y >= magnitude.z ? 1 : 2;
    float cosine = dot(Ng, L);
    vec3 normal = cosine < 0 ? -Ng : Ng;
    float visibility = pointFaceVisibility(dominant, p, normal, cosine, distanceToLight, farDepth);
    // The same normalized weights apply from either side of a face tie.
    // At a corner all three axes can contribute. Most pixels only read four taps.
    float seamStart = 1 - 4 / u_PointShadowParameters.y;
    vec3 weights = smoothstep(vec3(seamStart), vec3(1), magnitude / magnitude[dominant]);
    weights[dominant] = 0;
    for (int axis = 0; axis < 3; ++axis) {
        if (weights[axis] > 0)
            visibility += weights[axis] * pointFaceVisibility(axis, p, normal, cosine, distanceToLight, farDepth);
    }
    return mix(1, visibility / (1 + weights.x + weights.y + weights.z),
               smoothstep(2 * nearDepth, 4 * nearDepth, distanceToLight));
}
vec2 encodeReflectionNormal(vec3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    return n.z >= 0 ? n.xy : (1 - abs(n.yx)) * mix(vec2(-1), vec2(1), greaterThanEqual(n.xy, vec2(0)));
}
mat3 derivativeFrame(mat3 fallbackFrame,vec3 positionDx,vec3 positionDy,vec2 uvDx,vec2 uvDy){
    float determinant=uvDx.x*uvDy.y-uvDx.y*uvDy.x;
    vec3 normal=fallbackFrame[2];
    vec3 axisU=(positionDx*uvDy.y-positionDy*uvDx.y)*sign(determinant);
    vec3 axisV=(positionDy*uvDx.x-positionDx*uvDy.x)*sign(determinant);
    axisU-=normal*dot(axisU,normal);
    if(dot(axisU,axisU)<=1e-24 || dot(axisV,axisV)<=1e-24) return fallbackFrame;
    vec3 tangent=normalize(axisU), bitangent=cross(normal,tangent);
    return mat3(tangent,dot(bitangent,axisV)<0?-bitangent:bitangent,normal);
}
#ifdef HZ_METAL
// Constant material-role indices in a native Tier 2 descriptor buffer.
layout(set=1,binding=0) uniform sampler2D u_MaterialMaps[17];
#endif
#ifdef HZ_METAL
#define HZ_SAMPLE_BASE texture(u_MaterialMaps[0],materialUV(0))
#elif defined(HZ_BASE_BINDING)
layout(binding=HZ_BASE_BINDING) uniform sampler2D u_Base;
#define HZ_SAMPLE_BASE texture(u_Base,materialUV(0))
#else
#define HZ_SAMPLE_BASE vec4(1)
#endif
#ifdef HZ_METAL
#define HZ_SAMPLE_METAL_ROUGH materialSample(u_MaterialMaps[1],1,uvDx,uvDy)
#elif defined(HZ_METAL_ROUGH_BINDING)
layout(binding=HZ_METAL_ROUGH_BINDING) uniform sampler2D u_MetalRough;
#define HZ_SAMPLE_METAL_ROUGH materialSample(u_MetalRough,1,uvDx,uvDy)
#else
#define HZ_SAMPLE_METAL_ROUGH vec4(1)
#endif
#ifdef HZ_METAL
#define HZ_SAMPLE_NORMAL materialSample(u_MaterialMaps[2],2,uvDx,uvDy)
#elif defined(HZ_NORMAL_BINDING)
layout(binding=HZ_NORMAL_BINDING) uniform sampler2D u_Normal;
#define HZ_SAMPLE_NORMAL materialSample(u_Normal,2,uvDx,uvDy)
#else
#define HZ_SAMPLE_NORMAL vec4(1)
#endif
#ifdef HZ_METAL
#define HZ_SAMPLE_OCCLUSION materialSample(u_MaterialMaps[3],3,uvDx,uvDy)
#elif defined(HZ_OCCLUSION_BINDING)
layout(binding=HZ_OCCLUSION_BINDING) uniform sampler2D u_Occlusion;
#define HZ_SAMPLE_OCCLUSION materialSample(u_Occlusion,3,uvDx,uvDy)
#else
#define HZ_SAMPLE_OCCLUSION vec4(1)
#endif
#ifdef HZ_METAL
#define HZ_SAMPLE_EMISSIVE materialSample(u_MaterialMaps[4],4,uvDx,uvDy)
#elif defined(HZ_EMISSIVE_BINDING)
layout(binding=HZ_EMISSIVE_BINDING) uniform sampler2D u_Emissive;
#define HZ_SAMPLE_EMISSIVE materialSample(u_Emissive,4,uvDx,uvDy)
#else
#define HZ_SAMPLE_EMISSIVE vec4(1)
#endif
#ifdef HZ_METAL
#define HZ_SAMPLE_SPECULAR_WEIGHT materialSample(u_MaterialMaps[5],5,uvDx,uvDy)
#elif defined(HZ_SPECULAR_WEIGHT_BINDING)
layout(binding=HZ_SPECULAR_WEIGHT_BINDING) uniform sampler2D u_SpecularWeightMap;
#define HZ_SAMPLE_SPECULAR_WEIGHT materialSample(u_SpecularWeightMap,5,uvDx,uvDy)
#else
#define HZ_SAMPLE_SPECULAR_WEIGHT vec4(1)
#endif
#ifdef HZ_METAL
#define HZ_SAMPLE_SPECULAR_COLOR materialSample(u_MaterialMaps[6],6,uvDx,uvDy)
#elif defined(HZ_SPECULAR_COLOR_BINDING)
layout(binding=HZ_SPECULAR_COLOR_BINDING) uniform sampler2D u_SpecularColorMap;
#define HZ_SAMPLE_SPECULAR_COLOR materialSample(u_SpecularColorMap,6,uvDx,uvDy)
#else
#define HZ_SAMPLE_SPECULAR_COLOR vec4(1)
#endif
#ifdef HZ_METAL
#define HZ_SAMPLE_CLEARCOAT_WEIGHT coatSample(u_MaterialMaps[7],coatWeightSlot,uvDx,uvDy)
#elif defined(HZ_CLEARCOAT_WEIGHT_BINDING)
layout(binding=HZ_CLEARCOAT_WEIGHT_BINDING) uniform sampler2D u_ClearcoatWeightMap;
#define HZ_SAMPLE_CLEARCOAT_WEIGHT coatSample(u_ClearcoatWeightMap,coatWeightSlot,uvDx,uvDy)
#else
#define HZ_SAMPLE_CLEARCOAT_WEIGHT vec4(1)
#endif
#ifdef HZ_METAL
#define HZ_SAMPLE_CLEARCOAT_ROUGHNESS coatSample(u_MaterialMaps[8],coatRoughnessSlot,uvDx,uvDy)
#elif defined(HZ_CLEARCOAT_ROUGHNESS_BINDING)
layout(binding=HZ_CLEARCOAT_ROUGHNESS_BINDING) uniform sampler2D u_ClearcoatRoughnessMap;
#define HZ_SAMPLE_CLEARCOAT_ROUGHNESS coatSample(u_ClearcoatRoughnessMap,coatRoughnessSlot,uvDx,uvDy)
#else
#define HZ_SAMPLE_CLEARCOAT_ROUGHNESS vec4(1)
#endif
#ifdef HZ_METAL
#define HZ_SAMPLE_CLEARCOAT_NORMAL coatSample(u_MaterialMaps[9],coatNormalSlot,uvDx,uvDy)
#elif defined(HZ_CLEARCOAT_NORMAL_BINDING)
layout(binding=HZ_CLEARCOAT_NORMAL_BINDING) uniform sampler2D u_ClearcoatNormalMap;
#define HZ_SAMPLE_CLEARCOAT_NORMAL coatSample(u_ClearcoatNormalMap,coatNormalSlot,uvDx,uvDy)
#else
#define HZ_SAMPLE_CLEARCOAT_NORMAL vec4(1)
#endif
#ifdef HZ_METAL
#define HZ_SAMPLE_ANISOTROPY materialSample(u_MaterialMaps[10],anisotropySlot,uvDx,uvDy)
#elif defined(HZ_ANISOTROPY_BINDING)
layout(binding=HZ_ANISOTROPY_BINDING) uniform sampler2D u_AnisotropyMap;
#define HZ_SAMPLE_ANISOTROPY materialSample(u_AnisotropyMap,anisotropySlot,uvDx,uvDy)
#else
#define HZ_SAMPLE_ANISOTROPY vec4(1)
#endif
#ifdef HZ_METAL
#define HZ_SAMPLE_DIFFUSE_WEIGHT materialSample(u_MaterialMaps[11],11,uvDx,uvDy).a
#elif defined(HZ_DIFFUSE_TRANSMISSION_WEIGHT_BINDING)
layout(binding=HZ_DIFFUSE_TRANSMISSION_WEIGHT_BINDING) uniform sampler2D u_DiffuseTransmissionWeightMap;
#define HZ_SAMPLE_DIFFUSE_WEIGHT materialSample(u_DiffuseTransmissionWeightMap,11,uvDx,uvDy).a
#else
#define HZ_SAMPLE_DIFFUSE_WEIGHT 1
#endif
#ifdef HZ_METAL
#define HZ_SAMPLE_DIFFUSE_COLOR materialSample(u_MaterialMaps[12],12,uvDx,uvDy).rgb
#elif defined(HZ_DIFFUSE_TRANSMISSION_COLOR_BINDING)
layout(binding=HZ_DIFFUSE_TRANSMISSION_COLOR_BINDING) uniform sampler2D u_DiffuseTransmissionColorMap;
#define HZ_SAMPLE_DIFFUSE_COLOR materialSample(u_DiffuseTransmissionColorMap,12,uvDx,uvDy).rgb
#else
#define HZ_SAMPLE_DIFFUSE_COLOR vec3(1)
#endif

#ifdef HZ_METAL
#define HZ_SAMPLE_SHEEN_COLOR materialSample(u_MaterialMaps[13],13,uvDx,uvDy).rgb
#define HZ_SAMPLE_SHEEN_ROUGHNESS materialSample(u_MaterialMaps[14],14,uvDx,uvDy).a
#else
#ifdef HZ_SHEEN_COLOR_BINDING
layout(binding=HZ_SHEEN_COLOR_BINDING) uniform sampler2D u_SheenColorMap;
#define HZ_SAMPLE_SHEEN_COLOR materialSample(u_SheenColorMap,13,uvDx,uvDy).rgb
#else
#define HZ_SAMPLE_SHEEN_COLOR vec3(1)
#endif
#ifdef HZ_SHEEN_ROUGHNESS_BINDING
layout(binding=HZ_SHEEN_ROUGHNESS_BINDING) uniform sampler2D u_SheenRoughnessMap;
#define HZ_SAMPLE_SHEEN_ROUGHNESS materialSample(u_SheenRoughnessMap,14,uvDx,uvDy).a
#else
#define HZ_SAMPLE_SHEEN_ROUGHNESS 1.0
#endif
#endif


#ifdef HZ_METAL
#define HZ_SAMPLE_FILM_WEIGHT materialSample(u_MaterialMaps[15],15,uvDx,uvDy).r
#define HZ_SAMPLE_FILM_THICKNESS materialSample(u_MaterialMaps[16],16,uvDx,uvDy).g
#else
#ifdef HZ_IRIDESCENCE_WEIGHT_BINDING
layout(binding=HZ_IRIDESCENCE_WEIGHT_BINDING) uniform sampler2D u_IridescenceWeightMap;
#define HZ_SAMPLE_FILM_WEIGHT materialSample(u_IridescenceWeightMap,15,uvDx,uvDy).r
#else
#define HZ_SAMPLE_FILM_WEIGHT 1.0
#endif
#ifdef HZ_IRIDESCENCE_THICKNESS_BINDING
layout(binding=HZ_IRIDESCENCE_THICKNESS_BINDING) uniform sampler2D u_IridescenceThicknessMap;
#define HZ_SAMPLE_FILM_THICKNESS materialSample(u_IridescenceThicknessMap,16,uvDx,uvDy).g
#else
#define HZ_SAMPLE_FILM_THICKNESS 1.0
#endif
#endif

void main(){
    int diagnostic=int(u_ToCamera.w);
    bool reflectionSurface=(diagnostic&32)!=0;
    bool directGGX=(diagnostic&64)!=0;
    bool optical=(diagnostic&128)!=0;
    const int coatWeightSlot=7, coatRoughnessSlot=8, coatNormalSlot=9;
    const int coatWeightMap=1<<coatWeightSlot, coatRoughnessMap=1<<coatRoughnessSlot, coatNormalMap=1<<coatNormalSlot;
    const int anisotropySlot=10, anisotropyMap=1<<anisotropySlot;
#ifdef HZ_FORWARD_MAPS
    int maps=int(u_Options.z)&HZ_FORWARD_MAPS;
#else
    int maps=int(u_Options.z);
#endif
    bool hasCoat=hzClearcoat && u_Clearcoat.x>0 && !directGGX;
    vec3 reflectionWeight=vec3(0), reflectionFallback=vec3(0);
    vec3 opticalDiffuse=vec3(0);
    float opticalThroughput=0;
    // Evaluate geometric derivatives before a potentially nonuniform mask discard.
    vec3 positionDx=dFdx(v_Position),positionDy=dFdy(v_Position);
    vec3 geometricNormal=normalize(cross(positionDx,positionDy));
    // Capture gradients before alpha discard. Offset leaves the footprint intact.
    vec4 uvDx=vec4(0),uvDy=vec4(0);
    if((hzAnisotropy && u_Anisotropy.x>0) || u_Dielectric.y>.5 || (hasCoat && (maps&(coatWeightMap|coatRoughnessMap|coatNormalMap))!=0)){
        uvDx=dFdx(v_UV);uvDy=dFdy(v_UV);
    }
    vec2 normalDx=vec2(0),normalDy=vec2(0);
    if((maps&4)!=0){vec2 normalUV=materialUV(2);normalDx=dFdx(normalUV);normalDy=dFdy(normalUV);}
    if (hzCoverageKill && u_Light.w > .5 && v_Position.y <= u_Incident.w) discard;
    vec4 base=u_BaseFactor*v_Color*HZ_SAMPLE_BASE;
    vec2 direction = vec2(1,0);
    float strength = hzAnisotropy ? u_Anisotropy.x : 0;
    if (strength>0 && (maps&anisotropyMap)!=0)
    {
        vec3 sampleAnisotropy = HZ_SAMPLE_ANISOTROPY.rgb;
        vec2 decoded = sampleAnisotropy.rg*2-1;
        if (dot(decoded,decoded)>1e-12)
            direction = normalize(decoded);
        strength *= sampleAnisotropy.b;
    }
    if(hzCoverageKill&&u_Options.y>.5&&base.a<u_EmissionCutoff.a)discard;
    bool blendCoverage=u_Options.y<-.5;
    if(blendCoverage&&base.a<=0)discard;
    if (hzCenterGuides && !reflectionSurface) {
        o_Entity=u_Identity.x;
        return;
    }
    vec3 result=base.rgb,directTerm=vec3(0),diffuseTerm=vec3(0),specularTerm=vec3(0);// Vertex stage normalizes every corner. Eight FP32 epsilons on that
    // unit scale bound cancellation at the precision of interpolation.
    const float basisTolerance = 8.0 * 1.1920928955078125e-7;
    vec3 normalInput = v_Normal;
    if (dot(normalInput,normalInput) <= basisTolerance*basisTolerance)
        normalInput = u_Options.w>.5 && !gl_FrontFacing ? -geometricNormal : geometricNormal;
    vec3 N=normalize(normalInput);
    vec3 baseNormal=N;
    vec3 prefilteredProbe=vec3(0),brdfProbe=vec3(0),surfaceProbe=vec3(0),localProbe=vec3(0);
    vec3 view=u_Eye.w>.5?u_ToCamera.xyz:u_Eye.xyz-v_Position;vec3 V=dot(view,view)>1e-12?normalize(view):N;
    vec3 horizonProbe=vec3(dot(N,V),dot(geometricNormal,V),dot(N,V));
    vec3 projected=v_Tangent.xyz-N*dot(v_Tangent.xyz,N);
    float length2=dot(projected,projected);
    bool collapsed=length2<=basisTolerance*basisTolerance || abs(v_Tangent.w)<=basisTolerance;
    vec3 T=projected*(collapsed ? 0.0 : inversesqrt(length2));
    mat3 tangentFrame=mat3(T,cross(N,T)*v_Tangent.w,N);
    mat3 baseFrame=tangentFrame;
    if((maps&4)!=0 && (u_Dielectric.z>.5 || collapsed))
        baseFrame=derivativeFrame(tangentFrame,positionDx,positionDy,normalDx,normalDy);
    float metal=clamp(u_Surface.x*HZ_SAMPLE_METAL_ROUGH.b,0,1),rough=clamp(u_Surface.y*HZ_SAMPLE_METAL_ROUGH.g,0,1);
    if(u_Options.x<.5){
        if((maps&4)!=0){vec3 sampleN=HZ_SAMPLE_NORMAL.xyz*2-1;sampleN.xy*=u_Surface.z;if(dot(sampleN,sampleN)>1e-12 && any(notEqual(baseFrame[0],vec3(0))))N=normalize(baseFrame*normalize(sampleN));}
        if(u_Options.w>.5&&!gl_FrontFacing)N=-N;
        horizonProbe=vec3(dot(N,V),dot(geometricNormal,V),dot(N,V));
        // Keep the authored incident-light hemisphere. A visible triangle can
        // have a back-facing interpolated normal at its edge; resolve its view
        // frame before evaluating either the direct or the indirect BRDF.
        vec3 surfaceNormal=baseNormal;
        if(u_Options.w>.5&&!gl_FrontFacing)surfaceNormal=-surfaceNormal;
        vec3 directFrame=resolveShadingNormal(surfaceNormal,geometricNormal,V);
        vec3 directNormal=(maps&4)!=0?resolveShadingNormal(N,directFrame,V):directFrame;
        N=(maps&4)!=0?resolveShadingNormal(N,geometricNormal,V):directFrame;
        horizonProbe.z=dot(N,V);
        float r=max(rough,.045);
        const int useSpecularWeight=1<<5, useSpecularColor=1<<6;
        bool customSpecular=u_Dielectric.w>.5||(maps&(useSpecularWeight|useSpecularColor))!=0;
        vec3 dielectricF0=vec3(u_Dielectric.x);
        float dielectricF90=1;
        if(customSpecular){
            vec4 factors=u_SpecularFactors;
            if((maps&useSpecularWeight)!=0)
                factors.a*=HZ_SAMPLE_SPECULAR_WEIGHT.a;
            if((maps&useSpecularColor)!=0)
                factors.rgb*=HZ_SAMPLE_SPECULAR_COLOR.rgb;
            dielectricF0=min(dielectricF0*factors.rgb,vec3(1))*factors.a;
            dielectricF90=factors.a;
        }
        float f90=customSpecular?mix(dielectricF90,1,metal):1;
        vec3 f0=mix(dielectricF0,base.rgb,metal);
        ThinFilm film=ThinFilm(0,1.3,0,dielectricF0,base.rgb);
        if(hzIridescence && !directGGX)
        {
            film.weight=u_Iridescence.x;
            if((maps&(1<<15))!=0) film.weight*=HZ_SAMPLE_FILM_WEIGHT;
            film.ior=u_Iridescence.y;
            film.thickness=(maps&(1<<16))!=0?mix(u_Iridescence.z,u_Iridescence.w,HZ_SAMPLE_FILM_THICKNESS):
                                             u_Iridescence.w;
            if(film.thickness<=0 || film.ior<=1) film.weight=0;
        }
        bool hasFilm=hzIridescence && film.weight>0;
        float coatedF90=hasFilm?mix(f90,1,film.weight):f90;
        const AnisotropicLobe inactiveLobe = AnisotropicLobe(vec3(0),vec3(0),vec2(1),0);
        AnisotropicLobe directLobe = inactiveLobe, indirectLobe = inactiveLobe;
        mat3 axisFrame=tangentFrame;
        if (hzAnisotropy && strength>0 && collapsed) {
            vec2 axisDx=u_Anisotropy.w>.5 ? uvDx.zw : uvDx.xy;
            vec2 axisDy=u_Anisotropy.w>.5 ? uvDy.zw : uvDy.xy;
            axisFrame=derivativeFrame(tangentFrame,positionDx,positionDy,axisDx,axisDy);
        }
        if (strength>0 && any(notEqual(axisFrame[0],vec3(0))))
        {
            vec2 rotation = u_Anisotropy.yz;
            direction = mat2(rotation.x,rotation.y,-rotation.y,rotation.x)*direction;
            vec3 axis = axisFrame*vec3(direction,0);
            vec3 axis90 = axisFrame*vec3(-direction.y,direction.x,0);
            directLobe = anisotropicFrame(directNormal,axis,axis90,r,strength);
            indirectLobe = anisotropicFrame(N,axis,axis90,r,strength);
        }
        vec3 normalF0=hasFilm?filmFresnel(film,f0,f90,metal,1):f0;
        SurfaceEnergy directEnergy=surfaceEnergy(normalF0,coatedF90,customSpecular||hasFilm,
            baseEnergyTable(V,clamp(dot(directNormal,V),0,1),r,directLobe));
        ClearcoatLighting directCoat, indirectCoat;
        vec3 sheenColor=vec3(0);
        float sheenRoughness=.045;
        bool hasSheen=false;
        if(hzSheen && !directGGX)
        {
            sheenColor=u_Sheen.rgb;
            sheenRoughness=u_Sheen.w;
            if((maps&(1<<13))!=0) sheenColor*=HZ_SAMPLE_SHEEN_COLOR;
            if((maps&(1<<14))!=0) sheenRoughness*=HZ_SAMPLE_SHEEN_ROUGHNESS;
            sheenRoughness=max(.045,sheenRoughness);
            hasSheen=sheenStrength(sheenColor)>0;
        }
        float diffuseTransmission=0;
        vec3 transmittedColor=vec3(1);
        if(hzDiffuseTransmission)
        {
            diffuseTransmission=u_DiffuseTransmission.a;
            transmittedColor=u_DiffuseTransmission.rgb;
            if((maps&(1<<11))!=0)
                diffuseTransmission*=HZ_SAMPLE_DIFFUSE_WEIGHT;
            if((maps&(1<<12))!=0)
                transmittedColor*=HZ_SAMPLE_DIFFUSE_COLOR;
        }
        float emissionTransmission=1;
        float coatWeight=u_Clearcoat.x;
        if (hasCoat && (maps&coatWeightMap)!=0)
            coatWeight*=HZ_SAMPLE_CLEARCOAT_WEIGHT.r;
        hasCoat=hasCoat && coatWeight>0;
        if (hasCoat)
        {
            float coatRoughness=u_Clearcoat.y;
            if ((maps&coatRoughnessMap)!=0)
                coatRoughness*=HZ_SAMPLE_CLEARCOAT_ROUGHNESS.g;
            vec3 mappedCoatNormal=surfaceNormal;
            if ((maps&coatNormalMap)!=0)
            {
                mat3 coatFrame=tangentFrame;
                if (u_Clearcoat.w>.5 || collapsed)
                    coatFrame=derivativeFrame(tangentFrame,positionDx,positionDy,
                        materialGradient(coatNormalSlot,uvDx),materialGradient(coatNormalSlot,uvDy));
                vec3 sampleN=HZ_SAMPLE_CLEARCOAT_NORMAL.xyz*2-1;
                float scale=u_Clearcoat.z;
                float largest=max(max(abs(sampleN.x),abs(sampleN.y))*abs(scale),abs(sampleN.z));
                if (largest>0 && any(notEqual(coatFrame[0],vec3(0))))
                {
                    sampleN.xy=(sampleN.xy*scale)/largest;
                    sampleN.z/=largest;
                    mappedCoatNormal=normalize(coatFrame*sampleN);
                    if (u_Options.w>.5&&!gl_FrontFacing) mappedCoatNormal=-mappedCoatNormal;
                }
            }
            vec3 directCoatNormal=(maps&coatNormalMap)!=0?
                resolveShadingNormal(mappedCoatNormal,directFrame,V):directFrame;
            directCoat=prepareClearcoat(directCoatNormal,V,coatWeight,coatRoughness);
            vec3 coatNormal=resolveShadingNormal(mappedCoatNormal,geometricNormal,V);
            indirectCoat=all(equal(coatNormal,directCoatNormal))?directCoat:prepareClearcoat(coatNormal,V,coatWeight,coatRoughness);
            emissionTransmission=indirectCoat.viewTransmission;
        }
        vec3 L=normalize(u_Light.xyz);
        if(dot(directFrame,V)>0&&dot(surfaceNormal,L)>0)
        {
            vec3 lightRadiance=u_Incident.rgb*directionalVisibility(v_Position,geometricNormal,L);
            vec3 diffuse;
            float visibility=surfaceVisibility(surfaceNormal,directNormal,L);
            directTerm=direct(base.rgb,metal,rough,f0,f90,directNormal,V,L,directEnergy,directLobe,film,directGGX,diffuseTransmission,diffuse);
            if(hasSheen)
                directTerm=layerSheenDirect(directTerm,diffuse,sheenColor,sheenRoughness,directNormal,V,L);
            directTerm*=lightRadiance*visibility;
            float layerTransmission=1;
            if(hasCoat)
                directTerm=integrateCoatDirect(directTerm,lightRadiance,directCoat,V,L,layerTransmission);
            if(optical)
                opticalDiffuse=diffuse*lightRadiance*visibility*layerTransmission;
        }
        else if(hzDiffuseTransmission && !directGGX && diffuseTransmission>0 &&
                dot(directFrame,V)>0 && dot(surfaceNormal,L)<0)
        {
            float visibility=surfaceVisibility(-surfaceNormal,-directNormal,L);
            vec3 radiance=u_Incident.rgb*directionalVisibility(v_Position,-geometricNormal,L);
            if(hasCoat) visibility*=directCoat.viewTransmission;
            if(hasSheen) visibility*=sheenBaseTransmission(sheenColor,directNormal,V,sheenRoughness);
            directTerm=backDiffuse(transmittedColor,diffuseTransmission,metal,r,directNormal,L,directEnergy,directLobe)*
                radiance*visibility;
            if(optical) opticalDiffuse=directTerm;
        }
        vec3 directionalTerm=directTerm;
        int localCount=int(u_LocalMeta.x),listCount=localCount;
#ifdef HZ_METAL
        ivec2 tile=ivec2(gl_FragCoord.xy)/int(u_LocalMeta.w);
        // LocalLightCull stores membership in submission order. Consume only set
        // bits, skipping empty 32-light words. Full tiles already have that order.
        tile.x*=3;
        bool useTiles=(localCount>8||u_LocalMeta.z<0)&&u_LocalMeta.z<.5;
        uvec4 header=useTiles?texelFetch(u_LightTiles,tile,0):uvec4(0);
        uint tileCount=header.x;
        if(useTiles)listCount=int(tileCount);
        uint occupied=header.y, bits=0u;
        int word=0;
#endif
        if(dot(directFrame,V)>0)for(int entry=0;entry<listCount;++entry){
            int index=entry;
#ifdef HZ_METAL
            if(listCount<localCount){
                if(bits==0u){
                    word=findLSB(occupied);
                    occupied&=occupied-1u;
                    int slot=word+2;
                    uvec4 packed=slot<4?header:texelFetch(u_LightTiles,tile+ivec2(slot/4,0),0);
                    bits=packed[slot%4];
                }
                index=word*32+findLSB(bits);
                bits&=bits-1u;
            }
#endif
            vec4 positionRange=u_LocalLights[index*3],incidentInner=u_LocalLights[index*3+1],directionOuter=u_LocalLights[index*3+2];
            vec3 delta=positionRange.xyz-v_Position;
            float distanceSquared=dot(delta,delta),rangeSquared=positionRange.w*positionRange.w;
            if(distanceSquared>=rangeSquared || distanceSquared==0)continue;
            vec3 localL=delta*inversesqrt(distanceSquared);
            bool rear=dot(surfaceNormal,localL)<=0;
            if(rear && (!hzDiffuseTransmission || directGGX || diffuseTransmission<=0))continue;
            vec3 lightFacingNormal=rear?-geometricNormal:geometricNormal;
            // Smooth finite range and smooth finite source core (one centimetre).
            // No max-distance brightness step; the undefined direction at exact coincidence
            // is assigned zero, with a continuous zero-energy limit inside the source core.
            float window=max(1-pow(distanceSquared/rangeSquared,2),0);
            float core=distanceSquared/(distanceSquared+1e-4);
            float attenuation=window*window*core*core/(distanceSquared+1e-4);
            if(directionOuter.w>=0){
                float cone=clamp((dot(-localL,directionOuter.xyz)-directionOuter.w)/(incidentInner.w-directionOuter.w),0,1);
                attenuation*=cone*cone*(3-2*cone);
            }
            if(attenuation<=0)continue;
            if (u_SpotLightIndices.x != 0 && directionOuter.w >= 0) {
                int light = index + 1;
                for (int slot = 0; slot < 4; ++slot) {
                    if (u_SpotLightIndices[slot] == light) {
                        attenuation *= spotVisibility(slot, -delta, lightFacingNormal, localL, directionOuter.xyz, positionRange.w);
                        break;
                    }
                }
            }
            if (index + 1 == int(u_PointShadowParameters.x))
                attenuation *= pointVisibility(-delta, lightFacingNormal, localL, distanceSquared, positionRange.w);
            if(hzDiffuseTransmission && rear)
            {
                float visibility=surfaceVisibility(-surfaceNormal,-directNormal,localL);
                if(hasCoat) visibility*=directCoat.viewTransmission;
                if(hasSheen) visibility*=sheenBaseTransmission(sheenColor,directNormal,V,sheenRoughness);
                vec3 back=backDiffuse(transmittedColor,diffuseTransmission,metal,r,directNormal,localL,directEnergy,directLobe)*
                    incidentInner.rgb*attenuation*visibility;
                directTerm+=back;
                if(optical) opticalDiffuse+=back;
                continue;
            }
            vec3 diffuse;
            float visibility=surfaceVisibility(surfaceNormal,directNormal,localL);
            vec3 contribution=direct(base.rgb,metal,rough,f0,f90,directNormal,V,localL,directEnergy,directLobe,film,directGGX,diffuseTransmission,diffuse);
            if(hasSheen)
                contribution=layerSheenDirect(contribution,diffuse,sheenColor,sheenRoughness,directNormal,V,localL);
            contribution*=incidentInner.rgb*attenuation*visibility;
            float layerTransmission=1;
            if(hasCoat)
                contribution=integrateCoatDirect(contribution,incidentInner.rgb*attenuation,directCoat,V,localL,layerTransmission);
            if(optical)
                opticalDiffuse+=diffuse*incidentInner.rgb*attenuation*visibility*layerTransmission;
            directTerm+=contribution;
        }
        localProbe=directTerm-directionalTerm;
#ifdef HZ_METAL
        if(u_LocalMeta.y==2)localProbe=vec3(float(useTiles?tileCount:uint(localCount))/64,0.1,0);
        if(u_LocalMeta.y==3)localProbe=useTiles&&tileCount>64u?vec3(1,0,1):vec3(0);
#endif
        // Keep implicit material texture gradients in the same quad execution domain
        // for center guides and color, including across the SSR roughness cutoff.
        if(u_EnvOptions.x>.5 || u_EnvOptions.w>0 || reflectionSurface){
            float nv=clamp(dot(N,V),0,1);
            vec3 indirectF0=hasFilm?filmEquivalentF0(film,f0,f90,coatedF90,metal,nv):f0;
            SurfaceEnergy energy=surfaceEnergy(indirectF0,coatedF90,customSpecular||hasFilm,baseEnergyTable(V,nv,r,indirectLobe));
            if(dot(geometricNormal,V)>0){
                float ao=mix(1,HZ_SAMPLE_OCCLUSION.r,u_Surface.w);
                bool globalEnabled=u_EnvOptions.x>.5;
                float globalGain=globalEnabled?u_EnvRotationGain.z:0;
                vec3 worldReflection=reflect(-V,N);
                vec3 wideA=vec3(0), wideB=vec3(0);
                if (strength>0 && indirectLobe.alpha.x>indirectLobe.alpha.y)
                {
                    vec2 alpha=indirectLobe.alpha;
                    vec3 offset=.65*sqrt(alpha.x*alpha.x-alpha.y*alpha.y)*indirectLobe.tangent;
                    wideA=reflect(-V,resolveShadingNormal(normalize(N+offset),geometricNormal,V));
                    wideB=reflect(-V,resolveShadingNormal(normalize(N-offset),geometricNormal,V));
                }
                vec4 localSpecular=vec4(0);
                if (u_EnvOptions.w > 0 && dot(N,V) > 0)
                {
                    localSpecular = sampleProbe(0, worldReflection, wideA, wideB, r);
                    if (u_EnvOptions.w > 1)
                        localSpecular += sampleProbe(4, worldReflection, wideA, wideB, r);
                }
                vec3 irradiance=globalEnabled?globalCosine(environmentDirection(N))/PI:vec3(0);
                diffuseTerm=irradiance*base.rgb*(1-metal)*energy.diffuseScale*energy.diffuseShape;
                if(hzDiffuseTransmission)
                    diffuseTerm*=1-diffuseTransmission;
                vec2 ab=energy.table.xy;
                vec3 singleReflectance=indirectF0*ab.x+coatedF90*ab.y;
                vec3 prefiltered=vec3(0);
                if (globalEnabled && localSpecular.w < 1)
                {
                    prefiltered=globalSpecularRadiance(worldReflection,r);
                    if (dot(wideA,wideA)>0)
                        prefiltered=.5*prefiltered+.25*(globalSpecularRadiance(wideA,r)+globalSpecularRadiance(wideB,r));
                }
                if (globalEnabled || localSpecular.w > 0)
                {
                    prefilteredProbe=prefiltered;brdfProbe=vec3(ab,nv);surfaceProbe=vec3(dot(N,V),rough,metal);
                }
                // Retain the BRDF domain check after resolving the shading normal
                // against visible geometry; it is not a raster visibility cutoff.
                vec3 multiple=irradiance*energy.multipleFresnel*energy.missingView;
                vec3 fiberIntegral=vec3(0);
                float fiberTransmission=1;
                if(hasSheen)
                {
                    fiberIntegral=sheenIntegral(nv,sheenRoughness);
                    fiberTransmission=1-sheenStrength(sheenColor)*fiberIntegral.x;
                    diffuseTerm*=fiberTransmission;
                    singleReflectance*=fiberTransmission;
                    multiple*=fiberTransmission;
                }
                if(hasCoat)
                {
                    float averageCoat=coatReflectance(indirectCoat.table.zw,indirectCoat.multipleFresnel);
                    float meanTransmission=1-indirectCoat.weight*averageCoat;
                    float baseTransmission=indirectCoat.viewTransmission*meanTransmission;
                    diffuseTerm*=baseTransmission;
                    multiple*=baseTransmission;
                    float fromMirror=clamp(dot(indirectCoat.normal,worldReflection),0,1);
                    float incomingCoat=coatReflectance(sampleBRDF(fromMirror,indirectCoat.roughness).rg,
                                                       indirectCoat.multipleFresnel);
                    singleReflectance*=indirectCoat.viewTransmission *
                        (1-indirectCoat.weight*mix(incomingCoat,averageCoat,r*r));
                }
                specularTerm=dot(N,V)>0?(prefiltered*singleReflectance+multiple)*ao*globalGain:vec3(0);
                if (localSpecular.w > 0)
                {
                    // Normalize overlapping local radiance and spend any remaining
                    // weight on global radiance. Diffuse and its multiple-scatter
                    // contribution still use the global environment.
                    prefilteredProbe = prefiltered * globalGain * max(1 - localSpecular.w, 0) +
                                       localSpecular.rgb / max(1, localSpecular.w);
                    specularTerm = (prefilteredProbe * singleReflectance + multiple * globalGain) * ao;
                }
                if(hasSheen && fiberIntegral.x>1e-5)
                {
                    // Represent the integrated fabric lobe by its first incident
                    // direction moment. Reuse the radiance pyramid for angular blur.
                    vec3 tangent=V-N*nv;
                    float tangentLength=length(tangent);
                    if(tangentLength>1e-4) tangent/=tangentLength;
                    vec3 moment=N*fiberIntegral.z+tangent*fiberIntegral.y;
                    float spread=clamp(1-length(moment)/fiberIntegral.x,0,1);
                    vec3 direction=dot(moment,moment)>1e-12?normalize(moment):N;
                    float lodRoughness=clamp(pow(spread,.25),.045,1);
                    vec4 localSheen=vec4(0);
                    if(u_EnvOptions.w>0)
                        localSheen=sampleProbe(0,direction,vec3(0),vec3(0),lodRoughness);
                    if(u_EnvOptions.w>1)
                        localSheen+=sampleProbe(4,direction,vec3(0),vec3(0),lodRoughness);
                    vec3 incoming=localSheen.rgb/max(1,localSheen.w);
                    if(globalEnabled && localSheen.w<1)
                        incoming+=globalSpecularRadiance(direction,lodRoughness)*globalGain*(1-localSheen.w);
                    float coatTransmission=1;
                    if(hasCoat)
                    {
                        float coatLightCosine=clamp(dot(indirectCoat.normal,direction),0,1);
                        float coatOnLight=coatReflectance(sampleBRDF(coatLightCosine,indirectCoat.roughness).rg,
                                                          indirectCoat.multipleFresnel);
                        coatTransmission=indirectCoat.viewTransmission*(1-indirectCoat.weight*coatOnLight);
                    }
                    specularTerm+=incoming*sheenColor*(fiberIntegral.x*ao*coatTransmission);
                }
                if(hasCoat)
                    specularTerm+=coatIndirect(indirectCoat,V,globalGain,ao);
                if (reflectionSurface && strength==0 && dot(N,V)>0 && r<.55)
                {
                    reflectionWeight = singleReflectance*ao;
                    reflectionFallback = reflectionWeight *
                        (localSpecular.w > 0 ? prefilteredProbe : prefiltered*globalGain);
                }
                float diffuseAO=ao;
    #ifdef HZ_METAL
                if(u_EnvOptions.y>0) diffuseAO=min(ao,mix(1,texelFetch(u_ScreenAO,ivec2(gl_FragCoord.xy),0).r,u_EnvOptions.y));
    #endif
                diffuseTerm*=diffuseAO*globalGain;
                if(hzDiffuseTransmission && diffuseTransmission>0)
                {
                    vec4 localBack=vec4(0);
                    if(u_EnvOptions.w>0)
                        localBack=sampleProbe(0,-N,vec3(0),vec3(0),1);
                    if(u_EnvOptions.w>1)
                        localBack+=sampleProbe(4,-N,vec3(0),vec3(0),1);
                    vec3 back=localBack.rgb/max(1,localBack.w);
                    if(globalEnabled)
                        back+=globalCosine(environmentDirection(-N))/PI*globalGain*max(1-localBack.w,0);
                    float coatTransmission=hasCoat?indirectCoat.viewTransmission:1;
                    diffuseTerm+=back*transmittedColor*(diffuseTransmission*(1-metal)*energy.diffuseScale*
                        energy.diffuseShape*ao*coatTransmission*fiberTransmission);
                }
            }
        }
        if(optical && dot(geometricNormal,V)>0)
        {
            // Use the same directional integral as the reflected GGX energy.
            float nv=clamp(dot(N,V),0,1);
            float dielectricGrazing=hasFilm?mix(dielectricF90,1,film.weight):dielectricF90;
            vec3 exitF0=hasFilm?filmEquivalentF0(film,dielectricF0,dielectricF90,dielectricGrazing,0,nv):dielectricF0;
            SurfaceEnergy dielectric=surfaceEnergy(exitF0,dielectricGrazing,customSpecular||hasFilm,
                baseEnergyTable(V,nv,r,indirectLobe));
            vec3 reflected=exitF0*dielectric.table.x+dielectricGrazing*dielectric.table.y+
                dielectric.multipleFresnel*dielectric.missingView;
            opticalThroughput=max(1-max(max(reflected.r,reflected.g),reflected.b),0)*(1-metal);
            if(hasSheen)
                opticalThroughput*=sheenBaseTransmission(sheenColor,N,V,sheenRoughness);
            if(hasCoat)
                opticalThroughput*=indirectCoat.viewTransmission*indirectCoat.viewTransmission;
        }
        vec3 emission=u_EmissionCutoff.rgb*HZ_SAMPLE_EMISSIVE.rgb;
        if(hasCoat)
            emission*=emissionTransmission;
        result=directTerm+diffuseTerm+specularTerm+emission;
    }
    if (hzCenterGuides) {
        o_Entity=u_Identity.x;
        o_ReflectionNormals=vec4(encodeReflectionNormal(N),encodeReflectionNormal(geometricNormal));
        o_ReflectionWeight=vec4(reflectionWeight,max(rough,.045));
        o_ReflectionFallback=vec4(reflectionFallback,0);
        return;
    }
    int inspect=diagnostic&15;bool linearInspection=(diagnostic&16)!=0;
    if(inspect==1)result=base.rgb;
    if(inspect==2)result=N*.5+.5;
    if(inspect==3)result=baseFrame[0]*.5+.5;
    if(inspect==4)result=vec3(metal,rough,mix(1,HZ_SAMPLE_OCCLUSION.r,u_Surface.w));
    if(inspect==5)result=clamp(result,0,1); // SDR inspection of pre-exposure radiance; numeric HDR remains FP32.
    if(inspect==6 || directGGX)result=linearInspection?directTerm:clamp(directTerm,0,1);
    if(inspect==7)result=linearInspection?diffuseTerm:clamp(diffuseTerm,0,1);
    if(inspect==8)result=linearInspection?specularTerm:clamp(specularTerm,0,1);
    if(inspect==9)result=prefilteredProbe;
    if(inspect==10)result=brdfProbe;
    if(inspect==11)result=surfaceProbe;
    if(inspect==12)result=v_Position;
    if(inspect==13)result=geometricNormal;
    if(inspect==14)result=baseNormal;
    if(inspect==15)result=horizonProbe;
#ifdef HZ_METAL
    if(u_EnvOptions.z>0) {
        vec4 aoDebug=texelFetch(u_ScreenAO,ivec2(gl_FragCoord.xy),0);
        result=u_EnvOptions.z==3?aoDebug.rgb:vec3(u_EnvOptions.z==4?aoDebug.r/(1+aoDebug.r):aoDebug.r);
    }
#endif
    if(u_LocalMeta.y>0)result=localProbe;
    if(u_ShadowRange.w>0)result=shadowInspection(v_Position,geometricNormal,normalize(u_Light.xyz));
    o_Color=vec4(result,blendCoverage?base.a:1);o_Entity=u_Identity.x;
    if(optical)
    {
        vec3 replaceable=opticalDiffuse+diffuseTerm;
        o_Color=vec4(max(result-replaceable,vec3(0)),1);
        o_Entity=u_Identity.z;
        o_ReflectionNormals=vec4(N,rough);
        o_ReflectionWeight=vec4(0);
        o_ReflectionFallback=vec4(replaceable,opticalThroughput);
    }
    else if (reflectionSurface)
    {
        o_ReflectionNormals=vec4(encodeReflectionNormal(N),encodeReflectionNormal(geometricNormal));
        o_ReflectionWeight=vec4(reflectionWeight,max(rough,.045));
        o_ReflectionFallback=vec4(reflectionFallback,0);
    }
}
