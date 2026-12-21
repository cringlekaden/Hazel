import Scattering;
import RasterEnergy;
import Frames;

// Unit directions from the receiver. The oriented great-circle edge contributes
// half this vector to the integral of L dω by Stokes' theorem.
float3 edgeMoment(float3 a, float3 b)
{
    float3 axis = cross(a,b);
    float s = length(axis);
    return axis * (atan2(s,dot(a,b)) / max(s,1e-20));
}

float3 safeDirection(float3 v)
{
    return v * rsqrt(max(dot(v,v),1e-30));
}

// Stretch the half-vector, not the emitter. With Q = normalize(Ht + α Hn),
// D_GGX(H) NoH dωH = NoQ dωQ / π. The reflection Jacobian dωL/dωH
// is 4 VoH. The curved outline in Q is approximated by short spherical arcs.
float3 warpHalf(float3 L, float3 N, float3 V, float alpha)
{
    float3 h = V + L;
    return safeDirection(h + N*((alpha-1)*dot(N,h)));
}

// Integrate projected area exactly on each warped triangle. Evaluate its
// smoother residual (Schlick, correlated Smith and Jacobian) at the centroid.
float3 residual(float3 q, float3 N, float3 V, float nv, float alpha, float smithV,
                float3 f0, float f90, float3 surfaceNormal)
{
    float3 H = safeDirection(alpha*q + N*((1-alpha)*dot(N,q)));
    float nh = dot(N,H), vh = saturate(dot(V,H));
    float nl = 2*nh*vh-nv;
    if (nl<=0) return float3(0);
    float visibility = surfaceVisibility(surfaceNormal,N,2*vh*H-V);
    float smithL = sqrt(nl*nl*(1-alpha*alpha)+alpha*alpha);
    return fresnelSchlick(f0,f90,vh) * (visibility*2*nl*vh/(nh*(nl*smithV+nv*smithL)));
}

public float3 rectangleResponse(float3 delta, float3 x, float3 y, float3 N, float3 V,
    float3 surfaceNormal, float roughness, float3 f0, float f90, float3 base, float metal,
    SurfaceEnergy energy, float transmission, bool singleOnly, out float3 diffuse)
{
    diffuse = float3(0);
    float nv = saturate(dot(N,V));
    if (nv<=1e-6 || dot(N,delta)+abs(dot(N,x))+abs(dot(N,y))<=0) return float3(0);

    // One clipping plane cuts a convex quad into at most five vertices.
    float3 polygon[5];
    int count = 0;
    float3 prev = delta-x+y, sum = float3(0);
    float side = dot(N,prev);
    [unroll] for (int i=0; i<4; ++i) {
        float3 p = delta + ((i==1 || i==2) ? x : -x) + (i>=2 ? y : -y);
        float nextSide = dot(N,p);
        if ((side>0)!=(nextSide>0)) {
            float3 intersection = safeDirection(lerp(prev,p,side/(side-nextSide)));
            polygon[count++] = intersection;
            sum += intersection;
        }
        if (nextSide>0) {
            float3 direction = safeDirection(p);
            polygon[count++] = direction;
            sum += direction;
        }
        prev = p;
        side = nextSide;
    }
    if (count<3) return float3(0);

    float alpha = roughness*roughness;
    float smithV = sqrt(nv*nv*(1-alpha*alpha)+alpha*alpha);
    float3 center = warpHalf(safeDirection(sum),N,V,alpha);
    float3 L = polygon[count-1];
    float3 q = warpHalf(L,N,V,alpha);
    float3 radial = edgeMoment(center,q);
    float3 moment = float3(0), glossy = float3(0);
    // Subdivide twice more near grazing, where the half-vector turns fastest.
    // Grow the additional arcs continuously from the midpoint.
    float spread = .25*(1-smoothstep(.36,.6,nv));
    int segments = spread>0 ? 4 : 2;
    for (int j=0; j<count; ++j) {
        float3 end = polygon[j];
        moment += edgeMoment(L,end);
        for (int k=0; k<segments; ++k) {
            float t = (k==segments-1) ? 1 : .5+(k-1)*spread;
            float3 u = warpHalf(safeDirection(lerp(L,end,t)),N,V,alpha);
            float3 next = edgeMoment(center,u);
            float projected = dot(N,radial+edgeMoment(q,u)-next);
            glossy += projected*residual(center+q+u,N,V,nv,alpha,smithV,f0,f90,surfaceNormal);
            radial = next;
            q = u;
        }
        L = end;
    }
    glossy = saturate(glossy/(2*PI));
    if (singleOnly) return glossy;

    // Base isotropic reflection. Evaluate the incident energy split at the
    // polygon's mean direction and integrate its cosine factor analytically.
    float3 incident = safeDirection(moment);
    float cone = saturate(dot(N,moment)/(2*PI))*surfaceVisibility(surfaceNormal,N,incident);
    float2 ab = sampleBRDF(saturate(dot(N,incident)),roughness).rg;
    float missing = max(1-ab.x-ab.y,0);
    if (energy.diffuseAverage>0) {
        float shape = dot(energy.diffuseAB,ab)+energy.diffuseK*missing;
        diffuse = base*((1-metal)*(1-transmission)*cone*energy.diffuseScale*
                        energy.diffuseShape*shape/energy.diffuseAverage);
    }
    float3 multiple = energy.missingAverage>0 ?
        energy.multipleFresnel*(cone*energy.missingView*missing/energy.missingAverage) : float3(0);
    return diffuse+multiple+glossy;
}
