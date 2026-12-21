[[vk::constant_id(2)]] public const bool hzAnisotropy = true;
[[vk::constant_id(1)]] public const bool hzClearcoat = true;
[[vk::constant_id(3)]] public const bool hzDiffuseTransmission = true;
[[vk::constant_id(4)]] public const bool hzSheen = true;
[[vk::constant_id(5)]] public const bool hzIridescence = true;
[[vk::constant_id(6)]] public const bool hzCenterGuides = false;
[[vk::constant_id(7)]] public const bool hzRectangles = true;
[[vk::constant_id(0)]] public const bool hzCoverageKill = true;

public struct LocalData
{
    public float4 LocalMeta;
    public float4 LocalLights[960];
    public float4 RectMeta;
    public float4 RectLights[16];
}
[[vk::binding(7,0)]] public ConstantBuffer<LocalData> localData : register(b7);
[[vk::binding(18,2)]] public Texture2D<uint4> u_LightTiles : register(t18);
[[vk::binding(17,2)]] public Texture2D<float4> u_ScreenAO : register(t17);
[[vk::binding(7,2)]] public Texture2D<float4> u_BRDF : register(t7);
[[vk::binding(7,3)]] public SamplerState u_BRDFSampler : register(s7);
public struct Environment
{
    public float4x4 inverseVP;
    public float4 EnvRotationGain;
    public float4 EnvOptions;
    public float4 ReflectionProbes[8];
    public float4 SolarDisk, SolarBeam, AirSource;
}
[[vk::binding(6,0)]] public ConstantBuffer<Environment> environment : register(b6);
[[vk::binding(5,2)]] public TextureCube<float4> u_Irradiance : register(t5);
[[vk::binding(5,3)]] public SamplerState u_IrradianceSampler : register(s5);
[[vk::binding(6,2)]] public TextureCube<float4> u_Specular : register(t6);
[[vk::binding(6,3)]] public SamplerState u_SpecularSampler : register(s6);
[[vk::binding(13,2)]] public TextureCube<float4> u_ProbeSpecular0 : register(t13);
[[vk::binding(13,3)]] public SamplerState u_ProbeSpecular0Sampler : register(s13);
[[vk::binding(14,2)]] public TextureCube<float4> u_ProbeSpecular1 : register(t14);
[[vk::binding(14,3)]] public SamplerState u_ProbeSpecular1Sampler : register(s14);
[[vk::binding(22,2)]] public TextureCube<float4> u_ProbeCosine0 : register(t22);
[[vk::binding(11,3)]] public SamplerState u_ProbeCosine0Sampler : register(s11);
[[vk::binding(16,2)]] public TextureCube<float4> u_ProbeCosine1 : register(t16);
[[vk::binding(12,3)]] public SamplerState u_ProbeCosine1Sampler : register(s12);
