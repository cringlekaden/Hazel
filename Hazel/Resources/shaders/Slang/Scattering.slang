public static const float PI = 3.141592653589793;

public struct AnisotropicLobe
{
    public float3 tangent, bitangent;
    public float2 alpha;
    public float strength;
};
public AnisotropicLobe anisotropicFrame(float3 normal, float3 axis, float3 axis90, float roughness, float strength)
{
    float3 tangent = axis - normal*dot(normal,axis);
    if (dot(tangent,tangent) < 1e-12)
        tangent = cross(axis90,normal);
    tangent = normalize(tangent);
    float ab = roughness*roughness;
    return AnisotropicLobe(tangent,cross(normal,tangent),float2(lerp(ab,1,strength*strength),ab),strength);
}
public struct ThinFilm
{
    public float weight, ior, thickness;
    public float3 dielectricF0, metalF0;
};
public float fifthPower(float x)
{
    float square = x*x;
    return square*square*x;
}
public float3 fresnelSchlick(float3 f0,float f90,float cosine)
{
    return f0+(f90-f0)*fifthPower(1-cosine);
}
public float3 filmSensitivity(float pathNm,float3 phaseShift)
{
    // Gaussian fits to the eye's spectral response (Belcour and Barla).
    // Frequencies are in inverse meters. Integrate in Fourier space.
    float phase=2*PI*pathNm*1e-9;
    float3 variance=float3(4.3278e9,9.3046e9,6.6121e9);
    float3 amplitude=float3(5.4856e-13,4.4201e-13,5.2481e-13)*sqrt(2*PI*variance);
    float3 xyz=amplitude*cos(phase*float3(1.6810e6,1.7953e6,2.2084e6)+phaseShift)*
             exp(-phase*phase*variance);
    xyz.x+=9.7470e-14*sqrt(2*PI*4.5282e9)*cos(phase*2.2399e6+phaseShift.x)*
           exp(-4.5282e9*phase*phase);
    const float3x3 toLinearRGB=float3x3(3.2404542,-.9692660,.0556434,
                               -1.5371385,1.8760108,-.2040259,
                               -.4985314,.0415560,1.0572252);
    return mul(xyz/1.0685e-7,toLinearRGB);
}
public float3 filmInterference(float first,float3 second,float3 phaseShift,float eta,float thickness,float insideCosine)
{
    float3 product=min(float3(first)*second,float3(.9999));
    float entry=1-first;
    float3 internal=entry*entry*second/(1-product);
    float3 rgb=first+internal;
    float pathNm=2*eta*(thickness*insideCosine);
    // The spectral envelope is negligible here. Avoid sending an unbounded
    // imported optical thickness into the trigonometric argument.
    if(pathNm<10000 && first>0 && entry>0)
    {
        float3 rootProduct=sqrt(product);
        float3 harmonic=(internal-entry)*rootProduct;
        rgb+=2*harmonic*filmSensitivity(pathNm,phaseShift);
        rgb+=2*harmonic*rootProduct*filmSensitivity(2*pathNm,2*phaseShift);
    }
    return clamp(rgb,0,1);
}
public void filmInterfaces(float3 substrateF0,float cosine,float eta,
                           out float first,out float3 second,out float3 phaseShift,out float insideCosine)
{
    float etaInv=1/eta;
    insideCosine=sqrt(max(1-(1-cosine*cosine)*etaInv*etaInv,0));
    float ratio=(1-etaInv)/(1+etaInv);
    first=eta>1?lerp(ratio*ratio,1,fifthPower(1-cosine)):0;
    float3 root=sqrt(clamp(substrateF0,0,.9999));
    float3 substrate=(1+root)/(1-root);
    float3 relative=substrate*etaInv;
    float3 interfaceF0=(relative-1)/(relative+1);
    second=lerp(interfaceF0*interfaceF0,float3(1),fifthPower(1-insideCosine));
    phaseShift=select(substrate < eta, float3(0), float3(PI));
}
public float3 thinFilmReflectance(ThinFilm film,float3 substrateF0,float cosine)
{
    // Bring the film interface continuously to air for sub-30 nm layers.
    float eta=lerp(1,film.ior,smoothstep(0,30,film.thickness));
    float first,insideCosine;
    float3 second,phaseShift;
    filmInterfaces(substrateF0,cosine,eta,first,second,phaseShift,insideCosine);
    return filmInterference(first,second,phaseShift,eta,film.thickness,insideCosine);
}
public float3 filmFresnel(ThinFilm film,float3 f0,float f90,float metal,float cosine)
{
    float3 plain=fresnelSchlick(f0,f90,cosine);
    if(film.weight<=0) return plain;
    float3 coated;
    if(metal<=0) coated=thinFilmReflectance(film,film.dielectricF0,cosine);
    else if(metal>=1) coated=thinFilmReflectance(film,film.metalF0,cosine);
    else coated=lerp(thinFilmReflectance(film,film.dielectricF0,cosine),
                    thinFilmReflectance(film,film.metalF0,cosine),metal);
    return lerp(plain,coated,film.weight);
}
public float ellipticalGGX(float3 N,float3 V,float3 L,float3 H,float nv,float nl,AnisotropicLobe lobe)
{
    float3 h = float3(dot(lobe.tangent,H),dot(lobe.bitangent,H),max(dot(N,H),0));
    float3 scaledH = float3(h.xy/lobe.alpha,h.z);
    float q = dot(scaledH,scaledH);
    float distribution = 1/(PI*lobe.alpha.x*lobe.alpha.y*q*q);
    float3 scaledV = float3(lobe.alpha*float2(dot(lobe.tangent,V),dot(lobe.bitangent,V)),nv);
    float3 scaledL = float3(lobe.alpha*float2(dot(lobe.tangent,L),dot(lobe.bitangent,L)),nl);
    float visibility = .5/(nl*length(scaledV)+nv*length(scaledL));
    return distribution*visibility;
}
public float ggxDistribution(float a2,float3 N,float3 H)
{
    float nh=clamp(dot(N,H),0,1);
    // Retain small tangent energy at very narrow polished highlights.
    float3 tangentH=cross(N,H);float f=dot(tangentH,tangentH)+a2*nh*nh;return a2/(PI*f*f);
}
public float ggxGeometry(float a2,float3 N,float3 H,float nv,float nl)
{
    float D=ggxDistribution(a2,N,H);
    float visibility=.5/(nl*sqrt(nv*nv*(1-a2)+a2)+nv*sqrt(nl*nl*(1-a2)+a2));
    return D*visibility;
}
// Charlie distribution and correlated masking by Conty Estevez and Kulla.
public float sheenFit(float x,float a)
{
    float t=(1-a)*(1-a);
    float4 c=lerp(float4(21.5473,3.82987,.19823,-1.97760),
               float4(25.3245,3.32435,.16801,-1.27393),t);
    return c.x/(1+c.y*pow(x,c.z))+c.w*x+lerp(-4.32054,-4.85967,t);
}
public float sheenLambda(float cosine,float alpha)
{
    return exp(cosine<.5?sheenFit(cosine,alpha):2*sheenFit(.5,alpha)-sheenFit(1-cosine,alpha));
}
public float sheenStrength(float3 color)
{
    return max(max(color.r,color.g),color.b);
}

public float3 singleScatter(float3 N, float3 V, float3 L, float3 H, float nv, float nl,
                             float rough, float3 f0, float f90, float metal,
                             AnisotropicLobe lobe, ThinFilm film, bool anisotropic, bool iridescent)
{
    float r = max(rough,.045);
    float a = r*r;
    float geometry = anisotropic && lobe.strength > 0 ? ellipticalGGX(N,V,L,H,nv,nl,lobe) :
                                         ggxGeometry(a*a,N,H,nv,nl);
    float vh = clamp(dot(V,H),0,1);
    return geometry * (iridescent ? filmFresnel(film,f0,f90,metal,vh) : fresnelSchlick(f0,f90,vh));
}

// Single scattering only. The raster integrator owns the directional
// transmission tables and multiple-scatter compensation for both layers.
[ForceInline]
public float charlieDistribution(float3 normal, float3 halfway, float alpha)
{
    float3 tangentH = cross(normal, halfway);
    return (2+1/alpha)*pow(clamp(dot(tangentH,tangentH),0,1),.5/alpha)/(2*PI);
}

[ForceInline]
public float3 clearcoatScatter(float3 N, float3 V, float3 halfway, float nv, float nl, float roughness)
{
    float alpha = roughness*roughness;
    float3 H = normalize(halfway);
    return ggxGeometry(alpha*alpha,N,H,nv,nl)*fresnelSchlick(float3(.04),1,clamp(dot(V,H),0,1));
}
