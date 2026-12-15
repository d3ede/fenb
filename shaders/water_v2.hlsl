#include "water_ps.hlsl"
float4 WaterMode : register(c24); // warmth, split levels, sky (2 = stars in alpha), world ID
float4 GlintDirection : register(c25);
sampler2D RiverSky : register(s8);

// Soft caustic folds. Waves intersect the submerged floor in world coordinates.
float3 lightBands(float2 q, float time){
    float2 w=sin(float2(dot(q,float2(1.09,.57)),dot(q,float2(-.39,1.42)))+float2(.48,-.41)*time);
    q+=.31*w.yx+.13*sin(q.yx*2.15+float2(.62,-.54)*time);
    // Let the folds open and close locally, with only a slow net drift.
    float3 angles=float3(q.x*1.9+.67*q.y, q.y*2.42-.41*q.x, (q.x-q.y)*1.95)+float3(.12,-.17,.09)*time;
    float3 a=sin(angles);
    float3 b=cos(angles.zxy+1.3*a.yzx+float3(.84,-.72,.59)*time);
    float3 d=a+.56*b;
    // Chromatic focal shift across a bright wave crest, independent of reflection UV.
    float3 wgt=saturate(.34+.78*b.yzx)*float3(.82,1,.36);
    float3 red=d-.255,blue=d+.255;
    return float3(dot(exp2(-red*red*5.2),wgt),dot(exp2(-d*d*5.2),wgt),dot(exp2(-blue*blue*5.2),wgt));
}
// Alpha separates actual scenery from sky so clouds cannot bleach distant water.
float4 reflectedSample(float2 coord, float3 view, float height, float3 light, float2 stableUV) {
    float3 ray=reflect(-view,float3(0,1,0));
    float3 sky=lerp(FogColor.rgb,float3(.36,.58,.78),saturate(ray.y*.8+.2))*light;
    if(WaterMode.z>.5) sky=tex2Dlod(RiverSky,float4((coord-Viewport.xy)/Viewport.zw,0,0)).rgb;
    else if(Detail.w>.5) sky=texCUBE(SkyEnvironment,ray).rgb;
    // Keep point lights compact. Only the broad sky and scenery take full wave displacement.
    if(WaterMode.z>1.5) {
        float star=tex2Dlod(RiverSky,float4((stableUV-Viewport.xy)/Viewport.zw,0,0)).a;
        sky+=star*star*.65;
    }
    float4 geom=planarScenery(coord,height);
    // The depth trace stores premultiplied radiance. Keep planar silhouettes
    // (including off-screen objects) in front of it and the sky behind both.
    float4 hit=0;
    if(Optics.w>0 && geom.a<1) hit=tex2Dlod(SceneReflection,float4(coord,0,0));
    return lerp(float4(hit.rgb+sky*(1-hit.a),hit.a),float4(geom.rgb,1),geom.a);
}

float4 shadeWater(float2 uv,float3 relative,float3 normal,float4 color,float2 pixel,float4 raster,bool ocean) {
    float t=EyeTime.w*Sun.w;
    float3 world=relative+EyeTime.xyz;
    // Unknown maps use complementary passes for DuAhplan's level 109 tiles.
    if(WaterMode.y>.5)
        clip((abs(world.y-109)<.05)==ocean ? 1.0:-1.0);
    float2 p=world.xz*Surface.y;
    float2 footprintXY=max(abs(ddx(p)),abs(ddy(p)));
    float footprint=max(footprintXY.x,footprintXY.y)*1.414214;
    float3 viewPosition=raster.xyz;
    float3 v=normalize(-relative);
    float3 geometric=cross(ddx(relative),ddy(relative));
    geometric=normalize(geometric+float3(0,.00000001,0));
    if(geometric.y<0)geometric=-geometric;
    float surface=smoothstep(.45,.85,geometric.y);
    float3 planeNormal=mul(float4(geometric,0),View).xyz;
    // Use longer wind ripples along the shore without changing footprint-based visibility.
    if(ocean) p*=.63;
    // Crossed, domain-warped wave bands break the old regular horizontal comb.
    float firstLOD=clamp(log2(max(1,footprint*128*.109*(ocean ? .63:1))),0,7);
    float2 first=tex2Dlod(WaterNormals,float4(p*.065+t*float2(.011,.007),0,firstLOD)).rg*2-1;
    float2 rotated=float2(p.x*.8-p.y*.6,p.x*.6+p.y*.8);
    float2 second=tex2Dlod(WaterNormals,float4(rotated*.109+t*float2(-.008,.009),0,firstLOD)).rg*2-1;
    float2 fine=tex2Dlod(WaterNormals,float4((rotated+first*.22)*.218+t*float2(.013,-.009),0,min(7,firstLOD+1))).rg*2-1;
    float2 ripple=first+fine*.34+float2(second.x*.8+second.y*.6,-second.x*.6+second.y*.8)*.5;
    // Attenuate subpixel ripples at distance instead of letting specular highlights shimmer.
    float rippleFade=rcp(1+footprint*footprint*6);
    float2 screenUV=(pixel+.5)*Screen.xy;
    float path=3,shore=1,contact=1;
    // Trace.w includes two depth codes and the inverse projection scale.
    float uncertainty=Trace.w*raster.z*raster.z;
    if(Optics.x>.5){
        float bottom=tex2Dlod(SceneDepth,float4(screenUV,0,0)).r;
        float gap=((bottom-1)*raster.z-raster.w)/max(.000001,Camera.z-bottom);
        path=clamp(gap*length(viewPosition)/raster.z,0,80);
        // A single depth step on a distant bank can span the whole crest.
        // Approach full contrast gradually instead of crossing a hard cutoff.
        contact=path/(path+uncertainty);
        shore=.2+.8*smoothstep(0,max(Optics.z,fwidth(path)*2),path);
    }
    float macroFacing=saturate(abs(dot(geometric,v)));
    float vertical=Optics.x>.5 ? path*macroFacing : 2;
    if(ocean) {
        float cold=WaterMode.w==2 ? 1:0;
        // Independent, drifting layers break up the reflection while keeping the bed steady.
        float2 q=world.xz;
        float2 windUV=float2(.78*q.x+.626*q.y,-.626*q.x+.78*q.y);
        float2 longWave=tex2Dlod(WaterNormals,float4(windUV*float2(.015,.028)+t*float2(.005,.014),0,max(0,firstLOD-1.6))).rg*2-1;
        float2 wind=float2(.78*longWave.x-.626*longWave.y,.626*longWave.x+.78*longWave.y);
        float2 slope=(wind*.023+(ripple*.037+fine*.012)*rippleFade)*rcp(1+footprint*footprint*.63);
        float3 n=normalize(geometric+float3(slope.x,0,slope.y)*shore);
        float3 light=LightDir.xyz;
        float3 illumination=saturate(BodyAmbient.rgb+BodyDiffuse.rgb*saturate(dot(n,light)));
        float2 projected=mul(float4(slope.x,0,slope.y,0),View).xy;
        float2 refSlope=projected;
        refSlope.y+=dot(float2(View[0].z,View[2].z),slope)*.46;
        float2 shift=(refSlope*float2(.295,-.162)+float2(second.x*.009,first.y*.004)*rippleFade)*shore*surface;
        float4 reflected=reflectedSample(clamp(screenUV+shift,Screen.xy,1-Screen.xy),v,world.y,illumination,screenUV+.018*shift);
        float warm=max(WaterMode.x,smoothstep(.15,.55,reflected.r-reflected.b));
        float luminance=dot(reflected.rgb,float3(.2126,.7152,.0722));
        float3 sky=lerp(reflected.rgb,luminance.xxx,lerp(.39-.23*warm,.18,reflected.a));
        sky+=float3(.069,.048,.023)*(1-reflected.a)*(1-warm)*illumination;
        float3 clearSea=lerp(float3(.264,.46,.535),float3(.164,.237,.32),warm*.69);
        clearSea=lerp(clearSea,float3(.205,.375,.46),cold*.7)*illumination;
        float2 offset=projected*float2(.056,-.081)*Screen.w*shore*surface;
        float2 sampleUV=clamp(screenUV+offset,Screen.xy,1-Screen.xy);
        if(Optics.x>.5){
            float sampleZ=DepthZ(sampleUV);
            float3 samplePosition=ViewPoint(sampleUV,sampleZ);
            if(sampleZ<viewPosition.z+.01 || dot(samplePosition-viewPosition,planeNormal)>.03)sampleUV=screenUV;
        }
        float3 through=tex2D(SceneColor,sampleUV).rgb;
        float depth=vertical*.38+.084*min(path,14);
        float3 transmit=exp(-depth*float3(1.16,.83,.8));
        float3 water=through*transmit+clearSea*(1-transmit)+float3(.021,.052,.061)*illumination*depth*exp(-depth*.6);
        float edge=smoothstep(.025,.75,vertical+.065*path);
        float fresnel=pow(1-saturate(abs(dot(n,v))),4);
        float skyWeight=.23+.17*(1-macroFacing)+.19*fresnel+.13*warm;
        skyWeight*=1-.31*smoothstep(.51,.96,luminance);
        float geomWeight=.39+.26*(1-macroFacing)+.28*fresnel;
        float3 base=lerp(water,sky,lerp(skyWeight,geomWeight,reflected.a)*edge*surface);
        // Underwater light pools are strongest on the shelf. Use vertical projection
        // so the pattern stays in place as the camera moves.
        float2 bed=q;
        float2 lens=tex2Dlod(WaterNormals,float4(bed*float2(.029,.069)+.021*wind+t*float2(.003,.005),0,firstLOD)).rg*2-1;
        float focus=lens.y+.34*first.y+.19*lens.x;
        float caustic=exp2(-9.0*focus*focus);
        float visibility=smoothstep(.02,.17,vertical)*(1-smoothstep(.4,1.66,vertical))
                         *exp(-path*.124)*(1-smoothstep(.08,.33,footprint));
        base+=float3(.078,.092,.098)*illumination*visibility*surface*(caustic-.19)*saturate(.62+.48*second.y);
        float reach=.059+.033*wind.x+.036*first.y+.016*fine.x;
        float delta=(vertical-reach)*30;
        float lace=exp2(-delta*delta)*(.68+.18*wind.y+.23*second.x)*rcp(1+30*uncertainty);
        base=lerp(base,illumination*float3(.965,.961,.885),saturate(lace*1.14)*surface*(1-smoothstep(.05,.24,footprint)));
        base=lerp(through,base,smoothstep(0,.034,vertical)*contact);
        float3 h=normalize(v+GlintDirection.xyz);
        float spec=.23*pow(saturate(dot(n,h)),340)*Sun.x*GlintDirection.w;
        base+=LightColor.rgb*spec*shore*surface;
        float alpha=tex2D(OriginalWater,uv).a;
        clip(alpha-.001);
        return float4(base,alpha);
    } else {
        float2 tilt=ripple*Surface.x*.18*rippleFade;
        float3 n=normalize(lerp(geometric,normal+float3(tilt.x,0,tilt.y),surface*shore));
        if(v.y<0)n=-n;
        float4 tex=tex2D(OriginalWater,uv+ripple*Surface.x*.008);
        float3 body=float3(.316,.544,.691);
        body=body*lerp(float3(.75,.78,.82),float3(1,1,1),saturate(color.rgb));
        float3 light=LightDir.xyz;
        float3 illumination=saturate(BodyAmbient.rgb+BodyDiffuse.rgb*saturate(dot(n,light)));
        float haze=smoothstep(.79,.98,dot(FogColor.rgb,float3(.3,.55,.15)));
        body=lerp(body,float3(.31,.53,.645),haze*.38);
        body=lerp(body,float3(.168,.247,.342),WaterMode.x*.82);
        body*=illumination;
        // Keep the reflection readable while the caustic pattern moves independently.
        float2 slope=mul(float4(n-geometric,0),View).xy;
        slope.y+=dot(float3(View[0].z,0,View[2].z),n-geometric)*.68;
        float2 waveSlope=slope+float2(second.y,first.x)*float2(.066,.036)*rippleFade;
        float2 shift=clamp(waveSlope*float2(.083,-.107),-.012,.012)*rippleFade*shore*surface;
        float4 reflected=reflectedSample(clamp(screenUV+shift,Screen.xy,1-Screen.xy),v,world.y,illumination,screenUV+.018*shift);
        float3 scene=reflected.rgb;
        float broad=1-macroFacing;
        float surfaceF=pow(saturate(1-abs(dot(n,v))),5);

        float warmth=max(WaterMode.x,smoothstep(.15,.55,scene.r-scene.b));
        float luminance=dot(scene,float3(.2126,.7152,.0722));
        scene=lerp(scene,luminance.xxx,lerp(.21,.105,warmth))*.96+.035;
        float edge=smoothstep(.00,.32,vertical);
        float skyWeight=.085+.435*broad+.23*surfaceF+.115*warmth;
        skyWeight*=1-.21*smoothstep(.55,.95,luminance);
        float sceneryWeight=.19+.58*broad+.19*surfaceF;
        float reflectionWeight=lerp(skyWeight,sceneryWeight,reflected.a)*edge*surface;
        float3 sky=scene;sky.g+=warmth*.28*max(0,sky.r-sky.g);
        float3 base,bedColor;
        {
            float2 offset=slope*float2(.009,-.017)*Screen.w*rippleFade*shore*surface;
            float2 sampleUV=clamp(screenUV+offset,Screen.xy,1-Screen.xy);
            if(Optics.x>.5){
                float sampleZ=DepthZ(sampleUV);
                float3 samplePosition=ViewPoint(sampleUV,sampleZ);
                if(sampleZ<viewPosition.z+.01 || dot(samplePosition-viewPosition,planeNormal)>.03)sampleUV=screenUV;
            }
            float3 through=tex2D(SceneColor,sampleUV).rgb;
            bedColor=through;
            if(Subsurface.x>.5){
                float3 focused=(tex2D(CausticField,sampleUV).rgb-128/255.0)*8;
                through*=max(0,1+focused*(saturate(path*4)/(1+path*.1))*shore*surface);
            }
            {
                // Preserve the original mesh and alpha cutout at the shore.
                float opticalDepth=(vertical*.143+min(path,5)*.029)*Subsurface.y;
                float3 transmission=exp(-float3(1.21,.93,.84)*opticalDepth);
                base=through*transmission+body*(1-transmission);
                float shallows=saturate(opticalDepth*1.35)*exp(-opticalDepth*.72);
                base+=float3(.034,.063,.087)*illumination*shallows;
            }
        }
        base=lerp(base,sky,reflectionWeight);
        float travel=min(vertical,5)*rsqrt(.78+macroFacing*macroFacing);
        float2 floorXZ=world.xz-v.xz*travel +ripple*.070*shore;

        float2 bands=floorXZ*float2(.78,.93);
        float3 field=lightBands(bands,t*.89);
        float focus=saturate(.51+.96*second.y+.36*first.x);
        field*=lerp(.45,1.06,focus);
        float weight=surface*smoothstep(.025,.52,vertical)*exp(-vertical*.205)*(1-smoothstep(.068,.27,footprint));
        base+=lerp(float3(.113,.128,.145),float3(.102,.087,.082),warmth)*illumination*weight*
              (1-.55*reflectionWeight)*min(1.0,field);
        // A broad, slowly drifting crest in world space. Fine reflection
        // ripples move too fast to drive either edge of a narrow foam band.
        float2 swell=tex2Dlod(WaterNormals,float4(p*.019+t*float2(.003,.002),0,firstLOD)).rg;
        // Filter a 0.075-unit band over the depth span of a pixel. Conserve
        // coverage as the band becomes narrower than a pixel on steep banks.
        float coverage=rcp(1+6*fwidth(vertical));
        float delta=(vertical*13.33-(.95+.61*swell.y))*coverage;
        float foam=exp2(-delta*delta)*(.34+.24*swell.x);
        foam*=saturate(vertical*22)*surface*rippleFade*coverage*rcp(1+18*uncertainty);
        base=lerp(base,float3(.93,.95,.94)*illumination,foam);
        float3 h=normalize(v+GlintDirection.xyz);
        float spec=.26*pow(saturate(dot(n,h)),lerp(64,320,Sun.y))*Sun.x*GlintDirection.w;
        base+=LightColor.rgb*spec*shore*surface;
        // Surface depth participates in the post pass. No distant bottom bleeding back over the mirror.
        clip(tex.a-.001);
        return float4(lerp(bedColor,base,contact),tex.a);
    }
}

float4 WaterV2PS(float2 uv:TEXCOORD0,float3 relative:TEXCOORD1,float3 normal:TEXCOORD2,float fogDepth:TEXCOORD3,float4 color:COLOR0,float2 pixel:VPOS,float4 raster:TEXCOORD4):COLOR0 {
    return shadeWater(uv,relative,normal,color,pixel,raster,false);
}

float4 OceanPS(float2 uv:TEXCOORD0,float3 relative:TEXCOORD1,float3 normal:TEXCOORD2,float fogDepth:TEXCOORD3,float4 color:COLOR0,float2 pixel:VPOS,float4 raster:TEXCOORD4):COLOR0 {
    return shadeWater(uv,relative,normal,color,pixel,raster,true);
}
