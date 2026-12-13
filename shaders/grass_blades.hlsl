// Instanced ribbons and painted leaf cards share pinned roots and world-space wind.
#include "grass_ground_color.hlsli"
sampler2D Ground:register(s0);
sampler2D Contacts:register(s1);
sampler2D LeafArt:register(s2);
row_major float4x4 ViewProjection:register(c0);
float4 Eye:register(c4);
float4 Map:register(c5); // map center xz, radius, resolution
float4 Shape:register(c6); // height, width, variation, slope cosine
float4 Band:register(c7); // spacing, inner, outer, fade width
float4 Wind:register(c8); // direction xz, strength, time
float4 SunDirection:register(c9);
float4 SunColor:register(c10);
float4 Ambient:register(c11);
float4 Look:register(c12); // brightness, saturation, dryness, base shading
float4 Fog:register(c13);
float4 FogColor:register(c14);
float4 Extra:register(c15); // wind speed, cell anchor xz, snow grass
float4 Forward:register(c16);
float4 Lod:register(c18); // nested-grid factor, base spacing, total range, fade
float4 Center:register(c17); // player position; Eye remains the actual camera for fog
float4 GroundControl:register(c28);
float4 CardControl:register(c19); // brightness, saturation, dryness, style
struct Input {float4 blade:POSITION;float2 offset:TEXCOORD0;float height:TEXCOORD1;float2 cell:TEXCOORD2;};
struct Output {float4 position:POSITION;float4 color:COLOR0;float3 leaf:TEXCOORD0;float2 groundUV:TEXCOORD1;};
float Hash(float2 p) {
    float3 v=frac(float3(p.x,p.y,p.x)*.1031);
    v+=dot(v,v.yzx+33.33);
    return frac((v.x+v.y)*v.z);
}
float4 Surface(float2 uv,bool adapt,out float4 groundColor) {
    float2 p=uv*Map.w-.5,base=floor(p),f=frac(p);
    float2 a=(base+.5)/Map.w,b=1/Map.w;
    float4 v0=tex2Dlod(Ground,float4(a,0,0));
    float4 v1=tex2Dlod(Ground,float4(a+float2(b.x,0),0,0));
    float4 v2=tex2Dlod(Ground,float4(a+float2(0,b.y),0,0));
    float4 v3=tex2Dlod(Ground,float4(a+b,0,0));
    float4 value=lerp(lerp(v0,v1,f.x),lerp(v2,v3,f.x),f.y);
    groundColor=0;
    if(adapt){
        // Decode before filtering so a packed color cannot bleed between channels.
        float4 weights=float4(1-f.x,f.x,1-f.x,f.x)*float4(1-f.y,1-f.y,f.y,f.y);
        float signedLuma;
        groundColor=FilterGrassGroundColor(float4(v0.a,v1.a,v2.a,v3.a),weights,signedLuma);
        value.a=signedLuma;
    }
    // Reject a footprint crossing a road/prop instead of interpolating a few
    // surviving blades over its silhouette. Never interpolate across levels.
    float coverage=min(min(v0.g,v1.g),min(v2.g,v3.g));
    float high=max(max(v0.r,v1.r),max(v2.r,v3.r));
    float low=min(min(v0.r,v1.r),min(v2.r,v3.r));
    value.g=coverage;
    if(high-low>max(.4,16*Map.z/Map.w))value.g=0;
    return value;
}

float FogFactor(float3 p) {
    float mode=abs(Fog.x);
    if(mode<.5)return 1;
    float d=Fog.x<0?length(p-Eye.xyz):dot(p-Eye.xyz,Forward.xyz);
    if(mode<1.5)return saturate(exp(-d*Fog.y));
    if(mode<2.5)return saturate(exp(-d*d*Fog.y*Fog.y));
    return saturate((Fog.w-d)/max(.0001,Fog.w-Fog.z));
}
Output GrassBlade(Input i,bool adapt) {
    Output o=(Output)0;
    // Every coarse root is an exact subset of the finer world grid. Camera
    // movement cannot reseed roots, and shared blades keep their planted bases.
    float2 cell=(i.cell+Extra.yz)*Lod.x;
    float r=Hash(cell),r2=Hash(cell+17.3),r3=Hash(cell+41.7);
    float2 patchCell=floor(cell*.25);
    float2 patchOffset=(float2(Hash(patchCell+101.7),Hash(patchCell+157.3))*2-1)*1.1;
    float2 root=(cell+patchOffset+float2(r,r2)*.8+.1)*Lod.y;
    float distance=length(root-Center.xz);
    float cameraDistance=length(root-Eye.xz);
    if(distance<Band.y||distance>=Band.z){o.position=float4(2,2,2,1);return o;}
    float leaf=Hash(cell+i.blade.w*13.71+9.4);
    float patch=Hash(floor(root*.16));
    float simple=adapt?0:i.offset.y;
    float angle=i.blade.z+r*6.2831853+(leaf-.5)*.7;
    float sn,cs;sincos(angle,sn,cs);
    float2 radial=float2(cs,sn),side=float2(-sn,cs);
    float2 offset=radial*i.offset.x*Shape.x;
    float2 planted=root+offset;
    float2 uv=float2((planted.x-Map.x)/(2*Map.z)+.5,.5-(planted.y-Map.y)/(2*Map.z));
    float4 groundColor;
    float4 surface=Surface(uv,adapt,groundColor);
    float snow=surface.a<0||Extra.w>1.5?1:0;
    bool localWinter=adapt&&Extra.w>2.5;
    float brightness=dot(groundColor.rgb,float3(.2126,.7152,.0722));
    float spread=max(groundColor.r,max(groundColor.g,groundColor.b))-min(groundColor.r,min(groundColor.g,groundColor.b));
    float snowCover=saturate((brightness-.22)*2.5)*saturate((.22-spread)*6.6667);
    if(localWinter){
        snow=lerp(.14,.80,snowCover);
        if(r2>.70-.38*snowCover){o.position=float4(2,2,2,1);return o;}
    }
    float coverage=smoothstep(.02,.18,surface.g);
    float slope=smoothstep(max(0,Shape.w-.07),min(1,Shape.w+.04),surface.b);
    float contact=tex2Dlod(Contacts,float4(uv,0,0)).r;
    float obstacle=Center.y+(0.5-contact)*1024;
    bool water=contact>2;
    bool paving=contact>1&&!water;
    if(paving)obstacle=Center.y+(contact-1.5)*1024;
    bool submerged=water&&surface.r<=Center.y+(contact-2.5)*1024+.025;
    float clearance=obstacle-surface.r;
    bool solid=contact>0&&!water;
    bool blocked=solid&&(paving?clearance>=-.5&&clearance<=.85:clearance>=-.10&&clearance<=.14);
    if(any(uv<0)||any(uv>1)||coverage*slope<.001||(snow>0&&Extra.w<.5)||submerged||blocked){
        o.position=float4(2,2,2,1);return o;
    }
    float fade=1;
    // Fade only roots that do not survive in the next nested grid. Survivors
    // cross the LOD boundary at exactly the same location and full height.
    float2 parent=frac(cell/(Lod.x*2));
    bool survives=all(parent<.25)&&Band.z<Lod.z-.01;
    if(!survives)fade=1-smoothstep(Band.z-max(Band.w,Band.z*.35),Band.z,distance);
    float growth=sqrt(fade*coverage*slope);
    float t=i.blade.y;
    float height=Shape.x*i.height*lerp(1,.8+leaf*.55+patch*.15,Shape.z)*growth;
    float simpleShape=0;
    if(simple>.5){
        simpleShape=frac(leaf*7.31+r3);
        height=Shape.x*lerp(.48,1.08,leaf)*lerp(.9,1.1,patch)*
            lerp(1,.75+simpleShape*.5,Shape.z)*growth;
        height*=lerp(1,.78,snow);
    }
    // A raised canopy or stall leaves room to grow. Shorten the blades
    // underneath it instead of clearing the projection of the whole object.
    if(solid&&!paving&&clearance>.14)height=min(height,clearance-.04);
    float phase=dot(root,float2(.19,.13))+Wind.w*Extra.x*1.35;
    float sway=(sin(phase)*.65+sin(phase*1.7+r3*6.2831853)*.35)*Wind.z;
    float coverScale=1+smoothstep(min(15,Lod.z*.34)*.65,min(15,Lod.z*.34),distance)+
        2*smoothstep(min(42,Lod.z*.7)*.65,min(42,Lod.z*.7),distance);
    float span=growth*sqrt(coverScale)*max(1,cameraDistance/40);
    float3 p=float3(root.x+offset.x,surface.r+.008,root.y+offset.y);
    if(simple>.5){
        // The alpha strip contains multiple curved leaves with distributed
        // roots. Do not taper the whole carrier into one giant leaf again.
        float width=Shape.x*(.65+leaf*.30)*clamp(Shape.y/.03,.25,4)*span;
        p.xz+=radial*height*(.06+simpleShape*.16)*t*t+side*(leaf-.5)*height*.08*t*t+
            Wind.xy*sway*height*t*t+side*i.blade.x*width*.5;
        p.y-=lerp(.006,.025,snow);
    }else{
        float2 lean=(radial*(.18+leaf*.6)+Wind.xy*sway)*height;
        float width=Shape.y*1.15*(1-t)*(.9+.8*sin(t*3.14159265))*(.85+leaf*.3)*span;
        p.xz+=lean*t*t+side*((leaf-.5)*height*.16*t*t+i.blade.x*width*.5);
    }
    p.y+=height*t;
    // Detailed keeps its soft upward bias; the simple strips have more upright
    // faces so their orientation changes the light. Both faces transmit light.
    float normalSide=simple>.5?.85:.25;
    float3 n=normalize(float3(radial.x*normalSide,simple>.5?.6:1,radial.y*normalSide));
    float light=.45+.55*abs(dot(n,SunDirection.xyz));
    float3 lighting=Ambient.rgb+SunColor.rgb*light;
    // Native ambient plus sun can exceed display white. Keep the painted
    // palette readable instead of clipping a whole field to yellow/white.
    lighting/=max(1,max(lighting.r,max(lighting.g,lighting.b)));
    lighting*=lerp(.96,1.04,r3)*lerp(1-Look.w*lerp(.22,.38,snow),lerp(1.04,1.02,snow),t)*
        lerp(.88+abs(surface.a)*.22,.94,snow);
    float3 color;
    if(simple>.5){
        float3 tint=lerp(float3(.88,.98,.89),float3(1.04,1.01,.96),leaf*.61+patch*.39);
        color=lerp(lighting,dot(lighting,float3(.2126,.7152,.0722)),.35*(1-snow))*tint;
        o.leaf=float3(.5+.5*i.blade.x*(leaf<.5?-1:1),1-t,snow);
    }else{
        float3 base=lerp(float3(.16,.30,.055),float3(.25,.39,.07),leaf*.35+patch*.65);
        float3 tip=lerp(float3(.43,.60,.13),float3(.56,.68,.18),leaf*.4+patch*.6);
        float3 fresh=lerp(base,tip,smoothstep(.08,.95,t));
        float3 icy=lerp(float3(.52,.58,.61),float3(.79,.83,.85),t);
        if(localWinter){
            icy=groundColor.rgb*(.40+.60*t)+float3(.03,.025,.01);
        }
        if(adapt){
            const float3 luma=float3(.2126,.7152,.0722);
            float brightness=abs(surface.a);
            float lift=(dot(fresh,luma)+.32)/(brightness+.32);
            fresh=lerp(fresh,groundColor.rgb*lift,groundColor.a*(.80-.45*t));
        }
        float3 tint=lerp(lerp(fresh,float3(.58,.49,.20),Look.z),icy,snow);
        color=tint*lighting;
        o.leaf=float3(i.blade.x,t,snow);
    }
    o.position=mul(float4(p,1),ViewProjection);
    o.groundUV=.5+(p.xz-Map.xy)*float2(1,-1)/(2*Map.z);
    o.color=float4(color,FogFactor(p));
    return o;
}
Output GrassBladeVS(Input i) { return GrassBlade(i,false); }
Output GrassBladeAdaptedVS(Input i) { return GrassBlade(i,true); }
float4 Horizon:register(c31);
float4 GrassBladePS(Output i,float2 pixel:VPOS,out float4 mask:COLOR1):COLOR0 {
    mask=1;
    clip(tex2D(Ground,i.groundUV).g);
    if(CardControl.w>.5){
        float4 art=tex2D(LeafArt,i.leaf.xy);
        clip(art.a-.5);
        art.rgb=saturate(art.rgb*float3(.88,1.04,.94));
        float shade=dot(art.rgb,float3(.2126,.7152,.0722));
        float3 dry=float3(.58,.49,.20)*lerp(.62,1.2,shade);
        float3 stem=lerp(float3(.24,.27,.17),float3(.55,.58,.42),shade);
        float coating=smoothstep(.60,.95,1-i.leaf.y);
        float3 ice=lerp(stem,float3(.85,.89,.91)*(.78+.22*shade),coating);
        float3 color=lerp(lerp(art.rgb,dry,CardControl.z),ice,i.leaf.z)*i.color.rgb;
        float luma=dot(color,float3(.2126,.7152,.0722));
        color=lerp(luma,color,lerp(CardControl.y,min(CardControl.y,1),i.leaf.z))*CardControl.x;
        return float4(lerp(FogColor.rgb,color,i.color.a),1);
    }
    // The signed cross-section is -1..1. A fragment covering much of
    // that width is a subpixel tip or an edge-on blade.
    float footprint=max(.001,fwidth(i.leaf.x));
    float coverage=saturate(.5+(1-abs(i.leaf.x))/footprint)*clamp(2/footprint,.42,1);
    float rib=.99+.01*(1-abs(i.leaf.x));
    float3 color=i.color.rgb*rib;
    float luma=dot(color,float3(.2126,.7152,.0722));
    color=lerp(luma,color,lerp(CardControl.y,min(CardControl.y,1),i.leaf.z))*CardControl.x;
    float elevation=dot(float3(pixel,1),Horizon.xyz);
    coverage+=.9*coverage*(1-coverage)*smoothstep(-.35,0,elevation);
    mask.a=coverage;
    // Negative brightness is reserved for the MSAA coverage pass.
    return CardControl.x<0 ? mask : float4(lerp(FogColor.rgb,color,i.color.a),coverage);
}
