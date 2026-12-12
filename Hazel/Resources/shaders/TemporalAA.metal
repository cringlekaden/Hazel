#include <metal_stdlib>
using namespace metal;
struct TemporalConstants { float4 extentJitter; uint4 options; float4x4 skyMotion; };
float3 compressHDR(float3 c) { c=max(c,0.f);return c*(1.f/(1+dot(c,float3(.2126f,.7152f,.0722f)))); }
float3 expandHDR(float3 c) { return max(c,0.f)*(1.f/max(1-dot(c,float3(.2126f,.7152f,.0722f)),1e-5f)); }
float3 toYCoCg(float3 c) { return float3(dot(c,float3(.25f,.5f,.25f)),c.r*.5f-c.b*.5f,-c.r*.25f+c.g*.5f-c.b*.25f); }
float3 fromYCoCg(float3 c) { return float3(c.x+c.y-c.z,c.x+c.z,c.x-c.y-c.z); }
uint2 boundPixel(int2 p,uint2 size) { return uint2(clamp(p,int2(0),int2(size)-1)); }
float cubic(float x) { x=abs(x);return x<1 ? 1.5f*x*x*x-2.5f*x*x+1 : x<2 ? -.5f*x*x*x+2.5f*x*x-4*x+2 : 0; }
kernel void temporalResolve(constant TemporalConstants& c [[buffer(0)]],
    texture2d<float,access::read> current [[texture(0)]],
    texture2d<float,access::read> motion [[texture(1)]],
    texture2d<float,access::read> depth [[texture(2)]],
    texture2d<float,access::read> history [[texture(3)]],
    texture2d<int,access::read> ids [[texture(5)]],
    texture2d<int,access::read> oldIDs [[texture(6)]],
    texture2d<float,access::write> result [[texture(7)]],
    texture2d<float,access::write> display [[texture(8)]],
    texture2d<float,access::read> jitterDepth [[texture(9)]],
    texture2d<int,access::read> jitterIDs [[texture(10)]],
    texture2d<int,access::write> resultIDs [[texture(11)]], uint2 p [[thread_position_in_grid]])
{
    uint2 size=uint2(c.extentJitter.xy);
    if(any(p>=size))return;
    float2 uv=(float2(p)+.5f)/float2(size),samplePosition=float2(p)+c.extentJitter.zw;
    int id=ids.read(p).x;
    float d=depth.read(p).x;
    int2 base=int2(floor(samplePosition));
    float2 fraction=samplePosition-float2(base);
    float4 wx=float4(cubic(fraction.x+1),cubic(fraction.x),cubic(fraction.x-1),cubic(fraction.x-2));
    float4 wy=float4(cubic(fraction.y+1),cubic(fraction.y),cubic(fraction.y-1),cubic(fraction.y-2));
    float3 minimumRGB=float3(1e30f),maximumRGB=0;
    float alphaSum=0,minimumAlpha=1e30f,maximumAlpha=-1e30f;
    float3 sum=0,lo=float3(1e30f),hi=float3(-1e30f),mean=0,moment=0;
    float weights=0,count=0,surfaceWeight=0,totalWeight=0;
    // Reconstruct jittered radiance at the stable output grid. Cross-surface
    // samples encode silhouette coverage; IDs/depth remain unfiltered separately.
    // Fixed tap loops let the compiler specialize the weights and tap tests.
    #pragma unroll
    for(int y=-1;y<=2;++y)
    #pragma unroll
    for(int x=-1;x<=2;++x) {
        uint2 q=boundPixel(base+int2(x,y),size);
        float4 radiance=current.read(q);
        float3 color=radiance.rgb;
        if(!all(isfinite(color)))continue;
        float w=wx[x+1]*wy[y+1];
        minimumRGB=min(minimumRGB,color);maximumRGB=max(maximumRGB,color);
        sum+=color*w;weights+=w;
        alphaSum+=radiance.a*w;minimumAlpha=min(minimumAlpha,radiance.a);maximumAlpha=max(maximumAlpha,radiance.a);
        totalWeight+=abs(w);
        // With Less depth and a -1 clear, every other exact ID implies geometry.
        if(jitterIDs.read(q).x==id && (id!=-1 || d>=1 || jitterDepth.read(q).x<1))surfaceWeight+=abs(w);
        if(x<=1 && y<=1) {
            float3 v=toYCoCg(compressHDR(color));lo=min(lo,v);hi=max(hi,v);mean+=v;moment+=v*v;count+=1;
        }
    }
    float3 now=weights>.01f?max(sum*(1.f/weights),0.f):max(current.read(p).rgb,0.f);
    if(!all(isfinite(now)))now=0;
    if(weights>.01f)now=clamp(now,minimumRGB,maximumRGB);
    // Alpha remains current spatial coverage. History alpha stores depth;
    // preserve fractional backgrounds for the later world-2D composition.
    float alpha=weights>.01f?clamp(alphaSum/weights,minimumAlpha,maximumAlpha):current.read(p).a;
    float3 currentColor=toYCoCg(compressHDR(now));
    float3 resolved=now;
    if(count>0) {
        currentColor=clamp(currentColor,lo,hi); // Bound cubic ringing, retain the current highlight.
        float inverseCount=1.f/count;mean*=inverseCount;
        float3 sigma=sqrt(max(moment*inverseCount-mean*mean,0.f));
        lo=max(lo,mean-1.25f*sigma);hi=min(hi,mean+1.25f*sigma);
    } else lo=hi=currentColor;
    // A reconstructed silhouette pixel contains foreground coverage even when
    // its unjittered centre hits the background. Follow the closest surface's
    // motion on both sides of that edge. These proxy IDs/depth belong only to
    // history; presentation/picking retain the original unfiltered attachments.
    uint2 velocityPixel=p;float historyDepth=d;
    #pragma unroll
    for(int y=-1;y<=1;++y)
    #pragma unroll
    for(int x=-1;x<=1;++x) {
        uint2 q=boundPixel(int2(p)+int2(x,y),size);float z=depth.read(q).x;
        if(z<historyDepth){historyDepth=z;velocityPixel=q;}
    }
    int historyID=all(velocityPixel==p)?id:ids.read(velocityPixel).x;
    // A neighboring history tap lies at a different depth on a sloped face.
    // Bound that expected variation using only the same current surface ID;
    // background/other objects must not inflate the disocclusion tolerance.
    float depthSpan=0;
    // If the closest 3x3 depth is sky, every depth in this same footprint
    // is >=1, so the slope scan cannot contribute.
    if(historyDepth<1) {
        #pragma unroll
        for(int y=-1;y<=1;++y)
        #pragma unroll
        for(int x=-1;x<=1;++x) {
            uint2 q=boundPixel(int2(velocityPixel)+int2(x,y),size);float z=depth.read(q).x;
            if(z<1 && ids.read(q).x==historyID)depthSpan=max(depthSpan,abs(z-historyDepth));
        }
    }
    depthSpan*=2; // Cubic history support reaches two pixels from its anchor.
    float4 previous=motion.read(velocityPixel);
    previous.xy+=uv-(float2(velocityPixel)+.5f)/float2(size);
    bool sky=historyDepth>=1;
    if(sky) {
        float4 h=c.skyMotion*float4(uv*2-1,1,1);
        previous=float4(h.xy/max(h.w,1e-10f)*.5f+.5f,1,c.options.z==1 && h.w>0?1.f:0.f);
        if(c.options.z==2)previous=float4(uv,1,1);
    }
    float2 oldUV=previous.xy;
    bool valid=c.options.x && previous.w>.5f && previous.z>=0 && (sky || previous.z<1) &&
        all(oldUV>=0) && all(oldUV<1) && count>0;
    float3 past=0;
    float accepted=0,historyWeight=0;
    if(valid) {
        float2 oldPosition=oldUV*float2(size)-.5f;
        int2 b=int2(floor(oldPosition));float2 f=fract(oldPosition);
        float4 hx=float4(cubic(f.x+1),cubic(f.x),cubic(f.x-1),cubic(f.x-2));
        float4 hy=float4(cubic(f.y+1),cubic(f.y),cubic(f.y-1),cubic(f.y-2));
        // Repeated bilinear history interpolation diffuses a moving edge every
        // frame. Reconstruct it with the same bounded cubic kernel as current
        // radiance, retaining per-tap disocclusion tests. Central bilinear
        // support still determines validity, independently of signed weights.
        #pragma unroll
        for(int y=-1;y<=2;++y)
        #pragma unroll
        for(int x=-1;x<=2;++x) {
            int2 q=b+int2(x,y);if(any(q<0)||any(q>=int2(size)))continue;
            float4 sample=history.read(uint2(q));float z=sample.a;
            if(oldIDs.read(uint2(q)).x!=historyID || abs(z-previous.z)>max(max(2e-5f,.002f*(1-previous.z)),depthSpan))continue;
            float w=hx[x+1]*hy[y+1];
            float3 h=sample.rgb;
            if(!all(isfinite(h)))continue;
            past+=h*w;historyWeight+=w;
            if(x>=0&&x<=1&&y>=0&&y<=1)accepted+=(x?f.x:1-f.x)*(y?f.y:1-f.y);
        }
    }
    valid=valid && accepted>.5f && historyWeight>.5f;
    float contribution=0;
    if(valid) {
        past*=1.f/historyWeight;
        float3 h=toYCoCg(compressHDR(past));
        // Clip toward the variance-box centre, preserving chroma direction.
        float3 centre=(lo+hi)*.5f,extent=max((hi-lo)*.5f,1e-5f),delta=h-centre;
        float3 distance=abs(delta)/extent;
        float scale=max(max(distance.x,distance.y),distance.z);
        h=centre+delta/max(scale,1.f);
        float speed=length((uv-oldUV)*float2(size));
        float luminance=dot(now,float3(.2126f,.7152f,.0722f));
        float oldLuminance=dot(past,float3(.2126f,.7152f,.0722f));
        // Coverage changes across a sampled silhouette are the signal TAA must
        // integrate, not a lighting discontinuity. React only to changes beyond
        // the current neighbourhood's contrast; flat HDR changes remain reactive.
        float change=max(max(abs(h.x-currentColor.x)-(hi.x-lo.x),0.f)/max(max(h.x,currentColor.x),.05f),
            max(abs(luminance-oldLuminance)-dot(maximumRGB-minimumRGB,float3(.2126f,.7152f,.0722f)),0.f)/max(max(luminance,oldLuminance),.05f));
        float coverage=surfaceWeight/max(totalWeight,1e-5f);
        // Stationary subpixel coverage needs the full accumulation weight.
        // Fade in the moving-edge response over 1/16 pixel per frame.
        float edgeResponse=mix(1.f,mix(.7f,1.f,coverage),saturate(speed*16));
        // Shorten feedback with pixel motion so recursive reconstruction does
        // not widen moving edges after valid sloped history is restored.
        contribution=clamp(.92f-speed*.1f,.65f,.92f)*accepted*(1-saturate(change*2))*edgeResponse;
        // Accumulate original scene-linear HDR. Compressed coordinates guide
        // clipping/response only; avoid imposing the inverse transform's finite
        // precision ceiling on current radiance or an already in-range history.
        float3 clipped=scale<=1.f?past:expandHDR(fromYCoCg(h));
        // The clipping-coordinate epsilon must not admit a visibly different
        // bright history when a flat HDR neighbourhood has a zero-width box.
        clipped=clamp(clipped,minimumRGB,maximumRGB);
        resolved=mix(now,clipped,contribution);
    }
    if(!all(isfinite(resolved)))resolved=now;
    result.write(float4(resolved,historyDepth),p);
    resultIDs.write(int4(historyID),p);
    float3 debug=resolved;
    if(c.options.y==1)debug=float3(.5f+(uv-oldUV)*float2(size)/32,0);
    if(c.options.y==2)debug=float3(c.extentJitter.zw+.5f,0);
    if(c.options.y==3)debug=valid?float3(0,1,0):float3(1,0,0);
    if(c.options.y==4)debug=float3(contribution);
    if(c.options.y==5)debug=min(resolved,1.f);
    if(c.options.y==6 || c.options.y==7)debug=current.read(p).rgb;
    display.write(float4(debug,alpha),p);
}

// The source contains four independently lit subpixels. Integrate
// scene-linear RGBA before any nonlinear camera or display operation.
kernel void spatialResolve(texture2d<float, access::read> current [[texture(0)]],
                           texture2d<float, access::write> output [[texture(1)]],
                           uint2 pixel [[thread_position_in_grid]])
{
    if (pixel.x >= output.get_width() || pixel.y >= output.get_height())
        return;
    const uint2 origin = pixel * 2;
    output.write(current.read(origin) * .25f +
                 current.read(origin + uint2(1, 0)) * .25f +
                 current.read(origin + uint2(0, 1)) * .25f +
                 current.read(origin + uint2(1, 1)) * .25f, pixel);
}

// Single shaded raster with independent temporal support for two visible
// contributors. History stores an uncomposited sample for the center owner.
struct CoverageSurface {
    float3 radiance;
    float3 minimum;
    float3 maximum;
    float weight;
    float depth;
    int identity;
    float alpha;
};

bool sameCoverageSurface(int a, float az, int b, float bz)
{
    return a == b && (az >= 1) == (bz >= 1);
}

bool sameFootprintSurface(int a, float az, int b, float bz)
{
    return sameCoverageSurface(a,az,b,bz) &&
        abs(az-bz) <= max(4e-5f,.008f * (1.f-min(az,bz)));
}

void addCoverageSample(thread CoverageSurface& surface, float3 color, float weight, float alpha)
{
    surface.radiance += color * weight;
    surface.minimum = min(surface.minimum, color);
    surface.maximum = max(surface.maximum, color);
    surface.weight += weight;
    surface.alpha += alpha * weight;
}

bool reprojectCoverage(CoverageSurface surface, float2 uv, uint2 p, uint2 size,
    constant TemporalConstants& c, texture2d<float,access::read> motion,
    texture2d<float,access::read> depth, texture2d<int,access::read> ids,
    thread float4& previous, thread float& depthTolerance)
{
    const bool sky = surface.depth >= 1;
    depthTolerance = max(2e-5f, .002f * (1 - surface.depth));
    if (sky) {
        if (!c.options.z) return false;
        const float4 h=c.skyMotion*float4(uv*2-1,1,1);
        previous = c.options.z == 2 ? float4(uv,1,1) :
            float4(h.xy/max(h.w,1e-10f)*.5f+.5f,1,h.w>0 ? 1.f : 0.f);
    } else {
        uint2 anchor = p;
        float anchorDepth = depth.read(p).x;
        if (!sameCoverageSurface(surface.identity,surface.depth,ids.read(p).x,anchorDepth)) {
            float difference = 1e30f;
            for (int y=-1; y<=1; ++y) for (int x=-1; x<=1; ++x) {
                const uint2 q = boundPixel(int2(p)+int2(x,y),size);
                const float d = depth.read(q).x;
                const float error = abs(d-surface.depth);
                if (error < difference && sameCoverageSurface(surface.identity,surface.depth,ids.read(q).x,d)) {
                    difference = error;
                    anchorDepth = d;
                    anchor = q;
                }
            }
            if (difference > depthTolerance * 6) return false;
        }
        previous = motion.read(anchor);
        previous.xy += (float2(p)-float2(anchor))/float2(size);
        // Neighboring taps on the same sloped surface may differ in depth.
        const int2 axes[4] = {int2(-1,0),int2(1,0),int2(0,-1),int2(0,1)};
        for (int j=0; j<4; ++j) {
            const uint2 q=boundPixel(int2(anchor)+axes[j],size);
            const float z=depth.read(q).x;
            if (sameCoverageSurface(surface.identity,surface.depth,ids.read(q).x,z))
                depthTolerance=max(depthTolerance,min(abs(z-anchorDepth)*2,depthTolerance*4));
        }
    }
    if (previous.w < .5f || previous.z < 0 || (!sky && previous.z >= 1) ||
        any(previous.xy < 0) || any(previous.xy >= 1)) return false;

    return true;
}

float3 accumulateSurface(CoverageSurface surface, float2 uv, uint2 p, uint2 size,
    constant TemporalConstants& c, texture2d<float,access::read> motion,
    texture2d<float,access::read> depth, texture2d<int,access::read> ids,
    texture2d<float,access::read> history, texture2d<int,access::read> oldIDs,
    thread float& feedback)
{
    const float3 now = surface.radiance / max(surface.weight, 1e-6f);
    feedback = 0;
    if (!c.options.x || surface.weight <= 1e-6f) return now;
    float4 previous;
    float depthTolerance;
    if (!reprojectCoverage(surface,uv,p,size,c,motion,depth,ids,previous,depthTolerance)) return now;

    const float2 oldPosition = previous.xy * float2(size) - .5f;
    const int2 origin = int2(floor(oldPosition));
    const float2 t = fract(oldPosition);
    float accepted = 0;
    float3 past = 0;
    for (int y=0; y<2; ++y) for (int x=0; x<2; ++x) {
        const int2 q=origin+int2(x,y);
        if (any(q<0) || any(q>=int2(size))) continue;
        const float4 h=history.read(uint2(q));
        if (h.a<0 || !sameCoverageSurface(surface.identity,surface.depth,oldIDs.read(uint2(q)).x,h.a) ||
            abs(h.a-previous.z)>depthTolerance || !all(isfinite(h.rgb))) continue;
        const float w=(x?t.x:1-t.x)*(y?t.y:1-t.y);
        past+=h.rgb*w;
        accepted+=w;
    }
    if (accepted < .33f) return now;
    past /= accepted;

    // Shading agreement uses radiance from this owner only. A change in
    // coverage of another sample must never grant this history permission.
    const float3 luma=float3(.2126f,.7152f,.0722f);
    const float lower=dot(surface.minimum,luma), upper=dot(surface.maximum,luma);
    const float oldLuma=dot(past,luma), nowLuma=dot(now,luma);
    const float luminanceError=max(max(lower-oldLuma,oldLuma-upper),0.f)/max(max(oldLuma,nowLuma),.05f);
    const float3 range=surface.maximum-surface.minimum;
    const float3 padding=.04f * surface.maximum + .15f * range + .002f;
    const float3 bounded=clamp(past,max(surface.minimum-padding,0.f),surface.maximum+padding);
    const float3 chromaDelta=toYCoCg(compressHDR(past))-toYCoCg(compressHDR(bounded));
    const float chromaError=length(chromaDelta.yz);
    const float speed=length((uv-previous.xy)*float2(size));
    feedback=clamp(.86f-.07f*speed,.52f,.86f)*accepted*
        (1-saturate(luminanceError*1.8f+chromaError*4));
    return mix(now,bounded,feedback);
}

kernel void temporalCoverageResolve(constant TemporalConstants& c [[buffer(0)]],
    texture2d<float,access::read> current [[texture(0)]],
    texture2d<float,access::read> motion [[texture(1)]],
    texture2d<float,access::read> depth [[texture(2)]],
    texture2d<float,access::read> history [[texture(3)]],
    texture2d<int,access::read> ids [[texture(5)]],
    texture2d<int,access::read> oldIDs [[texture(6)]],
    texture2d<float,access::write> result [[texture(7)]],
    texture2d<float,access::write> display [[texture(8)]],
    texture2d<float,access::read> jitterDepth [[texture(9)]],
    texture2d<int,access::read> jitterIDs [[texture(10)]],
    texture2d<int,access::write> resultIDs [[texture(11)]], uint2 p [[thread_position_in_grid]])
{
    const uint2 size=uint2(c.extentJitter.xy);
    if (any(p>=size)) return;
    const uint2 sourceSize(current.get_width(),current.get_height());
    const float2 uv=(float2(p)+.5f)/float2(size);
    const float2 pixel=uv*float2(sourceSize)-.5f+c.extentJitter.zw;
    const int2 origin=int2(floor(pixel));
    const float2 t=fract(pixel);
    const float centerDepth=depth.read(p).x;
    const int centerID=ids.read(p).x;
    CoverageSurface center={float3(0),float3(1e30f),float3(0),0,centerDepth,centerID,0};
    CoverageSurface other={float3(0),float3(1e30f),float3(0),0,-1,-1,0};
    float3 residual=0;
    float alpha=0;
    for (int y=0; y<2; ++y) for (int x=0; x<2; ++x) {
        const uint2 q=boundPixel(origin+int2(x,y),sourceSize);
        const float w=(x?t.x:1-t.x)*(y?t.y:1-t.y);
        if (w<=1e-7f) continue;
        const float4 color=current.read(q);
        const float3 rgb=all(isfinite(color.rgb)) ? max(color.rgb,0.f) : float3(0);
        const float z=jitterDepth.read(q).x;
        const int owner=jitterIDs.read(q).x;
        alpha+=color.a*w;
        if (sameFootprintSurface(center.identity,center.depth,owner,z)) {
            addCoverageSample(center,rgb,w,color.a);
        } else {
            if (other.depth < 0) { other.depth=z; other.identity=owner; }
            if (sameFootprintSurface(other.identity,other.depth,owner,z))
                addCoverageSample(other,rgb,w,color.a);
            else
                residual+=rgb*w;
        }
    }

    float centerFeedback=0, otherFeedback=0;
    const float3 foreground=accumulateSurface(center,uv,p,size,c,motion,depth,ids,history,oldIDs,centerFeedback);
    float3 radiance=foreground*center.weight+residual;
    if (other.weight>1e-6f)
        radiance+=accumulateSurface(other,uv,p,size,c,motion,depth,ids,history,oldIDs,otherFeedback)*other.weight;
    result.write(float4(foreground,center.weight>1e-6f ? centerDepth : -1.f),p);
    resultIDs.write(int4(centerID),p);
    if(c.options.y==1)radiance=float3(.5f+(uv-motion.read(p).xy)*float2(size)/32,0);
    if(c.options.y==2)radiance=float3(c.extentJitter.zw+.5f,0);
    if(c.options.y==3)radiance=max(centerFeedback,otherFeedback)>0?float3(0,1,0):float3(1,0,0);
    if(c.options.y==4)radiance=float3(centerFeedback*center.weight+otherFeedback*other.weight);
    if(c.options.y==5)radiance=min(radiance,1.f);
    if(c.options.y==6)radiance=current.read(boundPixel(int2(round(pixel)),sourceSize)).rgb;
    display.write(float4(radiance,alpha),p);
}

struct CoverageReconstruction {
    float3 radiance;
    float weight;
    float feedback;
    float historyWeight;
};

CoverageReconstruction reconstructLayer(CoverageSurface surface, float2 uv, uint2 p, uint2 size,
    constant TemporalConstants& c, texture2d<float,access::read> motion,
    texture2d<float,access::read> depth, texture2d<int,access::read> ids,
    texture2d<float,access::read> history, texture2d<int,access::read> oldIDs,
    texture2d<float,access::read> secondary, texture2d<int,access::read> secondaryIDs,
    texture2d<float,access::read> oldCoverage)
{
    CoverageReconstruction output={surface.radiance/max(surface.weight,1e-6f),surface.weight,0,0};
    if (!c.options.x || surface.weight<=1e-6f) return output;

    float4 previous;
    float depthTolerance;
    if (!reprojectCoverage(surface,uv,p,size,c,motion,depth,ids,previous,depthTolerance)) return output;
    const float2 position=previous.xy*float2(size)-.5f;
    const int2 origin=int2(floor(position));
    const float2 t=fract(position);
    float3 past=0;
    float pastWeight=0, validWeight=0, footprintWeight=0;
    for (int y=0; y<2; ++y) for (int x=0; x<2; ++x) {
        const int2 q=origin+int2(x,y);
        if (any(q<0) || any(q>=int2(size))) continue;
        const uint2 pixel=uint2(q);
        const float w=(x?t.x:1-t.x)*(y?t.y:1-t.y);
        const float2 occupancy=oldCoverage.read(pixel).xy;
        footprintWeight+=w;
        for (int layer=0; layer<2; ++layer) {
            const float4 h=layer ? secondary.read(pixel) : history.read(pixel);
            if (h.a<0 || abs(h.a-previous.z)>depthTolerance || !all(isfinite(h.rgb))) continue;
            const int owner=layer ? secondaryIDs.read(pixel).x : oldIDs.read(pixel).x;
            if (!sameCoverageSurface(surface.identity,surface.depth,owner,h.a)) continue;
            past+=h.rgb*(occupancy[layer]*w);
            pastWeight+=occupancy[layer]*w;
            validWeight+=w;
        }
    }
    if (pastWeight<.04f || validWeight<.25f || footprintWeight<=0) return output;
    past/=pastWeight;
    output.historyWeight=saturate(pastWeight/footprintWeight);

    const float3 luma=float3(.2126f,.7152f,.0722f);
    const float oldLuma=dot(past,luma), newLuma=dot(output.radiance,luma);
    const float3 span=surface.maximum-surface.minimum;
    const float relativeError=max(abs(oldLuma-newLuma)-dot(span,luma),0.f)/max(max(oldLuma,newLuma),.05f);
    const float3 padding=.10f*surface.maximum+.22f*span+.002f;
    const float3 bounded=clamp(past,max(surface.minimum-padding,0.f),surface.maximum+padding);
    const float speed=length((uv-previous.xy)*float2(size));
    output.feedback=clamp(.88f-.08f*speed,.50f,.88f)*min(validWeight,1.f)*(1-saturate(relativeError*1.8f));
    output.radiance=mix(output.radiance,bounded,output.feedback);
    return output;
}

kernel void temporalLayeredResolve(constant TemporalConstants& c [[buffer(0)]],
    texture2d<float,access::read> current [[texture(0)]],
    texture2d<float,access::read> motion [[texture(1)]],
    texture2d<float,access::read> depth [[texture(2)]],
    texture2d<float,access::read> history [[texture(3)]],
    texture2d<int,access::read> ids [[texture(5)]],
    texture2d<int,access::read> oldIDs [[texture(6)]],
    texture2d<float,access::write> result [[texture(7)]],
    texture2d<float,access::write> display [[texture(8)]],
    texture2d<float,access::read> jitterDepth [[texture(9)]],
    texture2d<int,access::read> jitterIDs [[texture(10)]],
    texture2d<int,access::write> resultIDs [[texture(11)]],
    texture2d<float,access::read> secondary [[texture(12)]],
    texture2d<int,access::read> secondaryIDs [[texture(13)]],
    texture2d<float,access::read> oldCoverage [[texture(14)]],
    texture2d<float,access::write> resultSecondary [[texture(15)]],
    texture2d<int,access::write> resultSecondaryIDs [[texture(16)]],
    texture2d<float,access::write> resultCoverage [[texture(17)]], uint2 p [[thread_position_in_grid]])
{
    const uint2 size=uint2(c.extentJitter.xy);
    if(any(p>=size))return;
    const uint2 sourceSize(current.get_width(),current.get_height());
    const float2 uv=(float2(p)+.5f)/float2(size);
    const float2 pixel=uv*float2(sourceSize)-.5f+c.extentJitter.zw;
    const int2 origin=int2(floor(pixel));
    const float2 t=fract(pixel);
    const float centerDepth=depth.read(p).x;
    const int centerID=ids.read(p).x;
    CoverageSurface center={float3(0),float3(1e30f),float3(0),0,centerDepth,centerID,0};
    CoverageSurface other={float3(0),float3(1e30f),float3(0),0,-1,-1,0};
    float3 residual=0;
    float alpha=0;
    for (int y=0; y<2; ++y) for (int x=0; x<2; ++x) {
        const uint2 q=boundPixel(origin+int2(x,y),sourceSize);
        const float w=(x?t.x:1-t.x)*(y?t.y:1-t.y);
        if (w<=1e-7f) continue;
        const float4 color=current.read(q);
        const float3 rgb=all(isfinite(color.rgb)) ? max(color.rgb,0.f) : float3(0);
        const float z=jitterDepth.read(q).x;
        const int owner=jitterIDs.read(q).x;
        alpha+=color.a*w;
        if (sameFootprintSurface(center.identity,center.depth,owner,z)) {
            addCoverageSample(center,rgb,w,color.a);
        } else {
            if (other.depth<0) { other.depth=z; other.identity=owner; }
            if (sameFootprintSurface(other.identity,other.depth,owner,z))
                addCoverageSample(other,rgb,w,color.a);
            else residual+=rgb*w;
        }
    }
    // Restore the wider interior reconstruction without admitting signed
    // negative weights across an owner boundary into temporal history.
    if (center.weight>.9999f) {
        float3 rgb=0;
        float support=0;
        for (int y=-1; y<=2; ++y) for (int x=-1; x<=2; ++x) {
            const uint2 q=boundPixel(origin+int2(x,y),sourceSize);
            if (!sameFootprintSurface(center.identity,center.depth,jitterIDs.read(q).x,jitterDepth.read(q).x))
                continue;
            const float w=cubic(float(x)-t.x)*cubic(float(y)-t.y);
            const float3 color=current.read(q).rgb;
            if (!all(isfinite(color))) continue;
            rgb+=color*w;
            support+=w;
            center.minimum=min(center.minimum,color);
            center.maximum=max(center.maximum,color);
        }
        if (abs(support)>1e-5f)
            center.radiance=clamp(rgb/support,center.minimum,center.maximum);
    }

    const auto a=reconstructLayer(center,uv,p,size,c,motion,depth,ids,history,oldIDs,secondary,secondaryIDs,oldCoverage);
    CoverageReconstruction b={float3(0),0,0,0};
    if (other.weight>1e-6f)
        b=reconstructLayer(other,uv,p,size,c,motion,depth,ids,history,oldIDs,secondary,secondaryIDs,oldCoverage);
    float2 occupied=float2(a.weight,b.weight);
    const float total=occupied.x+occupied.y;
    // Reuse coverage only when both visible owners have validated histories.
    // Keep uncovered or ambiguous work in the current-only residual.
    if (a.historyWeight>0 && b.historyWeight>0 && total>0) {
        const float confidence=min(a.feedback,b.feedback);
        const float2 previous=float2(a.historyWeight,b.historyWeight);
        occupied=mix(occupied,previous*(total/(previous.x+previous.y)),confidence);
    }
    float3 color=a.radiance*occupied.x+b.radiance*occupied.y+residual;
    alpha+=center.alpha*(occupied.x/max(center.weight,1e-6f)-1.f)+
        other.alpha*(occupied.y/max(other.weight,1e-6f)-1.f);
    result.write(float4(a.radiance,a.weight>1e-6f?centerDepth:-1.f),p);
    resultIDs.write(int4(centerID),p);
    resultSecondary.write(float4(b.radiance,b.weight>1e-6f?other.depth:-1.f),p);
    resultSecondaryIDs.write(int4(other.identity),p);
    resultCoverage.write(float4(occupied,0,0),p);
    if(c.options.y==1)color=float3(.5f+(uv-motion.read(p).xy)*float2(size)/32,0);
    if(c.options.y==2)color=float3(c.extentJitter.zw+.5f,0);
    if(c.options.y==3)color=max(a.feedback,b.feedback)>0?float3(0,1,0):float3(1,0,0);
    if(c.options.y==4)color=float3(a.feedback*occupied.x+b.feedback*occupied.y);
    if(c.options.y==5)color=min(color,1.f);
    if(c.options.y==6)color=current.read(boundPixel(int2(round(pixel)),sourceSize)).rgb;
    display.write(float4(color,saturate(alpha)),p);
}

// Exact occupancy and current-frame shading have independent sampling rates.
// A resolved mixture is for the camera input only. It never becomes an
// opaque owner's temporal history.
struct GeometryLayer {
    int id;
    float depth;
    uint samples;
    float3 sum;
    float3 minimum;
    float3 maximum;
    uint shaded;
};

bool sameGeometry(int id, float z, thread const GeometryLayer& layer)
{
    if (z >= 1 || layer.depth >= 1)
        return z >= 1 && layer.depth >= 1;
    return id == layer.id && abs(z - layer.depth) <= max(2e-5f, .006f * (1 - layer.depth));
}

kernel void geometryComposite(constant TemporalConstants& c [[buffer(0)]],
    texture2d<float, access::read> current [[texture(0)]],
    texture2d<float, access::read> currentDepth [[texture(1)]],
    texture2d<int, access::read> currentIDs [[texture(2)]],
    texture2d<float, access::read> coverageDepth [[texture(3)]],
    texture2d<int, access::read> coverageIDs [[texture(4)]],
    texture2d<float, access::read_write> display [[texture(5)]],
    uint2 pixel [[thread_position_in_grid]])
{
    const uint2 extent = uint2(c.extentJitter.xy);
    if (any(pixel >= extent))
        return;
    GeometryLayer layers[2] = {};
    uint owners = 0;
    for (uint i = 0; i < 4; ++i) {
        const uint2 site = pixel * 2 + uint2(i % 2, i / 2);
        const float depth = coverageDepth.read(site).x;
        const int id = coverageIDs.read(site).x;
        uint index = 0;
        while (index < owners && !sameGeometry(id, depth, layers[index]))
            ++index;
        if (index == owners) {
            if (owners == 2)
                return;
            layers[index].id = id;
            layers[index].depth = depth;
            layers[index].minimum = float3(INFINITY);
            ++owners;
        }
        ++layers[index].samples;
    }
    if (owners != 2)
        return;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const int2 site = int2(pixel) + int2(x,y);
            if (any(site < 0) || any(site >= int2(extent)))
                continue;
            const uint2 sample = uint2(site);
            const float depth = currentDepth.read(sample).x;
            const int id = currentIDs.read(sample).x;
            for (uint i = 0; i < 2; ++i) {
                if (!sameGeometry(id, depth, layers[i]))
                    continue;
                const float3 color = current.read(sample).rgb;
                if (!all(isfinite(color)))
                    break;
                layers[i].sum += color;
                layers[i].minimum = min(layers[i].minimum, color);
                layers[i].maximum = max(layers[i].maximum, color);
                ++layers[i].shaded;
                break;
            }
        }
    }
    float3 integrated = 0;
    for (uint i = 0; i < 2; ++i) {
        const auto layer = layers[i];
        // Equivalent ownership cannot certify equivalent shading. A glint,
        // textured normal or lighting boundary can veto spatial borrowing.
        if (layer.shaded < 2 || any(layer.maximum - layer.minimum > .04f + .22f * layer.maximum))
            return;
        integrated += layer.sum * (float(layer.samples) / (4 * float(layer.shaded)));
    }
    display.write(float4(integrated, display.read(pixel).a), pixel);
}
