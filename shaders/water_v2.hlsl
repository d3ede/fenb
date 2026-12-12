#include "water_ps.hlsl"
float4 WaterMode : register(c24); // sunset warmth, valid planar pass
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
    float3 red=d-.124,blue=d+.124;
    return float3(dot(exp2(-red*red*8.6),wgt),dot(exp2(-d*d*8.6),wgt),dot(exp2(-blue*blue*8.6),wgt));
}
float3 reflectedSample(float2 coord, float3 view, float height, float3 light) {
    float3 ray=reflect(-view,float3(0,1,0));
    float3 sky=lerp(FogColor.rgb,float3(.36,.58,.78),saturate(ray.y*.8+.2))*light;
    if(WaterMode.z>.5) sky=tex2Dlod(RiverSky,float4((coord-Viewport.xy)/Viewport.zw,0,0)).rgb;
    else if(Detail.w>.5) sky=texCUBE(SkyEnvironment,ray).rgb;
    if(WaterMode.y<.5) return sky;
    // The target contains only above-water geometry. Reject a different river level.
    float4 geom=tex2Dlod(SceneReflection,float4(coord,0,0));
    float level=tex2Dlod(RiverPlane,float4(.5,.5,0,0)).r;
    float valid=1-smoothstep(.04,.32,abs(height-level));
    return lerp(sky,geom.rgb,geom.a*valid);
}

float4 WaterV2PS(float2 uv:TEXCOORD0,float3 relative:TEXCOORD1,float3 normal:TEXCOORD2,float fogDepth:TEXCOORD3,float4 color:COLOR0,float2 pixel:VPOS):COLOR0 {
    float t=EyeTime.w*Sun.w;
    float3 world=relative+EyeTime.xyz;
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
    // Animated shading is separate from the static geometric plane used to locate reflected objects.
    float3 n=normalize(lerp(geometric,normal,surface)+float3(ripple.x,0,ripple.y)*Surface.x*.18*rippleFade*surface);
    float2 screenUV=(pixel+.5)*Screen.xy;
    float path=3,shore=1;
    if(Optics.x>.5){
        float floorZ=DepthZ(screenUV);
        path=clamp((floorZ-viewPosition.z)*length(viewPosition)/max(.1,viewPosition.z),0,80);
        shore=.2+.8*smoothstep(0,max(Optics.z,fwidth(path)*2),path);
        n=normalize(lerp(float3(0,1,0),n,shore));
    }
    if(v.y<0)n=-n;
    float facing=saturate(abs(dot(n,v)));
    float fresnel=.025+.975*pow(1-facing,5);
    float4 tex=tex2D(OriginalWater,uv+ripple*Surface.x*.008);
    float3 body=lerp(float3(.115,.285,.48),float3(.33,.51,.63),Sun.z);
    body=lerp(body,tex.rgb,Detail.x)*lerp(float3(.75,.78,.82),float3(1,1,1),saturate(color.rgb));
    float3 light=normalize(LightDir.xyz+float3(0,.00001,0));
    float3 illumination=saturate(BodyAmbient.rgb+BodyDiffuse.rgb*saturate(dot(n,light)));
    float haze=smoothstep(.79,.98,dot(FogColor.rgb,float3(.3,.55,.15)));
    body=lerp(body,float3(.62,.805,.92),haze);
    body=lerp(body,float3(.16,.228,.282),WaterMode.x);
    body*=illumination;
    // Keep the reflection readable while the caustic pattern moves independently.
    float2 slope=mul(float4(n-geometric,0),View).xy;
    slope.y+=dot(float3(View[0].z,0,View[2].z),n-geometric)*.68;
    float2 shift=clamp(slope*float2(.024,-.045),-.005,.005)*rippleFade*shore*surface;
    float3 scene=reflectedSample(clamp(screenUV+shift,Screen.xy,1-Screen.xy),v,world.y,illumination);
    float macroFacing=saturate(abs(dot(geometric,v)));
    float broad=1-macroFacing;
    float grazing=.025+.975*pow(broad,5);
    float surfaceF=lerp(grazing,fresnel,.42);

    float warmth=max(WaterMode.x,smoothstep(.15,.55,scene.r-scene.b));
    float luminance=dot(scene,float3(.2126,.7152,.0722));
    scene=lerp(scene,luminance.xxx,lerp(.29,.145,warmth))*.93+.055;
    float vertical=Optics.x>.5 ? path*macroFacing : 2;
    float edge=smoothstep(.00,.32,vertical);
    float reflectionWeight=(lerp(.59,.155,macroFacing)+surfaceF*.31)*edge*surface;
    reflectionWeight=lerp(reflectionWeight,lerp(.815,.315,macroFacing)*edge*surface,warmth);
    float3 sky=scene;sky.g+=warmth*.305*max(0,sky.r-sky.g);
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
            float3 transmission=exp(-float3(1.21,.93,.84)*opticalDepth);
            base=through*transmission+body*(1-transmission);
            float shallows=saturate(opticalDepth*1.35)*exp(-opticalDepth*.72);
            base+=float3(.026,.045,.066)*illumination*shallows;
        }
    }
    base=lerp(base,sky,reflectionWeight);
    float travel=min(vertical,5)*rsqrt(.78+macroFacing*macroFacing);
    float2 floorXZ=world.xz-v.xz*travel +ripple*.070*shore;
    float3 field=lightBands(floorXZ*.895,t*.67);
    float weight=surface*smoothstep(.02,.53,vertical)*exp(-vertical*.19)*(1-smoothstep(.068,.27,footprint));
    base+=lerp(float3(.163,.17,.176),float3(.099,.083,.061),warmth)*illumination*weight*min(1.0,field);
    float crest=exp2(-vertical*vertical*26)*(.74+.26*ripple.x);
    base=lerp(base,float3(.91,.935,.93)*illumination,.46*crest*surface);
    float3 h=normalize(v+light);
    float nh=saturate(dot(n,h)),nl=saturate(dot(n,light)),nv=max(.04,facing);
    float roughness=lerp(.32,.11,Sun.y);
    float alpha2=pow(roughness,4);
    float denom=nh*nh*(alpha2-1)+1;
    float distribution=alpha2/(3.14159265*denom*denom);
    float smithK=(roughness+1)*(roughness+1)*.125;
    float geometry=nv/(nv*(1-smithK)+smithK)*nl/(nl*(1-smithK)+smithK);
    float lightFresnel=.02+.98*pow(1-saturate(dot(v,h)),5);
    float spec=min(.49,distribution*geometry*lightFresnel/max(.001,4*nv))*Sun.x*LightDir.w;
    base+=LightColor.rgb*spec*shore*surface;
    // Surface depth participates in the post pass. No distant bottom bleeding back over the mirror.
    clip(tex.a-.001);
    return float4(base,tex.a);
}
