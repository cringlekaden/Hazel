import Scattering;

// Decoded values only. A transport caller supplies filtered, linear texels and
// its own directions. No screen visibility, integration tables or AO here.
public struct Reflectance
{
    public float3 dielectricF0;
    public float dielectricF90;
    public float3 f0;
    public float f90;
}

public Reflectance metallicReflectance(float3 albedo, float metal, float dielectric,
                                       float4 specular, bool custom)
{
    Reflectance result;
    result.dielectricF0 = custom ? min(dielectric * specular.rgb, float3(1)) * specular.a
                                 : float3(dielectric);
    result.dielectricF90 = custom ? specular.a : 1;
    result.f0 = lerp(result.dielectricF0, albedo, metal);
    result.f90 = custom ? lerp(result.dielectricF90, 1, metal) : 1;
    return result;
}

public ThinFilm filmParameters(float4 factors, float weight, float thickness,
                               bool mappedThickness, float3 dielectric, float3 conductor)
{
    float nm = mappedThickness ? lerp(factors.z,factors.w,thickness) : factors.w;
    return ThinFilm(nm <= 0 || factors.y <= 1 ? 0 : factors.x * weight,
                    factors.y, nm, dielectric, conductor);
}

public float2 metallicRoughness(float2 factors, float4 texel)
{
    return saturate(factors * texel.bg);
}

public float3 anisotropyParameters(float strength, float3 texel)
{
    float2 axis = texel.rg * 2 - 1;
    return float3(dot(axis,axis) > 1e-12 ? normalize(axis) : float2(1,0), strength * texel.b);
}

// Weight is alpha for both specular and diffuse transmission. Texture views
// have already converted the independently sampled color from sRGB.
public float4 weightedColor(float4 factors, float3 color, float weight)
{
    return factors * float4(color,weight);
}

public float4 sheenParameters(float4 factors, float3 color, float roughness)
{
    return float4(factors.rgb * color, max(.045, factors.w * roughness));
}

public float3 emittedRadiance(float3 scaledEmission, float3 texel)
{
    return scaledEmission * texel;
}
