#type vertex
#version 450 core
layout(location=0) out vec2 v_UV;
void main()
{
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    v_UV = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
#type fragment
#version 450 core
layout(location=0) in vec2 v_UV;
layout(location=0) out vec4 o_Flare;
layout(binding=0) uniform sampler2D u_Highlights;
layout(std140,binding=5) uniform LensFlare { vec4 u_Ghost, u_Shape, u_Lens; };
vec3 source(vec2 uv)
{
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec3(0);
    vec3 light = texture(u_Highlights, uv).rgb;
    // Roll off the visible source footprint before it leaves the sampled gate.
    // This also rolls off contributors to the halo and diffraction spikes.
    vec2 edge = min(uv, 1.0 - uv) * vec2(textureSize(u_Highlights, 0));
    float visibility = smoothstep(0.0, 1.5, min(edge.x, edge.y));
    return light * (visibility / (1.0 + max(light.r, max(light.g, light.b)) * .125));
}
vec3 streak(vec2 uv, vec2 direction)
{
    vec3 sum = vec3(0);
    for (int i = 1; i <= 3; ++i) {
        vec2 offset = direction * float(i * i);
        sum += (source(uv + offset) + source(uv - offset)) / float(i * i + 1);
    }
    return sum;
}
vec3 ghost(vec2 offset, int index)
{
    // Each reflection has a different magnification and a weak coating tint.
    // Dispersion shifts the outer channels around the same optical axis.
    const vec3 coating[4] = vec3[4](vec3(1.0, .91, .78), vec3(.76, .95, 1.0),
        vec3(.91, .78, 1.0), vec3(.82, 1.0, .90));
    float scale = .55 + float(index) * u_Ghost.z;
    vec2 ray = (index == 2 ? offset : -offset) / scale;
    vec2 tangent = 2.0 * ray * u_Lens.xy;
    float pupil = 1.0 / (1.0 + dot(tangent, tangent));
    const float dispersion = .013;
    vec3 separated = vec3(source(.5 + ray * (1.0 - dispersion)).r, source(.5 + ray).g,
        source(.5 + ray * (1.0 + dispersion)).b);
    return separated * coating[index] * (pupil * pupil * .27 / float(index + 1));
}
void main()
{
    vec2 centered = v_UV - .5;
    vec2 aspect = vec2(u_Shape.w, 1);
    float distance = length(centered * aspect);
    vec3 result = vec3(0);
    for (int i = 0; i < int(u_Ghost.y); ++i)
        result += ghost(centered, i);
    if (u_Ghost.w > 0.0 && distance > 1e-5) {
        vec2 radial = centered / distance;
        vec2 halo = .5 - centered + radial * u_Shape.x;
        float aperture = 1.0 - smoothstep(.03, .30, abs(distance - u_Shape.x));
        result += source(halo) * aperture * u_Ghost.w * .32;
    }
    float diffraction = u_Shape.y * u_Lens.z;
    if (diffraction > 0.0) {
        vec3 star = vec3(0);
        for (int i = 0; i < 3; ++i) {
            float angle = float(i) * 1.04719755 - u_Lens.w;
            star += streak(v_UV, .004 * vec2(cos(angle), sin(angle)) / aspect);
        }
        result += star * diffraction * .12;
    }
    if (u_Shape.z > 0.0)
        result += streak(v_UV, vec2(.014, 0) / aspect) * u_Shape.z * .24;
    o_Flare = vec4(result * u_Ghost.x, 0);
}
