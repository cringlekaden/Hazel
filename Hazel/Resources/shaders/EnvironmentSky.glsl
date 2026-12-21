// IBL_v1 cube orientation, shared inverse yaw and linear gain. No depth/ID writes.
#type vertex
#version 450 core
layout(location=0) out vec2 v_UV;
void main(){vec2 p=vec2((gl_VertexIndex<<1)&2,gl_VertexIndex&2);v_UV=p;gl_Position=vec4(p*2-1,1,1);}
#type fragment
#version 450 core
layout(location=0) in vec2 v_UV;
layout(location=0) out vec4 o_Color;
layout(binding=5) uniform samplerCube u_Sky;
layout(std140,binding=6) uniform Environment {mat4 u_InverseVP;vec4 u_EnvRotationGain;vec4 u_EnvOptions;vec4 u_ReflectionProbes[8];vec4 u_SolarDisk;vec4 u_SolarBeam;vec4 u_AirSource;};
void main(){
    vec2 clip=v_UV*2-1;vec4 nearPoint=u_InverseVP*vec4(clip,-1,1),farPoint=u_InverseVP*vec4(clip,1,1);
    vec3 d=normalize(farPoint.xyz/farPoint.w-nearPoint.xyz/nearPoint.w);
    vec3 disk=vec3(0);
    if(u_SolarDisk.w>0){
        // Chord distance is stable on-axis. The analytic source is camera-only.
        float r=u_SolarDisk.w;
        float q=length(d-u_SolarDisk.xyz);
        float aa=max(.00001, .5*fwidth(q));
        float area=(1.-smoothstep(r-aa,r+aa,q))*smoothstep(-aa,aa,d.y);
        disk=area*u_SolarBeam.rgb/(3.14159265*r*r);
    }
    float c=u_EnvRotationGain.x,s=u_EnvRotationGain.y;
    d=vec3(c*d.x-s*d.z,d.y,s*d.x+c*d.z);
    o_Color=vec4(texture(u_Sky,d).rgb*u_EnvRotationGain.z+disk,1);
}
