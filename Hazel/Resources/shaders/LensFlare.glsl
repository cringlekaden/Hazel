#type vertex
#version 450 core
layout(binding=0) uniform sampler2D u_Highlights;
layout(std140,binding=5) uniform LensFlare { vec4 u_Ghost, u_Shape, u_Lens; };
layout(location=0) out vec2 v_UV;
layout(location=1) flat out vec4 v_Flux;
layout(location=2) flat out vec4 v_Profile;

float powerOf(vec3 c) { return dot(c, vec3(.26,.57,.17)); }
// Each bilinear sample integrates exactly four adjacent texels. Do not extend
// the last row or column into missing texels at an odd edge.
vec3 binLight(vec2 edge, vec2 extent)
{
    vec2 cover = clamp((extent + 1.0 - edge)*.5,0.0,1.0);
    vec2 inset = min(edge,extent-edge);
    float gate = smoothstep(0.,max(3.,.047*extent.y),min(inset.x,inset.y));
    vec3 c = max(textureLod(u_Highlights,edge/extent,0.).rgb,vec3(0));
    return c * (4.*gate*cover.x*cover.y*smoothstep(.12,2.7,powerOf(c)));
}

void main()
{
    v_Flux=vec4(0);
    v_Profile=vec4(0);
    if (u_Shape.w>0.) {
        vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
        v_UV=p;
        gl_Position=vec4(p*2.-1.,0.,1.);
        return;
    }
    gl_Position=vec4(2.,2.,0.,1.);
    v_UV=vec2(0);
    ivec2 res=textureSize(u_Highlights,0);
    int cols=(res.x+3)/4;
    int tile=gl_InstanceIndex/4;
    int path=gl_InstanceIndex%4;
    if (path>int(u_Ghost.y)) return;
    vec2 extent=vec2(res);
    vec2 mid=vec2(tile%cols,tile/cols)*4.+2.;
    vec3 flux=binLight(mid+vec2(-1,-1),extent)+binLight(mid+vec2(1,-1),extent)
             +binLight(mid+vec2(-1,1),extent)+binLight(mid+vec2(1,1),extent);
    if (powerOf(flux)<.0001) return;

    // The disjoint cell owns the energy. Nearby cells contribute only to
    // the position and extent estimate. Smooth support avoids hard tile edges.
    float scale=clamp(extent.y/105.,1.,1.65);
    int count=int(ceil(4.*scale));
    float mass=0., second=0., energy=0.;
    vec2 first=vec2(0);
    for(int y=-count;y<count;++y) for(int x=-count;x<count;++x) {
        vec2 t=2.*vec2(x,y)+1.;
        float r2=dot(t,t);
        float weight=1.-smoothstep(18.,64.,r2/(scale*scale));
        vec3 c=binLight(mid+t,extent);
        float value=powerOf(c);
        float m=value*weight;
        first+=m*t;
        mass+=m;
        second+=m*r2;
        energy+=value*m;
    }
    if(mass<.0001) return;
    vec2 mean=first/mass;
    float variance=max(0.,second/mass-dot(mean,mean));
    float sharp=1.-smoothstep(8.,16.,variance/(scale*scale));
    float radiance=energy/(4.*mass);
    float intense=smoothstep(8.,30.,radiance);
    float response=sharp*smoothstep(.45,5.,radiance);
    if(response<=.0001) return;
    vec2 aspect=vec2(-u_Shape.w,1.);
    vec2 uv=(mid+mean)/extent;
    vec2 field=uv-.5;
    vec2 slope=field*u_Lens.xy*2.;
    float incidence=dot(slope,slope);
    float pupil=1./(1.+incidence);
    float radius=.127+.045*intense;
    vec2 axis=field*aspect;
    axis/=max(length(axis),.0001);
    vec2 centre=uv;
    vec3 tint=vec3(1.);
    float transmission=1.;
    if(path!=0) {
        // Coated elements. Diffuse defocused reflections for ordinary lamps,
        // a smaller spectral pair reserved for intense compact highlights.
        float spacing=u_Ghost.z/.37;
        float stop=mix(1.05,.72,u_Lens.z);
        float white=min(flux.r,min(flux.g,flux.b))/max(max(flux.r,flux.g),flux.b);
        float selectivity=clamp(intense+.52*white,0.,1.);
        float position;
        if(path==1) {
            position=-.16-.14*incidence;
            radius=.081*stop;
            transmission=.009;
            tint=vec3(.55,.88,.76);
        } else if(path==2) {
            position=.47+.17*incidence;
            radius=.049*stop;
            transmission=.002+.010*selectivity;
            tint=vec3(.52,.48,1.);
        } else {
            position=-.72+.27*incidence;
            radius=mix(.076,.032,selectivity)*stop;
            transmission=.0025+.009*selectivity;
            tint=vec3(.95,.72,.36);
        }
        centre=.5+field*position*spacing;
        transmission*=pupil*pupil*min(1.,u_Ghost.y*.25);
        v_Profile=vec4(axis,float(path),selectivity);
    } else {
        float a=.22-u_Lens.w;
        v_Profile=vec4(cos(a),sin(a),0.,intense);
    }
    vec2 q=vec2(gl_VertexIndex&1,gl_VertexIndex>>1)*2.-1.;
    vec2 span=radius/aspect;
    float area=span.x*span.y*extent.x*extent.y;
    v_Flux=vec4(flux*tint*(abs(u_Ghost.x)*response*transmission/max(area,.001)),radius);
    v_UV=q;
    gl_Position=vec4((centre+q*span)*2.-1.,0.,1.);
}
#type fragment
#version 450 core
layout(location=0) in vec2 v_UV;
layout(location=0) out vec4 o_Flare;
layout(binding=0) uniform sampler2D u_Highlights;
layout(std140,binding=5) uniform LensFlare { vec4 u_Ghost, u_Shape, u_Lens; };
layout(location=1) flat in vec4 v_Flux;
layout(location=2) flat in vec4 v_Profile;

// Local coordinates are fractions of optical radius. Each two-sided ray
// has a unit-integral transverse Gaussian and a tapered exponential tail.
float ray(vec2 p)
{
    float t=abs(p.x);
    float sigma=mix(.051,.025,smoothstep(.0,1.,t));
    float z=p.y/sigma;
    return (2.05*.39894228/sigma)*exp(-4.*t-.5*z*z)*(1.-smoothstep(.69,1.,t));
}
float aperture(vec2 p)
{
    vec2 a=abs(p);
    float d=max(max(a.x,a.y),.70710678*(a.x+a.y));
    float interior=1.-smoothstep(.48,.99,d);
    float rim=exp(-92.*(d-.73)*(d-.73));
    return .497*(.94*interior+.29*rim);
}
vec3 response(vec2 p)
{
    vec2 a=v_Profile.xy;
    vec2 q=vec2(dot(p,a),dot(p,vec2(-a.y,a.x)));
    if(v_Profile.z>0.) {
        float d=(.027+.091*v_Profile.w)*v_Profile.z*.5;
        q.x*=.90;
        return .9*vec3(aperture(q+vec2(d,0)),aperture(q),aperture(q-vec2(d,0)));
    }
    float r=length(p);
    if (r>=1.) return vec3(0);
    vec2 diag=vec2(q.x+q.y,q.x-q.y)*.70710678;
    float rays=.28*(ray(q)+ray(q.yx))+.22*(ray(diag)+ray(diag.yx));
    float star=sqrt(max(u_Shape.y,0.))*(.094+.108*u_Lens.z);
    float core=mix(.18,.31,u_Shape.x);
    float c2=core*core;
    float local=c2/(3.141593*(c2+r*r)*(c2+r*r));
    // Leave the long diffuse skirt to bloom. Anamorphic response adds only
    // a slight horizontal preference, with the same smooth end conditions.
    float result=rays*star+ray(p)*(.010*u_Shape.z)+local*(.067*u_Ghost.w);
    return vec3(result*(1.-smoothstep(.80,1.,r)));
}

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
// Gather from the filtered visible scene. Keep out-of-gate taps black.
// Edge weight is in source texels, independent of the reflected image size.
vec3 bright(vec2 uv)
{
    vec2 edge = min(uv, 1.0 - uv) * vec2(textureSize(u_Highlights, 0));
    float coverage = smoothstep(0.0, 4.0, min(edge.x, edge.y));
    vec3 c = max(texture(u_Highlights, clamp(uv, 0.0, 1.0)).rgb, vec3(0));
    float y = dot(c, vec3(.2126, .7152, .0722));
    return c * (coverage * smoothstep(.20, 1.65, y) / (1.0 + .23 * y));
}

vec3 reflection(vec2 p, vec2 aspect, int i)
{
    const vec3 coat[4] = vec3[4](vec3(.95,.68,.39),vec3(.38,.78,.86),
                                  vec3(.83,.48,.38),vec3(.42,.72,.56));
    const vec4 energy = vec4(.14,.071,.042,.028);
    const vec4 radii = vec4(.009,.031,.014,.047);
    float scale = .36 + u_Ghost.z * float(i);
    vec2 ray = (i == 2 ? p : -p) / scale;
    vec2 slope = 2.0 * ray * u_Lens.xy;
    float pupil = 1.0 / (1.0 + dot(slope, slope));
    vec2 q = .5 + ray;
    vec2 d = radii[i] * mix(1.0, .63, u_Lens.z) / aspect;
    // Five overlapping taps with a wider, softer footprint for outer reflections.
    vec3 spot = bright(q) * .32;
    spot += .17 * (bright(q+d) + bright(q-d) + bright(q+vec2(d.x,-d.y)) + bright(q+vec2(-d.x,d.y)));
    return spot * coat[i] * energy[i] * pupil * pupil;
}

vec3 softLens(vec2 p, vec2 aspect)
{
    vec3 sum = vec3(0);
    for (int i=0; i<int(u_Ghost.y); ++i)
        sum += reflection(p, aspect, i);
    float r = length(p * aspect);
    if (u_Ghost.w > 0.0) {
        vec2 axis = p / max(r, .0001);
        vec2 arc = .5 - p + axis * u_Shape.x;
        float fade = smoothstep(0.0, .08, r) * (1.0 - smoothstep(.06,.38,abs(r-u_Shape.x)));
        sum += (bright(arc) + bright(arc + .016*axis) + bright(arc - .016*axis))
            * vec3(.65,.79,1) * (.041 * fade * u_Ghost.w);
    }
    if (u_Shape.z > 0.0) {
        vec3 glow = vec3(0);
        for (int i=1; i<=6; ++i) {
            vec2 stepUV = vec2(.015 * float(i),0) / aspect;
            glow += (bright(v_UV+stepUV)+bright(v_UV-stepUV)) * exp(-.48*float(i));
        }
        sum += glow * vec3(.64,.83,1) * (.14 * u_Shape.z);
    }
    float diffraction = u_Shape.y * u_Lens.z;
    if (diffraction > 0.0)
        for (int i=0; i<3; ++i) {
            float a = float(i) * 1.04719755 - u_Lens.w;
            sum += streak(v_UV, .003 * vec2(cos(a),sin(a))/aspect) * (.066 * diffraction);
        }
    return sum;
}

void main()
{
    if (u_Shape.w < 0.) {
        o_Flare=vec4(response(v_UV)*v_Flux.rgb,0.);
        return;
    }
    if (u_Ghost.x < 0.0) {
        o_Flare = vec4(softLens(v_UV-.5, vec2(u_Shape.w,1)) * -u_Ghost.x, 0);
        return;
    }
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
