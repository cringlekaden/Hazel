// Reconstruct display-linear color before output-density UI and editor geometry.
#type vertex
#version 450 core
layout(location=0) out vec2 v_UV;
void main() {
    vec2 p=vec2((gl_VertexIndex<<1)&2,gl_VertexIndex&2);
    v_UV=p;
    gl_Position=vec4(p*2.-1.,0.,1.);
}
#type fragment
#version 450 core
layout(location=0) in vec2 v_UV;
layout(location=0) out vec4 o_Color;
layout(location=1) out int o_Entity;
layout(binding=0) uniform sampler2D u_Color;
layout(binding=1) uniform isampler2D u_Entity;
layout(binding=2) uniform sampler2D u_Depth;
layout(binding=3) uniform sampler2D u_SourceAlpha;
layout(std140,binding=5) uniform SpatialOutput { ivec4 u_Extent; };
void main() {
    ivec2 size=textureSize(u_Entity,0);
    ivec2 dst=ivec2(gl_FragCoord.xy);
    dst.y=u_Extent.y-1-dst.y;
    ivec2 pixel=((2*dst+1)*size)/(2*u_Extent.xy);
    pixel.y=size.y-1-pixel.y;
    o_Color=texture(u_Color,v_UV);
    if (u_Extent.z != 0) o_Color.a=texture(u_SourceAlpha,v_UV).a;
    o_Entity=texelFetch(u_Entity,pixel,0).r;
    gl_FragDepth=texelFetch(u_Depth,pixel,0).r;
}
