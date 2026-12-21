// Hazel local lights use renderer-relative units and a one-centimetre core.
// Coincident or out-of-range lights are rejected before normalizing delta.
public float localAttenuation(float distanceSquared, float rangeSquared, float3 L,
                              float4 directionOuter, float inner)
{
    float ratio = distanceSquared/rangeSquared;
    float window = max(1-ratio*ratio,0);
    float core = distanceSquared/(distanceSquared+1e-4);
    float attenuation = window*window*core*core/(distanceSquared+1e-4);
    if (directionOuter.w >= 0) {
        float cone = saturate((dot(-L,directionOuter.xyz)-directionOuter.w)/(inner-directionOuter.w));
        attenuation *= cone*cone*(3-2*cone);
    }
    return attenuation;
}
