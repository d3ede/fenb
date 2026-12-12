#include "water_ps.hlsl"
float4 WaterMode : register(c24); // sunset warmth, planar pass, mirrored sky, world ID
sampler2D RiverPlane : register(s7);
sampler2D RiverSky : register(s8);

// Soft caustic folds. Waves intersect the submerged floor in world coordinates.
float3 lightBands(float2 q, float time){
    float2 warp=tex2D(WaterNormals,q*.057+time*float2(.012,-.015)).rg-.5;
    float2 focus=sin(float2(dot(q,float2(.89,2.1)),dot(q,float2(1.69,-.74)))+warp*2.9+time*float2(.7,-.54));
    float3 band=focus.x+.77*focus.y+float3(-.117,0,.117);
    return exp2(-band*band*6)*saturate(.6+warp.y);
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

float4 WaterV2PS(float2 uv:TEXCOORD0,float3 relative:TEXCOORD1,float3 normal:TEXCOORD2,float fogDepth:TEXCOORD3,float4 color:COLOR0,float2 pixel:VPOS):COLOR0 {
    float t=EyeTime.w*Sun.w;
    float3 world=relative+EyeTime.xyz;
    // WdKebaras and WdCisland have stable world IDs. DuAhplan is a custom
    // island chain whose native water tiles uniquely share level 109.
    float cold=WaterMode.w==2 ? 1:0;
    float kronna=(WaterMode.w!=1 && abs(world.y-109)<.05) ? 1:0;
    float coast=max(cold,max(kronna,WaterMode.w==3 ? 1:0));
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
    // Swell changes the reflected rays, never the positions of adjacent tiles.
    float2 phase=float2(dot(world.xz,float2(.28,.19)),dot(world.xz,float2(-.13,.37)))+t*float2(.73,-.56);
    float2 swell=cos(phase+second*.19)*float2(.041,.032)*coast*(1-.48*cold)*smoothstep(.2,3,vertical);
    float2 tilt=(ripple*Surface.x*.18+swell)*rippleFade;
    float3 n=normalize(lerp(geometric,normal+float3(tilt.x,0,tilt.y),surface*shore));
    if(v.y<0)n=-n;
    float4 tex=tex2D(OriginalWater,uv+ripple*Surface.x*.008);
    float3 body=lerp(float3(.18,.405,.578),float3(.084,.43,.534),coast);
    body=lerp(body,float3(.17,.373,.485),cold);
    body=lerp(body,tex.rgb,Detail.x)*lerp(float3(.75,.78,.82),float3(1,1,1),saturate(color.rgb));
    float3 light=normalize(LightDir.xyz+float3(0,.00001,0));
    float3 illumination=saturate(BodyAmbient.rgb+BodyDiffuse.rgb*saturate(dot(n,light)));
    float haze=smoothstep(.79,.98,dot(FogColor.rgb,float3(.3,.55,.15)));
    body=lerp(body,float3(.31,.53,.645),haze*.38);
    body=lerp(body,float3(.155,.254,.342),WaterMode.x*.72);
    body*=illumination;
    // Keep the reflection readable while the caustic pattern moves independently.
    float2 slope=mul(float4(n-geometric,0),View).xy;
    slope.y+=dot(float3(View[0].z,0,View[2].z),n-geometric)*.68;
    float2 shift=clamp(slope*float2(.032,-.065),-.005,.005)*rippleFade*shore*surface;
    float4 reflected=reflectedSample(clamp(screenUV+shift,Screen.xy,1-Screen.xy),v,world.y,illumination);
    float3 scene=reflected.rgb;
    float broad=1-macroFacing;
    float surfaceF=.025+.975*pow(broad,5);

    float warmth=max(WaterMode.x,smoothstep(.15,.55,scene.r-scene.b));
    float luminance=dot(scene,float3(.2126,.7152,.0722));
    scene=lerp(scene,luminance.xxx,lerp(.29,.145,warmth))*.93+.055;
    float edge=smoothstep(.00,.32,vertical);
    float skyWeight=.125+.22*broad+.105*surfaceF+.132*warmth;
    skyWeight*=1-.44*smoothstep(.54,.94,luminance);
    float sceneryWeight=.185+.32*broad+.12*surfaceF;
    float reflectionWeight=lerp(skyWeight,sceneryWeight,reflected.a)*edge*surface;
    float3 sky=scene;sky.g+=warmth*.15*max(0,sky.r-sky.g);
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
            opticalDepth*=lerp(1.32,lerp(.56,1.04,smoothstep(.12,2.4,vertical)),coast);
            float3 transmission=exp(-float3(1.21,.93,.84)*opticalDepth);
            base=through*transmission+body*(1-transmission);
            float shallows=saturate(opticalDepth*1.35)*exp(-opticalDepth*.72);
            base+=lerp(float3(.018,.04,.055),float3(.009,.133,.119),coast*(1-.65*cold))*illumination*shallows;
        }
    }
    base=lerp(base,sky,reflectionWeight);
    float travel=min(vertical,5)*rsqrt(.78+macroFacing*macroFacing);
    float2 floorXZ=world.xz-v.xz*travel +ripple*.070*shore;
    float3 field=lightBands(floorXZ*1.12,t*.53);
    float weight=surface*smoothstep(.02,.4,vertical)*exp(-vertical*.36)*(1-smoothstep(.045,.18,footprint));
    base+=float3(.084,.094,.102)*illumination*weight*field*(1-.4*warmth);
    // Let deep water catch light even where no shallow bed or scenery is visible.
    base+=float3(.034,.051,.056)*illumination*(ripple.y+.35*first.x)*surface*edge*rippleFade;
    // Broken wash at the depth intersection. No stripe over open water or skirts.
    float wash=saturate(.51+.31*ripple.x+.23*second.y);
    float crest=exp2(-vertical*vertical*lerp(40,18,coast))*(.47+.53*wash);
    float foamDistance=vertical-.07-.105*wash;
    crest+=coast*wash*exp2(-foamDistance*foamDistance*265)*(1-smoothstep(.05,.2,footprint));
    base=lerp(base,float3(.91,.935,.93)*illumination,(.32+.14*coast)*crest*surface);
    float3 h=normalize(v+light);
    float spec=.26*pow(saturate(dot(n,h)),lerp(64,320,Sun.y))*Sun.x*LightDir.w;
    base+=LightColor.rgb*spec*shore*surface;
    // Surface depth participates in the post pass. No distant bottom bleeding back over the mirror.
    clip(tex.a-.001);
    return float4(base,tex.a);
}
