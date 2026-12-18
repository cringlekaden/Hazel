#type vertex
#version 450 core
void main()
{
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2 - 1, 0, 1);
}
#type fragment
#version 450 core
layout(location=0) out vec4 o_Color;
layout(location=1) out int o_Entity;
layout(binding=0) uniform sampler2D u_Radiance;
layout(binding=1) uniform isampler2D u_Identity;
layout(binding=2) uniform sampler2D u_Depth;
layout(binding=3) uniform sampler2D u_Normals;
layout(binding=4) uniform sampler2D u_Weight;
layout(binding=5) uniform sampler2D u_Fallback;
layout(binding=6) uniform sampler2D u_Planar;
layout(binding=7) uniform isampler2D u_CenterIdentity;
layout(std140,binding=5) uniform Reflections
{
    mat4 u_Projection;
    mat4 u_InverseProjection;
    mat4 u_View;
    vec4 u_Trace; // World distance, view-depth thickness, steps, maximum pixel stride.
    vec4 u_Camera; // Near plane, orthographic flag, camera world Y, A2-R mode.
    mat4 u_ViewToPlanar;
    vec4 u_FloorBounds;
    vec4 u_Floor; // Height, enabled, plane distance tolerance, normal alignment.
    ivec4 u_Options; // Diagnostic view, floor entity, SSR enabled, spatial factor.
};
// Metal's offscreen vertex translation preserves OpenGL row order.
vec3 decodeNormal(vec2 e)
{
    vec3 n = vec3(e, 1 - abs(e.x) - abs(e.y));
    n.xy += mix(vec2(1), vec2(-1), greaterThanEqual(n.xy, vec2(0))) * max(-n.z, 0);
    return normalize(mat3(u_View) * n);
}

vec3 reconstruct(vec2 uv, float depth)
{
    vec2 ndc = uv * 2 - 1;
    vec4 point = u_InverseProjection * vec4(ndc, depth * 2 - 1, 1);
    return point.xyz / point.w;
}

vec2 projectedPixel(vec4 clip, vec2 extent)
{
    return (clip.xy / clip.w * .5 + .5) * extent;
}

bool inside(vec2 p, vec2 extent)
{
    return all(greaterThanEqual(p, vec2(0))) && all(lessThan(p, extent));
}

float deviceDepth(vec4 clip)
{
    return (clip.z / clip.w) * .5 + .5;
}

// Matches ReflectionTraceTermination and remains meaningful for a future
// hierarchical traversal. Rejected crossings never become supported hits.
const int Ineligible = 0, Horizon = 1, Degenerate = 2, ScreenExit = 3,
          RayEnd = 4, Budget = 5, Thickness = 6, Backface = 7,
          SelfHit = 8, Supported = 9;
struct TraceResult {
    vec2 Pixel;
    float Depth;
    float Confidence;
    int Termination;
};

TraceResult trace(vec3 origin, vec3 ray, vec2 extent)
{
    TraceResult result = TraceResult(vec2(-1), 1, 0, Degenerate);
    float distance = u_Trace.x;
    if (ray.z > 0)
        distance = min(distance, (-u_Camera.x - .0001 - origin.z) / ray.z);
    if (distance <= 0)
        return result;

    vec3 end = origin + ray * distance;
    vec4 startClip = u_Projection * vec4(origin, 1);
    vec4 endClip = u_Projection * vec4(end, 1);
    if (startClip.w <= 0 || endClip.w <= 0)
        return result;
    vec2 start = projectedPixel(startClip, extent);
    vec2 span = projectedPixel(endClip, extent) - start;
    float lengthPixels = max(abs(span.x), abs(span.y));
    if (lengthPixels < 3 || !inside(start, extent))
        return result;

    vec2 stepDirection = span / lengthPixels;
    // Window depth is affine along the projected line, including under
    // perspective. Convert to view depth only when testing hit thickness.
    float startDepth = deviceDepth(startClip);
    float depthSlope = (deviceDepth(endClip) - startDepth) / lengthPixels;
    // Preserve the angular step budget as backing resolution increases.
    float stride = clamp(lengthPixels / u_Trace.z, 1, u_Trace.w * max(extent.y / 720, 1));
    float previousT = 1.5;
    float previousGap = -1e20;
    result.Termination = Budget;
    for (int i = 0; i < int(u_Trace.z); ++i)
    {
        float t = min(1.5 + float(i) * stride, lengthPixels);
        vec2 p = start + stepDirection * t;
        if (!inside(p, extent)) {
            result.Termination = ScreenExit;
            break;
        }
        float surfaceDepth = texelFetch(u_Depth, ivec2(p), 0).r;
        float gap = surfaceDepth < 1 ? startDepth + depthSlope * t - surfaceDepth : -1;
        if (i > 0 && gap >= 0 && previousGap < 0)
        {
            // Find the first front-to-back crossing. A silhouette that jumps
            // from clear/background to far behind a foreground sample fails
            // the final thickness test even if it straddled the coarse step.
            float lo = previousT, hi = t;
            for (int refine = 0; refine < 5; ++refine)
            {
                float mid = (lo + hi) * .5;
                ivec2 pixel = ivec2(start + stepDirection * mid);
                float depth = texelFetch(u_Depth, pixel, 0).r;
                if (depth < 1 && startDepth + depthSlope * mid >= depth)
                    hi = mid;
                else
                    lo = mid;
            }
            vec2 position = start + stepDirection * hi;
            ivec2 pixel = ivec2(position);
            float depth = texelFetch(u_Depth, pixel, 0).r;
            vec2 uv = position / extent;
            float penetration = reconstruct((vec2(pixel) + .5) / extent, depth).z -
                reconstruct(uv, startDepth + depthSlope * hi).z;
            float facing = -dot(decodeNormal(texelFetch(u_Normals, pixel, 0).zw), ray);
            if (penetration >= 0 && penetration < u_Trace.y && facing > .06 && hi > 2)
            {
                vec2 border = min(uv, 1 - uv);
                float edge = smoothstep(.005, .09, min(border.x, border.y));
                float depthConfidence = 1 - smoothstep(u_Trace.y * .2, u_Trace.y, penetration);
                float range = min(lengthPixels, 1.5 + (u_Trace.z - 1) * stride);
                float travel = 1 - smoothstep(range * .78, range, hi);
                result.Pixel = position;
                result.Depth = depth;
                result.Confidence = edge * depthConfidence * travel * smoothstep(.06, .25, facing);
                result.Termination = Supported;
                return result;
            }
            // The rest of this ray is hidden or crosses an untrustworthy
            // silhouette. Keep the probe rather than looking through an occluder.
            result.Termination = penetration < 0 || penetration >= u_Trace.y ? Thickness :
                facing <= .06 ? Backface : SelfHit;
            return result;
        }
        if (t >= lengthPixels) {
            result.Termination = RayEnd;
            break;
        }
        previousT = t;
        previousGap = gap;
    }
    return result;
}

vec3 filteredRadiance(vec2 hit, vec2 receiver, vec2 extent, float roughness, out float support)
{
    support = 1;
    ivec2 center = ivec2(hit);
    vec3 color = texelFetch(u_Radiance, center, 0).rgb;
    float radius = clamp(roughness * roughness * length(hit - receiver) * .4, 0, 8);
    if (radius < .75)
    {
        // Interpolate within the hit object to keep a subpixel reflection
        // stable during camera motion. Avoid pulling a silhouette's background
        // into the polished reflection.
        vec2 footprint = hit - .5;
        ivec2 base = ivec2(floor(footprint));
        vec2 f = fract(footprint);
        int identity = texelFetch(u_Identity, center, 0).r;
        vec3 sum = vec3(0);
        float total = 0;
        for (int i = 0; i < 4; ++i)
        {
            ivec2 offset = ivec2(i & 1, i >> 1);
            ivec2 tap = base + offset;
            if (!inside(vec2(tap), extent) || texelFetch(u_Identity, tap, 0).r != identity)
                continue;
            float w = (offset.x > 0 ? f.x : 1 - f.x) * (offset.y > 0 ? f.y : 1 - f.y);
            sum += texelFetch(u_Radiance, tap, 0).rgb * w;
            total += w;
        }
        support = smoothstep(.25, .85, total);
        return total > 0 ? sum / total : color;
    }
    vec3 normal = decodeNormal(texelFetch(u_Normals, center, 0).zw);
    vec3 point = reconstruct((vec2(center) + .5) / extent, texelFetch(u_Depth, center, 0).r);
    vec3 sum = color * 2;
    float total = 2;
    const vec2 offsets[4] = vec2[4](vec2(1, 0), vec2(-1, 0), vec2(0, 1), vec2(0, -1));
    for (int i = 0; i < 4; ++i)
    {
        vec2 p = hit + offsets[i] * radius;
        if (!inside(p, extent))
            continue;
        ivec2 tap = ivec2(p);
        float raw = texelFetch(u_Depth, tap, 0).r;
        if (raw >= 1)
            continue;
        vec3 position = reconstruct((vec2(tap) + .5) / extent, raw);
        float separation = abs(dot(position - point, normal));
        float agreement = dot(normal, decodeNormal(texelFetch(u_Normals, tap, 0).zw));
        float width = max(.01, -point.z * .002);
        float w = (1 - smoothstep(width, width * 3, separation)) *
            smoothstep(.65, .95, agreement) * smoothstep(.75, 1.5, radius);
        sum += texelFetch(u_Radiance, tap, 0).rgb * w;
        total += w;
    }
    return sum / total;
}

bool validRadiance(vec3 color)
{
    return all(greaterThanEqual(color, vec3(0))) && !any(isinf(color));
}

vec3 replaceSpecular(vec3 base, vec3 reflected, vec3 weight, vec3 fallback, float coverage)
{
    if (!(coverage > 0 && coverage <= 1) || !validRadiance(reflected))
        return base;
    return max(base + coverage * (reflected * weight - fallback), vec3(0));
}

vec4 samplePlanar(vec3 viewPoint)
{
    vec4 clip = u_ViewToPlanar * vec4(viewPoint, 1);
    if (!(clip.w > 0))
        return vec4(0);
    vec3 ndc = clip.xyz / clip.w;
    if (!all(lessThan(abs(ndc), vec3(1))))
        return vec4(0);
    ivec2 size = textureSize(u_Planar, 0);
    vec2 pixel = (ndc.xy * .5 + .5) * vec2(size) - .5;
    ivec2 first = ivec2(floor(pixel));
    vec2 f = fract(pixel);
    vec4 sum = vec4(0);
    for (int i = 0; i < 4; ++i) {
        ivec2 offset = ivec2(i & 1, i >> 1);
        ivec2 p = first + offset;
        if (!inside(vec2(p), vec2(size)))
            continue;
        vec4 tap = texelFetch(u_Planar, p, 0);
        if (tap.a < .5 || !validRadiance(tap.rgb))
            continue;
        float weight = (offset.x == 0 ? 1 - f.x : f.x) * (offset.y == 0 ? 1 - f.y : f.y);
        sum += weight * vec4(tap.rgb, 1);
    }
    return sum.a > 0 ? vec4(sum.rgb / sum.a, min(sum.a, 1)) : vec4(0);
}

vec4 shadeReflectionSample(ivec2 pixel, out int entity)
{
    vec4 radiance = texelFetch(u_Radiance, pixel, 0);
    vec4 color = radiance;
    entity = texelFetch(u_Identity, pixel, 0).r;
    int viewMode = u_Options.x;
    if (viewMode == 4)
        return color;
    vec4 weight = texelFetch(u_Weight, pixel, 0);
    if (viewMode == 5 || viewMode == 6) {
        color = viewMode == 5 ? weight : texelFetch(u_Fallback, pixel, 0);
        return color;
    }
    bool traceDebug = viewMode == 1 || viewMode == 2;
    bool planarSample = viewMode == 7;
    if (planarSample)
        color = vec4(0);
    float rawDepth = texelFetch(u_Depth, pixel, 0).r;
    vec4 normals = texelFetch(u_Normals, pixel, 0);
    if (u_Options.x == 3) {
        color = vec4(rawDepth, normals.xy, weight.a);
        return color;
    }

    TraceResult result = TraceResult(vec2(-1), 1, 0, Ineligible);
    float coverage = 0;
    vec3 reflected = vec3(0);
    vec2 extent = vec2(textureSize(u_Radiance, 0));
    bool eligible = rawDepth < 1 && any(greaterThan(weight.rgb, vec3(0))) && weight.a < .55;
    if (eligible) {
        vec2 receiver = vec2(pixel) + .5;
        vec3 point = reconstruct(receiver / extent, rawDepth);
        vec3 geometric = decodeNormal(normals.zw);
        float roughnessFade = 1 - smoothstep(.22, .55, weight.a);
        if (!traceDebug && u_Floor.y > 0 && entity == u_Options.y) {
            mat3 view = mat3(u_View);
            vec3 offset = transpose(view) * point;
            vec3 world = offset - transpose(view) * u_View[3].xyz;
            if (abs(offset.y + u_Camera.z - u_Floor.x) < u_Floor.z &&
                dot(geometric, view[1]) >= u_Floor.w &&
                all(greaterThanEqual(world.xz, u_FloorBounds.xy)) &&
                all(lessThanEqual(world.xz, u_FloorBounds.zw))) {
                vec4 planar = samplePlanar(point);
                planar.a *= roughnessFade;
                if (planarSample)
                    color = planar;
                else {
                    vec3 fallback = texelFetch(u_Fallback, pixel, 0).rgb;
                    color.rgb = replaceSpecular(radiance.rgb, planar.rgb, weight.rgb, fallback, planar.a);
                }
                return color;
            }
        }

        // Native mirror and planar views never share slot 6. GBA holds
        // incident RGB or a replicated negative code, independent of A2-H.
        vec3 mirror = vec3(-2);
        if (viewMode == 0 && u_Floor.y == 0 && u_Camera.w > 0 && weight.a <= .11)
            mirror = texelFetch(u_Planar, pixel, 0).gba;
        bool miss = all(equal(mirror, vec3(-1)));
        bool hit = validRadiance(mirror);
        bool panel = all(equal(mirror, vec3(-3)));
        // Either side of a primary panel blocks the indirect path. A true
        // miss keeps the existing probe/environment contribution exactly.
        if (panel || hit) {
            vec3 fallback = texelFetch(u_Fallback, pixel, 0).rgb;
            color.rgb = replaceSpecular(radiance.rgb, panel ? vec3(0) : mirror, weight.rgb, fallback, 1);
            return color;
        }
        if (miss)
            return color;

        if (!planarSample && (traceDebug || u_Options.z != 0)) {
            vec3 ray = reflect(u_Camera.y > .5 ? vec3(0, 0, -1) : normalize(point), decodeNormal(normals.xy));
            float horizon = dot(geometric, ray);
            result.Termination = Horizon;
            if (horizon > .015) {
                result = trace(point + geometric * min(.005, u_Trace.y * .1), ray, extent);
                if (result.Termination == Supported && result.Confidence > 0) {
                    float support;
                    reflected = filteredRadiance(result.Pixel, receiver, extent, weight.a, support);
                    coverage = result.Confidence * (smoothstep(.015, .12, horizon) * roughnessFade);
                    coverage *= support;
                    if (!validRadiance(reflected))
                        coverage = 0;
                }
            }
        }
    }
    if (u_Options.x == 1) {
        color = vec4(result.Pixel, result.Depth, coverage);
    } else if (u_Options.x == 2) {
        uint source = result.Termination == Supported ? uint(texelFetch(u_Identity, ivec2(result.Pixel), 0).r) : 0xffffffffu;
        // Store exact signed ID bits as two FP32 integers, including -1.
        color = vec4(float(source & 65535u), float(source >> 16), float(result.Termination), result.Confidence);
    } else if (coverage > 0) {
        vec3 fallback = texelFetch(u_Fallback, pixel, 0).rgb;
        color.rgb = replaceSpecular(radiance.rgb, reflected, weight.rgb, fallback, coverage);
    }
    return color;
}
void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    if (u_Options.w == 4) {
        // The Metal pass installs the same four quarter-pixel sites in this
        // order and uses a scene-linear multisample color resolve.
        int sampleIndex = gl_SampleID;
        o_Color = shadeReflectionSample(pixel * 2 + ivec2(sampleIndex & 1, sampleIndex >> 1), o_Entity);
        return;
    }
    if (u_Options.w == 2) {
        // Evaluate the exact same quarter-pixel receivers and integrate
        // radiance before presentation. Only the center producer owns IDs.
        ivec2 origin = pixel * 2;
        int unused;
        o_Color = shadeReflectionSample(origin, unused) * .25
            + shadeReflectionSample(origin + ivec2(1, 0), unused) * .25
            + shadeReflectionSample(origin + ivec2(0, 1), unused) * .25
            + shadeReflectionSample(origin + ivec2(1, 1), unused) * .25;
        o_Entity = texelFetch(u_CenterIdentity, pixel, 0).r;
        return;
    }
    o_Color = shadeReflectionSample(pixel, o_Entity);
}
