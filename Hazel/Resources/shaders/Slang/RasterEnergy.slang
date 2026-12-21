import ForwardInputs;
import Scattering;

float2 atlasSize()
{
    uint w, h;
    u_BRDF.GetDimensions(w,h);
    return float2(w,h);
}

// Multiscattering_v2: reciprocal Kulla-Conty plus scalar complementary diffuse.
// RG is RuntimeBRDF_v2 A/B; BA holds matching cosine-weighted means.
public float4 sampleBRDF(float nv,float rough){
    float2 size=atlasSize();
    float2 coordinate=float2(sqrt(sqrt(nv)),(max(rough,.045)-.045)/.955);
    return u_BRDF.SampleLevel(u_BRDFSampler,(coordinate*(size.x-1)+.5)/size,0);
}
public float4 anisotropicEnergyTile(int2 tile, float2 view)
{
    int index = tile.y * 16 + tile.x;
    float2 origin = float2((index % 8) * 32, 256 + (index / 8) * 16);
    return u_BRDF.SampleLevel(u_BRDFSampler,(origin+view+.5)/atlasSize(),0);
}
public float4 baseEnergyTable(float3 v, float nv, float roughness, AnisotropicLobe lobe)
{
    if (!hzAnisotropy || lobe.strength <= 0)
        return sampleBRDF(nv,roughness);
    float2 axes = abs(float2(dot(lobe.tangent,v),dot(lobe.bitangent,v)));
    float phi = axes.x+axes.y > 0 ? atan2(axes.y,max(axes.x,1e-10)) : 0;
    float2 view = float2(sqrt(sqrt(nv))*31,phi*(30/PI));
    float2 material = float2((roughness-.045)/.955,lobe.strength)*15;
    int2 lo = int2(material), hi = min(lo+1,int2(15));
    float2 weight = frac(material);
    return lerp(lerp(anisotropicEnergyTile(lo,view),anisotropicEnergyTile(int2(hi.x,lo.y),view),weight.x),
               lerp(anisotropicEnergyTile(int2(lo.x,hi.y),view),anisotropicEnergyTile(hi,view),weight.x),weight.y);
}

public float3 filmEquivalentF0(ThinFilm film,float3 f0,float f90,float grazing,float metal,float nv)
{
    // The split-sum tables integrate Schlick. Fit a temporary F0 to the
    // colored Fresnel at the view angle, away from the singular grazing limit.
    float cosine=max(nv,.1);
    float g=fifthPower(1-cosine);
    return clamp((filmFresnel(film,f0,f90,metal,cosine)-g*grazing)/(1-g),0,1);
}

public struct SurfaceEnergy {
    public float4 table;
    public float3 multipleFresnel;
    public float missingView;
    public float missingAverage;
    public float diffuseK;
    public float2 diffuseAB;
    public float diffuseScale;
    public float diffuseShape;
    public float diffuseAverage;
};
public SurfaceEnergy surfaceEnergy(float3 f0,float f90,bool customSpecular,float4 table){
    SurfaceEnergy energy;
    energy.table=table;
    energy.missingView=max(1-table.x-table.y,0);
    energy.missingAverage=max(1-table.z-table.w,0);
    float average=1-energy.missingAverage;
    float3 f=f0+(f90-f0)/21;
    // Algebraically equivalent denominator avoids subtracting near-equal values.
    float3 denominator=(1-f)+f*average;
    for(int c=0;c<3;++c)
        energy.multipleFresnel[c]=denominator[c]>0?f[c]*f[c]*average/denominator[c]:1;
    float maximum=max(f0.x,max(f0.y,f0.z)),fm=maximum+(1-maximum)/21;
    if(customSpecular){
        // q = (1-F0)*A + (1-F90)*B + (1-C)*missing. Using nonnegative
        // terms keeps the reciprocal diffuse lobe stable near a perfect mirror.
        fm=maximum+(f90-maximum)/21;
        float meanDenominator=(1-fm)+fm*average;
        energy.diffuseK=meanDenominator>0?(1-fm)*(1+fm*average)/meanDenominator:0;
        energy.diffuseAB=float2(1-maximum,1-f90);
        energy.diffuseScale=1;
        energy.diffuseShape=dot(energy.diffuseAB,table.xy)+energy.diffuseK*energy.missingView;
        energy.diffuseAverage=dot(energy.diffuseAB,table.zw)+energy.diffuseK*energy.missingAverage;
        return energy;
    }
    energy.diffuseAB=float2(1,0);
    // Factor (1-F0max) out of q and qbar. Diffuse tends continuously to zero
    // without dividing by a vanishing residual at the perfect-reflector limit.
    float k=maximum<1?(20.0/21)*(1+fm*average)/((1-fm)+fm*average):0;
    energy.diffuseK=k;
    energy.diffuseScale=1-maximum;
    energy.diffuseShape=table.x+k*energy.missingView;
    energy.diffuseAverage=table.z+k*energy.missingAverage;
    return energy;
}
public float3 direct(float3 base,float metal,float rough,float3 f0,float f90,float3 N,float3 V,float3 L,SurfaceEnergy energy,AnisotropicLobe lobe,ThinFilm film,bool singleScatterOnly,float diffuseTransmission,out float3 diffuseTerm){
    diffuseTerm=float3(0);
    float nl=clamp(dot(N,L),0,1),nv=clamp(dot(N,V),0,1);if(nl<=0||nv<=0)return float3(0);
    float3 sum=V+L;if(dot(sum,sum)<1e-12)return float3(0);float3 H=normalize(sum);
    float3 single=singleScatter(N,V,L,H,nv,nl,rough,f0,f90,metal,lobe,film,hzAnisotropy,hzIridescence);
    if(singleScatterOnly)return single*nl;
    float2 lightAB=baseEnergyTable(L,nl,rough,lobe).rg;
    float missingLight=max(1-lightAB.x-lightAB.y,0);
    float diffuseLight=dot(energy.diffuseAB,lightAB)+energy.diffuseK*missingLight;
    // When average missing energy is exactly zero, both deficits vanish and
    // the analytic compensation limit is zero. No roughness/view threshold.
    float3 multiple=energy.missingAverage>0?
        energy.multipleFresnel*(energy.missingView*missingLight/(PI*energy.missingAverage)):float3(0);
    float diffuse=energy.diffuseAverage>0?
        energy.diffuseScale*energy.diffuseShape*diffuseLight/(PI*energy.diffuseAverage):0;
    float3 diffuseBRDF=(1-metal)*base*diffuse;
    if(hzDiffuseTransmission)
        diffuseBRDF*=1-diffuseTransmission;
    diffuseTerm=diffuseBRDF*nl;
    return (diffuseBRDF+single+multiple)*nl;
}

public float3 sheenIntegral(float cosine,float roughness)
{
    float2 size=atlasSize();
    float2 position=float2(sqrt(clamp((cosine-.001)/.999,0,1))*23,
                       clamp((roughness-.045)/.955,0,1)*15+size.y-16);
    float3 moment=u_BRDF.SampleLevel(u_BRDFSampler,(position+.5)/size,0).rgb;
    return float3(moment.x,moment.y*2-1,moment.z);
}
public float sheenBaseTransmission(float3 color,float3 N,float3 V,float roughness)
{
    return 1-sheenStrength(color)*sheenIntegral(dot(N,V),roughness).x;
}
public float3 layerSheenDirect(float3 reflected,inout float3 diffuse,float3 color,float roughness,float3 N,float3 V,float3 L)
{
    float nl=clamp(dot(N,L),0,1),nv=clamp(dot(N,V),0,1);
    if(nl<=0 || nv<=0 || sheenStrength(color)<=0) return reflected;
    float3 halfVector=V+L;
    if(dot(halfVector,halfVector)<1e-12) return reflected;
    float alpha=roughness*roughness;
    float D=charlieDistribution(N,normalize(halfVector),alpha);
    float lobe=D/(4*max(nv,1e-4)*(1+sheenLambda(nv,alpha)+sheenLambda(nl,alpha)));
    float transmission=min(sheenBaseTransmission(color,N,V,roughness),
                           sheenBaseTransmission(color,N,L,roughness));
    diffuse*=transmission;
    return reflected*transmission+color*lobe;
}

public struct ClearcoatLighting {
    public float3 normal;
    public float weight;
    public float roughness;
    public float noView;
    public float4 table;
    public float averageMissing;
    public float multipleFresnel;
    public float viewTransmission;
};
public float3 backDiffuse(float3 color,float amount,float metal,float rough,float3 N,float3 L,
                 SurfaceEnergy energy,AnisotropicLobe lobe)
{
    float nl=clamp(dot(N,-L),0,1);
    if(nl<=0 || energy.diffuseAverage<=0)
        return float3(0);
    float2 ab=baseEnergyTable(-L,nl,rough,lobe).rg;
    float incident=dot(energy.diffuseAB,ab)+energy.diffuseK*max(1-ab.x-ab.y,0);
    float residual=energy.diffuseScale*energy.diffuseShape*incident/(PI*energy.diffuseAverage);
    return (1-metal)*amount*color*(residual*nl);
}
public float coatReflectance(float2 table,float multipleFresnel)
{
    return .04*table.x+table.y+multipleFresnel*max(1-table.x-table.y,0);
}
public ClearcoatLighting prepareClearcoat(float3 normal,float3 view,float weight,float roughness)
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
public float3 integrateCoatDirect(float3 base,float3 lightRadiance,ClearcoatLighting coat,float3 V,float3 L,out float baseTransmission)
{
    float nl=clamp(dot(coat.normal,L),0,1);
    float2 lightTable=sampleBRDF(nl,coat.roughness).rg;
    float lightTransmission=1-coat.weight*coatReflectance(lightTable,coat.multipleFresnel);
    float3 reflected=float3(0);
    float3 halfway=V+L;
    if(nl>0 && coat.noView>0 && dot(halfway,halfway)>1e-12)
    {
        reflected=clearcoatScatter(coat.normal,V,halfway,coat.noView,nl,coat.roughness);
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
