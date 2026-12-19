sampler2D Art : register(s0);
sampler2D Background : register(s1);
row_major float4x4 Clip : register(c0);
row_major float4x4 TextureMatrix : register(c4);
row_major float4x4 WorldView : register(c8);
float4 Layout : register(c12);
struct Input {float3 position:POSITION;float4 color:COLOR0;float2 uv:TEXCOORD0;};
struct Output {float4 position:POSITION;float4 color:COLOR0;float2 uv:TEXCOORD0;float depth:TEXCOORD1;};
Output SfxVS(Input input) {
 Output o;o.position=mul(float4(input.position,1),Clip);
 o.uv=Layout.y>.5?mul(float4(input.uv,1,0),TextureMatrix).xy:input.uv;
 o.color=Layout.x>.5?input.color:1;
 float3 p=mul(float4(input.position,1),WorldView).xyz;
 o.depth=Layout.z>.5?length(p):p.z;return o;
}
float4 Style : register(c0); // gain, local glow, chroma, edge softness
float4 ColorStage : register(c1);
float4 AlphaStage : register(c2);
float4 Factor : register(c3);
float4 Constant : register(c4);
float4 Bounds : register(c5);
float4 Texel : register(c6); // texel xy, kind, crowding/age attenuation
float4 Screen : register(c7); // inverse viewport / refinement RGB, snapshot valid, wake strength / curtain time / refinement phase
float4 FogColor : register(c8);
float4 Fog : register(c9);
float4 FogExtra : register(c10); // fog density, aura strength, custom color enabled, equipment daylight
float3 RefinementColor(float3 rgb) {
 return FogExtra.z>.5?Screen.xyz*max(rgb.r,max(rgb.g,rgb.b)):rgb;
}
float4 Argument(float argument,float4 textureValue,float4 diffuse) {
 float base=fmod(argument,16);
 float4 value=base==2?textureValue:base==3?Factor:base==6?Constant:diffuse;
 if(argument>=32)value=value.aaaa;
 if(fmod(floor(argument/16),2)>0)value=1-value;
 return value;
}
float4 Operation(float op,float4 a,float4 b) {
 if(op<2.5)return a;if(op<3.5)return b;if(op>6.5)return a+b;
 return a*b*(op>5.5?4:op>4.5?2:1);
}
float4 Native(float4 texel,float4 diffuse) {
 float3 rgb=Operation(ColorStage.x,Argument(ColorStage.y,texel,diffuse),Argument(ColorStage.z,texel,diffuse)).rgb;
 float alpha=ColorStage.w<1.5?diffuse.a:Operation(ColorStage.w,Argument(AlphaStage.x,texel,diffuse),Argument(AlphaStage.y,texel,diffuse)).a;
 return saturate(float4(rgb,alpha));
}
// Nine-tap Catmull-Rom reconstruction is confined to magnification and the current atlas cell.
float4 ReconstructArt(float2 uv,float2 low,float2 high) {
 float2 p=uv/Texel.xy-.5,base=floor(p),f=frac(p);
 float2 w0=f*(-.5+f*(1-.5*f)),w1=1+f*f*(-2.5+1.5*f);
 float2 w2=f*(.5+f*(2-1.5*f)),w3=f*f*(-.5+.5*f),w12=w1+w2;
 float3 x=float3(base.x-.5,base.x+.5+w2.x/w12.x,base.x+2.5)*Texel.x;
 float3 y=float3(base.y-.5,base.y+.5+w2.y/w12.y,base.y+2.5)*Texel.y;
 float3 wx=float3(w0.x,w12.x,w3.x),wy=float3(w0.y,w12.y,w3.y);
 float4 sum=0;
 [unroll]for(int j=0;j<3;++j)[unroll]for(int i=0;i<3;++i)
  sum+=tex2Dlod(Art,float4(clamp(float2(x[i],y[j]),low,high),0,0))*wx[i]*wy[j];
 return saturate(sum);
}
// Premultiplied daylight blend for elemental weapons. Attenuating the
// destination removes more competing light on sand than on a dark weapon.
// Key coverage to visible chroma, never the rectangular sprite's alpha alone.
float4 ElementDaylight(float4 source,float visibility) {
 float opacity=AlphaStage.z>.5?saturate(source.a):1;
 float3 light=saturate(source.rgb)*opacity;
 float peak=max(light.r,max(light.g,light.b));
 float chroma=(peak-min(light.r,min(light.g,light.b)))/max(peak,.001);
 float weight=FogExtra.w*visibility*smoothstep(.08,.50,chroma)*smoothstep(.008,.15,peak);
 // Lift midtones gently. At the core, leave headroom for overlapping layers.
 float3 rgb=light*(1+weight*(.46-.56*peak));
 return float4(rgb,weight*min(.78,.84*peak));
}
float4 ParticleColor(float2 uv,float fogDepth,float4 color,float2 pixel,bool worldParticle,bool element) {
 float2 low=Bounds.xy+Texel.xy*.5,high=max(low,Bounds.zw-Texel.xy*.5);
 float2 materialUV=uv;
 bool curtain=!worldParticle && Texel.z==5;
 bool styled=Style.x!=1 || Style.y>0 || Style.z!=1 || Style.w>0;
 if(curtain && Style.y>0) {
  float flow=sin(uv.y*4.4+Screen.w*.13+sin(uv.x*8));
  materialUV=clamp(uv+float2(flow*.012,sin(uv.x*5+Screen.w*.09)*.004)*Style.y,low,high);
 }
 float4 original=Native(tex2D(Art,materialUV),color);
 if(!worldParticle && Texel.z==3 && Screen.z>.5) {
  float2 screenUV=(pixel+.5)*Screen.xy;
  float signal=dot(original.rgb,float3(.2126,.7152,.0722))*original.a;
  float2 gradient=float2(ddx(signal),ddy(signal));
  gradient/=max(.02,length(gradient));
  float mask=saturate(signal*Texel.w*Screen.w);
  float3 surface=tex2D(Background,screenUV+gradient*Screen.xy*(4.5*Screen.w*Texel.w)).rgb;
  return float4(surface,mask);
 }
 float2 uvDx=ddx(uv),uvDy=ddy(uv);
 float footprint=max(length(uvDx/Texel.xy),length(uvDy/Texel.xy));
 float safeUV=all(materialUV>=Bounds.xy)&&all(materialUV<=Bounds.zw);
 [branch]if(styled) {
  // Detailed quality improves the actual material sampling; distant particles keep mip filtering.
  [branch]if(AlphaStage.w>.5 && footprint<1.2 && safeUV>.5)
   original=lerp(original,Native(ReconstructArt(materialUV,low,high),color),Texel.w*.65);
  float2 offset=Texel.xy*1.5;
  float4 left=Native(tex2Dgrad(Art,clamp(materialUV-float2(offset.x,0),low,high),uvDx,uvDy),color);
  float4 right=Native(tex2Dgrad(Art,clamp(materialUV+float2(offset.x,0),low,high),uvDx,uvDy),color);
  float4 up=Native(tex2Dgrad(Art,clamp(materialUV-float2(0,offset.y),low,high),uvDx,uvDy),color);
  float4 down=Native(tex2Dgrad(Art,clamp(materialUV+float2(0,offset.y),low,high),uvDx,uvDy),color);
  float3 average=(left.rgb+right.rgb+up.rgb+down.rgb)*.25;
  float smoke=Texel.z==2,peak=max(original.r,max(original.g,original.b));
  float soft=Style.w*(smoke?.18:.08)*(1-smoothstep(.08,.35,peak))*safeUV;
  float3 filtered=lerp(original.rgb,average,soft);
  // Local detail contrast separates rune strokes from their haze without changing vertex fading.
  float sharp=(1-smoke)*AlphaStage.w*.08*saturate(Style.x)*safeUV*saturate(2-footprint);
  filtered=max(0,filtered+(original.rgb-average)*sharp);
  float luminance=dot(filtered,float3(.2126,.7152,.0722));
  float3 rgb=max(0,lerp(luminance.xxx,filtered,Style.z))*Style.x;
  rgb+=average*(Style.y*(smoke?.06:.16))*pow(saturate(1-peak),2)*safeUV;
  if(curtain) {
   float tint=.5+.5*sin(uv.y*4+Screen.w*.05);
   float3 palette=lerp(float3(.35,.65,1),float3(.26,1,.68),tint);
   float filaments=pow(saturate(.5+.5*sin(uv.x*120+sin(uv.y*5-Screen.w*.1))),6);
   rgb=lerp(rgb,max(rgb.r,max(rgb.g,rgb.b))*palette,saturate(Style.y*.9));
   rgb+=peak*palette*filaments*(Style.y*.45);
  }
  // Preserve the native additive energy and bright cores. Bound only shader overshoot,
  // never replace the game's blend with Screen or remap every faint layer through a shoulder.
  rgb/=max(1,max(rgb.r,max(rgb.g,rgb.b)));
  original.rgb=lerp(original.rgb,rgb,Texel.w);
 }
 float visibility=1;
 if(Fog.x>.5) {
  if(Fog.y>2.5)visibility=saturate((Fog.w-fogDepth)/max(.001,Fog.w-Fog.z));
  else if(Fog.y>1.5)visibility=exp(-pow(FogExtra.x*fogDepth,2));
  else visibility=exp(-FogExtra.x*fogDepth);
 }
 original.rgb=lerp(FogColor.rgb,original.rgb,visibility);
 if(element)return ElementDaylight(original,visibility);
 return original;
}
float4 SfxPS(float2 uv:TEXCOORD0,float fogDepth:TEXCOORD1,float4 color:COLOR0,float2 pixel:VPOS):COLOR0 {
 return ParticleColor(uv,fogDepth,color,pixel,false,false);
}
// Specialize away curtain and water refraction on the SM3 weapon path.
float4 ElementPS(float2 uv:TEXCOORD0,float fogDepth:TEXCOORD1,float4 color:COLOR0):COLOR0 {
 return ParticleColor(uv,fogDepth,color,0,true,true);
}
void SfxCoveragePS(float2 uv:TEXCOORD0,float fogDepth:TEXCOORD1,float4 color:COLOR0,float2 pixel:VPOS,
                   out float4 scene:COLOR0,out float4 coverage:COLOR1) {
 scene=coverage=ParticleColor(uv,fogDepth,color,pixel,true,false);
}
// Energy-weighted filtering avoids opaque RGB leaking out of transparent source texels.
float4 RefinementSample(float2 uv,float2 dx,float2 dy,float2 low,float2 high) {
 float4 value=tex2Dgrad(Art,clamp(uv,low,high),dx,dy);
 value.rgb*=value.a;
 return value;
}
float4 RefinementWisp(float2 uv,float2 dx,float2 dy,float4 color,float phase,bool fan) {
 float2 span=max(Texel.xy,Bounds.zw-Bounds.xy),p=(uv-Bounds.xy)/span;
 float2 low=Bounds.xy+Texel.xy*.5,high=max(low,Bounds.zw-Texel.xy*.5);
 // A periodic, slowly curling field has no frame history or emission-rate dependency.
 float2 curl=float2(sin(p.y*9+phase+sin(p.x*6-phase)),
                    sin(p.x*8-phase+sin(p.y*5+phase)));
 float2 q=Bounds.xy+(float2(.5,.52)+(p-float2(.5,.5))*.72+curl*.035)*span;
 float2 radius=span*float2(.12,.085);
 float4 cloud=RefinementSample(q,dx,dy,low,high)*.20;
 cloud+=RefinementSample(q+float2(radius.x,0),dx,dy,low,high)*.12;
 cloud+=RefinementSample(q-float2(radius.x,0),dx,dy,low,high)*.12;
 cloud+=RefinementSample(q+float2(0,radius.y),dx,dy,low,high)*.12;
 cloud+=RefinementSample(q-float2(0,radius.y),dx,dy,low,high)*.12;
 cloud+=RefinementSample(q+radius,dx,dy,low,high)*.08;
 cloud+=RefinementSample(q-radius,dx,dy,low,high)*.08;
 cloud+=RefinementSample(q+float2(radius.x,-radius.y),dx,dy,low,high)*.08;
 cloud+=RefinementSample(q+float2(-radius.x,radius.y),dx,dy,low,high)*.08;
 cloud.rgb/=max(.0001,cloud.a);
 cloud=fan?saturate(float4(cloud.rgb,cloud.a*color.a)):Native(cloud,color);
 // Feather all four billboard/atlas edges; broad overlapping lobes stay soft in motion.
 float2 edge=smoothstep(0,.22,p)*smoothstep(0,.22,1-p);
 float envelope=edge.x*edge.y;
 if(AlphaStage.z>.5)cloud.a*=envelope;
 else cloud.rgb*=envelope;
 return cloud;
}
// Equipment refinement, pet beads and elemental weapon auras have a dedicated
// shader. Native fade endpoints, material animation and additive blend mode are preserved.
float4 StyleAura(float4 original,float2 uv,float fogDepth,float4 color,bool wisp) {
 if(Style.x!=1 || Style.y>0 || Style.z!=1 || Style.w>0 || FogExtra.y>0) {
 if(!wisp && AlphaStage.w>.5 && max(length(ddx(uv)/Texel.xy),length(ddy(uv)/Texel.xy))<1.2)
  original=lerp(original,Native(ReconstructArt(uv,Bounds.xy+Texel.xy*.5,Bounds.zw-Texel.xy*.5),color),Texel.w*.65);
 float peak=max(original.r,max(original.g,original.b));
 float3 hue=saturate(original.rgb/max(.001,peak));
 float3 rich=hue*lerp(1,hue,saturate((Style.z-1)*2+.2*FogExtra.y));
 float energy=lerp(peak,sqrt(max(0,peak)),saturate(FogExtra.y)*.45);
 float gain=max(1,Style.x)*(1+FogExtra.y*.65);
 float3 rgb=rich*energy*gain;
 // Keep a colored core and a restrained halo inside the native aura geometry.
 if(Style.y>0 && !wisp) {
  float2 delta=Texel.xy*1.5,dx=ddx(uv),dy=ddy(uv);
  float3 sum=Native(tex2Dgrad(Art,uv+float2(delta.x,0),dx,dy),color).rgb;
  sum+=Native(tex2Dgrad(Art,uv-float2(delta.x,0),dx,dy),color).rgb;
  sum+=Native(tex2Dgrad(Art,uv+float2(0,delta.y),dx,dy),color).rgb;
  sum+=Native(tex2Dgrad(Art,uv-float2(0,delta.y),dx,dy),color).rgb;
  rgb+=sum*(Style.y*.08)*(1-saturate(peak));
 }
 original.rgb=lerp(original.rgb,rgb,Texel.w);
 // Saturated blue already reaches the UNORM color ceiling. Its additive
 // contribution still depends on source alpha, so RGB gain alone is invisible.
 // Raise optical coverage smoothly; preserve both zero fade and opaque endpoints.
 if(AlphaStage.z>.5 && FogExtra.y>0)
  original.a=1-pow(saturate(1-original.a),1+FogExtra.y*.7);
 }
 original.rgb=RefinementColor(original.rgb);
 float visibility=1;
 if(Fog.x>.5) {
  if(Fog.y>2.5)visibility=saturate((Fog.w-fogDepth)/max(.001,Fog.w-Fog.z));
  else if(Fog.y>1.5)visibility=exp(-pow(FogExtra.x*fogDepth,2));
  else visibility=exp(-FogExtra.x*fogDepth);
 }
 original.rgb=lerp(FogColor.rgb,original.rgb,visibility);
 if(!wisp && FogExtra.w>0)return ElementDaylight(original,visibility);
 return original;
}
float4 AuraPS(float2 uv:TEXCOORD0,float fogDepth:TEXCOORD1,float4 color:COLOR0):COLOR0 {
 return StyleAura(Native(tex2D(Art,uv),color),uv,fogDepth,color,false);
}
float4 RefinementPS(float2 uv:TEXCOORD0,float fogDepth:TEXCOORD1,float4 color:COLOR0):COLOR0 {
 float4 original=Native(tex2D(Art,uv),color);
 float2 dx=ddx(uv),dy=ddy(uv);
 [branch]if(all(uv>=Bounds.xy) && all(uv<=Bounds.zw))
  original=lerp(original,RefinementWisp(uv,dx,dy,color,Screen.w,false),saturate(FogExtra.y));
 return StyleAura(original,uv,fogDepth,color,true);
}
// Consecutive XYZ/UV quads with native texture RGB and texture * factor
// alpha. Each quad retains its own transform, fade and animation phase.
struct SpriteOutput { float4 position:POSITION; float2 uv:TEXCOORD0; float3 style:TEXCOORD1; };
SpriteOutput SpriteVS(float3 p:POSITION,float2 uv:TEXCOORD0,float4 data:TEXCOORD1) {
 SpriteOutput o;
 o.position=float4(p,data.x);
 o.uv=Layout.y>.5?mul(float4(uv,1,0),TextureMatrix).xy:uv;
 o.style=data.yzw;
 return o;
}
float4 SpritePS(float2 uv:TEXCOORD0,float3 style:TEXCOORD1):COLOR0 {
 float4 color=float4(1,1,1,style.y);
 float4 original=saturate(tex2D(Art,uv)*color);
 float2 dx=ddx(uv),dy=ddy(uv);
 [branch]if(all(uv>=Bounds.xy) && all(uv<=Bounds.zw))
  original=lerp(original,RefinementWisp(uv,dx,dy,color,style.z,true),saturate(FogExtra.y));
 return StyleAura(original,uv,style.x,color,true);
}
float4 RefinementDiscardPS():COLOR0 { return 0; }
float4 RefinementCloudPS(float2 uv:TEXCOORD0,float fogDepth:TEXCOORD1,float4 color:COLOR0):COLOR0 {
 // V is zero on the ribbon and covers the longitudinal axis on rounded caps.
 float across=uv.x*2-1;
 float radius=across*across+uv.y*uv.y;
 float density=exp(-radius*2.7)*smoothstep(1,.42,radius);
 float3 palette=tex2Dlod(Art,float4(.4,.65,0,0)).rgb;
 palette+=tex2Dlod(Art,float4(.5,.55,0,0)).rgb;
 palette+=tex2Dlod(Art,float4(.6,.65,0,0)).rgb;
 palette/=max(1,max(palette.r,max(palette.g,palette.b)));
 float luma=dot(palette,float3(.2126,.7152,.0722));
 float3 rgb=max(0,lerp(luma.xxx,palette,Style.z))*color.rgb*Style.x*(1+FogExtra.y*.35);
 rgb=RefinementColor(rgb);
 float opacity=saturate(color.a*density*saturate(FogExtra.y));
 float visibility=1;
 if(Fog.x>.5){
  if(Fog.y>2.5)visibility=saturate((Fog.w-fogDepth)/max(.001,Fog.w-Fog.z));
  else if(Fog.y>1.5)visibility=exp(-pow(FogExtra.x*fogDepth,2));
  else visibility=exp(-FogExtra.x*fogDepth);
 }
 // Additive mist loses its hue on bright ground. In daylight use a
 // premultiplied contribution with bounded background attenuation.
 // Both terms fade with the trail, its source color and scene fog.
 if(FogExtra.w>0) {
  float3 light=rgb*opacity*visibility;
  float amount=FogExtra.w*saturate(max(light.r,max(light.g,light.b)));
  return float4(light*(1+.22*FogExtra.w),.78*amount);
 }
 if(AlphaStage.z<.5)rgb*=opacity;
 return float4(rgb*visibility,opacity);
}

// The native ring supplies a unit UV quad. Clip maps its axes to the
// lateral and forward directions of this contact, independent of the camera.
// For spray the same XYZ/TEX1 layout carries view positions and opacity.
struct WakeVertex {float4 position:POSITION;float2 uv:TEXCOORD0;};
WakeVertex WakeVS(float3 pos:POSITION,float2 uv:TEXCOORD0) {
 WakeVertex o;
 o.position=mul(float4(Layout.w>.5?pos:float3(uv*2-1,0),1),Clip);
 o.uv=uv;
 return o;
}
// WakePS repurposes Style for normalized age, landing, phase and spray mode.
// Integrate narrow crests over the screen footprint and fade unresolved detail.
float ridge(float x,float w,float pixelSpan) {
 float sigma2=w*w+pixelSpan*pixelSpan*.72;
 return (w*rsqrt(sigma2))*exp2(-x*x/sigma2);
}
float4 WakePS(float2 uv:TEXCOORD0,float2 pixel:VPOS):COLOR0 {
 if (Style.w > .5) return float4(.83,.95,.985,saturate(uv.x));
 float2 p=uv*2-1;
 float a=Style.x,impact=Style.y,seed=Style.z;
 float2 q=p*float2(1.0,1.08);
 float t=a*2.7;
 float2 dx=ddx(p),dy=ddy(p);
 float footprint=max(length(dx),length(dy));
 float detail=1-smoothstep(.02,.080,footprint);
 float slow=sin(9*p.y+5*p.x+seed+t);
 float curl=sin(12*p.x-7*p.y-seed*.53+t*.63+slow*.81);
 float swell=sin(6*p.y+seed+.86*t)+.47*curl;
 float side=abs(p.x)+p.y*.36+.29*p.y*p.y-.51;
 float around=length(q)-.7;
 float ripple=detail*sin(p.x*24-p.y*18+1.15*curl+seed*.8+t);
 // Untracked footsteps leave broken arcs, never a stack of complete circles.
 float arc=1-abs(2*impact-1);
 float d=lerp(side,around,smoothstep(0,.55,impact))+.029*swell+.013*slow+.008*ripple;
 float2 normal=float2(ddx(d),ddy(d));
 float span=max(.0001,length(normal));
 float trail=(1-smoothstep(.16,.84,abs(p.y+.17)))*smoothstep(.06,.3,abs(p.x));
 float cover=lerp(trail,1.,impact)*(1-smoothstep(.80,.98,max(abs(p.x),abs(p.y))));
 cover*=1-arc*smoothstep(-.75,.65,slow+.64*curl);
 float lace=detail*sin(p.x*19+p.y*14+seed+curl*1.6-t);
 float crest=saturate(.54+.24*curl+.16*slow+.18*lace+.15*ripple);
 float bank=ridge(d,.029,span);
 float trough=ridge(d+.09,.072,span);
 float echo=ridge(d+.185+.023*curl,.04,span);
 float refract=(bank-trough+.34*echo)*(.41+.59*crest);
 float2 screen=(pixel+.5)*Screen.xy;
 float2 offset=normal/span*Screen.xy*refract*min(.046/span,3.8);
 float3 base=tex2D(Background,screen+offset).rgb;
 float k=dot(base,float3(.21,.72,.07));
 float glint=(bank+.35*echo)*(.17+.83*crest);
 float froth=ridge(d+.095,.117,span)*smoothstep(-.24,1.62,lace+.52*curl+.32*slow+.55*ripple)*(1-smoothstep(.06,.56,a));
 float spray=ridge(length(q)-.27,.23,footprint)*smoothstep(-.23,1.53,lace+.57*slow-.65*ripple)*(1-smoothstep(.015,.31,a));
 float3 c=base*(1-.12*trough*(.40+.60*crest))+float3(.74,.94,1)*(.269*glint+.20*froth+.19*spray)*(.14+k);
 float envelope=smoothstep(-.012,.07,a)*(1-smoothstep(.07,.91,a));
 float alpha=envelope*(cover*ridge(d+.073,.196,span)+spray);
 // A failed MSAA resolve still leaves a small foam wake without sampling the HUD.
 if(Screen.z<.5)return float4(.73,.88,.94,saturate(alpha*(.24*glint+.17*froth+.16*spray)));
 return float4(c,saturate(alpha*1.09));
}
