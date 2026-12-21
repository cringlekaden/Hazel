// Base-color factors and vertex colors are linear. The texture view handles sRGB.
// Preserve alpha separately from any estimator's lighting or coverage approximation.
public float4 evaluateBaseColor(float4 factor, float4 vertex, float4 texel)
{
    return factor * vertex * texel;
}

public bool passesMask(float opacity, float cutoff, bool masked)
{
    return !(masked && opacity < cutoff);
}

// MaterialDefinition::MaxIOR. Transmission uses the red channel, physical
// thickness the green. The estimator supplies distance in world units.
public static const float maxIOR = 1000000.0;
public float3 volumeAttenuation(float4 attenuation, float distance)
{
    float3 transmittance = float3(1);
    if (attenuation.a > 0 && !isinf(attenuation.a))
    {
        float exponent = distance / attenuation.a;
        for (int channel = 0; channel < 3; ++channel)
        {
            float color = attenuation[channel];
            if (color < 1)
                transmittance[channel] = color == 0 ? 0 : exp(log(color)*exponent);
        }
    }
    return transmittance;
}

public float transmissionWeight(float factor, float4 texel) { return factor * texel.r; }
public float volumeThickness(float factor, float4 texel) { return factor * texel.g; }
