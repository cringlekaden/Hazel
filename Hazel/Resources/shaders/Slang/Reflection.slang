import Scattering;
import MaterialParameters;
import RaySurface;
import Frames;
import CharlieEnergy;

// Directions point away from the interface. Continuous f is measured against
// projected geometric solid angle. A discrete sample carries mass, never sr^-1.
public struct Reflection
{
    public float3 ng, n, v, diffuse, f0, dielectric;
    public float f90, edge, alpha, specularProbability;
    public float3 tint;
    public float metal, transmission, eta, cosT, reflectMass, transmitMass;
    public AnisotropicLobe axes;
    public float3 coatNormal;
    public float coat, coatAlpha;
    public ThinFilm film;
    public float3 opticalColor;
    public float4 sheen;
    public float sheenChance, sheenView;
    public bool optical, solid;
}
public struct Scatter
{
    public float3 direction, weight;
    public float pdf; // solid angle only
    public float mass; // discrete probability only
    public bool delta, transmitted, diffuse;
}
public float maximum(float3 x) { return max(x.x,max(x.y,x.z)); }
// eta = n_incident / n_target. Both media are nonmagnetic.
public float dielectricFresnel(float ci,float eta,out float ct)
{
    if (eta==1) { ct=ci; return 0; }
    float sin2=eta*eta*max(0,(1-ci)*(1+ci));
    ct=sqrt(max(0,1-sin2));
    if (sin2>=1) return 1;
    float rs=(eta*ci-ct)/(eta*ci+ct);
    float rp=(ci-eta*ct)/(ci+eta*ct);
    return saturate(.5*(rs*rs+rp*rp));
}

// KHR_materials_clearcoat uses the macro view cosine, including emission.
public float coatShare(RaySurface s,float3 v)
{
    return s.coat.x*(.04+.96*fifthPower(1-saturate(dot(s.coatNormal.xyz,v))));
}

// The raster RGB16 table clips the Charlie masking fit above unity at
// grazing angles. Retain the unclipped budget and normalize those tails.
float sheenBudget(float mu,float roughness)
{
    float x=31*sqrt(saturate((mu-.001)/.999));
    float y=23*saturate(log(roughness/.045)/log(1/.045));
    uint i=min(uint(x),30u), j=min(uint(y),22u);
    uint k=32*j+i;
    float a=lerp(charlieEnergy[k],charlieEnergy[k+1],x-i);
    float b=lerp(charlieEnergy[k+32],charlieEnergy[k+33],x-i);
    // Interpolation reserve measured by the independent half-vector sweep.
    // Largest curvature is near the grazing peak, not at normal incidence.
    float energy=lerp(a,b,y-j);
    return energy*(1+.02*saturate((.08-mu)/.05))+.001;
}

// RGB approximation. KHR rgb_mix reserves the largest reflected
// component from the dielectric base, including its transmitted lobe.
float3 filmDielectric(ThinFilm film,float ci,float3 plain)
{
    if (film.weight<=0) return plain;
    return lerp(plain,thinFilmReflectance(film,film.dielectricF0,ci),film.weight);
}
// For a lossless stack the two Snell-paired directions see the same
// power reflectance. Evaluate in canonical air -> film -> bulk order.
// Above the critical angle there is no propagating air-side direction.
float3 interfaceColor(Reflection b,float ci,float ct,float plain)
{
    if (b.film.weight<=0) return float3(plain);
    float eta=lerp(1,b.film.ior,smoothstep(0,30,b.film.thickness));
    float first,inside;
    float3 second,shift;
    if (b.solid) {
        if (ct<=0) return float3(1);
        float air=b.eta>1 ? ct : ci;
        float glass=b.eta>1 ? b.eta : 1/b.eta;
        float unused;
        first=dielectricFresnel(air,1/eta,inside);
        second=float3(dielectricFresnel(inside,eta/glass,unused));
        shift=float3(glass<eta ? 0 : PI);
    } else {
        filmInterfaces(b.film.dielectricF0,ci,eta,first,second,shift,inside);
    }
    float3 coated=filmInterference(first,second,shift,eta,b.film.thickness,inside);
    return lerp(float3(plain),coated,b.film.weight);
}
public float3 baseFresnel(Reflection b,float ci)
{
    if (b.film.weight<=0) return fresnelSchlick(b.f0,b.f90,ci);
    return filmFresnel(b.film,b.f0,b.f90,b.metal,ci);
}
float3 dielectricBudget(Reflection b,float ci)
{
    float3 plain=fresnelSchlick(b.dielectric,b.edge,ci);
    if (b.film.weight<=0) return plain;
    return float3(maximum(filmDielectric(b.film,ci,plain)));
}

public Reflection reflectionFor(RaySurface s, float3 v,uint flags,HitTriangle hit)
{
    Reflection b={};
    b.ng = s.geometric.xyz * (s.geometric.w > 0 ? 1 : -1);
    b.n = s.normal.xyz;
    b.v = v;
    b.metal=s.parameters.x;
    b.film=ThinFilm(s.film.x,s.film.y,s.film.z,float3(s.normal.w),s.base.rgb);
    b.sheen=s.sheen;
    if (sheenStrength(s.sheen.rgb)>0) {
        b.sheenChance=.5*sheenStrength(s.sheen.rgb);
        b.sheenView=sheenBudget(dot(b.v,b.n),s.sheen.w);
    }
    b.coatNormal=s.coatNormal.xyz;
    b.coat=coatShare(s,v);
    b.coatAlpha=s.coat.y<.001 ? 0 : s.coat.y*s.coat.y;
    b.optical=(flags & 56)!=0;
    if (b.optical) {
        b.solid=(flags & 16)!=0;
        b.transmission=s.transmission.x;
        b.eta=b.solid && s.geometric.w==0 ? s.transmission.y : 1/s.transmission.y;
        // Match Hazel's resolved smooth limit. Equal media have no
        // refracting interface, independent of the authored roughness.
        b.alpha=s.parameters.y<.001 || b.eta==1 ? 0 : s.parameters.y*s.parameters.y;
        if (b.solid || (b.alpha==0 && (s.selection.w&4)==0)) b.n=b.ng;
        float f=dielectricFresnel(saturate(dot(v,b.n)),b.eta,b.cosT);
        b.reflectMass=(flags & 32)!=0 ? 2*f/(1+f) : f;
        b.opticalColor=interfaceColor(b,saturate(dot(v,b.n)),b.cosT,b.reflectMass);
        b.reflectMass=maximum(b.opticalColor);
        b.transmitMass=(1-b.metal)*(1-b.reflectMass)*b.transmission;
        b.specularProbability=lerp(b.reflectMass,1.0,b.metal)+b.transmitMass;
        b.tint=s.base.rgb;
        b.diffuse=(1-b.metal)*(1-b.transmission)*b.tint;
        return b;
    }
    // Below this angular scale use the explicitly discrete smooth limit.
    b.alpha = s.parameters.y < .001 ? 0 : s.parameters.y*s.parameters.y;
    if (s.anisotropy.z>0) {
        float3x3 frame=float3x3(s.tangent.xyz,s.bitangent.xyz,s.interpolated.xyz);
        if (s.bitangent.w>0) {
            bool second=s.anisotropy.w>.5;
            frame=derivativeFrame(frame,hit.edge1,hit.edge2,second ? hit.delta1.zw : hit.delta1.xy,
                                  second ? hit.delta2.zw : hit.delta2.xy);
        }
        // Derivative fallback is possible only on a nondegenerate chart.
        if (!any(frame[0]!=float3(0))) {
            b.axes.strength=-1;
            return b;
        }
        float2 a=s.anisotropy.xy;
        b.axes=anisotropicFrame(b.n,mul(float3(a,0),frame),mul(float3(-a.y,a.x,0),frame),
                                max(.001,s.parameters.y),s.anisotropy.z);
        b.alpha=b.axes.alpha.y;
    }
    Reflectance r = metallicReflectance(s.base.rgb,s.parameters.x,s.normal.w,s.specular,true);
    b.f0 = r.f0;
    b.f90 = r.f90;
    b.dielectric = r.dielectricF0;
    b.edge = r.dielectricF90;
    b.diffuse = (1-s.parameters.x)*s.base.rgb;
    b.specularProbability = b.f90 == 0 ? 0 : (maximum(b.diffuse)==0 ? 1 : .5);
    return b;
}
float3 localAxis(float3 n)
{
    return normalize(cross(abs(n.z)<.99 ? float3(0,0,1) : float3(0,1,0),n));
}
// Heitz stretched-view disk construction. Below-horizon outcomes are null
// samples. Resampling them would require renormalizing the reflected PDF.
float3 visibleNormal(float3 v, float2 a, float2 u)
{
    float3 vh = normalize(float3(a*v.xy,v.z));
    float3 x = dot(vh.xy,vh.xy)>0 ? normalize(float3(-vh.y,vh.x,0)) : float3(1,0,0);
    float2 disk = sqrt(u.x)*float2(cos(2*PI*u.y),sin(2*PI*u.y));
    disk.y = lerp(sqrt(max(0,1-disk.x*disk.x)),disk.y,.5*(1+vh.z));
    float3 h = disk.x*x + disk.y*cross(vh,x) + sqrt(max(0,1-dot(disk,disk)))*vh;
    return normalize(float3(a*h.xy,max(h.z,0)));
}
bool supported(Reflection b, float3 l)
{
    return dot(b.ng,b.v)>0 && dot(b.n,b.v)>0 && dot(b.n,b.ng)>0 &&
           dot(b.ng,l)>0 && dot(b.n,l)>0;
}
// pR + pT leaves a cosine proposal for the residual dielectric base.
// Metallic coverage selects a conductor. The transmitting portion selects
// by microfacet Fresnel, the opaque portion by the ordinary 50:50 proposal.
float reflectionChance(Reflection b,float f)
{
    return lerp(lerp(.5,f,b.transmission),1.0,b.metal);
}
public float3 reflectedColor(Reflection b,float cosine)
{
    return lerp(b.opticalColor,fresnelSchlick(b.tint,1,cosine),b.metal);
}

public struct ScatteringValue
{
    public float3 f;
    public float pdf;
}
// Both continuous strategies use this evaluation, including the Jacobian.
// eta is incident/target. Folding a thin transmitted direction has unit
// Jacobian. Only solid transmission changes the optical medium.
ScatteringValue opticalValue(Reflection b,float3 l)
{
    ScatteringValue o={};
    float gv=dot(b.ng,b.v), gl=dot(b.ng,l);
    float nv=dot(b.n,b.v), signedL=dot(b.n,l);
    if (gv<=0 || nv<=0 || dot(b.ng,b.n)<=0 || signedL*gl<=0) return o;
    float nl=abs(signedL);
    bool through=gl<0;
    if (!through) {
        float unused;
        o.f=b.diffuse/PI*(1-b.reflectMass)*(1-dielectricFresnel(saturate(nl),b.eta,unused));
        o.pdf=(b.alpha>0 ? .5*(1-b.metal)*(1-b.transmission) : max(0,1-b.specularProbability))*nl/PI;
    }
    if (b.alpha>0) {
        bool bend=through && b.solid;
        float3 folded=through && !bend ? reflect(l,b.n) : l;
        float3 sum=bend ? b.eta*b.v+l : b.v+folded;
        float len2=dot(sum,sum);
        if (len2>0) {
            float3 h=sum*rsqrt(len2);
            if (dot(h,b.n)<0) h=-h;
            float vh=dot(b.v,h), lh=dot(folded,h);
            if (vh>0 && dot(h,b.n)>0 && (bend ? lh<0 : lh>0)) {
                float ct;
                float f=dielectricFresnel(saturate(vh),b.eta,ct);
                float3 color=interfaceColor(b,saturate(vh),ct,f);
                f=maximum(color);
                float a2=b.alpha*b.alpha;
                float d=ggxDistribution(a2,b.n,h);
                float sv=sqrt(a2+(1-a2)*nv*nv);
                float sl=sqrt(a2+(1-a2)*nl*nl);
                // G/(4 nv nl). KHR thin BTDF uses separable Smith.
                float vis=through && !bend ? 1/((nv+sv)*(nl+sl)) : .5/(nl*sv+nv*sl);
                // Relative to 1/(4 vh) for reflection, the refractive
                // change of variables is |lh| / |eta v + l|².
                float jac=bend ? 4*vh*abs(lh)/len2 : 1;
                float pt=(1-b.metal)*b.transmission*(1-f);
                o.pdf+=d*jac/(2*(nv+sv))*(through ? pt : reflectionChance(b,f));
                float3 response=through ? pt*b.tint*(bend ? b.eta*b.eta : 1) :
                    lerp(color,fresnelSchlick(b.tint,1,saturate(vh)),b.metal);
                o.f+=response*(d*vis*jac);
            }
        }
    }
    o.f*=min(1,nv/gv)*min(1,nl/abs(gl));
    return o;
}

Scatter sampleRough(Reflection b,float selectLobe,float2 u,float3 x,float3 y)
{
    Scatter s={};
    float pd=.5*(1-b.transmission)*(1-b.metal);
    if (selectLobe<pd) {
        s.diffuse=true;
        s.direction=normalize(sqrt(u.x)*(x*cos(2*PI*u.y)+y*sin(2*PI*u.y))+b.n*sqrt(1-u.x));
    } else {
        float3 local=visibleNormal(float3(dot(b.v,x),dot(b.v,y),dot(b.v,b.n)),float2(b.alpha),u);
        float3 h=normalize(x*local.x+y*local.y+b.n*local.z);
        float ci=saturate(dot(b.v,h)), ct;
        if (ci<=0) return s;
        float f=dielectricFresnel(ci,b.eta,ct);
        f=maximum(interfaceColor(b,ci,ct,f));
        s.transmitted=selectLobe>=1-(1-b.metal)*b.transmission*(1-f);
        float3 r=reflect(-b.v,h);
        if (!s.transmitted) s.direction=normalize(r);
        else if (b.solid) s.direction=normalize(b.eta*(ci*h-b.v)-ct*h);
        else s.direction=normalize(reflect(r,b.n));
    }
    // A wrong-side draw consumes its probability. Never relabel it.
    float side=s.transmitted ? -1 : 1;
    if (side*dot(b.ng,s.direction)<=0 || side*dot(b.n,s.direction)<=0) return s;
    s.pdf=1; // valid continuous proposal, evaluated below
    return s;
}

ScatteringValue opaqueValue(Reflection b,float3 l)
{
    ScatteringValue o={};
    if (!supported(b,l)) return o;
    float nv=saturate(dot(b.n,b.v)), nl=saturate(dot(b.n,l));
    float density=0;
    if (maximum(b.diffuse)>0)
        o.f=b.diffuse/PI*(1-dielectricBudget(b,nv))*(1-dielectricBudget(b,nl));
    if (b.alpha>0 && b.specularProbability>0) {
        float3 h=normalize(b.v+l);
        float d, sv, sl;
        if (b.axes.strength>0) {
            float3 t=b.axes.tangent, y=b.axes.bitangent;
            float2 a=b.axes.alpha;
            float3 m=float3(float2(dot(h,t),dot(h,y))/a,dot(h,b.n));
            float q=dot(m,m);
            d=1/(PI*a.x*a.y*q*q);
            sv=length(float3(a*float2(dot(b.v,t),dot(b.v,y)),nv));
            sl=length(float3(a*float2(dot(l,t),dot(l,y)),nl));
            density=d/(2*(nv+sv));
        } else {
            float a2=b.alpha*b.alpha;
            d=ggxDistribution(a2,b.n,h);
            sv=sqrt(nv*nv*(1-a2)+a2);
            sl=sqrt(nl*nl*(1-a2)+a2);
            // Preserve the original FP32 density order and unclamped view.
            float v=dot(b.n,b.v);
            density=d/(2*(v+sqrt(a2+(1-a2)*v*v)));
        }
        o.f+=d*(.5/(nl*sv+nv*sl))*baseFresnel(b,saturate(dot(h,b.v)));
    }
    o.pdf=lerp(dot(b.n,l)/PI,density,b.specularProbability);
    o.f=o.f*min(1,nv/dot(b.ng,b.v))*min(1,nl/dot(b.ng,l));
    return o;
}

Scatter sampleBase(Reflection b, float selectLobe, float2 u)
{
    Scatter s = {};
    if (dot(b.n,b.v)<=0 || dot(b.ng,b.v)<=0 || dot(b.ng,b.n)<=0) return s;
    float3 x = localAxis(b.n), y = cross(b.n,x);
    if (b.optical && b.alpha>0) return sampleRough(b,selectLobe,u,x,y);
    if (b.optical && selectLobe < b.specularProbability) {
        s.delta=true;
        float pr=lerp(b.reflectMass,1.0,b.metal);
        s.transmitted=selectLobe>=pr;
        s.mass=s.transmitted ? b.transmitMass : pr;
        if (!s.transmitted) {
            s.direction=normalize(reflect(-b.v,b.n));
            if (!supported(b,s.direction)) return s;
            float nv=saturate(dot(b.n,b.v));
            s.weight=reflectedColor(b,nv)/pr;
            if (any(b.n!=b.ng)) s.weight*=min(1,nv/dot(b.ng,b.v))*min(1,dot(b.ng,s.direction)/nv);
        } else {
            s.direction=-b.v;
            s.weight=b.tint; // (1-F) t C / p_t
            if (b.solid && b.eta!=1) {
                float3 tangent=dot(b.v,b.ng)*b.ng-b.v;
                s.direction=normalize(b.eta*tangent-b.cosT*b.ng);
                s.weight*=b.eta*b.eta;
            }
        }
        return s;
    }
    if (selectLobe < b.specularProbability) {
        if (b.alpha==0) {
            s.direction = normalize(reflect(-b.v,b.n));
            s.delta = true;
            if (supported(b,s.direction)) {
                s.mass = b.specularProbability;
                float nv = saturate(dot(b.v,b.n));
                s.weight = baseFresnel(b,nv)/s.mass *
                    min(1,nv/dot(b.ng,b.v))*min(1,dot(b.ng,s.direction)/nv);
            }
            return s;
        }
        if (b.axes.strength>0) { x=b.axes.tangent; y=b.axes.bitangent; }
        float3 h = visibleNormal(float3(dot(b.v,x),dot(b.v,y),dot(b.v,b.n)),
                                 b.axes.strength>0 ? b.axes.alpha : float2(b.alpha),u);
        s.direction = normalize(reflect(-b.v,normalize(x*h.x+y*h.y+b.n*h.z)));
    } else {
        s.diffuse=true;
        s.direction = normalize(sqrt(u.x)*(x*cos(2*PI*u.y)+y*sin(2*PI*u.y))+b.n*sqrt(1-u.x));
    }
    if (supported(b,s.direction)) s.pdf=1;
    return s;
}

// Evaluate and Pdf share the same half-vector, support and proposal weights.
// Never include discrete mass here, even at the exact mirror direction.
public ScatteringValue evaluateScattering(Reflection b,float3 l)
{
    ScatteringValue o;
    if (b.optical) o=opticalValue(b,l);
    else o=opaqueValue(b,l);
    if (b.sheenChance>0 && supported(b,l)) {
        float nv=saturate(dot(b.n,b.v)), nl=saturate(dot(b.n,l));
        float a=b.sheen.w*b.sheen.w;
        float d=charlieDistribution(b.n,normalize(b.v+l),a);
        float g=1/(1+sheenLambda(nv,a)+sheenLambda(nl,a));
        float e=max(b.sheenView,sheenBudget(nl,b.sheen.w));
        float projected=min(1,nv/dot(b.ng,b.v))*min(1,nl/dot(b.ng,l));
        float sheen=d*g*projected/(4*max(.001,nv)*max(.001,nl)*max(1,e));
        o.f=o.f*(1-sheenStrength(b.sheen.rgb)*min(1,e))+b.sheen.rgb*sheen;
        o.pdf=lerp(o.pdf,1/(2*PI),b.sheenChance);
    }
    if (b.coat>0) {
        o.f*=1-b.coat;
        o.pdf*=1-b.coat;
        float3 n=b.coatNormal;
        float nv=dot(n,b.v), nl=dot(n,l), gv=dot(b.ng,b.v), gl=dot(b.ng,l);
        if (b.coatAlpha>0 && nv>0 && nl>0 && gv>0 && gl>0 && dot(n,b.ng)>0) {
            float a2=b.coatAlpha*b.coatAlpha;
            float d=b.coat*ggxDistribution(a2,n,normalize(b.v+l));
            float sv=sqrt(a2+(1-a2)*nv*nv), sl=sqrt(a2+(1-a2)*nl*nl);
            o.f+=d*.5/(nl*sv+nv*sl)*min(1,nv/gv)*min(1,nl/gl);
            o.pdf+=d/(2*(nv+sv));
        }
    }
    return o;
}

public Scatter sampleReflection(Reflection b,float selectLobe,float2 u)
{
    Scatter s={};
    if (selectLobe<b.coat) {
        float3 n=b.coatNormal;
        float nv=dot(n,b.v), gv=dot(b.ng,b.v);
        if (nv<=0 || gv<=0 || dot(n,b.ng)<=0) return s;
        float3 h=n;
        if (b.coatAlpha>0) {
            float3 x=localAxis(n), y=cross(n,x);
            float3 m=visibleNormal(float3(dot(b.v,x),dot(b.v,y),nv),float2(b.coatAlpha),u);
            h=normalize(x*m.x+y*m.y+n*m.z);
        }
        s.direction=normalize(reflect(-b.v,h));
        float gl=dot(b.ng,s.direction);
        if (gl<=0 || dot(n,s.direction)<=0) return s;
        if (b.coatAlpha==0) {
            // Labelled discrete branches. Even for coincident mirrors the
            // branch response and proposal contain the identical coat share.
            s.delta=true;
            s.mass=b.coat;
            s.weight=min(1,nv/gv)*min(1,gl/nv);
            return s;
        }
    } else {
        float pick=(selectLobe-b.coat)/(1-b.coat);
        if (pick<b.sheenChance) {
            float3 x=localAxis(b.n), y=cross(b.n,x);
            s.direction=normalize(sqrt(1-u.x*u.x)*(x*cos(2*PI*u.y)+y*sin(2*PI*u.y))+u.x*b.n);
            if (!supported(b,s.direction)) return s;
        } else {
            s=sampleBase(b,(pick-b.sheenChance)/(1-b.sheenChance),u);
            if (s.delta) {
                s.mass*=(1-b.coat)*(1-b.sheenChance);
                if (b.sheenChance>0) {
                    // The base mirror has equal view and light cosines.
                    s.weight*=(1-sheenStrength(b.sheen.rgb)*min(1,b.sheenView))/(1-b.sheenChance);
                }
                return s;
            }
            if (s.pdf==0) return s;
        }
    }
    ScatteringValue o=evaluateScattering(b,s.direction);
    s.pdf=o.pdf;
    if (o.pdf>0) s.weight=o.f*(abs(dot(b.ng,s.direction))/o.pdf);
    return s;
}
