// Original env_grass mesh. Its position/UV data and local origin stay intact.
#include "grass_ground_color.hlsli"
sampler2D Ground:register(s0);
sampler2D Contacts:register(s1);
sampler2D Summer:register(s2);
sampler2D Winter:register(s3);
sampler2D BushRound:register(s4);
sampler2D BushBlossom:register(s5);
sampler2D BushBlue:register(s6);
row_major float4x4 ViewProjection:register(c0);
float4 Eye:register(c4);
float4 Map:register(c5);
float4 Shape:register(c6);
float4 Band:register(c7);
float4 Wind:register(c8);
float4 SunDirection:register(c9);
float4 SunColor:register(c10);
float4 Ambient:register(c11);
float4 Look:register(c12);
float4 Fog:register(c13);
float4 FogColor:register(c14);
float4 Extra:register(c15);
float4 Forward:register(c16);
float4 Center:register(c17);
float4 Lod:register(c18);
float4 CardControl:register(c19);
float4 GroundControl:register(c28); // packed terrain color, Flaris, marsh grass
float4 GroundAmbient:register(c29);
float4 SnowPressure:register(c30); // field center xz, radius, compression
struct Input {float3 position:POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD0;float2 anchor:TEXCOORD1;float2 cell:TEXCOORD2;};
struct Output {float4 position:POSITION;float4 color:COLOR0;float3 uv:TEXCOORD0;float2 groundUV:TEXCOORD1;float4 terrain:TEXCOORD2;};
float Hash(float2 p){float3 v=frac(float3(p.x,p.y,p.x)*.1031);v+=dot(v,v.yzx+33.33);return frac((v.x+v.y)*v.z);}
float4 Surface(float2 uv,out float4 groundColor){
    float2 p=uv*Map.w-.5,base=floor(p),f=frac(p),a=(base+.5)/Map.w,b=1/Map.w;
    float4 v0=tex2Dlod(Ground,float4(a,0,0)),v1=tex2Dlod(Ground,float4(a+float2(b.x,0),0,0));
    float4 v2=tex2Dlod(Ground,float4(a+float2(0,b.y),0,0)),v3=tex2Dlod(Ground,float4(a+b,0,0));
    float4 value=lerp(lerp(v0,v1,f.x),lerp(v2,v3,f.x),f.y);
    groundColor=0;
    if(GroundControl.x>.5){
        float4 weights=float4(1-f.x,f.x,1-f.x,f.x)*float4(1-f.y,1-f.y,f.y,f.y);
        groundColor=FilterGrassGroundColor(float4(v0.a,v1.a,v2.a,v3.a),weights,value.a);
    }
    value.g=min(min(v0.g,v1.g),min(v2.g,v3.g));
    float high=max(max(v0.r,v1.r),max(v2.r,v3.r)),low=min(min(v0.r,v1.r),min(v2.r,v3.r));
    if(high-low>max(.4,16*Map.z/Map.w))value.g=0;
    return value;
}
float4 Surface(float2 uv){float4 groundColor;return Surface(uv,groundColor);}
float FogFactor(float3 p){
    float mode=abs(Fog.x);if(mode<.5)return 1;
    float d=Fog.x<0?length(p-Eye.xyz):dot(p-Eye.xyz,Forward.xyz);
    if(mode<1.5)return saturate(exp(-d*Fog.y));
    if(mode<2.5)return saturate(exp(-d*d*Fog.y*Fog.y));
    return saturate((Fog.w-d)/max(.0001,Fog.w-Fog.z));
}
Output GrassModelVS(Input i){
    Output o=(Output)0;
    float2 cell=(i.cell+Extra.yz)*Lod.x;
    float r=Hash(cell),r2=Hash(cell+17.3),r3=Hash(cell+41.7);
    float2 origin=(cell+(float2(r,r2)-.5)*(GroundControl.z>0?1.12:.35))*Lod.y;
    float bandDistance=length(origin-Center.xz);
    if(bandDistance<Band.y||bandDistance>=Band.z){o.position=float4(2,2,2,1);return o;}
    float sn,cs;sincos(r3*6.2831853,sn,cs);
    float width=clamp(Shape.y/.03,.25,4);
    float2 local=float2(i.position.x*cs-i.position.z*sn,i.position.x*sn+i.position.z*cs)*width;
    float2 anchor=float2(i.anchor.x*cs-i.anchor.y*sn,i.anchor.x*sn+i.anchor.y*cs)*width;
    // The six folded tufts in a marsh instance share a rotation, but each
    // has its own proportions. Scale around the root, never the mesh pivot.
    float stature=1;
    [branch] if(GroundControl.z>0){
        float2 seed=cell+i.anchor*31.7;
        float breadth=Hash(seed+4.3);
        local=anchor+(local-anchor)*lerp(.70,1.43,breadth);
        stature=lerp(.64,1.45,Hash(seed+78.2));
    }
    float2 planted=origin+anchor;
    float2 uv=float2((planted.x-Map.x)/(2*Map.z)+.5,.5-(planted.y-Map.y)/(2*Map.z));
    float4 groundColor;float4 surface=Surface(uv,groundColor);
    float snow=surface.a<0||Extra.w>1.5?1:0;
    bool localWinter=GroundControl.x>.5&&Extra.w>2.5;
    float brightness=dot(groundColor.rgb,float3(.2126,.7152,.0722));
    float spread=max(groundColor.r,max(groundColor.g,groundColor.b))-min(groundColor.r,min(groundColor.g,groundColor.b));
    float snowCover=smoothstep(.22,.62,brightness)*(1-smoothstep(.07,.22,spread));
    if(localWinter){
        snow=lerp(.14,.80,snowCover);
        if(Hash(cell+91.4)>.70-.38*snowCover){o.position=float4(2,2,2,1);return o;}
    }
    float coverage=smoothstep(.02,.18,surface.g);
    float slope=smoothstep(max(0,Shape.w-.07),min(1,Shape.w+.04),GroundControl.z>0?-surface.b:surface.b);
    float contact=tex2Dlod(Contacts,float4(uv,0,0)).r;
    bool water=contact>2,paving=contact>1&&!water,solid=contact>0&&!water;
    float obstacle=Center.y+(.5-contact)*1024;if(paving)obstacle=Center.y+(contact-1.5)*1024;
    float clearance=obstacle-surface.r;
    bool blocked=solid&&(paving?clearance>=-.5&&clearance<=.85:clearance>=-.10&&clearance<=.14);
    bool submerged=water&&surface.r<=Center.y+(contact-2.5)*1024+.025;
    if(any(uv<0)||any(uv>1)||coverage*slope<.001||(snow>0&&Extra.w<.5)||submerged||blocked){o.position=float4(2,2,2,1);return o;}
    float distance=length(planted-Center.xz);
    float fade=1-smoothstep(Lod.z-max(1,Lod.z*Lod.w),Lod.z,distance);
    if(fade<.001){o.position=float4(2,2,2,1);return o;}
    float height=Shape.x/.6*lerp(1,.85+.30*Hash(cell+73.2),Shape.z)*sqrt(fade*coverage*slope);
    height*=stature;
    if(solid&&!paving&&clearance>.14)height=min(height,(clearance-.04)/.88481617);
    float t=saturate(i.position.y/.88481617);
    float phase=dot(planted,float2(.19,.13))+Wind.w*Extra.x*1.35;
    float sway=(sin(phase)*.65+sin(phase*1.7+r3*6.2831853)*.35)*Wind.z;
    float3 p=float3(origin.x+local.x,surface.r+i.position.y*height,origin.y+local.y);
    p.xz+=Wind.xy*sway*height*t*t*.35;
    float light=.45+.55*abs(dot(normalize(i.normal),SunDirection.xyz));
    float3 lighting=Ambient.rgb+SunColor.rgb*light;
    lighting/=max(1,max(lighting.r,max(lighting.g,lighting.b)));
    lighting*=lerp(.96,1.04,r3)*lerp(1-Look.w*.22,1.04,t);
    // Surface.a is ground luminance with or without packed terrain tint.
    if(GroundControl.z>0)lighting*=lerp(.82,1.08,smoothstep(.15,.56,abs(surface.a)));
    o.position=mul(float4(p,1),ViewProjection);o.color=float4(lighting,FogFactor(p));
    o.groundUV=.5+(p.xz-Map.xy)*float2(1,-1)/(2*Map.z);
    // OBJ V is bottom-up; convert the convention only, without repacking UVs.
    o.uv=float3(i.uv.x,1-i.uv.y,snow);o.terrain=float4(groundColor.rgb,localWinter?snowCover:-1);return o;
}
float4 Horizon:register(c31);
float4 GrassModelPS(Output i,float2 pixel:VPOS,out float4 mask:COLOR1):COLOR0 {
    // Integrate a slightly wider footprint before testing thin blades.
    float4 sampleUV=float4(i.uv.xy,0,.55);
    float4 art=lerp(tex2Dbias(Summer,sampleUV),tex2Dbias(Winter,sampleUV),i.uv.z);
    // The marsh cutout has black transparent texels around thin leaves.
    // Compensate filtered edges without brightening opaque blades.
    if(GroundControl.z>0){
        float3 leaf=saturate(art.rgb/max(.66,art.a));
        // Match the lighter yellow-green tips of the meadow atlas while
        // retaining the darker painted bases and veins of the wetland leaf.
        float tip=smoothstep(.04,.90,1-i.uv.y);
        float3 tint=lerp(float3(.98,.98,1),float3(1.15,1.04,1),tip);
        art.rgb=saturate(lerp(leaf,dot(leaf,float3(.21,.72,.07)),.17)*tint);
    }
    // Mip alpha represents fractional coverage. Keep the opaque core, but
    // let filtered edges cross the old half-alpha threshold continuously.
    float coverage=smoothstep(.10,.90,art.a);
    clip(coverage-.09);
    // Keep fine blades legible against bright sky without hardening the mip cutoff.
    float elevation=dot(float3(pixel,1),Horizon.xyz);
    coverage+=.9*coverage*(1-coverage)*smoothstep(-.35,0,elevation);
    clip(tex2D(Ground,i.groundUV).g);
    float shade=dot(art.rgb,float3(.2126,.7152,.0722));
    float3 color=lerp(art.rgb,float3(.58,.49,.20)*lerp(.62,1.2,shade),CardControl.z*(1-i.uv.z))*i.color.rgb;
    if(i.terrain.a>=0){
        float tip=smoothstep(.25,.9,i.uv.y);
        float3 stem=lerp(float3(.29,.26,.18),i.terrain.rgb*.85,.6);
        float3 frost=i.terrain.rgb*1.03+float3(.025,.03,.035);
        float3 matched=lerp(stem,frost,tip*lerp(.22,.85,i.terrain.a));
        color=lerp(color,matched*(.85+.15*shade)*i.color.rgb,.85);
    }
    float luma=dot(color,float3(.2126,.7152,.0722));color=lerp(luma,color,CardControl.y)*CardControl.x;
    mask=float4(1,1,1,coverage);
    // Negative brightness is reserved for the MSAA coverage pass.
    return CardControl.x<0 ? mask : float4(lerp(FogColor.rgb,color,i.color.a),coverage);
}

row_major float4x4 PlantMotion:register(c20);
float4 Plant:register(c24); // acceptance probability, scale range, species salt
float4 PlantGrid:register(c25); // cell spacing, radius, world salt, 0 for grass, 1 for bushes, 2 for bush varieties
float4 PlantAmbient:register(c26); // Global and directional ambient light for the native plant meshes.
struct PlantInput {float3 position:POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD0;float berry:TEXCOORD1;float2 cell:TEXCOORD2;};
struct PlantOutput {
    float4 position:POSITION;
    float4 color:COLOR0;
    float3 uv:TEXCOORD0;
    float2 groundUV:TEXCOORD1;
    float berry:TEXCOORD2;
    float3 berryNormal:TEXCOORD3;
    float3 berryHalfVector:TEXCOORD4;
    float bush:TEXCOORD5;
};

float BushVariety(float roll) {
    // Relative weights: original 10, narrow 4, round 4, red 3, blossoms 2, blue 1.
    float bucket=roll*24;
    if(bucket<10)return 0;
    if(bucket<14)return 1;
    if(bucket<18)return 2;
    if(bucket<21)return 4;
    if(bucket<23)return 3;
    return 5;
}

PlantOutput UnderstoryVS(PlantInput i) {
    PlantOutput o=(PlantOutput)0;
    o.position=float4(2,2,2,1);
    float2 cell=i.cell+Extra.yz;
    float2 seed=cell+Plant.w+PlantGrid.z;
    float2 patch=floor(cell/4)+PlantGrid.z;
    float probability=Plant.x*lerp(.12,1.88,Hash(patch+21.2));
    if(Hash(seed+18.7)>=probability)return o;
    // The material choice is independent of acceptance, placement, rotation and scale.
    float variety=PlantGrid.w>1?BushVariety(Hash(seed+107.5)):0;
    if(i.berry>0&&variety!=4)return o;
    float2 origin=(cell+(float2(Hash(seed+3.2),Hash(seed+11.6))-.5)*.80)*PlantGrid.x;
    float distance=length(origin-Center.xz);
    if(distance>=PlantGrid.y)return o;
    float2 rootUV=.5+(origin-Map.xy)*float2(1,-1)/(2*Map.z);
    if(any(rootUV<0)||any(rootUV>1))return o;
    float4 surface=Surface(rootUV);
    if(surface.g<.18||abs(surface.b)<.7071||surface.a<0)return o;
    float contact=tex2Dlod(Contacts,float4(rootUV,0,0)).r;
    bool water=contact>2,paving=contact>1&&!water,solid=contact>0&&!water;
    float obstacle=Center.y+(paving?contact-1.5:.5-contact)*1024;
    float clearance=obstacle-surface.r;
    bool blocked=solid&&(paving?clearance>=-.5&&clearance<=.85:clearance>=-.10&&clearance<=.14);
    if(blocked||(water&&surface.r<=Center.y+(contact-2.5)*1024+.025))return o;

    float sn,cs;
    sincos(Hash(seed+41.7)*6.2831853,sn,cs);
    float scale=lerp(Plant.y,Plant.z,Hash(seed+72.1));
    scale*=1-smoothstep(.80*PlantGrid.y,PlantGrid.y,distance);
    float3 local=mul(float4(i.position,1),PlantMotion).xyz*scale;
    float3 p=float3(origin.x+local.x*cs-local.z*sn,surface.r+local.y,origin.y+local.x*sn+local.z*cs);
    float3 n=mul(float4(i.normal,0),PlantMotion).xyz;
    n=float3(n.x*cs-n.z*sn,n.y,n.x*sn+n.z*cs);
    n=normalize(n);
    float facing=dot(n,SunDirection.xyz);
    float light=.45+.55*abs(facing);
    float3 lighting=saturate(PlantAmbient.rgb+SunColor.rgb*light);
    if(i.berry>0){
        float3 toEye=Eye.xyz-p;
        o.berryNormal=n;
        o.berryHalfVector=SunDirection.xyz+toEye*rsqrt(max(dot(toEye,toEye),.0001));
    }
    o.position=mul(float4(p,1),ViewProjection);
    o.color=float4(lighting,FogFactor(p));
    o.uv=float3(i.uv,variety);
    o.berry=i.berry;
    o.bush=PlantGrid.w>0;
    o.groundUV=.5+(p.xz-Map.xy)*float2(1,-1)/(2*Map.z);
    return o;
}

float4 UnderstoryPS(PlantOutput i):COLOR0 {
    float2 uv=i.uv.xy, dx=ddx(uv), dy=ddy(uv);
    clip(tex2D(Ground,i.groundUV).g-.02);
    [branch] if(i.berry>0){
        // The interpolated normals keep the gradient smooth across the small fruit mesh.
        float3 n=normalize(i.berryNormal);
        float3 halfVector=i.berryHalfVector*rsqrt(max(dot(i.berryHalfVector,i.berryHalfVector),.0001));
        float facing=saturate(dot(n,SunDirection.xyz));
        float3 skin=lerp(float3(.57,.103,.083),float3(.63,.127,.098),smoothstep(.10,.90,facing));
        float3 diffuse=saturate(PlantAmbient.rgb+SunColor.rgb*(.25+.75*facing));
        float gloss=pow(saturate(dot(n,halfVector)),11)*smoothstep(0,.45,facing);
        float3 color=skin*diffuse+SunColor.rgb*float3(1,.9,.84)*gloss*.20;
        return float4(lerp(FogColor.rgb,color,i.color.a),1);
    }
    float4 art=tex2D(Summer,uv);
    float4 decal=0;
    [branch] if(i.uv.z>.5){
        // Slot 3 holds narrow leaves in this pass. The dense grass pass uses it for snow.
        [branch] if(i.uv.z<1.5)art=tex2Dgrad(Winter,uv,dx,dy);
        else if(i.uv.z<2.5)art=tex2Dgrad(BushRound,uv,dx,dy);
        else if(i.uv.z<3.5||i.uv.z>4.5){
            [branch] if(i.uv.z>4.5){
                decal=tex2Dgrad(BushBlue,uv,dx,dy);
                const float luma=dot(art.rgb,float3(.2126,.7152,.0722));
                art.rgb=1.12*(float3(.64,.70,.77)*lerp(art.rgb,luma,float3(.38,.35,.38))+
                              float3(0,0,.05)*luma);
            }else decal=tex2Dgrad(BushBlossom,uv,dx,dy);
        }
    }
    [branch] if(i.bush>.5){
        // Lift leaf midtones and reduce their yellow cast so the canopy reads against turf.
        float leafLuma=dot(art.rgb,float3(.2126,.7152,.0722));
        float contrast=smoothstep(.07,.33,leafLuma)*(i.uv.z>4.5?.6:1);
        art.rgb=saturate(art.rgb*lerp(1,float3(1.02,1.17,1.29),contrast));
        // The premultiplied blossom and berry artwork keeps its original colors.
        float baseAlpha=art.a*(1-decal.a);
        art.a=decal.a+baseAlpha;
        art.rgb=(decal.rgb+art.rgb*baseAlpha)/max(art.a,.001);
    }
    clip(art.a-176.0/255.0);
    return float4(lerp(FogColor.rgb,art.rgb*i.color.rgb,i.color.a),1);
}

float4 DriftGrid:register(c27); // spacing, draw radius, integer world cell offset

struct DriftInput {
    float2 position:POSITION;
    float2 cell:TEXCOORD2;
};
struct DriftOutput {
    float4 position:POSITION;
    float3 world:TEXCOORD0;
    float4 shape:TEXCOORD1; // height, distance fade, fog factor, terrain validity
    float3 normal:TEXCOORD2;
};

float2 DriftUV(float2 p) {
    return .5+(p-Map.xy)*float2(1,-1)/(2*Map.z);
}

float3 DriftProfile(float2 p,float seed){
    // Broad wind-packed shelves, with independently warped shoulders and rim.
    // Avoid a single radial apex, even on adjacent patches.
    float2 q=p+float2((.16+.1*frac(seed))*(p.y*p.y-.4)+.14*p.y,
                       .18*p.x*p.y+.10*p.x*p.x);
    float bowl=saturate(1-dot(q,q));
    float sx,cx,sy,cy;sincos(2.6*p.x+seed,sx,cx);sincos(3.5*p.y-seed,sy,cy);
    float ridge=.70+.19*sx+.11*sy;
    float k=saturate(bowl/.65),rim=k*k*(3-2*k),lift=.6+.4*bowl;
    float2 slope=-2*q*(6*k*(1-k)/.65*lift+.4*rim)*ridge+
                 rim*lift*float2(.494*cx,.385*cy);
    return float3(rim*lift*ridge,slope);
}

float DriftPressure(float2 p,out float2 gradient){
    gradient=0;
    if(SnowPressure.w<=0)return 0;
    float2 uv=.5+(p-SnowPressure.xy)*float2(1,-1)/(2*SnowPressure.z);
    if(any(uv<0)||any(uv>1))return 0;
    float2 q=uv*1024-.5,base=floor(q),f=frac(q),a=(base+.5)/1024,b=1.0/1024;
    // Sampler 2 is the summer atlas in the grass pass and the walking field
    // in this vertex program. Manual filtering also supports point-only VTF.
    float v0=tex2Dlod(Summer,float4(a,0,0)).r,v1=tex2Dlod(Summer,float4(a+float2(b.x,0),0,0)).r;
    float v2=tex2Dlod(Summer,float4(a+float2(0,b.y),0,0)).r,v3=tex2Dlod(Summer,float4(a+b,0,0)).r;
    gradient=float2(lerp(v1-v0,v3-v2,f.y),lerp(v0-v2,v1-v3,f.x))*1024/(2*SnowPressure.z);
    return lerp(lerp(v0,v1,f.x),lerp(v2,v3,f.x),f.y);
}

float DriftReceiver(float4 surface,float contact,float depth) {
    float coverage=(1-smoothstep(.02,.24,-surface.g))*smoothstep(.76,.93,surface.b);
    if(contact>2)
        return coverage*step(Center.y+(contact-2.5)*1024+.035,surface.r);
    if(contact<=0)return coverage;
    float height=Center.y+(contact>1?contact-1.5:.5-contact)*1024-surface.r;
    if(height<-.16)return coverage;
    return coverage*smoothstep(depth+.08,depth+.38,height);
}

// Roll the bank down over several mesh cells before reaching a cut in
// the terrain. Compare heights locally so a long continuous hill still fits.
float DriftSupport(float2 uv,float height,float depth) {
    // Measure to fixed sample centers. Moving a ring of point samples
    // with the vertex would snap the entire rim by one cell at a time.
    float texel=2*Map.z/Map.w;
    float stride=max(1,floor(.68/texel+.5));
    float2 p=uv*Map.w-.5;
    float2 offset=round(Map.xy*float2(1,-1)/texel);
    float2 base=floor((p+offset)/stride+.5)*stride-offset;
    float nearest=6.25;
    [loop] for(int j=0;j<25;++j){
        float row=floor(j*.2);
        float2 samplePoint=base+(float2(j-5*row,row)-2)*stride;
        float2 delta=(samplePoint-p)/stride;
        float d2=dot(delta,delta);
        float2 at=(samplePoint+.5)/Map.w;
        float4 ground=tex2Dlod(Ground,float4(at,0,0));
        float receive=DriftReceiver(ground,tex2Dlod(Contacts,float4(at,0,0)).r,depth);
        float distance=max(texel,sqrt(d2)*stride*texel);
        receive*=step(abs(ground.r-height),distance);
        nearest=min(nearest,d2+6.25*receive);
    }
    // Leave the full bilinear footprint clear of the last supported vertex.
    return smoothstep(max(1,1.45/stride),2.5,sqrt(nearest));
}

float4 DriftSurface(float2 uv,out float2 terrainSlope) {
    float2 p=uv*Map.w-.5,base=floor(p),f=frac(p),a=(base+.5)/Map.w,b=1/Map.w;
    float4 v0=tex2Dlod(Ground,float4(a,0,0)),v1=tex2Dlod(Ground,float4(a+float2(b.x,0),0,0));
    float4 v2=tex2Dlod(Ground,float4(a+float2(0,b.y),0,0)),v3=tex2Dlod(Ground,float4(a+b,0,0));
    float4 value=lerp(lerp(v0,v1,f.x),lerp(v2,v3,f.x),f.y);
    value.g=min(min(v0.g,v1.g),min(v2.g,v3.g));
    // Let boundary vertices return to the ground before the pixel mask cuts
    // missing terrain. The four height samples also supply its real slope.
    value.b=min(min(v0.b,v1.b),min(v2.b,v3.b));
    float high=max(max(v0.r,v1.r),max(v2.r,v3.r)),low=min(min(v0.r,v1.r),min(v2.r,v3.r));
    if(high-low>3*Map.z/Map.w)value.b=0;
    terrainSlope=float2(lerp(v1.r-v0.r,v3.r-v2.r,f.y),lerp(v0.r-v2.r,v1.r-v3.r,f.x))*Map.w/(2*Map.z);
    terrainSlope=clamp(terrainSlope,-2,2);
    return value;
}

DriftOutput SnowDriftVS(DriftInput i) {
    DriftOutput o=(DriftOutput)0;
    o.position=float4(2,2,2,1);
    float2 cell=i.cell+DriftGrid.zw;
    float size=Hash(cell+17.3);
    float2 origin=(cell+(float2(Hash(cell+3.2),Hash(cell+9.8))-.5)*.82)*DriftGrid.x;
    float distance=length(origin-Center.xz);
    if(distance>=DriftGrid.y||Hash(cell+28.3)>lerp(.19+.35*Hash(floor(cell/3)+7.6),.58+.20*Hash(floor(cell/3)+7.6),GroundControl.y))return o;
    float2 rootUV=DriftUV(origin);
    float4 root=tex2Dlod(Ground,float4(rootUV,0,0));
    // A trunk at the origin must not remove the whole broad bank. Solid and
    // water contacts are still applied at each vertex and fragment below.
    if(root.b<.76||root.g<-.20)return o;

    float sn,cs;
    sincos(.7+(Hash(cell+32.6)-.5)*2.9,sn,cs);
    float2 axes=lerp(float2(1.7+2.25*size,1.0+1.45*Hash(cell+6.7)),
                     float2(6.5+7.5*size,4.5+6.0*Hash(cell+6.7)),GroundControl.y);
    float2 width=axes.x*float2(cs,sn),lengthwise=axes.y*float2(-sn,cs);
    float2 local=i.position;
    float2 world=origin+local.x*width+local.y*lengthwise;
    float2 uv=DriftUV(world);
    float2 terrainSlope;
    float4 surface=DriftSurface(uv,terrainSlope);
    float seed=size*17.3;
    // Broad Flaris banks need enough relief to remain visible across their wider footprint.
    float peak=lerp(.17+.78*size,.26+.82*size,GroundControl.y);
    float fade=1-smoothstep(DriftGrid.y*.78,DriftGrid.y,distance);
    float3 profile=DriftProfile(i.position,seed);
    float depth=peak*profile.x*fade;
    float support=DriftReceiver(surface,tex2Dlod(Contacts,float4(uv,0,0)).r,depth);
    [branch] if(depth*support>0)support=min(support,DriftSupport(uv,surface.r,depth));
    support*=1-smoothstep(.94,1.15,max(abs(local.x),abs(local.y)));
    depth*=support;
    float2 pressureSlope;
    float pressure=DriftPressure(world,pressureSlope);
    float unpressedDepth=depth;
    depth*=1-SnowPressure.w*pressure;
    // A wide bank can span more than 4.5 height units on an ordinary hillside.
    // Local sample continuity above, rather than distance from the origin's
    // height, decides whether the terrain is usable.
    float floorY=surface.r;
    o.world=float3(world.x,floorY+depth,world.y);
    o.position=mul(float4(o.world,1),ViewProjection);
    o.shape=float4(depth,fade,FogFactor(o.world),step(.76,surface.b));

    float2 gradient=peak*profile.yz*fade*support/axes;
    float2 bankSlope=float2(gradient.x*cs-gradient.y*sn,gradient.x*sn+gradient.y*cs);
    float2 slope=terrainSlope+bankSlope*(1-SnowPressure.w*pressure)-unpressedDepth*SnowPressure.w*pressureSlope;
    o.normal=float3(-slope.x,1,-slope.y);
    return o;
}

float4 SnowDriftPS(DriftOutput i):COLOR0 {
    float2 uv=DriftUV(i.world.xz);
    float4 surface=Surface(uv);
    float depth=i.shape.x;
    clip(min(uv,1-uv));
    // Discard fragments which interpolate across a discontinuity in the terrain map.
    clip(i.shape.w-.9999);
    float error=abs(surface.r-(i.world.y-depth));
    float receiver=DriftReceiver(surface,tex2D(Contacts,uv).r,depth);
    float alpha=smoothstep(0,.14,depth)*receiver*i.shape.y*(1-smoothstep(.035,.12,error));
    clip(alpha-.01);
    float grains=Hash(floor(i.world.xz*14))-.5;
    float softness=Hash(floor(i.world.xz*3.4))-.5;
    float grainFade=1-saturate(max(length(ddx(i.world.xz)),length(ddy(i.world.xz)))*12);
    float3 face=cross(ddx(i.world),ddy(i.world));face=normalize(face)*sign(face.y);
    // Pressure has a filtered analytic gradient; flat triangle normals would
    // turn diagonal paths into a row of alternating bright/dark facets.
    float3 normal=normalize(lerp(normalize(i.normal),face,.08));
    float diffuse=saturate(dot(normal,SunDirection.xyz));
    float3 sceneLight=GroundAmbient.rgb+SunColor.rgb*diffuse;
    float3 light=lerp(float3(.88,.90,.93),float3(.92,.935,.95),diffuse)*saturate(sceneLight);
    float3 snow=saturate(light*(.99+.027*softness+.039*grains*grainFade));
    return float4(lerp(FogColor.rgb,snow,i.shape.z),alpha);
}
