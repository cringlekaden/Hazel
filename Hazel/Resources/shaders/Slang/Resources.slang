// Immutable handles. The admitted roles of each consumer determine its bound.
public struct SampledMaps<let N : int>
{
    public Texture2D<float4> images[N];
    public SamplerState states[N];
}
