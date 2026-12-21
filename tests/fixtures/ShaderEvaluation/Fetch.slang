#ifdef FETCH
[[vk::input_attachment_index(0)]]
SubpassInput<float4> surface;
float4 probe(float4 pixel:SV_Position) : SV_Target { return surface.SubpassLoad(); }
#elif defined(PER_SAMPLE)
[[vk::input_attachment_index(0)]]
SubpassInputMS<float4> surface;
float4 probe(uint s:SV_SampleIndex) : SV_Target { return surface.SubpassLoad(3-s); }
#else
Texture2DMS<float4,4> surface;
float4 probe(float4 pixel:SV_Position, uint s:SV_SampleIndex) : SV_Target {
    return surface.Load(int2(pixel.xy),3-s);
}
#endif
