// Same value function imported by Slang and included by DXC.
#ifdef __SLANG__
public
#endif
float2 transformUV(float4 uv, int setIndex, float4 scaleOffset) {
    return (setIndex == 0 ? uv.xy : uv.zw) * scaleOffset.xy + scaleOffset.zw;
}
