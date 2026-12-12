// Rotational correspondence for the infinite environment. Both axes follow offscreen texture rows.
#type vertex
#version 450 core
layout(location=0) out vec2 v_UV;
void main() {
    v_UV = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(v_UV * 2.0 - 1.0, 1, 1);
}
#type fragment
#version 450 core
layout(location=0) in vec2 v_UV;
layout(location=0) out vec4 o_Color;
layout(location=1) out int o_Entity;
layout(std140,binding=5) uniform Motion { mat4 u_PreviousMVP; vec4 u_Valid; };
void main() {
    vec4 previous = u_PreviousMVP * vec4(v_UV * 2.0 - 1.0, 1, 1);
    vec2 current = v_UV - u_Valid.zw;
    o_Color = vec4(previous.w > 0.0 ? previous.xy / previous.w * .5 + .5 - current : vec2(0), 1, 0);
    o_Entity = -1;
}
