import LightingMath;
import Atmosphere;
import MaterialParameters;
import Scene;
import Material;
import Frames;
import Scattering;
import SurfaceBindings;
import ForwardInputs;
import RasterEnergy;
import RasterEnvironment;
import ShadowVisibility;
import RectangleLighting;

struct ForwardTargets
{
    float4 Color : SV_Target0;
    int Entity : SV_Target1;
    float4 ReflectionNormals : SV_Target2;
    float4 ReflectionWeight : SV_Target3;
    float4 ReflectionFallback : SV_Target4;
}

float2 encodeReflectionNormal(float3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    return n.z >= 0 ? n.xy : (1 - abs(n.yx)) * select(n.xy >= 0, float2(1), float2(-1));
}

[shader("fragment")]
ForwardTargets forwardFS(SurfaceVertexData input, bool front : SV_IsFrontFace)
{
    ForwardTargets output = {};
    int diagnostic=int(camera.toCamera.w);
    bool reflectionSurface=(diagnostic&32)!=0;
    bool directGGX=(diagnostic&64)!=0;
    bool optical=(diagnostic&128)!=0;
    const int coatWeightSlot=7, coatRoughnessSlot=8, coatNormalSlot=9;
    const int coatWeightMap=1<<coatWeightSlot, coatRoughnessMap=1<<coatRoughnessSlot, coatNormalMap=1<<coatNormalSlot;
    const int anisotropySlot=10, anisotropyMap=1<<anisotropySlot;
    int maps=int(materials[selection.indices.x].options.z);
    bool hasCoat=hzClearcoat && materials[selection.indices.x].clearcoat.x>0 && !directGGX;
    float3 reflectionWeight=float3(0), reflectionFallback=float3(0);
    float3 opticalDiffuse=float3(0);
    float opticalThroughput=0;
    // Evaluate geometric derivatives before a potentially nonuniform mask discard.
    float3 positionDx=ddx(input.world),positionDy=ddy(input.world);
    float3 geometricNormal=normalize(cross(positionDx,positionDy));
    // Capture gradients before alpha discard. Offset leaves the footprint intact.
    float4 uvDx=float4(0),uvDy=float4(0);
    if((hzAnisotropy && materials[selection.indices.x].anisotropy.x>0) || materials[selection.indices.x].dielectric.y>.5 || (hasCoat && (maps&(coatWeightMap|coatRoughnessMap|coatNormalMap))!=0)){
        uvDx=ddx(input.uv);uvDy=ddy(input.uv);
    }
    float2 normalDx=float2(0),normalDy=float2(0);
    if((maps&4)!=0){float2 normalUV=materialUV(2,input.uv);normalDx=ddx(normalUV);normalDy=ddy(normalUV);}
    if (hzCoverageKill && camera.lightDirection.w > .5 && input.world.y <= camera.incident.w) discard;
    float4 base=evaluateBaseColor(materials[selection.indices.x].base,input.color,sampleMap(0,materialUV(0,input.uv)));
    float2 direction = float2(1,0);
    float strength = hzAnisotropy ? materials[selection.indices.x].anisotropy.x : 0;
    if (strength>0 && (maps&anisotropyMap)!=0)
    {
        float3 sampleAnisotropy = materialSample(10,input.uv,uvDx,uvDy).rgb;
        float3 decoded = anisotropyParameters(strength,sampleAnisotropy);
        direction = decoded.xy;
        strength = decoded.z;
    }
    if(hzCoverageKill && !passesMask(base.a,materials[selection.indices.x].emissionCutoff.a,materials[selection.indices.x].options.y>.5))discard;
    bool blendCoverage=materials[selection.indices.x].options.y<-.5;
    if(blendCoverage&&base.a<=0)discard;
    if (hzCenterGuides && !reflectionSurface) {
        output.Entity=objectData.identity.x;
        return output;
    }
    float3 result=base.rgb,directTerm=float3(0),diffuseTerm=float3(0),specularTerm=float3(0);
    // Vertex stage normalizes every corner. Eight FP32 epsilons on that
    // unit scale bound cancellation at the precision of interpolation.
    const float basisTolerance = 8.0 * 1.1920928955078125e-7;
    float3 normalInput = input.normal;
    if (dot(normalInput,normalInput) <= basisTolerance*basisTolerance)
        normalInput = materials[selection.indices.x].options.w>.5 && !front ? -geometricNormal : geometricNormal;
    float3 N=normalize(normalInput);
    float3 baseNormal=N;
    float3 prefilteredProbe=float3(0),brdfProbe=float3(0),surfaceProbe=float3(0),localProbe=float3(0);
    float3 view=camera.eye.w>.5?camera.toCamera.xyz:camera.eye.xyz-input.world;float3 V=dot(view,view)>1e-12?normalize(view):N;
    float3 horizonProbe=float3(dot(N,V),dot(geometricNormal,V),dot(N,V));
    bool collapsed;
    float3x3 tangentFrame = tangentBasis(N,input.tangent,collapsed);
    float3x3 baseFrame=tangentFrame;
    if((maps&4)!=0 && (materials[selection.indices.x].dielectric.z>.5 || collapsed))
        baseFrame=derivativeFrame(tangentFrame,positionDx,positionDy,normalDx,normalDy);
    float2 mr = metallicRoughness(materials[selection.indices.x].surface.xy, materialSample(1,input.uv,uvDx,uvDy));
    float metal = mr.x, rough = mr.y;
    if (materials[selection.indices.x].options.x < .5) {
        bool reverse = materials[selection.indices.x].options.w > .5 && !front;
        if ((maps & 4) != 0)
            N = mappedNormal(N,baseFrame,materialSample(2,input.uv,uvDx,uvDy).xyz,materials[selection.indices.x].surface.z);
        if (reverse) N = -N;
        horizonProbe=float3(dot(N,V),dot(geometricNormal,V),dot(N,V));
        // Keep the authored incident-light hemisphere. A visible triangle can
        // have a back-facing interpolated normal at its edge; resolve its view
        // frame before evaluating either the direct or the indirect BRDF.
        float3 surfaceNormal = reverse ? -baseNormal : baseNormal;
        float3 directFrame=resolveShadingNormal(surfaceNormal,geometricNormal,V);
        // First honor geometric reflection, then the authored direct frame.
        // Resolving the raw texel against directFrame alone lets even a flat
        // normal map undo the geometric correction on a smooth silhouette.
        N=(maps&4)!=0?resolveShadingNormal(N,geometricNormal,V):directFrame;
        float3 directNormal=(maps&4)!=0?resolveShadingNormal(N,directFrame,V):directFrame;
        horizonProbe.z=dot(N,V);
        float r=max(rough,.045);
        bool customSpecular = materials[selection.indices.x].dielectric.w > .5 || (maps & (3<<5)) != 0;
        float4 specular = weightedColor(materials[selection.indices.x].specular,
            (maps & (1<<6)) != 0 ? materialSample(6,input.uv,uvDx,uvDy).rgb : float3(1),
            (maps & (1<<5)) != 0 ? materialSample(5,input.uv,uvDx,uvDy).a : 1);
        Reflectance reflectance = metallicReflectance(base.rgb,metal,materials[selection.indices.x].dielectric.x,
                                                       specular,customSpecular);
        float3 dielectricF0 = reflectance.dielectricF0, f0 = reflectance.f0;
        float dielectricF90 = reflectance.dielectricF90, f90 = reflectance.f90;
        ThinFilm film = ThinFilm(0,1.3,0,dielectricF0,base.rgb);
        if (hzIridescence && !directGGX) {
            bool mapped = (maps & (1<<16)) != 0;
            film = filmParameters(materials[selection.indices.x].iridescence,
                (maps & (1<<15)) != 0 ? materialSample(15,input.uv,uvDx,uvDy).r : 1,
                mapped ? materialSample(16,input.uv,uvDx,uvDy).g : 1, mapped, dielectricF0,base.rgb);
        }
        bool hasFilm=hzIridescence && film.weight>0;
        float coatedF90=hasFilm?lerp(f90,1,film.weight):f90;
        const AnisotropicLobe inactiveLobe = AnisotropicLobe(float3(0),float3(0),float2(1),0);
        AnisotropicLobe directLobe = inactiveLobe, indirectLobe = inactiveLobe;
        float3x3 axisFrame=tangentFrame;
        if (hzAnisotropy && strength>0 && collapsed) {
            float2 axisDx=materials[selection.indices.x].anisotropy.w>.5 ? uvDx.zw : uvDx.xy;
            float2 axisDy=materials[selection.indices.x].anisotropy.w>.5 ? uvDy.zw : uvDy.xy;
            axisFrame=derivativeFrame(tangentFrame,positionDx,positionDy,axisDx,axisDy);
        }
        if (strength>0 && any((axisFrame[0] != float3(0))))
        {
            float2 rotation = materials[selection.indices.x].anisotropy.yz;
            direction = mul(direction,float2x2(rotation.x,rotation.y,-rotation.y,rotation.x));
            float3 axis = mul(float3(direction,0),axisFrame);
            float3 axis90 = mul(float3(-direction.y,direction.x,0),axisFrame);
            directLobe = anisotropicFrame(directNormal,axis,axis90,r,strength);
            indirectLobe = anisotropicFrame(N,axis,axis90,r,strength);
        }
        float3 normalF0=hasFilm?filmFresnel(film,f0,f90,metal,1):f0;
        SurfaceEnergy directEnergy=surfaceEnergy(normalF0,coatedF90,customSpecular||hasFilm,
            baseEnergyTable(V,clamp(dot(directNormal,V),0,1),r,directLobe));
        ClearcoatLighting directCoat = {}, indirectCoat = {};
        float3 sheenColor=float3(0);
        float sheenRoughness=.045;
        bool hasSheen=false;
        if(hzSheen && !directGGX)
        {
            float4 sheen = sheenParameters(materials[selection.indices.x].sheen,
                (maps & (1<<13)) != 0 ? materialSample(13,input.uv,uvDx,uvDy).rgb : float3(1),
                (maps & (1<<14)) != 0 ? materialSample(14,input.uv,uvDx,uvDy).a : 1);
            sheenColor = sheen.rgb;
            sheenRoughness = sheen.a;
            hasSheen=sheenStrength(sheenColor)>0;
        }
        float diffuseTransmission=0;
        float3 transmittedColor=float3(1);
        if(hzDiffuseTransmission)
        {
            float4 diffuseLayer = weightedColor(materials[selection.indices.x].diffuseTransmission,
                (maps & (1<<12)) != 0 ? materialSample(12,input.uv,uvDx,uvDy).rgb : float3(1),
                (maps & (1<<11)) != 0 ? materialSample(11,input.uv,uvDx,uvDy).a : 1);
            transmittedColor = diffuseLayer.rgb;
            diffuseTransmission = diffuseLayer.a;
        }
        float emissionTransmission=1;
        float coatWeight=materials[selection.indices.x].clearcoat.x;
        if (hasCoat && (maps&coatWeightMap)!=0)
            coatWeight*=materialSample(7,input.uv,uvDx,uvDy,true).r;
        hasCoat=hasCoat && coatWeight>0;
        if (hasCoat)
        {
            float coatRoughness=materials[selection.indices.x].clearcoat.y;
            if ((maps&coatRoughnessMap)!=0)
                coatRoughness*=materialSample(8,input.uv,uvDx,uvDy,true).g;
            float3 mappedCoatNormal=surfaceNormal;
            if ((maps&coatNormalMap)!=0)
            {
                float3x3 coatFrame=tangentFrame;
                if (materials[selection.indices.x].clearcoat.w>.5 || collapsed)
                    coatFrame=derivativeFrame(tangentFrame,positionDx,positionDy,
                        materialGradient(coatNormalSlot,uvDx),materialGradient(coatNormalSlot,uvDy));
                mappedCoatNormal = decodeCoatNormal(surfaceNormal,coatFrame,materialSample(9,input.uv,uvDx,uvDy,true).xyz,
                                                  materials[selection.indices.x].clearcoat.z,reverse);
            }
            float3 coatNormal=resolveShadingNormal(mappedCoatNormal,geometricNormal,V);
            float3 directCoatNormal=(maps&coatNormalMap)!=0?
                resolveShadingNormal(coatNormal,directFrame,V):directFrame;
            directCoat=prepareClearcoat(directCoatNormal,V,coatWeight,coatRoughness);
            indirectCoat=all((coatNormal == directCoatNormal))?directCoat:prepareClearcoat(coatNormal,V,coatWeight,coatRoughness);
            emissionTransmission=indirectCoat.viewTransmission;
        }
        float3 L=normalize(camera.lightDirection.xyz);
        if(dot(directFrame,V)>0&&dot(surfaceNormal,L)>0)
        {
            // A conventional directional atlas is always square. Slot 19 contains
            // a per-pixel visibility map only for the private 720p 1x pass.
            uint mapWidth,mapHeight;
            u_ShadowAtlas.GetDimensions(mapWidth,mapHeight);
            bool binary = directional.ShadowRange.z >= .5 && mapWidth == 1280 && mapHeight == 720;
            float3 lightRadiance=camera.incident.rgb*(binary ?
                u_ShadowAtlas.Load(int3(int2(input.position.xy),0)).r : directionalVisibility(input.world,geometricNormal,L));
            float3 diffuse;
            float visibility=surfaceVisibility(surfaceNormal,directNormal,L);
            directTerm=direct(base.rgb,metal,rough,f0,f90,directNormal,V,L,directEnergy,directLobe,film,directGGX,diffuseTransmission,diffuse);
            if(hasSheen)
                directTerm=layerSheenDirect(directTerm,diffuse,sheenColor,sheenRoughness,directNormal,V,L);
            directTerm*=lightRadiance*visibility;
            float layerTransmission=1;
            if(hasCoat)
                directTerm=integrateCoatDirect(directTerm,lightRadiance,directCoat,V,L,layerTransmission);
            if(optical)
                opticalDiffuse=diffuse*lightRadiance*visibility*layerTransmission;
        }
        else if(hzDiffuseTransmission && !directGGX && diffuseTransmission>0 &&
                dot(directFrame,V)>0 && dot(surfaceNormal,L)<0)
        {
            float visibility=surfaceVisibility(-surfaceNormal,-directNormal,L);
            float3 radiance=camera.incident.rgb*directionalVisibility(input.world,-geometricNormal,L);
            if(hasCoat) visibility*=directCoat.viewTransmission;
            if(hasSheen) visibility*=sheenBaseTransmission(sheenColor,directNormal,V,sheenRoughness);
            directTerm=backDiffuse(transmittedColor,diffuseTransmission,metal,r,directNormal,L,directEnergy,directLobe)*
                radiance*visibility;
            if(optical) opticalDiffuse=directTerm;
        }
        float3 directionalTerm=directTerm;
        int localCount=int(localData.LocalMeta.x),listCount=localCount;
        int2 tile=int2(input.position.xy)/int(localData.LocalMeta.w);
        // LocalLightCull stores membership in submission order. Consume only set
        // bits, skipping empty 32-light words. Full tiles already have that order.
        tile.x*=3;
        bool useTiles=(localCount>8||localData.LocalMeta.z<0)&&localData.LocalMeta.z<.5;
        uint4 header=useTiles?u_LightTiles.Load(int3(tile,0)):uint4(0);
        uint tileCount=header.x;
        if(useTiles)listCount=int(tileCount);
        uint occupied=header.y, bits=0u;
        int word=0;
        if(dot(directFrame,V)>0)for(int entry=0;entry<listCount;++entry){
            int index=entry;
            if(listCount<localCount){
                if(bits==0u){
                    word=firstbitlow(occupied);
                    occupied&=occupied-1u;
                    int slot=word+2;
                    uint4 packed=slot<4?header:u_LightTiles.Load(int3(tile+int2(slot/4,0),0));
                    bits=packed[slot%4];
                }
                index=word*32+firstbitlow(bits);
                bits&=bits-1u;
            }
            float4 positionRange=localData.LocalLights[index*3],incidentInner=localData.LocalLights[index*3+1],directionOuter=localData.LocalLights[index*3+2];
            float3 delta=positionRange.xyz-input.world;
            float distanceSquared=dot(delta,delta),rangeSquared=positionRange.w*positionRange.w;
            if(distanceSquared>=rangeSquared || distanceSquared==0)continue;
            float3 localL=delta*rsqrt(distanceSquared);
            bool rear=dot(surfaceNormal,localL)<=0;
            if(rear && (!hzDiffuseTransmission || directGGX || diffuseTransmission<=0))continue;
            float3 lightFacingNormal=rear?-geometricNormal:geometricNormal;
            float attenuation = localAttenuation(distanceSquared,rangeSquared,localL,directionOuter,incidentInner.w);
            if(attenuation<=0)continue;
            if (spot.SpotLightIndices.x != 0 && directionOuter.w >= 0) {
                int light = index + 1;
                for (int slot = 0; slot < 4; ++slot) {
                    if (spot.SpotLightIndices[slot] == light) {
                        attenuation *= spotVisibility(slot, -delta, lightFacingNormal, localL, directionOuter.xyz, positionRange.w);
                        break;
                    }
                }
            }
            if (index + 1 == int(pointLight.PointShadowParameters.x))
                attenuation *= pointVisibility(-delta, lightFacingNormal, localL, distanceSquared, positionRange.w);
            if(hzDiffuseTransmission && rear)
            {
                float visibility=surfaceVisibility(-surfaceNormal,-directNormal,localL);
                if(hasCoat) visibility*=directCoat.viewTransmission;
                if(hasSheen) visibility*=sheenBaseTransmission(sheenColor,directNormal,V,sheenRoughness);
                float3 back=backDiffuse(transmittedColor,diffuseTransmission,metal,r,directNormal,localL,directEnergy,directLobe)*
                    incidentInner.rgb*attenuation*visibility;
                directTerm+=back;
                if(optical) opticalDiffuse+=back;
                continue;
            }
            float3 diffuse;
            float visibility=surfaceVisibility(surfaceNormal,directNormal,localL);
            float3 contribution=direct(base.rgb,metal,rough,f0,f90,directNormal,V,localL,directEnergy,directLobe,film,directGGX,diffuseTransmission,diffuse);
            if(hasSheen)
                contribution=layerSheenDirect(contribution,diffuse,sheenColor,sheenRoughness,directNormal,V,localL);
            contribution*=incidentInner.rgb*attenuation*visibility;
            float layerTransmission=1;
            if(hasCoat)
                contribution=integrateCoatDirect(contribution,incidentInner.rgb*attenuation,directCoat,V,localL,layerTransmission);
            if(optical)
                opticalDiffuse+=diffuse*incidentInner.rgb*attenuation*visibility*layerTransmission;
            directTerm+=contribution;
        }
        if (hzRectangles && dot(directFrame,V)>0) for (int rect=0; rect<int(localData.RectMeta.x); ++rect) {
            float4 p = localData.RectLights[rect*4];
            float4 x = localData.RectLights[rect*4+1], y = localData.RectLights[rect*4+2];
            float4 radiance = localData.RectLights[rect*4+3];
            float3 forward = float3(p.w,x.w,y.w), delta = p.xyz-input.world;
            if (dot(forward,delta)>=0 || !any(radiance.rgb>0)) continue;
            float visible = 1;
            if (radiance.w>0) {
                for (int slot=0; slot<4; ++slot) {
                    if (spot.SpotLightIndices[slot]==-(rect+1)) {
                        visible = spotVisibility(slot,-delta,geometricNormal,normalize(delta),forward,64);
                        break;
                    }
                }
                if (visible<=0) continue;
            }
            float3 diffuse;
            float3 reflected = rectangleResponse(delta,x.xyz,y.xyz,directNormal,V,surfaceNormal,r,
                f0,f90,base.rgb,metal,directEnergy,diffuseTransmission,directGGX,diffuse);
            directTerm += reflected*radiance.rgb*visible;
            if (optical) opticalDiffuse += diffuse*radiance.rgb*visible;
        }
        localProbe=directTerm-directionalTerm;
        if(localData.LocalMeta.y==2)localProbe=float3(float(useTiles?tileCount:uint(localCount))/64,0.1,0);
        if(localData.LocalMeta.y==3)localProbe=useTiles&&tileCount>64u?float3(1,0,1):float3(0);
        // Keep implicit material texture gradients in the same quad execution domain
        // for center guides and color, including across the SSR roughness cutoff.
        if(environment.EnvOptions.x>.5 || environment.EnvOptions.w>0 || reflectionSurface){
            float nv=clamp(dot(N,V),0,1);
            float3 indirectF0=hasFilm?filmEquivalentF0(film,f0,f90,coatedF90,metal,nv):f0;
            SurfaceEnergy energy=surfaceEnergy(indirectF0,coatedF90,customSpecular||hasFilm,baseEnergyTable(V,nv,r,indirectLobe));
            if(dot(geometricNormal,V)>0){
                float ao=lerp(1,materialSample(3,input.uv,uvDx,uvDy).r,materials[selection.indices.x].surface.w);
                bool globalEnabled=environment.EnvOptions.x>.5;
                float globalGain=globalEnabled?environment.EnvRotationGain.z:0;
                float3 worldReflection=reflect(-V,N);
                float3 wideA=float3(0), wideB=float3(0);
                if (strength>0 && indirectLobe.alpha.x>indirectLobe.alpha.y)
                {
                    float2 alpha=indirectLobe.alpha;
                    float3 offset=.65*sqrt(alpha.x*alpha.x-alpha.y*alpha.y)*indirectLobe.tangent;
                    wideA=reflect(-V,resolveShadingNormal(normalize(N+offset),geometricNormal,V));
                    wideB=reflect(-V,resolveShadingNormal(normalize(N-offset),geometricNormal,V));
                }
                float4 localSpecular=float4(0);
                if (environment.EnvOptions.w > 0 && dot(N,V) > 0)
                {
                    localSpecular = sampleProbe(input.world,0, worldReflection, wideA, wideB, r);
                    if (environment.EnvOptions.w > 1)
                        localSpecular += sampleProbe(input.world,4, worldReflection, wideA, wideB, r);
                }
                float3 irradiance=globalEnabled?globalCosine(environmentDirection(N))/PI:float3(0);
                diffuseTerm=irradiance*base.rgb*(1-metal)*energy.diffuseScale*energy.diffuseShape;
                if(hzDiffuseTransmission)
                    diffuseTerm*=1-diffuseTransmission;
                float2 ab=energy.table.xy;
                float3 singleReflectance=indirectF0*ab.x+coatedF90*ab.y;
                float3 prefiltered=float3(0);
                if (globalEnabled && localSpecular.w < 1)
                {
                    prefiltered=globalSpecularRadiance(worldReflection,r);
                    if (dot(wideA,wideA)>0)
                        prefiltered=.5*prefiltered+.25*(globalSpecularRadiance(wideA,r)+globalSpecularRadiance(wideB,r));
                }
                if (globalEnabled || localSpecular.w > 0)
                {
                    prefilteredProbe=prefiltered;brdfProbe=float3(ab,nv);surfaceProbe=float3(dot(N,V),rough,metal);
                }
                // Retain the BRDF domain check after resolving the shading normal
                // against visible geometry; it is not a raster visibility cutoff.
                float3 multiple=irradiance*energy.multipleFresnel*energy.missingView;
                float3 fiberIntegral=float3(0);
                float fiberTransmission=1;
                if(hasSheen)
                {
                    fiberIntegral=sheenIntegral(nv,sheenRoughness);
                    fiberTransmission=1-sheenStrength(sheenColor)*fiberIntegral.x;
                    diffuseTerm*=fiberTransmission;
                    singleReflectance*=fiberTransmission;
                    multiple*=fiberTransmission;
                }
                if(hasCoat)
                {
                    float averageCoat=coatReflectance(indirectCoat.table.zw,indirectCoat.multipleFresnel);
                    float meanTransmission=1-indirectCoat.weight*averageCoat;
                    float baseTransmission=indirectCoat.viewTransmission*meanTransmission;
                    diffuseTerm*=baseTransmission;
                    multiple*=baseTransmission;
                    float fromMirror=clamp(dot(indirectCoat.normal,worldReflection),0,1);
                    float incomingCoat=coatReflectance(sampleBRDF(fromMirror,indirectCoat.roughness).rg,
                                                       indirectCoat.multipleFresnel);
                    singleReflectance*=indirectCoat.viewTransmission *
                        (1-indirectCoat.weight*lerp(incomingCoat,averageCoat,r*r));
                }
                specularTerm=dot(N,V)>0?(prefiltered*singleReflectance+multiple)*ao*globalGain:float3(0);
                if (localSpecular.w > 0)
                {
                    // Normalize overlapping local radiance and spend any remaining
                    // weight on global radiance. Diffuse and its multiple-scatter
                    // contribution still use the global environment.
                    prefilteredProbe = prefiltered * globalGain * max(1 - localSpecular.w, 0) +
                                       localSpecular.rgb / max(1, localSpecular.w);
                    specularTerm = (prefilteredProbe * singleReflectance + multiple * globalGain) * ao;
                }
                if(hasSheen && fiberIntegral.x>1e-5)
                {
                    // Represent the integrated fabric lobe by its first incident
                    // direction moment. Reuse the radiance pyramid for angular blur.
                    float3 tangent=V-N*nv;
                    float tangentLength=length(tangent);
                    if(tangentLength>1e-4) tangent/=tangentLength;
                    float3 moment=N*fiberIntegral.z+tangent*fiberIntegral.y;
                    float spread=clamp(1-length(moment)/fiberIntegral.x,0,1);
                    float3 direction=dot(moment,moment)>1e-12?normalize(moment):N;
                    float lodRoughness=clamp(pow(spread,.25),.045,1);
                    float4 localSheen=float4(0);
                    if(environment.EnvOptions.w>0)
                        localSheen=sampleProbe(input.world,0,direction,float3(0),float3(0),lodRoughness);
                    if(environment.EnvOptions.w>1)
                        localSheen+=sampleProbe(input.world,4,direction,float3(0),float3(0),lodRoughness);
                    float3 incoming=localSheen.rgb/max(1,localSheen.w);
                    if(globalEnabled && localSheen.w<1)
                        incoming+=globalSpecularRadiance(direction,lodRoughness)*globalGain*(1-localSheen.w);
                    float coatTransmission=1;
                    if(hasCoat)
                    {
                        float coatLightCosine=clamp(dot(indirectCoat.normal,direction),0,1);
                        float coatOnLight=coatReflectance(sampleBRDF(coatLightCosine,indirectCoat.roughness).rg,
                                                          indirectCoat.multipleFresnel);
                        coatTransmission=indirectCoat.viewTransmission*(1-indirectCoat.weight*coatOnLight);
                    }
                    specularTerm+=incoming*sheenColor*(fiberIntegral.x*ao*coatTransmission);
                }
                if(hasCoat)
                    specularTerm+=coatIndirect(input.world,indirectCoat,V,globalGain,ao);
                if (reflectionSurface && strength==0 && dot(N,V)>0 && r<.55)
                {
                    reflectionWeight = singleReflectance*ao;
                    reflectionFallback = reflectionWeight *
                        (localSpecular.w > 0 ? prefilteredProbe : prefiltered*globalGain);
                }
                float diffuseAO=ao;
                if(environment.EnvOptions.y>0) diffuseAO=min(ao,lerp(1,u_ScreenAO.Load(int3(int2(input.position.xy),0)).r,environment.EnvOptions.y));
                diffuseTerm*=diffuseAO*globalGain;
                if(hzDiffuseTransmission && diffuseTransmission>0)
                {
                    float4 localBack=float4(0);
                    if(environment.EnvOptions.w>0)
                        localBack=sampleProbe(input.world,0,-N,float3(0),float3(0),1);
                    if(environment.EnvOptions.w>1)
                        localBack+=sampleProbe(input.world,4,-N,float3(0),float3(0),1);
                    float3 back=localBack.rgb/max(1,localBack.w);
                    if(globalEnabled)
                        back+=globalCosine(environmentDirection(-N))/PI*globalGain*max(1-localBack.w,0);
                    float coatTransmission=hasCoat?indirectCoat.viewTransmission:1;
                    diffuseTerm+=back*transmittedColor*(diffuseTransmission*(1-metal)*energy.diffuseScale*
                        energy.diffuseShape*ao*coatTransmission*fiberTransmission);
                }
            }
        }
        if(optical && dot(geometricNormal,V)>0)
        {
            // Use the same directional integral as the reflected GGX energy.
            float nv=clamp(dot(N,V),0,1);
            float dielectricGrazing=hasFilm?lerp(dielectricF90,1,film.weight):dielectricF90;
            float3 exitF0=hasFilm?filmEquivalentF0(film,dielectricF0,dielectricF90,dielectricGrazing,0,nv):dielectricF0;
            SurfaceEnergy dielectric=surfaceEnergy(exitF0,dielectricGrazing,customSpecular||hasFilm,
                baseEnergyTable(V,nv,r,indirectLobe));
            float3 reflected=exitF0*dielectric.table.x+dielectricGrazing*dielectric.table.y+
                dielectric.multipleFresnel*dielectric.missingView;
            opticalThroughput=max(1-max(max(reflected.r,reflected.g),reflected.b),0)*(1-metal);
            if(hasSheen)
                opticalThroughput*=sheenBaseTransmission(sheenColor,N,V,sheenRoughness);
            if(hasCoat)
                opticalThroughput*=indirectCoat.viewTransmission*indirectCoat.viewTransmission;
        }
        float3 emission = emittedRadiance(materials[selection.indices.x].emissionCutoff.rgb,materialSample(4,input.uv,uvDx,uvDy).rgb);
        if(hasCoat)
            emission*=emissionTransmission;
        result=directTerm+diffuseTerm+specularTerm+emission;
    }
    // Apply in linear light before camera effects. The hybrid resolve
    // replaces only the attenuated reflection term on an accepted hit.
    if (environment.AirSource.w>0 && !optical && !directGGX && (diagnostic&15)==0) {
        float3 attenuation;
        float3 scattered=aerialSegment(environment.SolarDisk.xyz,environment.SolarBeam,
            environment.AirSource.rgb,-V,length(view),attenuation);
        result=result*attenuation+scattered;
        reflectionWeight*=attenuation;
        reflectionFallback*=attenuation;
    }
    if (hzCenterGuides) {
        output.Entity=objectData.identity.x;
        output.ReflectionNormals=float4(encodeReflectionNormal(N),encodeReflectionNormal(geometricNormal));
        output.ReflectionWeight=float4(reflectionWeight,max(rough,.045));
        output.ReflectionFallback=float4(reflectionFallback,0);
        return output;
    }
    int inspect=diagnostic&15;bool linearInspection=(diagnostic&16)!=0;
    if(inspect==1)result=base.rgb;
    if(inspect==2)result=N*.5+.5;
    if(inspect==3)result=baseFrame[0]*.5+.5;
    if(inspect==4)result=float3(metal,rough,lerp(1,materialSample(3,input.uv,uvDx,uvDy).r,materials[selection.indices.x].surface.w));
    if(inspect==5)result=clamp(result,0,1); // SDR inspection of pre-exposure radiance; numeric HDR remains FP32.
    if(inspect==6 || directGGX)result=linearInspection?directTerm:clamp(directTerm,0,1);
    if(inspect==7)result=linearInspection?diffuseTerm:clamp(diffuseTerm,0,1);
    if(inspect==8)result=linearInspection?specularTerm:clamp(specularTerm,0,1);
    if(inspect==9)result=prefilteredProbe;
    if(inspect==10)result=brdfProbe;
    if(inspect==11)result=surfaceProbe;
    if(inspect==12)result=input.world;
    if(inspect==13)result=geometricNormal;
    if(inspect==14)result=baseNormal;
    if(inspect==15)result=horizonProbe;
    if(environment.EnvOptions.z>0) {
        float4 aoDebug=u_ScreenAO.Load(int3(int2(input.position.xy),0));
        result=environment.EnvOptions.z==3?aoDebug.rgb:float3(environment.EnvOptions.z==4?aoDebug.r/(1+aoDebug.r):aoDebug.r);
    }
    if(localData.LocalMeta.y>0)result=localProbe;
    if(directional.ShadowRange.w>0)result=shadowInspection(input.world,geometricNormal,normalize(camera.lightDirection.xyz));
    output.Color=float4(result,blendCoverage?base.a:1);output.Entity=objectData.identity.x;
    if(optical)
    {
        float3 replaceable=opticalDiffuse+diffuseTerm;
        output.Color=float4(max(result-replaceable,float3(0)),1);
        output.Entity=objectData.identity.z;
        output.ReflectionNormals=float4(N,rough);
        output.ReflectionWeight=float4(0);
        output.ReflectionFallback=float4(replaceable,opticalThroughput);
    }
    else if (reflectionSurface)
    {
        output.ReflectionNormals=float4(encodeReflectionNormal(N),encodeReflectionNormal(geometricNormal));
        output.ReflectionWeight=float4(reflectionWeight,max(rough,.045));
        output.ReflectionFallback=float4(reflectionFallback,0);
    }
    return output;
}
