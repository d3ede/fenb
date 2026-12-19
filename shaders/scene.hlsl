sampler2D Image : register(s0);
sampler2D Depth : register(s1);
sampler2D AO : register(s2);
sampler2D Rays : register(s3);
sampler2D LocalField : register(s4);
sampler2D SkyBackdrop : register(s5);
sampler2D MeanSky : register(s6);
sampler2D TerrainCloudCoverage : register(s7);
sampler2D GrassCoverage : register(s8);
sampler2D BeforeShadows : register(s9);
samplerCUBE Atmosphere : register(s7);
float4 SurfaceControls : register(c56); // planar replay, filter radius in pixels, trace distance, steps
float4 SurfaceLight : register(c57); // view-space directional light, daylight
float4 SurfaceEnvironment : register(c58); // captured sky, Flaris, stars, timed sky strength
float4 PavingHorizon : register(c82);
float4 PavingZenith : register(c83);
float4 SurfaceDepth : register(c59); // projection _43, native depth bias, native slope-scale bias
float4 DepthPrecision : register(c60); // quantum, mask available, quantum / abs(_43), transform roundoff
float4 PuddleControls : register(c61); // accumulated rain, world size, coverage, reflection strength
float4 PuddleMaterial : register(c62); // material coverage, 0 city / 1 grass / 2 soil, grass coverage
float4 PuddleWeather : register(c63); // seconds, rain, ripple strength
float4 ProjectionOffset : register(c64); // shifted viewport origin for off-center perspective
float4 GlowBounds : register(c65); // count, nearest and farthest affected depth
float4 GlowPositions[8] : register(c66); // view-space position, inverse radius
float4 GlowColors[8] : register(c74);
float4 Camera : register(c0);
float4 Viewport : register(c1);
float4 Texel : register(c2);
float4 Occlusion : register(c3); // strength, radius, bias, far fade
float4 FogParameters : register(c4); // density, start, height, falloff
float4 FogTint : register(c5); // fog RGB, procedural sky active
float4 Lens : register(c6); // focus, range, radius, near strength
float4 Enabled : register(c7); // AO, fog, DoF, rays
float4 SunPosition : register(c8); // screen xy, enabled, rays strength
float4 RayParameters : register(c9); // length, decay, samples
float4 SunColor : register(c10);
float4 Eye : register(c11);
row_major float4x4 View : register(c12);
float4 Illumination : register(c16);
float4 Resolution : register(c17);
float4 Quality : register(c18);
float4 Local : register(c19); // count, strength, radius scale
float4 ActiveSources[32] : register(c116); // atlas UV, fade and radius scale
float4 PostBulbs[24] : register(c148); // view-space centers and radii
float4 SourceToEye : register(c52);
float4 FogBackdrop : register(c53);
float4 NativeFog : register(c54);
float4 NativeFogColor : register(c55);
float4 LightPositions[8] : register(c20);
float4 LightColors[8] : register(c28);
float4 LightAttenuation[8] : register(c36);

float2 DepthUV(float2 uv) {return (floor(uv/Texel.xy)+.5)*Texel.xy;}
float RawDepth(float2 uv) {return tex2Dlod(Depth,float4(DepthUV(uv),0,0)).r;}
float LinearZ(float raw) {return min(10000,Camera.w/min(-.000001,raw-Camera.z));}
float Z(float2 uv) {return LinearZ(RawDepth(uv));}
float3 Point(float2 uv,float z) {
    uv=DepthUV(uv)-Texel.xy*.5;
    float2 ndc=(uv-ProjectionOffset.xy)/Viewport.zw*float2(2,-2)+float2(-1,1);
    return float3(ndc/Camera.xy,1)*z;
}
float DepthUncertainty(float z) {
    return z*z*DepthPrecision.z;
}
float ReceiverDepth(float raw,float height,float3 ray,float3 n) {
    float center=dot(ray,n),span=dot(abs(n.xy),Texel.xy/(Camera.xy*Viewport.zw));
    if(abs(center)<=span)return 0;
    float z=height/center;
    if(z<=0 || z>10000)return 0;
    float za=height/(center-span),zb=height/(center+span);
    // Absolute-world vertices lose precision before projection. Account for
    // native/replay FP32 transform roundoff in world height, not a fixed Z bias.
    float precision=max(.012,z*.0015)+DepthPrecision.w/abs(center);
    float nearZ=max(.001,min(za,zb)-precision),farZ=max(nearZ,max(za,zb)+precision);
    float lower=Camera.z+Camera.w/nearZ,upper=Camera.z+Camera.w/farZ;
    float quantum=DepthPrecision.x*.6+.00000012;
    return raw>=lower-quantum && raw<=upper+quantum?z:0;
}
float AboveReceiver(float2 uv,float z,float3 n,float plane) {
    float3 ray=Point(uv,1);
    float span=dot(abs(n.xy),Texel.xy/(Camera.xy*Viewport.zw));
    float uncertainty=abs(dot(ray,n))*DepthUncertainty(z)+span*z+max(.012,z*.0015);
    // A coarse depth step on the paving is never evidence of an object above it.
    return saturate((dot(ray*z,n)-plane-.035-uncertainty)/.065);
}
float3 SurfaceNormal(float2 uv,float3 p) {
    // Pick the same surface on each axis; derivatives across silhouettes invent slanted receivers.
    float2 dx=float2(max(Texel.x,Quality.z),0),dy=float2(0,max(Texel.y,Quality.w));
    float3 l=Point(uv-dx,Z(uv-dx)),r=Point(uv+dx,Z(uv+dx));
    float3 u=Point(uv-dy,Z(uv-dy)),d=Point(uv+dy,Z(uv+dy));
    float3 x=abs(l.z-p.z)<abs(r.z-p.z)?p-l:r-p;
    float3 y=abs(u.z-p.z)<abs(d.z-p.z)?p-u:d-p;
    float3 n=cross(x,y);
    n*=rsqrt(max(1e-20,dot(n,n)));
    return dot(n,-p)>0?n:-n;
}
float2 Kernel(int i) {
    float a=i*2.39996323;
    return float2(cos(a),sin(a));
}
float4 SceneAO(float2 uv:TEXCOORD0):COLOR0 {
    // At even downsample factors the field centres fall exactly between
    // depth texels. Resolve ties the same way here and in BilateralFields.
    uv=DepthUV(uv+.01*Texel.xy);
    float raw=RawDepth(uv),z=LinearZ(raw);
    // The final fade is zero for sky and for receivers beyond the AO distance.
    [branch]if(raw>=.999999 || z>=Occlusion.w)return 1;
    float3 p=Point(uv,z),n=SurfaceNormal(uv,p);
    float occlusion=0;
    // Limit the whole view-space sphere when its projection reaches the
    // screen cap. Keeping a long Z range on a tiny disk makes nearby layers
    // of armor occlude each other across almost the entire silhouette.
    float range=min(Occlusion.y,.24*z/max(Camera.x,Camera.y));
    float2 radius=range*Camera.xy/max(.1,z)*.5*Viewport.zw;
    [loop]for(int i=0;i<16;++i){
        if(i>=Quality.x)break;
        float2 q=uv+Kernel(i)*radius*(.2+.8*(i+.5)/Quality.x);
        float sampleDepth=RawDepth(q);
        float3 delta=Point(q,LinearZ(sampleDepth))-p;
        float distance=length(delta);
        float horizon=max(0,dot(n,delta)-Occlusion.z)/max(.01,distance);
        float valid=all(q>=Viewport.xy)&&all(q<=Viewport.xy+Viewport.zw)&&sampleDepth<.999999;
        occlusion+=horizon*saturate(1-distance/range)*valid;
    }
    float fade=saturate(1-z/Occlusion.w)*(raw<.999999);
    // Share depth samples, then choose the receiver at full resolution.
    // Retain the weak-contact slope but leave indirect light in deep creases.
    float2 amount=occlusion*(4/Quality.x)*fade*float2(Occlusion.x,Texel.z);
    float2 visibility=1-amount/(1+1.5*amount);
    // The AO footprint includes ground visible through subpixel holes in
    // the same tuft. Keep strong object AO from flashing through those gaps.
    [branch]if(Texel.w>.5) {
        float2 d=Texel.xy;
        float cover=tex2Dlod(GrassCoverage,float4(uv+d,0,0)).r+
                    tex2Dlod(GrassCoverage,float4(uv-d,0,0)).r+
                    tex2Dlod(GrassCoverage,float4(uv+float2(d.x,-d.y),0,0)).r+
                    tex2Dlod(GrassCoverage,float4(uv+float2(-d.x,d.y),0,0)).r;
        visibility.x=lerp(visibility.x,visibility.y,smoothstep(0,1.25,cover));
    }
    return float4(visibility,1,1);
}
float4 SceneRaySource(float2 uv:TEXCOORD0):COLOR0 {
    // Area-filter the sky classification before radial integration. A single binary depth
    // tap replicated along a ray turns leaf holes into large moving rectangular stamps.
    float sum=0;
    [unroll]for(int y=0;y<4;++y)[unroll]for(int x=0;x<4;++x){
        float2 q=uv+(float2(x,y)-1.5)*Quality.zw*.25;
        float2 fromSun=(q-SunPosition.xy)*float2(Texel.y/Texel.x,1);
        float brightness=dot(tex2Dlod(Image,float4(q,0,0)).rgb,float3(.2126,.7152,.0722));
        float brightSky=saturate((brightness-.45)/.55);
        float valid=all(q>=Viewport.xy)&&all(q<=Viewport.xy+Viewport.zw);
        sum+=brightSky*(RawDepth(q)>.999999)*exp(-dot(fromSun,fromSun)*800)*valid;
    }
    // A directional game light also exists at night: it is not evidence of a visible sun.
    // No bright sky source means no invented luminous disc in front of the camera.
    return float4((sum*(SunPosition.z/16)).xxx,1);
}
float4 SceneRays(float2 uv:TEXCOORD0):COLOR0 {
    float samples=RayParameters.w;
    float2 delta=(SunPosition.xy-uv)*RayParameters.x/samples;
    float sum=0,weight=1;
    [loop]for(int i=0;i<64;++i){
        if(i>=samples)break;
        float2 q=uv+delta*(i+.5);
        float valid=all(q>=Viewport.xy)&&all(q<=Viewport.xy+Viewport.zw);
        sum+=tex2Dlod(Image,float4(q,0,0)).r*weight*valid;
        weight*=RayParameters.z;
    }
    return float4(SunColor.rgb*sum*(SunPosition.w*.12*24/samples),1);
}

// Keep strict AO edges but allow local light to cross gaps inside one tuft.
float4 BilateralFields(float2 uv,float z) {
    float2 stepUV=Enabled.x>.5?Resolution.xy:Resolution.zw;
    float2 cell=uv/stepUV-.5,base=floor(cell),f=frac(cell);
    float2 visibility=0;
    float3 light=0;
    float weights=0,lightWeights=0;
    float grass=Texel.w*tex2Dlod(GrassCoverage,float4(uv,0,0)).r;
    [loop]for(int i=0;i<4;++i){
        float2 corner=float2(fmod(i,2),floor(i*.5));
        float2 q=(base+corner+.5)*stepUV;
        float2 bilinear=lerp(1-f,f,corner);
        // Depth is point sampled. Match the field's texel tie break directly.
        float dz=abs(LinearZ(tex2Dlod(Depth,float4(q+.01*Texel.xy,0,0)).r)-z);
        float w=bilinear.x*bilinear.y*exp(-dz/max(.1,z*.01));
        if(Enabled.x>.5)visibility+=tex2Dlod(AO,float4(q,0,0)).rg*w;
        if(Local.w>.5){
            float4 field=tex2Dlod(LocalField,float4(q,0,0));
            float lw=lerp(w,bilinear.x*bilinear.y*saturate(1.5-.6*dz),max(grass,-field.a));
            light+=field.rgb*lw;
            lightWeights+=lw;
        }
        weights+=w;
    }
    // A barely matching background texel must not become a full-strength foreground light.
    return float4(light/(lightWeights+.03),(lerp(visibility.x,visibility.y,grass)+.03)/(weights+.03));
}
float CircleOfConfusion(float z) {
 return saturate((abs(z-Lens.x)-Lens.y)/max(1,Lens.y))*(z<Lens.x?Lens.w:1);
}
float4 SceneDoF(float2 uv:TEXCOORD0):COLOR0 {
 float4 source=tex2D(Image,uv);float raw=RawDepth(uv),z=Z(uv);
 float radius=Lens.z*CircleOfConfusion(z);
 if(radius<.25 || any(uv<Viewport.xy) || any(uv>Viewport.xy+Viewport.zw))return source;
 // Keep sky detail while allowing nearby defocused silhouettes to spill into it.
 bool sky=FogTint.w>.5 && raw>=.999999;
 float core=raw<.999999?smoothstep(.85,.99,max(source.r,max(source.g,source.b))):0;
 if(core>.999)return source;
 // At a two pixel radius, 24 depth taps repeatedly cover the same
 // texels. Keep more support as the blur disk grows.
 float samples=Quality.x==12 ? clamp(ceil(Lens.z*3),8,24) : max(16,Quality.x*2),weights=1;
 float3 rgb=pow(max(0,source.rgb),2.2),sum=rgb;
 [loop]for(int i=0;i<32;++i){
  if(i>=samples)break;
  float r=sqrt((i+.5)/samples),distance=r*radius;
  float2 q=clamp(uv+Kernel(i)*distance*Texel.xy,Viewport.xy+Texel.xy*.5,Viewport.xy+Viewport.zw-Texel.xy*.5);
  float sampleZ=Z(q),sampleRadius=Lens.z*CircleOfConfusion(sampleZ);
  // Out-of-focus foreground leaves must spread into sky pixels as well as receive sky.
  // Focused foreground remains sharp; a soft support test avoids binary depth-tap popping.
  float nearer=saturate((z-sampleZ)/max(1,z*.02));
  float support=saturate(sampleRadius-distance+.5);
  float weight=lerp(1,support,nearer)*(1-.5*r*r);
  float3 tap=sky && nearer==0 ? rgb : pow(max(0,tex2Dlod(Image,float4(q,0,0)).rgb),2.2);
  sum+=tap*weight;weights+=weight;
 }
 return float4(pow(max(0,lerp(sum/weights,rgb,core)),1/2.2),source.a);
}
// Estimate only silhouette coverage, keeping full pixels and all opaque interiors untouched.
float SkylineCoverage(float2 uv,float3 source,float3 sky) {
 float2 c=DepthUV(uv),dx=float2(Texel.x,0),dy=float2(0,Texel.y);
 float4 raw=float4(tex2Dlod(Depth,float4(c-dx,0,0)).r,tex2Dlod(Depth,float4(c+dx,0,0)).r,
                   tex2Dlod(Depth,float4(c-dy,0,0)).r,tex2Dlod(Depth,float4(c+dy,0,0)).r);
 if(all(raw<.999999))return 1;
 // Grass has measured coverage even when its fogged color matches the sky.
 float blade=Texel.w*tex2Dlod(GrassCoverage,float4(c,0,0)).r;
 float3 unit=float3(1,1,1);
 float contrast=dot(abs(source-sky),unit);
 float4 neighbors=float4(dot(abs(tex2Dlod(Image,float4(c-dx,0,0)).rgb-sky),unit),
                         dot(abs(tex2Dlod(Image,float4(c+dx,0,0)).rgb-sky),unit),
                         dot(abs(tex2Dlod(Image,float4(c-dy,0,0)).rgb-sky),unit),
                         dot(abs(tex2Dlod(Image,float4(c+dy,0,0)).rgb-sky),unit));
 neighbors*=raw<.999999;
 return max(blade,saturate(contrast/max(.00001,max(contrast,max(max(neighbors.x,neighbors.y),max(neighbors.z,neighbors.w))))));
}

float3 GrassReceiver(float2 uv,float3 p,out float coverage, bool field) {
    coverage=0;
    // Share depth across blades and small gaps in the same tuft. Keep the
    // original ray and reject distant surfaces on either side of an edge.
    [branch]if(Texel.w>.5) {
        float2 center=DepthUV(uv);
        float grass=tex2Dlod(GrassCoverage,float4(center,0,0)).r;
        float sum=p.z,weight=1;
        // A blade at a normal tap can disturb an otherwise clear patch of ground.
        [loop]for(int i=0;i<(field?8:4);++i) {
            float2 offset=(float2(fmod(i,2),floor(i*.5))*2-1)*Texel.xy;
            if(field && i>=4)offset=(i<6?float2(Quality.z,0):float2(0,Quality.w))*(fmod(i,2)*2-1);
            float2 q=center+offset;
            float z=LinearZ(tex2Dlod(Depth,float4(q,0,0)).r);
            float w=1-smoothstep(.55,1.1,abs(z-p.z));
            grass+=tex2Dlod(GrassCoverage,float4(q,0,0)).r*w;
            if(i<4){sum+=z*w;weight+=w;}
        }
        coverage=smoothstep(.05,.70,grass);
        p*=lerp(1,sum/(weight*p.z),coverage);
    }
    return p;
}

float3 EquipmentLight(float2 uv,float3 p,float3 reflectance) {
    float coverage;
    p=GrassReceiver(uv,p,coverage,false);
    float3 glow=0;
    [loop]for(int g=0;g<8;++g) {
        if(g>=GlowBounds.x)break;
        float3 delta=GlowPositions[g].xyz-p;
        float d=length(delta), falloff=saturate(1-d*GlowPositions[g].w);
        falloff*=falloff;
        // Bias the pool toward the ground without deriving normals across
        // cutouts. The wearer already receives the additive core of the aura.
        float facing=saturate((dot(View[1].xyz,delta)+.6)/(d+.6));
        glow+=GlowColors[g].rgb*falloff*lerp(.12,facing,smoothstep(.15,.95,d));
    }
    // A single smooth gain preserves material colours near the bright core.
    float gain=1+4/(1+32*max(reflectance.r,max(reflectance.g,reflectance.b)));
    return min(1.6,glow*gain);
}
float4 SceneComposite(float2 uv:TEXCOORD0):COLOR0 {
    float4 source=tex2D(Image,uv);
    float raw=RawDepth(uv),z=Z(uv);
    float3 p=Point(uv,z);
    if(any(uv<Viewport.xy)||any(uv>Viewport.xy+Viewport.zw))return source;
    float3 rgb=pow(max(0,source.rgb),2.2);
    float emissiveCore=smoothstep(.6,.95,max(source.r,max(source.g,source.b)));
    // Input already includes the game's night lighting. Bounded reflectance recovery lets an
    // additional lamp illuminate a dark receiver without adding an unmasked screen-space glow.
    float3 reflectance=min(.8,rgb*Illumination.w);
    float4 fields=float4(0,0,0,1);
    if((Enabled.x>.5 || Local.w>.5) && raw<.999999)fields=BilateralFields(uv,z);
    // Additive particles are already in the scene color but have no depth
    // of their own. Avoid imprinting the underlying surface AO on bright cores.
    if(Enabled.x>.5)rgb*=lerp(fields.a,1,emissiveCore);
    bool equipment=z>=GlowBounds.y && z<=GlowBounds.z;
    if((Local.w>.5 || equipment) && raw<.999999){
        float3 light=fields.rgb;
        [branch]if(equipment)light+=EquipmentLight(uv,p,reflectance)*Local.y;
        // Tree shadows attenuate the directional light only. Recover the receiver
        // from the same frame before ShadowFX, only inside the local light pool.
        float3 direct=tex2Dlod(BeforeShadows,float4(uv,0,0)).rgb;
        float3 material=max(reflectance,min(.8,direct*direct*Illumination.w));
        float3 extra=(reflectance*min(3,light)+(material-reflectance+.026)*fields.rgb)*(1-emissiveCore);
        // Soft bounded response avoids hard clipping and harsh polygon-shaped light patches.
        rgb+=saturate(1-rgb)*(1-exp(-extra));
    }
    if(Enabled.w>.5)rgb+=tex2D(Rays,uv).rgb;
    // Match the native DX9 fog composition space when replacing its existing air color.
    rgb=pow(saturate(rgb),1/2.2);
    float3 air=FogBackdrop.x>.5?tex2Dlod(MeanSky,float4(.5,.5,0,0)).rgb:FogTint.rgb*sqrt(Illumination.rgb);
    if(Enabled.y>.5 && FogParameters.x>0 && raw<1){
        float worldVisibility=1;
        if(FogBackdrop.z>.5)
            worldVisibility=1-smoothstep(.04,.76,tex2Dlod(TerrainCloudCoverage,float4(DepthUV(uv),0,0)).r);
        float3 worldDelta=mul((float3x3)View,p);
        float density=FogParameters.x*exp(clamp(-(Eye.y+worldDelta.y*.5-FogParameters.z)*FogParameters.w,-8,8));
        float fog=1-exp(-max(0,length(p)-FogParameters.y)*density);
        float3 inscatter=air;
        if(FogBackdrop.x>.5){
            // Atmospheric light is diffuse. Never project moon/cloud detail through an opaque object.
            // Retint the native fog already in the image instead of fogging its attenuated
            // detail a second time. Additional extinction only fills the difference in opacity.
            float native=NativeFog.x*saturate(((NativeFog.w>.5?length(p):p.z)-NativeFog.y)/max(.001,NativeFog.z-NativeFog.y));
            // Let blue daylight reach distant silhouettes even when the lower cloud pass is active.
            // Reject pixels outside the possible range of a natively fogged surface (e.g. overlays).
            float clearDay=saturate(FogBackdrop.w*1.65)*smoothstep(.20,.46,air.b)*smoothstep(.025,.16,air.b-air.r);
            float3 residual=source.rgb-NativeFogColor.rgb*native;
            float3 excess=max(-residual,residual-(1-native));
            clearDay*=1-smoothstep(.025,.18,max(excess.r,max(excess.g,excess.b)));
            inscatter=lerp(inscatter,NativeFogColor.rgb,FogBackdrop.y*smoothstep(.55,1,native)*(1-clearDay));
            float3 backdrop=tex2Dlod(SkyBackdrop,float4(DepthUV(uv),0,0)).rgb;
            float coverage=SkylineCoverage(uv,source.rgb,backdrop);
            rgb=max(0,rgb+(inscatter-NativeFogColor.rgb)*native*saturate(FogParameters.x*500)*coverage*worldVisibility);
            fog=saturate((fog-native)/max(.001,1-native));
            inscatter=lerp(backdrop,inscatter*lerp(FogTint.rgb/float3(.56,.66,.76),1,fog),coverage);
        }
        rgb=lerp(rgb,inscatter,fog*worldVisibility);
    }
    return float4(saturate(rgb),source.a);
}
float4 SkyMean(float2 uv:TEXCOORD0):COLOR0 {
    if(Camera.w>.5){
        // World-space horizon radiance, not a view-dependent average dominated by the zenith.
        // The shared sky-only cubemap has no terrain, particles or HUD in it.
        float a=uv.x*6.2831853,y=uv.y*.15;
        float3 rgb=texCUBElod(Atmosphere,float4(cos(a),y,sin(a),0)).rgb;
        rgb=pow(max(0,rgb),2.2);
        rgb/=max(1,dot(rgb,float3(.2126,.7152,.0722))/.65);
        return float4(rgb,1);
    }
    float3 sum=0;
    [unroll]for(int y=0;y<4;++y)[unroll]for(int x=0;x<4;++x) {
        float3 rgb=tex2D(Image,uv+float2(x-1.5,y-1.5)*Camera.xy).rgb;
        if(Camera.z>.5) {
            rgb=pow(max(0,rgb),2.2);
            rgb/=max(1,dot(rgb,float3(.2126,.7152,.0722))/.65);
        }
        sum+=rgb;
    }
    float3 mean=sum/16;
    if(Camera.w<-.5)mean=pow(max(0,mean),1/2.2);
    return float4(mean,1);
}
// Exposure reduction stores mean log2 luminance, mapped from [-12,0] to [0,1].
float4 Luminance(float2 uv:TEXCOORD0):COLOR0 {
    float sum=0;
    [unroll]for(int i=0;i<4;++i){
        float2 q=uv+float2(frac(i*.5)*2-.5,floor(i*.5)-.5)*Camera.xy;
        float l=dot(pow(max(0,tex2D(Image,q).rgb),2.2),float3(.2126,.7152,.0722));
        sum+=saturate((log2(max(.00024414,l))+12)/12);
    }
    return float4((sum*.25).xxx,1);
}
float4 Reduce(float2 uv:TEXCOORD0):COLOR0 {
    float sum=0;
    [unroll]for(int y=0;y<4;++y)[unroll]for(int x=0;x<4;++x)
        sum+=tex2D(Image,uv+float2(x-1.5,y-1.5)*Camera.xy).r;
    return float4((sum/16).xxx,1);
}
float4 Adapt(float2 uv:TEXCOORD0):COLOR0 {
    float average=tex2D(Image,float2(.5,.5)).r*12-12;
    float target=clamp(log2(Camera.x)-average,Camera.y,Camera.z);
    if(Camera.w<-1.5)return float4(target,0,0,1);
    if(Camera.w<0)return float4(0,0,0,1);
    float previous=tex2D(Depth,float2(.5,.5)).r;
    float speed=target<previous?Viewport.x:Viewport.y;
    float ev=lerp(previous,target,1-exp(-Camera.w*speed));
    return float4(ev,0,0,1);
}
row_major float4x4 SkyWorld : register(c0);
row_major float4x4 SkyView : register(c4);
row_major float4x4 SkyProjection : register(c8);
row_major float4x4 SkyUV : register(c12);
float4 SkyLayout : register(c16);
struct SkyInput{float3 position:POSITION;float4 color:COLOR0;float2 uv:TEXCOORD0;};
struct SkyOutput{float4 position:POSITION;float4 color:COLOR0;float2 uv:TEXCOORD0;float3 direction:TEXCOORD1;};
SkyOutput SkyVS(SkyInput input){
    SkyOutput o;float4 w=mul(float4(input.position,1),SkyWorld);
    o.position=mul(mul(w,SkyView),SkyProjection);o.direction=w.xyz;
    // The native panorama mesh need not extend to the zenith. For the timed
    // sky reconstruct each world ray from clip space, including reflected views.
    if(SkyLayout.y>.5){
        o.position=float4(input.position,1);
        float2 ray=(input.position.xy-SkyProjection._31_32)/SkyProjection._11_22;
        o.direction=mul((float3x3)SkyView,float3(ray,1));
    }
    o.color=input.color;o.uv=SkyLayout.x>.5?mul(float4(input.uv,1,0),SkyUV).xy:input.uv;return o;
}
float4 SkyColorStage:register(c20);
float4 SkyAlphaStage:register(c21);
float4 SkyFactor:register(c22);
float4 SkyConstant:register(c23);
float4 SkyTexture:register(c24); // inverse native size, detail, fine stars
float4 HorizonLight:register(c25); // horizon, cycle blend
float4 UpperLight:register(c26); // upper sky, star visibility
float4 CloudShade:register(c27); // cloud shadow, low sun warmth
float4 CloudRim:register(c28); // illuminated edge, panorama tag
float4 Cirrus:register(c29); // daily drift, tile bound, water star mask
float4 Moon:register(c30); // direction, dawn intensity
float4 MirrorBackdrop:register(c31); // native fog RGB, reflected horizon blend enabled
sampler2D CloudNoise:register(s1);
float4 ReconstructSky(float2 uv){
    float2 p=uv/SkyTexture.xy-.5,base=floor(p),f=frac(p);
    float2 w0=f*(-.5+f*(1-.5*f));
    float2 w1=1+f*f*(-2.5+1.5*f);
    float2 w2=f*(.5+f*(2-1.5*f));
    float2 w3=f*f*(-.5+.5*f),w12=w1+w2;
    float3 x=float3(base.x-.5,base.x+.5+w2.x/w12.x,base.x+2.5)*SkyTexture.x;
    float3 y=float3(base.y-.5,base.y+.5+w2.y/w12.y,base.y+2.5)*SkyTexture.y;
    float3 wx=float3(w0.x,w12.x,w3.x),wy=float3(w0.y,w12.y,w3.y);
    float4 sum=0;
    [unroll]for(int j=0;j<3;++j)[unroll]for(int i=0;i<3;++i)
        sum+=tex2Dlod(Image,float4(x[i],y[j],0,0))*wx[i]*wy[j];
    return saturate(sum);
}
float3 FineSkyStars(float2 p,float2 dx,float2 dy,float height){
    // Upper-hemisphere octahedral coordinates avoid a panorama seam and pole singularity.
    float2 cell=floor(p),local=frac(p)-.5;
    float3 hash=frac(float3(cell.x,cell.y,cell.x)*float3(.1031,.1030,.0973));
    hash+=dot(hash,hash.yzx+33.33);
    hash=frac((hash.xxy+hash.yzz)*hash.zyx);
    float rarity=frac(hash.z*29.97);
    float radius=.045+.13*pow(rarity,7);
    float2 delta=local-(hash.xy-.5)*.6;
    float determinant=dx.x*dy.y-dx.y*dy.x;
    float inverse=(determinant>=0?1:-1)/max(.000001,abs(determinant));
    float2 screenDelta=float2(delta.x*dy.y-delta.y*dy.x,dx.x*delta.y-dx.y*delta.x)*inverse;
    float size=radius*radius/max(.000001,abs(determinant)),variance=size+.35;
    float star=exp(-dot(screenDelta,screenDelta)/variance)*size/variance;
    star*=step(.965,hash.z)*smoothstep(0,.12,height)*(1+rarity);
    return lerp(float3(.76,.84,1),float3(1,.9,.74),rarity*.45)*star;
}
float4 SkyArgument(float argument,float4 textureValue,float4 diffuse){
    float base=fmod(argument,16);
    float4 value=base==2?textureValue:base==3?SkyFactor:base==6?SkyConstant:diffuse;
    if(argument>=32)value=value.aaaa;
    if(fmod(floor(argument/16),2)>0)value=1-value;
    return value;
}
float4 SkyOperation(float op,float4 a,float4 b){
    if(op<2.5)return a;
    if(op<3.5)return b;
    if(op>6.5)return a+b;
    return a*b*(op>5.5?4:op>4.5?2:1);
}
float4 SkySource(float4 texel,float4 color){
    float3 nativeRGB=SkyOperation(SkyColorStage.x,SkyArgument(SkyColorStage.y,texel,color),SkyArgument(SkyColorStage.z,texel,color)).rgb;
    float nativeAlpha=SkyColorStage.w<1.5?color.a:SkyOperation(SkyColorStage.w,SkyArgument(SkyAlphaStage.x,texel,color),SkyArgument(SkyAlphaStage.y,texel,color)).a;
    return float4(nativeRGB,nativeAlpha);
}
float3 SkySun(float3 rgb,float facing){
    // Analytic angular falloff avoids the low-resolution disc and hard ring edges.
    // It belongs to the native sky pass, so opaque world geometry occludes it.
    float halo=(pow(facing,96)*.22+pow(facing,640)*.8)*Camera.w*Eye.w;
    float angularPixel=fwidth(facing);
    float core=smoothstep(.99955-angularPixel,.99994+angularPixel,facing)*saturate(Camera.w*3)*Eye.w;
    rgb=lerp(rgb,float3(1,.96,.85),core);
    rgb+=lerp(float3(1,.87,.66),saturate(SunColor.rgb*2),.35)*halo;
    return rgb;
}
// One jittered star per occupied cell. Filter the core in pixel units so
// magnification never turns it into a large, soft panorama texel.
float3 CelestialStars(float3 d,float compact) {
    float2 p=d.xz*(193/dot(abs(d),float3(1,1,1)));
    float2 dx=ddx(p),dy=ddy(p);
    float2 cell=floor(p);
    float3 h=frac(cell.xyx*float3(.1031,.1030,.0973));
    h+=dot(h,h.yzx+33.33);
    h=frac((h.xxy+h.yzz)*h.zyx);
    float2 v=frac(p)-.5-(h.xy-.5)*.64;
    float2 q=float2(v.x*dy.y-v.y*dy.x,dx.x*v.y-dx.y*v.x)/max(.00001,abs(dx.x*dy.y-dx.y*dy.x));
    float r2=dot(q,q)*(1+.65*compact);
    float bright=pow(frac(h.z*37.31),6);
    float star=exp2(-r2/(.54+.8*bright))*(.45+1.4*bright)+.14*bright*exp2(-r2*.086);
    return star*step(.957,h.z)*smoothstep(.015,.23,d.y)*lerp(float3(.65,.82,1),float3(1,.86,.69),h.x);
}
// The client supplies only the panorama's crossfade alpha. All visible sky
// features are evaluated in world space, including in the reflection passes.
float4 SkyCyclePS(float2 uv:TEXCOORD0,float3 direction:TEXCOORD1,float4 color:COLOR0):COLOR0 {
    float alpha=SkySource(tex2D(Image,uv),color).a;
    float3 d=normalize(direction);
    float night=UpperLight.w, dawn=Moon.w;
    float3 moon=normalize(Moon.xyz);
    float moonFacing=saturate(dot(d,moon));
    float moonLight=smoothstep(.48,.98,night)*smoothstep(.015,.14,moon.y);
    float moonDist=length(d-moon);
    float aa=max(.00065,fwidth(moonDist)*.65);
    float moonDisc=1-smoothstep(.017-aa,.017+aa,moonDist);
    float altitude=saturate(d.y);
    // Preserve the original horizon ramp, then ease into the high sky.
    float upper=smoothstep(.22,.80,altitude);
    float elevation=saturate(altitude*(1.52-.52*altitude*upper));
    float ramp=1-pow(1-elevation,1.15+1.9*(1-Camera.y));
    float3 solar=normalize(Eye.xyz+float3(0,.000001,0));
    float facing=saturate(dot(d,solar));
    float warmth=CloudShade.w;
    float sunlight=smoothstep(-.018,.034,solar.y)*(1-smoothstep(.49,.86,night));
    float aureole=pow(facing,9)*warmth*saturate(Camera.w*2)*sunlight;
    float3 sky=lerp(HorizonLight.rgb,UpperLight.rgb,ramp)+aureole*float3(.46,.22,.11);
    float3 stars=CelestialStars(d,Cirrus.z)*SkyTexture.w*night*night*1.92;
    sky+=stars*(1-Cirrus.z);
    float backlight=pow(moonFacing,11)*moonLight;
    // A small pearl-white disc, with a bright inner halo and broad blue scatter.
    float halo=exp2(-moonDist*moonDist*46)*.26+exp2(-moonDist*25)*.96;
    sky+=float3(.49,.71,1)*(.095*backlight+moonLight*halo);
    sky=lerp(sky,lerp(float3(1,.995,.91),float3(.83,.94,1),saturate(moonDist*51)),moonDisc*moonLight);
    float sunDist=length(d-solar);
    float soft=max(.0004,fwidth(sunDist));
    float disc=1-smoothstep(.022-soft,.022+soft,sunDist);
    float glow=exp2(-sunDist*sunDist*36)*.38+exp2(-sunDist*sunDist*345)*.89;
    sky=lerp(sky,float3(1,.93,.8),saturate(glow*Camera.w*sunlight));
    // Roll highlights into a peach halo while leaving headroom for the solar limb.
    float3 peak=max(0,sky-.74);
    sky-=dawn*(peak-peak/(1+peak*float3(2.4,5,9)));
    float2 rays=abs(d.xy-solar.xy);
    float crossLight=exp2(-min(rays.x,rays.y)*170);
    sky+=float3(.26,.17,.025)*dawn*sunlight*Camera.w*(1+crossLight)*exp2(-sunDist*sunDist*277);
    sky=lerp(sky,float3(1,1,.985),disc*sunlight);

    // March a shallow curved cloud layer front to back. Each altitude has
    // its own projection. Integer advection periods close the daily loop.
    float t=Cirrus.x, h=max(0,d.y);
    // Project on a curved dome. A flat layer compresses puffs into horizontal
    // slivers near the horizon, even if the resulting image is blurred.
    float2 slope=d.xz/(.43+.75*h);
    float2 sun=lerp(normalize(Eye.xyz+float3(.00001,.001,0)).xz,moon.xz,night);
    float2 high=slope*.19+float2(t,.39);
    float veil=.76*tex2D(CloudNoise,high).r+.24*tex2D(CloudNoise,high*3).r;
    float flecks=tex2Dbias(CloudNoise,float4(high*10+float2(0,t),0,.87)).r-.5;
    float streak=smoothstep(.54,.77,veil+.11*flecks*SkyTexture.z)*(1-.5*smoothstep(.36,.86,h));
    float thin=streak*smoothstep(.02,.21,d.y)*lerp(.38,.17,warmth);
    float3 mist=lerp(CloudShade.rgb,CloudRim.rgb,.12+.38*(1-UpperLight.w)+1.4*thin*(1-thin));
    sky=lerp(sky,mist+backlight*float3(.26,.35,.51),thin);

    // A distant bank behind the nearer puffs. Vary its height with both
    // wind and heading, so the moonlit crest never sticks to the camera.
    float2 bankUV=d.xz*.22+float2(t,.46);
    float crest=.17+.16*(tex2D(CloudNoise,bankUV).r-.5)+.026*flecks;
    float edge=h-crest;
    float bank=moonLight*smoothstep(.02,.13,h)*(1-smoothstep(-.01,.018,edge));
    float lining=exp2(-edge*edge*4300)*(.22+.39*moonFacing);
    sky=lerp(sky,CloudShade.rgb+CloudRim.rgb*lining,bank*.83);

    float trans=1, scattering=0;
    float layer=smoothstep(.015,.14,d.y);
    float solarLight=pow(facing,22)*sunlight;
    float threshold=.496+.103*smoothstep(.11,.48,h)-.045*smoothstep(.55,1,h)+.048*night-.018*warmth+.07*dawn+.068*backlight+.07*solarLight;
    float2 grainUV=slope*2.7+float2(20*t,-t);
    // Soften the fine breakup before it cuts into the cloud silhouette.
    // Filter the density and shadow samples at matching scales below.
    float erosion=tex2Dbias(CloudNoise,float4(grainUV,0,1.08)).r-.5;
    float filaments=tex2Dbias(CloudNoise,float4(grainUV*3.0,0,1.45)).r-.5;
    float turbulence=(.03*erosion+.009*filaments)*SkyTexture.z;
    [loop]for(int k=0;k<10;++k){
        if(layer<=0 || trans<.003)break;
        float z=(k+.5)*.1;
        float2 p=slope*(.175+.017*z);
        float2 uv0=p+float2(t,.16);
        float2 uv1=float2(p.x+p.y,p.y-p.x)+float2(2*t,-t)+float2(.006,-.004)*z;
        float base=tex2Dlod(CloudNoise,float4(uv0,0,.78)).r;
        float4 cells=tex2Dlod(CloudNoise,float4(uv1,0,1.08));
        float w=clamp((z-.5)*2.5,-1,1);
        float puff=cells.b+max(0,w)*(cells.a-cells.b)+max(0,-w)*(cells.g-cells.b);
        float billow=.43*cells.r+.57*puff;
        float detail=tex2Dlod(CloudNoise,float4(p*5+float2(5*t,t+.12*z),0,1.32)).r;
        float shape=.69*base+.31*billow+(detail-.5)*.155*SkyTexture.z+turbulence;
        float density=(shape-threshold)*Camera.z-.72*(z-.38)*(z-.38);
        float opacity=smoothstep(-.042,.195,density)*layer;
        // Look toward the light for self-shadowing and a silver edge.
        float cast=tex2Dlod(CloudNoise,float4(uv0+sun*.024,0,.78)).r;
        float side=tex2Dlod(CloudNoise,float4(uv1+float2(sun.x+sun.y,sun.y-sun.x)*.023,0,1.08)).b;
        float light=saturate(.27+.91*z+2.35*(base-cast)-.55*density+.66*(puff-side)+.19*(detail-.5));
        scattering+=trans*opacity*light;
        trans*=1-opacity;
    }
    float coverage=1-trans;
    float edgeLight=4*coverage*trans;
    float illumination=saturate(scattering*(1-.75*night+.51*backlight)+edgeLight*(.1+.2*aureole+.35*backlight));
    float3 cloudShade=CloudShade.rgb*lerp(float3(.76,.815,.9),float3(.91,.74,.85),warmth);
    float3 lit=cloudShade*coverage+(CloudRim.rgb-cloudShade)*min(coverage,illumination);
    lit+=edgeLight*float3(.114,.077,.058)*(.17+.16*warmth+.56*aureole);
    lit+=coverage*float3(1,.87,.64)*solarLight*(.12+.15*edgeLight);
    float through=moonLight*exp2(-moonDist*17)+sunlight*exp2(-sunDist*18);
    sky+=(lit-sky*coverage)*lerp(.96,.84,warmth)*(1-.68*through);
    float gray=dot(sky,float3(.2126,.7152,.0722));
    // A 128px cube stores only sky visibility. Resolve stellar cores at the receiver resolution.
    float starMask=(Cirrus.w>.5?night*night:stars.g)*trans*(1-thin)*(1-bank*.83)*(1-moonDisc*moonLight);
    // The old panorama faded against the cleared scene along a 110-radius
    // wall, 150 above the horizon and 20 below. Use its mean radius across
    // each of the 28 facets. Approximate tan(elevation) near the horizon
    // without a pole singularity. Let the haze recede all the way to the
    // zenith so there is no circular cutoff at the old upper rim.
    float slopeY=d.y*(1+.52*d.y*d.y);
    float fade=saturate((d.y-.22)/.78);
    float haze=saturate(max(.7303*slopeY,-5.477*slopeY)*(1-fade*fade)*exp2(-6*fade*fade));
    float3 rgb=saturate(lerp(gray.xxx,sky,.62+.4*HorizonLight.w));
    // The mirror and cube reserve alpha for stars. Blend against their
    // clear colour here. The camera uses the actual framebuffer instead.
    float veilWeight=haze*MirrorBackdrop.a;
    rgb=lerp(rgb,MirrorBackdrop.rgb,veilWeight);
    float opacity=lerp(alpha,1,upper)*(1-haze);
    return float4(rgb,lerp(opacity,saturate(starMask)*(1-veilWeight),Cirrus.z));
}
float4 SkyPS(float2 uv:TEXCOORD0,float3 direction:TEXCOORD1,float4 color:COLOR0):COLOR0 {
    float4 texel=tex2D(Image,uv);
    float3 d=normalize(direction);
    float2 starCoordinates=d.xz/max(.001,abs(d.x)+abs(d.y)+abs(d.z))*256;
    float2 starDx=ddx(starCoordinates),starDy=ddy(starCoordinates);
    float2 uvDx=ddx(uv),uvDy=ddy(uv);
    float footprint=max(length(uvDx/SkyTexture.xy),length(uvDy/SkyTexture.xy));
    float cycle=HorizonLight.w;
    float night=lerp(Viewport.y,UpperLight.w,cycle);
    float3 stars=0;
    [branch]if(SkyTexture.z>0){
        [branch]if(footprint<1.2)texel=lerp(texel,ReconstructSky(uv),SkyTexture.z);
        [branch]if((Viewport.x<.5 || Viewport.x>1.5) && night>.01){
            float2 span=SkyTexture.xy*(Viewport.x>1.5?8:2.5);
            float3 base=min(texel.rgb,tex2Dgrad(Image,uv+span,uvDx,uvDy).rgb);
            base=min(base,tex2Dgrad(Image,uv-span,uvDx,uvDy).rgb);
            base=min(base,tex2Dgrad(Image,uv+span*float2(1,-1),uvDx,uvDy).rgb);
            base=min(base,tex2Dgrad(Image,uv+span*float2(-1,1),uvDx,uvDy).rgb);
            texel.rgb=lerp(texel.rgb,base,night*lerp(SkyTexture.z*.9,1,cycle));
            // Gray cloud silhouettes baked into the panorama must occlude the new points.
            float clearSky=1-smoothstep(.08,.2,min(base.r,min(base.g,base.b)));
            if(Viewport.x<.5){
                stars=FineSkyStars(starCoordinates,starDx,starDy,d.y)*(SkyTexture.z*SkyTexture.w*night);
                texel.rgb+=stars*clearSky*(1-cycle);
            }
        }
    }
    float4 source=SkySource(texel,color);
    if(Viewport.z>.5){
        float lum=dot(source.rgb,float3(.2126,.7152,.0722));
        float cover=(.43+lum*.22)*lerp(1,.12,saturate(Viewport.y));
        float3 cloudy=cover*float3(.88,.94,1.0);
        if(Viewport.x<.5)return float4(cloudy,source.a);
        if(Viewport.x>1.5)return float4(0,0,0,0);
        return float4(cloudy,source.a*.3);
    }
    if(Viewport.x>.5){
        if(Viewport.x<1.5){
            source.rgb=saturate((source.rgb-.5)*Camera.z+.5);
            source.rgb=lerp(source.rgb,source.rgb*CloudRim.rgb,cycle);
        }
        return source*(1-Cirrus.y*smoothstep(0,.8,cycle));
    }
    float height=pow(saturate(d.y),Camera.y);
    // Keep the native gradient luminance as the base for all times of day.
    float3 weights=float3(.2126,.7152,.0722);
    float luminance=dot(source.rgb,weights);
    float blue=smoothstep(.015,.18,source.b-min(source.r,source.g));
    float3 gradient=lerp(float3(.72,.82,.95),float3(.28,.50,.88),height);
    gradient*=luminance/max(.01,dot(gradient,weights));
    float3 rgb=lerp(source.rgb,gradient,Camera.x*.65*blue);
    rgb=lerp(rgb,luminance.xxx,pow(1-height,4)*Camera.x*.08*blue);
    // Fade out on dark and warm sky art independently of the directional light.
    float clearDay=saturate(Viewport.w*1.17)*smoothstep(.19,.42,luminance)*(1-smoothstep(.03,.16,source.r-source.b));
    float3 daylight=lerp(float3(.29,.695,.965),float3(.115,.55,.945),saturate(d.y*2.7));
    float3 whites=lerp(rgb,float3(.97,.989,1)*saturate(.31+.82*luminance),.49);
    rgb=lerp(rgb,lerp(whites,daylight,smoothstep(.16,.54,source.b-source.r)),clearDay);
    float facing=saturate(dot(d,normalize(Eye.xyz+float3(0,.000001,0))));
    [branch]if(cycle>0){
        // The three panoramas encode cloud density differently. Work from the
        // artwork before texture-stage fades, leaving the client's alpha intact.
        // skybox03 contains a green nebula. Reject its green excess before
        // lighting the cloud edges, retaining neutral and blue cloud banks.
        float nightCloud=min(texel.g,2*texel.b-texel.g);
        float density=CloudRim.w<5 ? 1-(texel.b-texel.r)*1.48 :
                      CloudRim.w<6.5 ? texel.r-texel.g+.16 : nightCloud*3.1;
        float cloud=smoothstep(.15,.91,(density-.5)*Camera.z+.5);
        float elevation=saturate(d.y*1.52);
        float ramp=1-pow(1-elevation,1.15+1.9*(1-Camera.y));
        float3 sky=lerp(HorizonLight.rgb,UpperLight.rgb,ramp);
        float warmth=CloudShade.w;
        float aureole=pow(facing,9)*warmth*saturate(Camera.w*2)*saturate(Eye.w*4);
        sky+=aureole*float3(.46,.22,.11);
        float silver=4*cloud*(1-cloud);
        float light=saturate(.095+.43*texel.g+silver*.48+warmth*(.34-ramp*.64)+aureole*.35);
        float3 bank=lerp(CloudShade.rgb,CloudRim.rgb,light);
        float opacity=cloud*lerp(.98,.70,warmth)*smoothstep(-.05,.14,d.y);
        sky=lerp(sky,bank,opacity);
        sky+=stars*(1-cloud)*2.1;
        rgb=lerp(rgb,sky,cycle);
    }
    rgb=SkySun(rgb,facing);
    return float4(saturate(rgb),source.a);
}
float4 CloudEye : register(c24); // world camera, SkyFX strength
float4 CloudForward : register(c25); // camera forward, far plane
float4 CloudAir : register(c26); // native fog color, linear fog enabled
float4 CloudFog : register(c27); // start, end, range-based, cloud contrast
float4 CloudProjection : register(c28); // perspective depth coefficients and inverse target size
float4 CloudDepthTolerance : register(c29);

float TerrainCloudOpacity(float4 original, float4 diffuse) {
    if(SkyConstant.x>=0)diffuse.a=SkyConstant.x;
    float4 a=SkyArgument(SkyAlphaStage.x,original,diffuse);
    float4 b=SkyArgument(SkyAlphaStage.y,original,diffuse);
    return saturate(SkyOperation(SkyColorStage.w,a,b).a);
}

float4 TerrainCloudPS(float2 uv:TEXCOORD0, float3 world:TEXCOORD1, float4 diffuse:COLOR0):COLOR0 {
    const float3 luma=float3(.2126,.7152,.0722);
    float4 original=tex2D(Image,uv);
    float2 broadUV=float2(.43*uv.x+.24*uv.y,-.24*uv.x+.43*uv.y)+float2(.31,.63);
    float3 broad=tex2D(Image,broadUV).rgb;
    float3 detail=tex2D(Image,uv*1.71+float2(.13,.37)).rgb;
    float density=smoothstep(.30,.81,dot(broad*.60+original.rgb*.30+detail*.10,luma));
    float relief=density-smoothstep(.30,.81,dot(tex2D(Image,broadUV+float2(.025,.038)).rgb,luma));
    float3 cloud=lerp(broad,original.rgb,.37)+((density-.52)*.18+relief*.075)*CloudFog.w;
    cloud=saturate(lerp(original.rgb,cloud,CloudEye.w));

    float3 delta=world-CloudEye.xyz;
    float z=dot(delta,CloudForward.xyz);
    float distance=CloudFog.z>.5?length(delta):z;
    float haze=CloudAir.w*saturate((distance-CloudFog.x)/max(.001,CloudFog.y-CloudFog.x));
    float fade=1-smoothstep(CloudForward.w*.78,CloudForward.w*.998,z);
    float opacity=TerrainCloudOpacity(original,diffuse);
    opacity*=lerp(1,lerp(.91,1.06,density),CloudEye.w*(1-haze));
    return float4(lerp(cloud,CloudAir.rgb,haze),saturate(opacity)*fade);
}

float4 TerrainCloudCoveragePS(float2 uv:TEXCOORD0, float3 world:TEXCOORD1, float4 diffuse:COLOR0,
                              float2 pixel:VPOS):COLOR0 {
    float z=dot(world-CloudEye.xyz,CloudForward.xyz);
    float cloudDepth=CloudProjection.x+CloudProjection.y/max(.001,z);
    float2 screen=(pixel+.5)*CloudProjection.zw;
    float sceneDepth=tex2Dlod(Depth,float4(screen,0,0)).r;
    clip(sceneDepth-cloudDepth+CloudDepthTolerance.x);
    return float4(1,1,1,TerrainCloudOpacity(tex2D(Image,uv),diffuse));
}

float4 FlarePS(float2 uv:TEXCOORD0,float4 color:COLOR0):COLOR0 {
    float2 p=(uv-.5)*2;
    float radius=dot(p,p);
    if(Camera.y>.5) {
        float core=1-smoothstep(.16,.25,radius);
        float aureole=exp(-radius*5)*pow(saturate(1-radius),2);
        float energy=(core*saturate(Camera.x*4)+aureole*Camera.x*.65)*color.a;
        return float4(float3(1,.94,.79)*color.rgb,saturate(energy));
    }
    float halo=exp(-radius*7)*pow(saturate(1-radius),2);
    float brightness=dot(color.rgb,float3(.2126,.7152,.0722));
    return float4(float3(1,.91,.76)*brightness,halo*color.a*Camera.x);
}
float4 EmitterFlags : register(c12);
SkyOutput EmitterVS(SkyInput input){
    SkyOutput o;float4 p=mul(float4(input.position,1),SkyWorld);
    // Each native draw owns a 32x32 tile, rasterized in material UV space, not camera space.
    // Reduction produces one source per draw regardless of projected size or camera heading.
    o.position=float4(input.uv*float2(2,-2)+float2(-1-1/32.0,1+1/32.0),0,1);
    o.direction=p.xyz;o.uv=input.uv;
    o.color=EmitterFlags.x>.5?input.color:1;return o;
}
struct Emission{float4 color:COLOR0;float4 position:COLOR1;};
float4 EmitterColorStage:register(c1);
float4 EmitterAlphaStage:register(c2);
float4 EmitterFactor:register(c3);
float4 EmitterConstant:register(c4);
float4 EmitterArgument(float argument,float4 textureValue,float4 diffuse){
    float base=fmod(argument,16);
    float4 value=base==2?textureValue:base==3?EmitterFactor:base==6?EmitterConstant:diffuse;
    if(argument>=32)value=value.aaaa;
    if(fmod(floor(argument/16),2)>0)value=1-value;
    return value;
}
float4 EmitterOperation(float operation,float4 a,float4 b){
    if(operation<2.5)return a;
    if(operation<3.5)return b;
    if(operation>6.5)return a+b;
    return a*b*(operation>5.5?4:operation>4.5?2:1);
}
Emission EmitterPS(float2 uv:TEXCOORD0,float3 p:TEXCOORD1,float4 color:COLOR0){
    float4 texelColor=tex2D(Image,uv);
    float4 a=EmitterArgument(EmitterColorStage.y,texelColor,color),b=EmitterArgument(EmitterColorStage.z,texelColor,color);
    float3 rgb=pow(saturate(EmitterOperation(EmitterColorStage.x,a,b).rgb),Camera.y>.5?1:2.2);
    float4 aa=EmitterArgument(EmitterAlphaStage.x,texelColor,color),ab=EmitterArgument(EmitterAlphaStage.y,texelColor,color);
    float nativeAlpha=EmitterColorStage.w<1.5?color.a:EmitterOperation(EmitterColorStage.w,aa,ab).a;
    float alpha=lerp(1,saturate(nativeAlpha),Camera.x);
    float weight=saturate((max(rgb.r,max(rgb.g,rgb.b))-.015)*10)*alpha;
    Emission o;o.color=float4(rgb*alpha*weight,weight);o.position=float4(p*weight,weight);return o;
}
float4 EmitterSum(float2 uv:TEXCOORD0):COLOR0 {
    float4 sum=0;
    [unroll]for(int y=0;y<4;++y)[unroll]for(int x=0;x<4;++x)
        if(x<Camera.z&&y<Camera.z)sum+=tex2D(Image,uv+(float2(x,y)-(Camera.z-1)*.5)*Camera.xy);
    return sum/(Camera.z*Camera.z);
}
float4 EmitterLighting(float2 uv:TEXCOORD0):COLOR0 {
    uv=DepthUV(uv+.01*Texel.xy); // Shared receiver depth with SceneAO and BilateralFields.
    float raw=RawDepth(uv),z=Z(uv);float3 p=Point(uv,z),n=SurfaceNormal(uv,p);
    if(DepthPrecision.y>.5) {
        float4 receiver=tex2Dlod(SkyBackdrop,float4(DepthUV(uv),0,0));
        float3 planeNormal=normalize(View[1].xyz);
        float planeZ=ReceiverDepth(raw,receiver.b,Point(uv,1),planeNormal);
        if(receiver.a>.0001 && planeZ>0) {p=Point(uv,planeZ);n=planeNormal;}
    }
    if(raw>=.999999)return float4(0,0,0,saturate(n.z*.5+.5));
    // Cutout edges do not describe the surface under a tuft.
    float grass;
    p=GrassReceiver(uv,p,grass,true);
    n=lerp(n,View[1].xyz,grass);
    float3 light=0;
    [loop]for(int j=0;j<8;++j){
        if(j>=Local.x)break;
        float3 delta=LightPositions[j].xyz-p;
        float d=length(delta),r=LightPositions[j].w*Local.z;
        float falloff=pow(saturate(1-d/max(.01,r)),2);
        float attenuation=max(.1,dot(LightAttenuation[j].xyz,float3(1,d,d*d)));
        light+=LightColors[j].rgb*(saturate((dot(n,delta)+.6)/(d+.6))*falloff/attenuation);
    }
    [loop]for(int bulb=0;bulb<24;++bulb){
        if(bulb>=SourceToEye.w)break;
        float4 entry=PostBulbs[bulb];
        float3 delta=entry.xyz-p;
        float radius=entry.w*Local.z;
        float d2=dot(delta,delta);
        if(d2<radius*radius){
            float d=sqrt(d2), falloff=saturate(1-d/radius);
            float facing=saturate((dot(n,delta)+.6)/(d+.6));
            // Downward lamp shades. Suppress spill above each shade.
            float down=smoothstep(-.1,.55,dot(delta,View[1].xyz)/max(.01,d));
            light+=float3(1,.79,.38)*falloff*falloff*facing*down;
        }
    }
    [loop]for(int i=0;i<32;++i){
        if(i>=Quality.y)break;
        float4 entry=ActiveSources[i];
        float2 q=entry.xy;
        float4 position=tex2Dlod(AO,float4(q,0,0));
        if(position.w>.00001){
            float3 source=mul(float4(position.xyz/position.w+SourceToEye.xyz,0),View).xyz;
            float3 delta=source-p;float d2=dot(delta,delta),range=Local.z*8*entry.w;
            if(d2<range*range){
                float distance=sqrt(d2);
                float3 color=tex2Dlod(Rays,float4(q,0,0)).rgb/position.w;
                float falloff=pow(saturate(1-distance/range),2);
                light+=min(3,color)*falloff*saturate((dot(n,delta)+.6)/(distance+.6))*entry.z;
            }
        }
    }
    // Negative alpha carries tuft coverage to gaps, positive alpha records the rigid receiver.
    return float4(min(3,light*Local.y),grass>0?-grass:saturate(n.z*.5+.5));
}
float Luma(float3 rgb){return dot(rgb,float3(.299,.587,.114));}
float4 FXAA(float2 uv:TEXCOORD0):COLOR0 {
    float4 original=tex2D(Image,uv);float3 center=original.rgb;
    float n=Luma(tex2D(Image,uv-float2(0,Camera.y)).rgb),s=Luma(tex2D(Image,uv+float2(0,Camera.y)).rgb);
    float e=Luma(tex2D(Image,uv+float2(Camera.x,0)).rgb),w=Luma(tex2D(Image,uv-float2(Camera.x,0)).rgb),m=Luma(center);
    float lo=min(m,min(min(n,s),min(e,w))),hi=max(m,max(max(n,s),max(e,w)));
    if(hi-lo<max(.025,hi*Viewport.y))return original;
    float2 direction=float2(n-s,e-w);
    float reduce=max(.005,(n+s+e+w)*.03125);
    direction=clamp(direction/(min(abs(direction.x),abs(direction.y))+reduce),-8,8)*Camera.xy;
    float3 a=(tex2D(Image,uv-direction/6).rgb+tex2D(Image,uv+direction/6).rgb)*.5;
    float3 b=a*.5+(tex2D(Image,uv-direction*.5).rgb+tex2D(Image,uv+direction*.5).rgb)*.25;
    float l=Luma(b);float3 smooth=l<lo||l>hi?a:b;
    return float4(lerp(center,smooth,Viewport.x),original.a);
}

struct SurfaceInput {float3 position:POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD0;float2 blendUV:TEXCOORD1;};
struct SurfaceOutput {float4 position:POSITION;float2 blendUV:TEXCOORD0;float depth:TEXCOORD1;float3 world:TEXCOORD2;float2 materialUV:TEXCOORD3;};
SurfaceOutput SurfaceVS(SurfaceInput i) {
 SurfaceOutput o;
 float4 p=mul(float4(i.position,1),SkyWorld);
 float4 v=mul(p,SkyView);
 o.position=mul(v,SkyProjection); o.depth=v.z;
 // Interpolate camera-relative coordinates so large map offsets cannot quantize
 // derivatives into blocky or zero-length plane normals near the camera.
 o.world=mul(v.xyz,transpose((float3x3)SkyView)); o.blendUV=i.blendUV;o.materialUV=i.uv;
 return o;
}
float PuddleHash(float2 cell) {
 // Small integer-domain polynomial: stable across frames and texture repeats.
 float3 q=frac(float3(cell.xyx)*.1031);q+=dot(q,q.yzx+33.33);
 return frac((q.x+q.y)*q.z);
}
float PuddleNoise(float2 at) {
 float2 cell=floor(at),f=frac(at);f=f*f*(3-2*f);
 return lerp(lerp(PuddleHash(cell),PuddleHash(cell+float2(1,0)),f.x),
             lerp(PuddleHash(cell+float2(0,1)),PuddleHash(cell+1),f.x),f.y);
}
float4 SurfaceMaskPS(float2 blendUV:TEXCOORD0,float depth:TEXCOORD1,float3 world:TEXCOORD2,float2 materialUV:TEXCOORD3):COLOR0 {
 // Authored smooth normals can cross the ground cutoff inside a flat triangle.
 // Classify its actual plane instead; walls and slopes remain excluded.
 clip(abs(normalize(cross(ddx(world),ddy(world))).y)-.995);
 // Northern Flaris bridge: only the inset cobble strip shares the road response.
 // The stone caps, bell, wood and trim use other regions of this same atlas.
 if(Camera.w<-.5) clip(min(.195-materialUV.x,.51-materialUV.y));
 // This verified plaza atlas also contains a planter's grass patch. Its material
 // response must follow the sampled atlas region rather than the entire texture.
 bool atlasGrass=Camera.w>.5 && materialUV.x>.805 && materialUV.y>.69 && materialUV.y<.86;
 float2 response=Camera.xy;
 if(atlasGrass)response=0;
 if(response.x>0) {
  float grain=dot(tex2D(Image,materialUV).rgb,float3(.2126,.7152,.0722));
  // Bright stone faces catch light while the recessed joints stay matte.
  response.x=(1-(1-response.x)*(1-response.x))*lerp(.26,1,smoothstep(.14,.55,grain));
  response.y=saturate(response.y+(1-grain)*.12);
 }
 response.y*=PuddleMaterial.w;
 if(PuddleControls.x>0 && PuddleControls.z>0 && PuddleControls.w>0) {
  float type=atlasGrass?1:PuddleMaterial.y;
  float density=atlasGrass?PuddleMaterial.z:PuddleMaterial.x;
  // Grass holds smaller broken pools; city paving merges into broader sheets.
  float2 at=(world.xz+Eye.xz)/PuddleControls.y*(type>.5?1.65:1);
  float shape=PuddleNoise(at)+.23*PuddleNoise(at*3.17+17);
  float fill=PuddleControls.x*PuddleControls.z*density*(type>.5?.75:1);
  float edge=max(.025,fwidth(shape));
  float pool=smoothstep(1.13-fill-edge,1.13-fill+edge,shape)*smoothstep(0,.12,fill);
  response.x=lerp(response.x,.96*PuddleControls.w,pool);
  response.y=lerp(response.y,-.1,pool);
 }
 // Native raster depth includes polygon bias. Differentiate _43/z directly
 // to avoid cancellation near an NDC depth of one.
 float projected=SurfaceDepth.x/depth;
 float slope=max(abs(ddx(projected)),abs(ddy(projected)));
 float offset=SurfaceDepth.y+SurfaceDepth.z*slope;
 float receiver=depth/max(.000001,1+offset*depth/SurfaceDepth.x);
 // Receiver height is FP32 and unblended, including through terrain layers.
 float coverage=Camera.z>.5?tex2D(Depth,blendUV).a:1;
 clip(coverage-.00001);
 return float4(response,world.y*(receiver/depth),coverage);
}
// Prefer the majority street level. A single sample crossing a step or
// planter must not change the reflection camera for the whole square.
float MirrorSample(int i,out float score) {
 float2 offset=float2((i%7)-3,(i/7)-2)*float2(.137,.115);
 float2 uv=Viewport.xy+(float2(.5,.71)+offset)*Viewport.zw;
 float4 m=tex2Dlod(Image,float4(uv,0,0));
 score=1-dot(offset,offset);
 return m.r>.001 && m.a>.01 && m.g>=0 && m.b<-.04?m.b:0;
}
float4 MirrorPlanePS():COLOR0 {
 float best=0,plane=0,candidate=0;
 int votes=0,total=0;
 [loop]for(int i=0;i<35;++i) {
  float score,height=MirrorSample(i,score);
  if(height==0)continue;
  if(score>best){best=score;plane=height;}
  if(votes==0)candidate=height;
  votes+=abs(height-candidate)<.035?1:-1;
  ++total;
 }
 // Verify the candidate and average small transform errors. If the street
 // has several distinct levels with no majority, keep the central choice.
 int count=0;
 float sum=0;
 [loop]for(int j=0;j<35;++j) {
  float score,height=MirrorSample(j,score);
  if(height<0 && abs(height-candidate)<.035){sum+=height;++count;}
 }
 if(count*2>total)plane=sum/max(count,1);
 // A raised plaza and the surrounding road can trade the majority during
 // a tilt. Keep the nearest distinct receiver in the same 1x1 texture.
 float other=0,second=0;
 [loop]for(int k=0;k<35;++k) {
  float score,height=MirrorSample(k,score);
  if(height<0 && abs(height-plane)>.13 && score>second){second=score;other=height;}
 }
 return float4(plane,best,other,second);
}

struct MirrorOutput {
 float4 position:POSITION;
 float2 uv:TEXCOORD0;
 float3 normal:TEXCOORD1;
 float3 reflected:TEXCOORD2;
 float2 height:TEXCOORD3;
 float2 maskUV:TEXCOORD4;
};
MirrorOutput MirrorVS(float3 position:POSITION,float3 normal:NORMAL,float2 uv:TEXCOORD0) {
 MirrorOutput o;
 float4 levels=tex2Dlod(Image,float4(.5,.5,0,0));
 float2 selected=SkyUV[0].x>.5?levels.zw:levels.xy;
 float plane=selected.x;
 float3 view=mul(mul(float4(position,1),SkyWorld),SkyView).xyz;
 float3 up=SkyView[1].xyz;
 float above=dot(view,up)-plane;
 o.reflected=view-2*above*up;
 o.position=mul(float4(o.reflected,1),SkyProjection);
 o.normal=mul(normal,(float3x3)SkyWorld);
 if(selected.y<=0)o.position=float4(0,0,-1,1);
 o.height=float2(above,plane);
 o.maskUV=SkyUV[0].yy;
 o.uv=uv;
 return o;
}
// Mirror pass c0..c2 hold material-modulated ambient, direct light and direction.
float4 MirrorPS(MirrorOutput i,float2 pixel:VPOS):COLOR0 {
 if(i.maskUV.x>.5) {
  float height=tex2Dlod(AO,float4((pixel+.5)*Occlusion.xy,0,0)).b;
  clip(.065-abs(i.height.y-height));
 }
 float4 art=tex2D(Image,i.uv);
 clip(art.a-Camera.w);
 clip(i.height.x-.065);
 float range=length(i.reflected)*i.height.x/max(.001,i.height.x-i.height.y);
 clip(Viewport.w-range);
 float3 light=Camera.rgb+Viewport.rgb*saturate(dot(normalize(i.normal),Texel.xyz));
 return float4(art.rgb*saturate(light),1-smoothstep(.78,1,range/Viewport.w));
}

// Sample the visible water mesh, including indexed WRITEONLY buffers. DX9
// raster centers are integers, so move the 64x48 grid half a sample inward.
static const float2 RiverBlocks = float2(16,12);
static const float2 RiverGrid = 4*RiverBlocks;
struct RiverSample { float4 position:POSITION; float2 levelZ:TEXCOORD0; };
RiverSample RiverLevelVS(float3 position:POSITION) {
 RiverSample o;
 float4 w=mul(float4(position,1),SkyWorld);
 o.position=mul(mul(w,SkyView),SkyProjection);
 o.levelZ=float2(w.y,o.position.w);
 o.position.xy+=float2(-1,1)*o.position.w/RiverGrid;
 return o;
}
float4 RiverLevelPS(RiverSample s,float2 pixel:VPOS):COLOR0 {
 float2 uv=Viewport.xy+(pixel+.5)*Viewport.zw/RiverGrid;
 if(Texel.x>0)clip(Z(uv)+.02-s.levelZ.y);
 clip(.04-fwidth(s.levelZ.x)); // exclude vertical skirts
 return float4(s.levelZ.x,0,0,1);
}
// Cancel opposing votes within each 4x4 block. Any absolute majority
// survives cancellation, even when the river occupies only a few pixels.
float4 RiverBlockPS(float2 pixel:VPOS):COLOR0 {
 float candidate=0, votes=0, central=0, best=-1;
 [loop]for(int i=0;i<16;++i) {
  float2 uv=(4*pixel+float2(i%4,i/4)+.5)/RiverGrid;
  float4 m=tex2Dlod(Image,float4(uv,0,0));
  if(m.a<.5)continue;
  float2 offset=uv-float2(.5,.65);
  float score=1-dot(offset,offset);
  if(score>best){best=score;central=m.r;}
  if(votes==0)candidate=m.r;
  votes+=abs(m.r-candidate)<.04?1:-1;
 }
 return float4(candidate,votes,central,best);
}
float4 RiverPlanePS():COLOR0 {
 float candidate=0, votes=0, central=0, best=-1;
 [loop]for(int i=0;i<192;++i) {
  float2 uv=(float2(i%16,i/16)+.5)/RiverBlocks;
  float4 block=tex2Dlod(Image,float4(uv,0,0));
  if(block.w>best){best=block.w;central=block.z;}
  if(block.y==0)continue;
  if(abs(block.x-candidate)<.04)votes+=block.y;
  else {
   votes-=block.y;
   if(votes<0){candidate=block.x;votes=-votes;}
  }
 }
 // No valid sample this frame. Keep the last GPU height only when
 // initialized. The receiver separately rejects other elevations.
 if(best<0 && Camera.x>0)discard;
 return float4(best<0 ? -1e6 : votes>0 ? candidate : central,0,0,1);
}
MirrorOutput RiverMirrorVS(float3 position:POSITION,float3 normal:NORMAL,float2 uv:TEXCOORD0) {
 MirrorOutput o;
 float level=tex2Dlod(Image,float4(.5,.5,0,0)).r;
 float4 w=mul(float4(position,1),SkyWorld);
 o.height=float2(w.y-level,0);
 o.maskUV=0;
 w.y=2*level-w.y;
 o.reflected=mul(w,SkyView).xyz;
 o.position=mul(float4(o.reflected,1),SkyProjection);
 o.normal=mul(normal,(float3x3)SkyWorld);
 o.uv=uv;
 return o;
}
MirrorOutput RiverLayerVS(float3 position:POSITION,float3 normal:NORMAL,float2 uv:TEXCOORD0,float2 mask:TEXCOORD1) {
 MirrorOutput o=RiverMirrorVS(position,normal,uv);
 o.maskUV=mask;
 return o;
}
sampler2D RiverMask:register(s1);
float4 RiverMirrorPS(MirrorOutput i):COLOR0 {
 float4 art=tex2D(Image,i.uv);
 clip(art.a-Camera.w);
 clip(i.height.x+.005);
 float3 light=Camera.rgb+Viewport.rgb*saturate(dot(normalize(i.normal),Texel.xyz));
 // Keep distant trees. Only tall floating scenery fades back to the sky.
 float visibility=(1-smoothstep(60,97,i.height.x))*(1-smoothstep(230,320,length(i.reflected)));
 if(Texel.w>.5)visibility=tex2Dlod(RiverMask,float4(i.maskUV,0,0)).a;
 return float4(art.rgb*saturate(light),visibility);
}

float2 SurfaceProject(float3 p) {
 return (p.xy*Camera.xy/p.z*float2(.5,-.5)+.5)*Viewport.zw+ProjectionOffset.xy+Texel.xy*.5;
}
float4 SurfaceReflectionPS(float2 uv:TEXCOORD0):COLOR0 {
 float4 material=tex2Dlod(AO,float4(DepthUV(uv),0,0));
 float raw=RawDepth(uv);
 // The replay records receiver height. Later characters, water and props cannot inherit it.
 if(material.r<.001 || material.a<.0001 || raw>=.999999)return 0;
 float2 dx=float2(Texel.x,0),dy=float2(0,Texel.y);
 float3 n=normalize(View[1].xyz),ray=Point(uv,1);
 // Resolve depth may come from any MSAA sample inside this pixel. Bound that
 // range using the replayed plane, not neighboring foreground/background depths.
 // A fixed world-space tolerance cuts the far end of grazing paving into bands.
 float plane=material.b;
 float receiverZ=ReceiverDepth(raw,plane,ray,n);
 if(receiverZ<=0)return 0;
 // A reprojected rigid object remains valid even when its source pixels are
 // outside the main camera. Keep SSR for other levels, gaps and moving actors.
 if(SurfaceControls.x>.5 && material.g>=0) {
  float4 selected=tex2Dlod(LocalField,float4(.5,.5,0,0));
  float4 mirror=tex2Dlod(Rays,float4(uv,0,0));
  bool match=selected.y>0 && abs(plane-selected.x)<.065;
  if(SurfaceControls.x>1.5 && selected.w>0 && abs(plane-selected.z)<.065)match=true;
  if(match && mirror.a>0) {
   float weight=mirror.a*(254./255.);
   return float4(mirror.rgb*weight,weight+1./255.);
  }
 }
 float3 p=ray*receiverZ;
 // The material replay accepts horizontal surfaces only. Their geometry normal avoids
 // differentiating quantized or multisample-resolved depth into a noisy mirror direction.
 float3 direction=reflect(normalize(p),n),origin=p+n*.035;
 float previousT=0,previousDelta=-1,found=0;
 float2 hit=0;
 [loop]for(int i=0;i<40;++i) {
  if(i>=SurfaceControls.w)break;
  float f=(i+1)/SurfaceControls.w,t=.08+f*f*SurfaceControls.z;
  float3 q=origin+direction*t;
  if(q.z<=.05)break;
  float2 at=SurfaceProject(q);
  if(any(at<Viewport.xy+Texel.xy*2)||any(at>Viewport.xy+Viewport.zw-Texel.xy*2))break;
  float depth=Z(at),delta=q.z-depth;
  if(RawDepth(at)<.999999 && delta>=0 && previousDelta<0 &&
     length((at-uv)/Texel.xy)>3) {
   float lo=previousT,hi=t;
   [loop]for(int refine=0;refine<8;++refine) {
    float mid=(lo+hi)*.5; float3 candidate=origin+direction*mid;
    float2 st=SurfaceProject(candidate);
    if(candidate.z>Z(st))hi=mid;else lo=mid;
   }
   q=origin+direction*hi;at=SurfaceProject(q);depth=Z(at);
   float tolerance=max(.025,depth*.0015)+DepthUncertainty(depth);
   float dz=abs(q.z-depth);
   // Reject unsupported crossings and thin foliage silhouettes, rather than stretching them.
   float spread=max(abs(Z(at+dx)-depth),abs(Z(at-dx)-depth));
   spread=max(spread,max(abs(Z(at+dy)-depth),abs(Z(at-dy)-depth)));
   float above=AboveReceiver(at,depth,n,plane);
   if(RawDepth(at)<.999999 && dz<tolerance && spread<max(.12,depth*.01)+2*DepthUncertainty(depth) && above>0) {
    found=saturate(1-dz/(tolerance*3))*above;hit=at;
    break;
   }
  }
  previousT=t;previousDelta=delta;
 }
 // Reserve alpha zero for invalid receivers and one byte for a valid miss.
 // Premultiplication lets the resolve soften silhouettes without dark fringes.
 float2 border=min(hit-Viewport.xy,Viewport.xy+Viewport.zw-hit);
 float confidence=found*saturate(min(border.x,border.y)/.025)*(254./255.);
 return float4(tex2Dlod(Image,float4(hit,0,0)).rgb*confidence,confidence+1./255.);
}
float4 SurfaceResolvePS(float2 uv:TEXCOORD0):COLOR0 {
 // s0 is the trace buffer, s1 the untouched scene. Never filter the stone itself.
 float4 base=tex2D(Depth,uv),center=tex2D(Image,uv);
 if(center.a<.5/255.)return base;
 float4 material=tex2Dlod(AO,float4(DepthUV(uv),0,0));
 // Low-resolution rays must never spill a floor reflection onto a
 // foreground silhouette. Recheck the plane at the exact output pixel.
 if(SurfaceControls.w<=16) {
  float raw=tex2Dlod(LocalField,float4(DepthUV(uv),0,0)).r;
  if(material.r<.001 || material.a<.0001 || raw>=.999999 ||
     ReceiverDepth(raw,material.b,Point(uv,1),normalize(View[1].xyz))<=0)return base;
 }
 float rough=saturate(abs(material.g)/max(.0001,material.a));
 // A negative plane count selects the same wet stone response with
 // screen-space hits. No reflected mesh textures are bound in that mode.
 bool planar=(abs(SurfaceControls.x)>.5 || (SurfaceEnvironment.w>0 && SurfaceControls.w>32)) && material.g>=0;
 float3 n=normalize(View[1].xyz),ray=Point(uv,1);
 float z=material.b/min(-.0001,dot(ray,n));
 float2 sampleUV=uv;
 float radius=rough*rough*SurfaceControls.y;
 if(planar) {
  // Warp only the reflection. The native stone grain and the HUD stay sharp.
  float2 dx=float2(Texel.x,0)*2,dy=float2(0,Texel.y)*2;
  float4 sides=float4(tex2Dlod(AO,float4(uv-dx,0,0)).r,tex2Dlod(AO,float4(uv+dx,0,0)).r,
                      tex2Dlod(AO,float4(uv-dy,0,0)).r,tex2Dlod(AO,float4(uv+dy,0,0)).r);
  float farStone=smoothstep(11,23,z);
  float2 offset=clamp((sides.yw-sides.xz)*float2(12,17),-3,3);
  if(all(sides>.001))sampleUV+=offset*Texel.xy*(1-.45*farStone)*saturate(rough*3);
  float4 warped=tex2Dlod(Image,float4(sampleUV,0,0));
  if(warped.a<.5/255.)sampleUV=uv;else center=warped;
  radius*=.79+.36*farStone;
 }
 float4 sum=center*2;
 float weight=2;
 if(radius>.5) {
  int count=SurfaceControls.x<0?6:planar?32:12;
  [loop]for(int i=0;i<count;++i) {
   float f=(i+.5)/count;
   float2 at=sampleUV+Kernel(i)*sqrt(f)*radius*Texel.xy;
   float4 tap=tex2Dlod(Image,float4(at,0,0));
   float w=(1-.7*f)*saturate(tap.a*255);
   sum+=tap*w;
   weight+=w;
  }
 }
 float3 direction=reflect(normalize(ray),n);
 float fresnel=pow(1-saturate(dot(n,direction)),5);
 float polish=saturate(material.r);
 float3 worldRay=mul(direction,transpose((float3x3)View));
 float3 environment=base.rgb;
 float transmission=PavingZenith.w*PavingZenith.w;
 if(SurfaceEnvironment.x>.5) {
  float4 skySample=texCUBElod(Atmosphere,float4(worldRay,0));
  environment=skySample.rgb;
  float3 broad=texCUBElod(Atmosphere,float4(normalize(lerp(worldRay,float3(0,1,0),rough*.7)),0)).rgb;
  environment=lerp(environment,broad,rough*.7);
  transmission=skySample.a;
 }
 if(SurfaceEnvironment.w>0) {
  // At high angles a partially rendered sky cube can expose clear-colour
  // faces. Use the same clock gradient even if the native sky is culled.
  float3 gradient=lerp(PavingHorizon.rgb,PavingZenith.rgb,smoothstep(.04,.68,worldRay.y));
  gradient=lerp(base.rgb,gradient,SurfaceEnvironment.w);
  float detail=(1-smoothstep(.22,.62,worldRay.y))*(1-rough)*.35*SurfaceEnvironment.x;
  environment=gradient+clamp(environment-gradient,-.10,.10)*detail;
 }
 if(SurfaceEnvironment.z*PavingZenith.w>0) {
  float3 stars=CelestialStars(worldRay,1)*SurfaceEnvironment.z*transmission;
  environment+=min(stars,.85)*(.62*(1-rough)*(1-rough));
 }
 // A miss gets only a restrained sky sheen. Object hits carry more colour.
 float coverage=saturate((sum.a/weight-1./255.)*(255./254.));
 float3 reflected=sum.rgb/weight*(255./254.);
 float strength=polish*lerp(.78,1,fresnel)*(1-.13*rough);
 float3 sky=lerp(base.rgb,environment,.52);
 float3 reflection=sky*(1-coverage)+reflected;
 // Approximate linear-light mixing for bright facades on darker paving.
 float3 rgb=sqrt(lerp(base.rgb*base.rgb,reflection*reflection,strength));
 if(planar) {
  float3 pos=Eye.xyz+mul(ray*z,transpose((float3x3)View));
  float patch=PuddleNoise(pos.xz*.58);
  float grain=dot(base.rgb,float3(.2126,.7152,.0722));
  float face=smoothstep(.33,.69,grain);
  // Use the same captured world-space sky as water. With no sky draw, keep
  // the fallback proportional to scene brightness, including at night.
  float daylight=smoothstep(.07,.5,grain);
  if(SurfaceEnvironment.x<.5 && SurfaceEnvironment.w<=0)
   environment=lerp(float3(.88,.9,.91),float3(.37,.49,.56),smoothstep(.06,.48,worldRay.y))*daylight;
  float3 object=reflected/max(.01,coverage);
  float3 chroma=object-dot(object,float3(.2126,.7152,.0722));
  float3 tint=saturate(object+(.37-.83*saturate(11*(object.g-object.b)))*chroma);
  float wet=saturate(polish*(.78+.58*face+.35*(patch-.5)));
  float3 stone=base.rgb*lerp(1,float3(.708,.73,.72),saturate(polish*2));
  float3 skyStone=lerp(stone,environment,wet*.70);
  float sheen=exp(-pow(abs(worldRay.y-.277)*9.8,2))*(.5+.5*patch);
  skyStone+=float3(.98,.995,1)*wet*sheen*.23*daylight;
  // Only Flaris needs a warmer sky response. Keep the sky's full colour
  // on Saint Morning stone and leave reflected objects independent.
  if(SurfaceEnvironment.y>.5) {
   float cool=smoothstep(.02,.17,environment.b-environment.r);
   float overhead=smoothstep(.24,.62,worldRay.y);
   float skyLuma=dot(skyStone,float3(.2126,.7152,.0722));
   skyStone=lerp(skyStone,base.rgb+.72*(skyLuma-grain),cool*lerp(.14,.86,overhead));
  }
  float3 objectStone=lerp(base.rgb*(1-.14*polish),tint,wet*.91);
  rgb=lerp(skyStone,objectStone,smoothstep(.01,.97,coverage)*.72);
  rgb+=face*wet*(float3(.054,.065,.074)+(patch-.5)*float3(.14,.125,.1)+(grain-.57)*.32);
 }
 if(SurfaceLight.w>0) {
  float3 light=normalize(SurfaceLight.xyz);
  float alignment=saturate(dot(direction,light));
  float highlight=pow(alignment,lerp(200,5,rough*rough));
  rgb+=SunColor.rgb*highlight*SurfaceLight.w*polish*.55*saturate(dot(n,light));
 }
 return float4(saturate(rgb),base.a);
}

// Keep ring distortion outside the SSR shader's 512-slot DX9 instruction budget.
// Signed roughness identifies smooth pool interiors through native layer blending.
float4 PuddleRipplePS(float2 uv:TEXCOORD0):COLOR0 {
 float4 base=tex2D(Image,uv),material=tex2Dlod(AO,float4(DepthUV(uv),0,0));
 if(material.r<.001 || material.a<.0001 || material.g>=0 || RawDepth(uv)>=.999999)return base;
 float3 n=normalize(View[1].xyz),ray=Point(uv,1);
 float z=ReceiverDepth(RawDepth(uv),material.b,ray,n);
 if(z<=0)return base;
 float2 world=(mul(ray*z,transpose((float3x3)View))+Eye.xyz).xz;
 float2 cell=floor(world*1.7),local=frac(world*1.7)-.5;
 float age=frac(PuddleWeather.x*.75+PuddleHash(cell));
 float radius=length(local),ring=radius-age*.75;
 float wave=sin(ring*65)*exp(-abs(ring)*32)*sin(age*3.141593);
 float pool=smoothstep(0,.07,-material.g/material.a);
 float2 offset=local/max(.02,radius)*wave*pool*PuddleWeather.y*PuddleWeather.z*Texel.xy*2;
 float2 at=uv+offset;
 if(any(at<Viewport.xy+Texel.xy)||any(at>Viewport.xy+Viewport.zw-Texel.xy))return base;
 float4 target=tex2Dlod(AO,float4(DepthUV(at),0,0));
 if(target.r<.001 || target.a<.0001 || target.g>=0 ||
    ReceiverDepth(RawDepth(at),material.b,Point(at,1),n)<=0)return base;
 return float4(tex2Dlod(Image,float4(at,0,0)).rgb,base.a);
}

#include "weather.hlsl"
