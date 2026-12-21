public float3 resolveShadingNormal(float3 N,float3 Ng,float3 V){
    // Raster coverage belongs to the geometric surface. Interpolated/mapped
    // normals must not turn a visible sample into a back-facing BRDF or send
    // its mirror direction beneath that surface. Rotate only as far toward Ng
    // as the geometric reflection horizon requires, in the original N/Ng plane.
    float a=dot(Ng,V),c=dot(N,Ng);
    if(a<=0||(c>0&&dot(reflect(-V,N),Ng)>=0))return N;
    float3 tangent=N-Ng*c;
    if(dot(tangent,tangent)<1e-12)return Ng;
    tangent=normalize(tangent);
    // For N(theta)=Ng*cos(theta)+T*sin(theta), R.Ng =
    // a*cos(2*theta)+b*sin(2*theta). Solve its first zero with stable
    // half angles (including b=0 and grazing a); no atan-axis ambiguity.
    float b=dot(tangent,V),h=length(float2(a,b)),co,si;
    if(b<=0){co=sqrt(.5*(1-b/h));si=a/(2*h*co);}
    else{si=sqrt(.5*(1+b/h));co=a/(2*h*si);}
    return normalize(Ng*co+tangent*si);
}
// Chiang et al. 2019, applied only to material-normal deviation from
// the continuous authored surface. It is identity for unmapped normals.
public float surfaceVisibility(float3 surfaceNormal,float3 N,float3 L){
    float cosine=dot(surfaceNormal,L);
    if(cosine<=0)return 0;
    float projected=dot(N,L)*dot(surfaceNormal,N);
    if(cosine>=projected)return 1;
    float g=cosine/projected;
    return g*(1+g*(1-g));
}
public float3x3 derivativeFrame(float3x3 fallbackFrame,float3 positionDx,float3 positionDy,float2 uvDx,float2 uvDy){
    float determinant=uvDx.x*uvDy.y-uvDx.y*uvDy.x;
    float3 normal=fallbackFrame[2];
    float3 axisU=(positionDx*uvDy.y-positionDy*uvDx.y)*sign(determinant);
    float3 axisV=(positionDy*uvDx.x-positionDx*uvDy.x)*sign(determinant);
    axisU-=normal*dot(axisU,normal);
    if(dot(axisU,axisU)<=1e-24 || dot(axisV,axisV)<=1e-24) return fallbackFrame;
    float3 tangent=normalize(axisU), bitangent=cross(normal,tangent);
    return float3x3(tangent,dot(bitangent,axisV)<0?-bitangent:bitangent,normal);
}

// Store axes as rows. Slang mul(local, frame) reconstructs the world vector.
public float3x3 tangentBasis(float3 N, float4 tangent, out bool collapsed)
{
    const float tolerance = 8.0 * 1.1920928955078125e-7;
    float3 projected = tangent.xyz - N*dot(tangent.xyz,N);
    float length2 = dot(projected,projected);
    collapsed = length2 <= tolerance*tolerance || abs(tangent.w) <= tolerance;
    float3 T = projected * (collapsed ? 0.0 : rsqrt(length2));
    return float3x3(T,cross(N,T)*tangent.w,N);
}

public float3 mappedNormal(float3 fallback, float3x3 frame, float3 texel, float scale)
{
    float3 n = texel * 2 - 1;
    n.xy *= scale;
    if (dot(n,n) > 1e-12 && any(frame[0] != float3(0)))
        return normalize(mul(normalize(n),frame));
    return fallback;
}

public float3 decodeCoatNormal(float3 fallback, float3x3 frame, float3 texel, float scale, bool reverse)
{
    float3 n = texel * 2 - 1;
    float largest = max(max(abs(n.x),abs(n.y))*abs(scale),abs(n.z));
    if (largest <= 0 || !any(frame[0] != float3(0))) return fallback;
    n.xy = (n.xy * scale)/largest;
    n.z /= largest;
    float3 mapped = normalize(mul(n,frame));
    return reverse ? -mapped : mapped;
}
