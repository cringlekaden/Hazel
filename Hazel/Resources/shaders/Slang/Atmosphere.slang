// Density averaged along a locally planar segment. dz is measured in
// scale heights. A series at zero avoids the cancellation in 1-exp(-dz).
float meanDensity(float dz, float inverseHeight)
{
    float a=dz*inverseHeight;
    float factor=abs(a)<.01 ? 1-a*(.5-a/6) : (1-exp(-a))/a;
    return exp(-.002*inverseHeight)*factor;
}

// Primary camera segment only. Match Daylight.cpp: distances in km,
// Rayleigh + g=.8 HG, aerosol albedo .9 and no ozone near sea level.
// The incident field is held at the observer throughout this short segment.
public float3 aerialSegment(float3 axis, float4 beam, float3 meanField,
                            float3 direction, float distanceMetres, out float3 transmittance)
{
    float km=min(.001*distanceMetres,12.0);
    float rise=max(-.002,direction.y*km);
    float3 air=float3(.005802,.013558,.0331)*meanDensity(rise,.125);
    float aerosol=.00444*beam.w*meanDensity(rise,1/1.2);
    float3 extinction=air+aerosol;
    float mu=clamp(dot(direction,axis),-1,1);
    float h=1.64-1.6*mu;
    float rayleigh=.0596831037*(1+mu*mu);
    float mie=.0286478898*rsqrt(h)/h;
    float3 source=air*(beam.rgb*rayleigh+meanField)+(.9*aerosol)*(beam.rgb*mie+meanField);
    float3 tau=km*extinction;
    transmittance=exp(-tau);
    float3 integral=km<.08 ? km*(1-tau*(.5-tau/6)) : (1-transmittance)/extinction;
    return source*integral;
}
