#include "water_ps.hlsl"
float4 WaterMode : register(c24); // sunset warmth, planar pass, mirrored sky, world ID
sampler2D RiverPlane : register(s7);
sampler2D RiverSky : register(s8);

// Soft caustic folds. Waves intersect the submerged floor in world coordinates.
float3 lightBands(float2 q, float time){
    float2 w=sin(float2(dot(q,float2(1.09,.57)),dot(q,float2(-.39,1.42)))+float2(.78,-.56)*time);
    q+=.44*w.yx+.21*sin(q.yx*2.15+float2(.62,-.54)*time);
    float3 angles=float3(q.x*1.9+.67*q.y, q.y*2.42-.41*q.x, (q.x-q.y)*1.95)+float3(.74,-.68,.46)*time;
    float3 a=sin(angles);
    float3 b=cos(angles.zxy+1.6*a.yzx);
    float3 d=a+.56*b;
    // Chromatic focal shift across a bright wave crest, independent of reflection UV.
    float3 wgt=saturate(.49+.66*b.yzx)*float3(1,.95,.43);
    float3 red=d-.171,blue=d+.171;
    return float3(dot(exp2(-red*red*8.6),wgt),dot(exp2(-d*d*8.6),wgt),dot(exp2(-blue*blue*8.6),wgt));
}
// Alpha separates actual scenery from sky so clouds cannot bleach distant water.
float4 reflectedSample(float2 coord, float3 view, float height, float3 light) {
    float3 ray=reflect(-view,float3(0,1,0));
    float3 sky=lerp(FogColor.rgb,float3(.36,.58,.78),saturate(ray.y*.8+.2))*light;
    if(WaterMode.z>.5) sky=tex2Dlod(RiverSky,float4((coord-Viewport.xy)/Viewport.zw,0,0)).rgb;
    else if(Detail.w>.5) sky=texCUBE(SkyEnvironment,ray).rgb;
    if(WaterMode.y<.5) return float4(sky,0);
    // The target contains only above-water geometry. Reject a different river level.
    float4 geom=tex2Dlod(SceneReflection,float4(coord,0,0));
    float level=tex2Dlod(RiverPlane,float4(.5,.5,0,0)).r;
    float valid=1-smoothstep(.04,.32,abs(height-level));
    return float4(lerp(sky,geom.rgb,geom.a*valid),geom.a*valid);
}

float4 shadeWater(float2 uv,float3 relative,float3 normal,float4 color,float2 pixel,bool ocean) {
    float t=EyeTime.w*Sun.w;
    float3 world=relative+EyeTime.xyz;
    // Unknown maps use complementary passes for DuAhplan's level 109 tiles.
    if(WaterMode.w!=1 && WaterMode.w!=2 && WaterMode.w!=3)
        clip((abs(world.y-109)<.05)==ocean ? 1.0:-1.0);
    float2 p=world.xz*Surface.y;
    float2 footprintXY=max(abs(ddx(p)),abs(ddy(p)));
    float footprint=max(footprintXY.x,footprintXY.y)*1.414214;
    float3 viewPosition=mul(float4(relative,0),View).xyz;
    float3 v=normalize(-relative);
    float3 geometric=cross(ddx(relative),ddy(relative));
    geometric=normalize(geometric+float3(0,.00000001,0));
    if(geometric.y<0)geometric=-geometric;
    float surface=smoothstep(.45,.85,geometric.y);
    float3 planeNormal=mul(float4(geometric,0),View).xyz;
    // Crossed, domain-warped wave bands break the old regular horizontal comb.
    float firstLOD=clamp(log2(max(1,footprint*128*.109)),0,7);
    float2 first=tex2Dlod(WaterNormals,float4(p*.065+t*float2(.011,.007),0,firstLOD)).rg*2-1;
    float2 rotated=float2(p.x*.8-p.y*.6,p.x*.6+p.y*.8);
    float2 second=tex2Dlod(WaterNormals,float4(rotated*.109+t*float2(-.008,.009),0,firstLOD)).rg*2-1;
    float2 fine=tex2Dlod(WaterNormals,float4((rotated+first*.22)*.218+t*float2(.013,-.009),0,min(7,firstLOD+1))).rg*2-1;
    float2 ripple=first+fine*.34+float2(second.x*.8+second.y*.6,-second.x*.6+second.y*.8)*.5;
    // Attenuate subpixel ripples at distance instead of letting specular highlights shimmer.
    float rippleFade=rcp(1+footprint*footprint*6);
    float2 screenUV=(pixel+.5)*Screen.xy;
    float path=3,shore=1;
    if(Optics.x>.5){
        float floorZ=DepthZ(screenUV);
        path=clamp((floorZ-viewPosition.z)*length(viewPosition)/max(.1,viewPosition.z),0,80);
        shore=.2+.8*smoothstep(0,max(Optics.z,fwidth(path)*2),path);
    }
    float macroFacing=saturate(abs(dot(geometric,v)));
    float vertical=Optics.x>.5 ? path*macroFacing : 2;
    if(ocean) {
        float cold=WaterMode.w==2 ? 1:0;
        // Local wind along the beach, with a second low amplitude swell.
        float2 q=world.xz;
        float2 wave=sin(float2(dot(q,float2(1.7,-.64)),dot(q,float2(.67,2.4)))+first*.85+t*float2(.7,-.93));
        float2 slope=(ripple*.043+wave*.018+fine*.016)*rippleFade;
        float3 n=normalize(geometric+float3(slope.x,0,slope.y)*shore);
        float3 light=normalize(LightDir.xyz+float3(0,.00001,0));
        float3 illumination=saturate(BodyAmbient.rgb+BodyDiffuse.rgb*saturate(dot(n,light)));
        float2 projected=mul(float4(slope.x,0,slope.y,0),View).xy;
        float2 shift=(projected*float2(.251,-.075)+float2(second.x*.007,first.y*.005)*rippleFade)*shore*surface;
        float4 reflected=reflectedSample(clamp(screenUV+shift,Screen.xy,1-Screen.xy),v,world.y,illumination);
        float warm=max(WaterMode.x,smoothstep(.15,.55,reflected.r-reflected.b));
        float luminance=dot(reflected.rgb,float3(.2126,.7152,.0722));
        float3 sky=lerp(reflected.rgb,luminance.xxx,lerp(.46-.28*warm,.18,reflected.a));
        sky+=float3(.069,.048,.023)*(1-reflected.a)*(1-warm)*illumination;
        float3 clearSea=lerp(float3(.273,.44,.49),float3(.164,.237,.32),warm*.69);
        clearSea=lerp(clearSea,float3(.205,.375,.46),cold*.7)*illumination;
        float2 offset=projected*float2(.1,-.141)*Screen.w*shore*surface;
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
        float geomWeight=.33+.28*(1-macroFacing)+.28*fresnel;
        float3 base=lerp(water,sky,lerp(skyWeight,geomWeight,reflected.a)*edge*surface);
        // Fine, broken sand ridges visible through the shallow column.
        float2 bed=q-v.xz*min(3,vertical)*.66;
        float a=dot(bed,float2(10.43,4.52))+1.53*sin(dot(bed,float2(.79,2.7))+.6*t)+first.x*1.84-t*1.54;
        float b=dot(bed,float2(8.13,1.48))+1.24*sin(bed.y*3.1+t*.42)+second.y*1.62+t*.82;
        float crest=saturate(.51+.29*sin(a)+.265*sin(b));
        float visibility=exp(-depth*1.26)*saturate(.87+.34*second.y)*smoothstep(.0,.13,vertical)*(1-smoothstep(.07,.38,footprint));
        base+=float3(.101,.117,.127)*illumination*visibility*surface*(crest*crest-.095);
        float reach=.055+.035*wave.x+.062*first.y+.036*fine.x;
        float delta=(vertical-reach)*26;
        float lace=exp2(-delta*delta)*(.55+.24*wave.y+.24*second.x);
        base=lerp(base,illumination*float3(.965,.961,.885),saturate(lace*1.14)*surface*(1-smoothstep(.05,.24,footprint)));
        base=lerp(through,base,smoothstep(0,.034,vertical));
        float3 h=normalize(v+light);
        float spec=.23*pow(saturate(dot(n,h)),340)*Sun.x*LightDir.w;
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
        float3 light=normalize(LightDir.xyz+float3(0,.00001,0));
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
        float4 reflected=reflectedSample(clamp(screenUV+shift,Screen.xy,1-Screen.xy),v,world.y,illumination);
        float3 scene=reflected.rgb;
        float broad=1-macroFacing;
        float surfaceF=pow(saturate(1-abs(dot(n,v))),5);

        float warmth=max(WaterMode.x,smoothstep(.15,.55,scene.r-scene.b));
        float luminance=dot(scene,float3(.2126,.7152,.0722));
        scene=lerp(scene,luminance.xxx,lerp(.29,.145,warmth))*.93+.055;
        float edge=smoothstep(.00,.32,vertical);
        float skyWeight=.155+.377*broad+.16*surfaceF+.202*warmth;
        skyWeight*=1-.30*smoothstep(.55,.95,luminance);
        float sceneryWeight=.16+.43*broad+.24*surfaceF;
        float reflectionWeight=lerp(skyWeight,sceneryWeight,reflected.a)*edge*surface;
        float3 sky=scene;sky.g+=warmth*.28*max(0,sky.r-sky.g);
        float3 base=body;
        {
            float2 offset=slope*float2(.009,-.017)*Screen.w*rippleFade*shore*surface;
            float2 sampleUV=clamp(screenUV+offset,Screen.xy,1-Screen.xy);
            if(Optics.x>.5){
                float sampleZ=DepthZ(sampleUV);
                float3 samplePosition=ViewPoint(sampleUV,sampleZ);
                if(sampleZ<viewPosition.z+.01 || dot(samplePosition-viewPosition,planeNormal)>.03)sampleUV=screenUV;
            }
            float3 through=tex2D(SceneColor,sampleUV).rgb;
            if(Subsurface.x>.5){
                float3 focused=(tex2D(CausticField,sampleUV).rgb-128/255.0)*8;
                through*=max(0,1+focused*(saturate(path*4)/(1+path*.1))*shore*surface);
            }
            {
                // The original mesh/cutout defines coverage, even on almost coplanar sand flats.
                // Minimum optical presence belongs to the surface, not to reconstructed floor depth.
                float opticalDepth=(vertical*.215+min(path,5)*.041)*Subsurface.y;
                opticalDepth*=1.01;
                float3 transmission=exp(-float3(1.21,.93,.84)*opticalDepth);
                base=through*transmission+body*(1-transmission);
                float shallows=saturate(opticalDepth*1.35)*exp(-opticalDepth*.72);
                base+=float3(.034,.063,.087)*illumination*shallows;
            }
        }
        base=lerp(base,sky,reflectionWeight);
        float travel=min(vertical,5)*rsqrt(.78+macroFacing*macroFacing);
        float2 floorXZ=world.xz-v.xz*travel +ripple*.070*shore;

        float2 bands=floorXZ*float2(.93,.87);
        float3 field=lightBands(bands,t*.64);
        float focus=saturate(.51+.96*second.y+.36*first.x);
        field*=lerp(.45,1.06,focus);
        float weight=surface*smoothstep(.025,.52,vertical)*exp(-vertical*.205)*(1-smoothstep(.068,.27,footprint));
        base+=lerp(float3(.181,.2,.22),float3(.144,.119,.1),warmth)*illumination*weight*min(1.0,field);
        // Broken wash at the depth intersection. No stripe over open water or skirts.
        float wash=saturate(.51+.31*ripple.x+.23*second.y);
        float crest=exp2(-vertical*vertical*40)*(.47+.53*wash);
        base=lerp(base,float3(.91,.935,.93)*illumination,.32*crest*surface);
        float3 h=normalize(v+light);
        float spec=.26*pow(saturate(dot(n,h)),lerp(64,320,Sun.y))*Sun.x*LightDir.w;
        base+=LightColor.rgb*spec*shore*surface;
        // Surface depth participates in the post pass. No distant bottom bleeding back over the mirror.
        clip(tex.a-.001);
        return float4(base,tex.a);
    }
}

float4 WaterV2PS(float2 uv:TEXCOORD0,float3 relative:TEXCOORD1,float3 normal:TEXCOORD2,float fogDepth:TEXCOORD3,float4 color:COLOR0,float2 pixel:VPOS):COLOR0 {
    return shadeWater(uv,relative,normal,color,pixel,false);
}

float4 OceanPS(float2 uv:TEXCOORD0,float3 relative:TEXCOORD1,float3 normal:TEXCOORD2,float fogDepth:TEXCOORD3,float4 color:COLOR0,float2 pixel:VPOS):COLOR0 {
    return shadeWater(uv,relative,normal,color,pixel,true);
}
