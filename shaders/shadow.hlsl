// View-space light transforms. The same rows project casters and depth receivers.
float4 Bones[84] : register(c0);
float4 Placement[4] : register(c84);
float4 SkinLens : register(c88);
float4 CastRows[3] : register(c89);
struct Caster { float4 position:POSITION; float2 uv:TEXCOORD0; float depth:TEXCOORD1; };
Caster PlaceCaster(float3 v, float2 uv) {
    Caster o;
    float4 p=float4(v,1);
    o.position=float4(dot(CastRows[0],p),dot(CastRows[1],p),dot(CastRows[2],p),1);
    o.depth=o.position.z;
    o.uv=uv;
    return o;
}
Caster ShadowRigidVS(float4 p:POSITION,float2 uv:TEXCOORD0) {
    Caster o;
    o.position=float4(dot(Placement[0],p),dot(Placement[1],p),dot(Placement[2],p),1);
    o.depth=o.position.z;
    o.uv=uv;
    return o;
}
float3 SkinPoint(float4 p,int i) {
    i=clamp(i,0,81);
    return float3(dot(p,Bones[i]),dot(p,Bones[i+1]),dot(p,Bones[i+2]));
}
Caster ShadowSkinVS(float4 p:POSITION,float2 weights:BLENDWEIGHT,float2 indices:BLENDINDICES,float2 uv:TEXCOORD0) {
    // The two indices are palette register offsets. Reuse the captured pose and
    // remove only the projection from the client's transposed world-view-projection.
    float4 pos=float4(SkinPoint(p,(int)indices.x)*weights.x+SkinPoint(p,(int)indices.y)*weights.y,1);
    float z=dot(Placement[3],pos);
    float2 xy=(float2(dot(Placement[0],pos),dot(Placement[1],pos))-SkinLens.zw*z)/SkinLens.xy;
    return PlaceCaster(float3(xy,z),uv);
}
sampler2D Source : register(s0);
float4 CastMaterial : register(c0);
float4 ShadowCastPS(Caster i):COLOR0 {
    clip(tex2D(Source,i.uv).a-CastMaterial.x);
    return i.depth*CastMaterial.y;
}

sampler2D ZBuffer : register(s1);
sampler2D Extra : register(s2);
sampler2D PreviousMask : register(s4);
sampler2D MistCoverage : register(s7);
sampler2D GrassCoverage : register(s8);
float4 GrassSettings : register(c2); // same mask flag as the scene composite
float4 WorldRows[3] : register(c90);
float4 ActorRows[3] : register(c93);
float4 Camera : register(c96); // lens, depth coefficients
float4 Screen : register(c97); // UV to view ray
float4 Coverage : register(c98); // world texel, actor texel, filter footprint, range
float4 Control : register(c99); // density, softness, sky tint, warmth
float4 Lights : register(c100); // night blend, depth quantization, world ready, actor ready
float4 Texels : register(c101); // screen texel, mask texel
float4 Vertical : register(c102); // view-space up, lighting distance
float4 History : register(c103); // history weight, world and actor radii, screen mode
float4 MistControl : register(c104);
float DepthAt(float2 uv) {
    float z=tex2Dlod(ZBuffer,float4(uv,0,0)).r;
    return z>=1 ? 2048 : Camera.w/min(-.000001,z-Camera.z);
}
float3 PointAt(float2 uv) { return float3(uv*Screen.xy+Screen.zw,1)*DepthAt(uv); }
float3 ClosestTangent(float2 uv,float2 stepUV,float3 p,out float instability) {
    // Depth increments can exceed one screen pixel on D16. Fit both sides
    // of a continuous receiver, but never average across a silhouette.
    float3 a=PointAt(uv+stepUV*2)-p,b=p-PointAt(uv-stepUV*2);
    float tolerance=3*Lights.y*p.z*p.z+.15*(abs(a.z)+abs(b.z))+.0005;
    // On thin grass and foliage, both neighbours can be unrelated surfaces.
    // Avoid turning subpixel changes in depth into a different sun direction.
    float pixel=p.z*length(Screen.xy*stepUV)*2;
    float noise=3*Lights.y*p.z*p.z;
    instability=smoothstep(pixel,4*pixel+.0001,min(abs(a.z),abs(b.z))-noise)*
                smoothstep(pixel,3*pixel+.0001,abs(a.z-b.z)-noise);
    float continuous=1-smoothstep(tolerance,2*tolerance,abs(a.z-b.z));
    // At a ridge the two sides can have equal lengths but opposite
    // slopes. A hard shorter-side choice switches the lighting instantly
    // when the eye passes the bisector. Use inverse squared distances so
    // the nearer tangent dominates smoothly across a depth discontinuity.
    float aa=dot(a,a),bb=dot(b,b);
    float right=bb/max(aa+bb,1e-12);
    return lerp(b,a,lerp(right,.5,continuous));
}
float FilterMap(sampler2D map,float3 p,float3 normal,float4 x,float4 y,float4 z,
                float pitch,float softness,bool actor) {
    float4 pos=float4(p,1);
    float3 q=float3(dot(x,pos),dot(y,pos),dot(z,pos));
    float edge=max(abs(q.x),abs(q.y));
    if(edge>=.99 || q.z<=0 || q.z>=1)return 0;
    // DX9 rasterizes on integer pixel centers. Texture taps use half-integers.
    float radius=actor ? History.z : History.y;
    float texel=.5*pitch/radius;
    float2 center=.5+float2(.5,-.5)*q.xy+.5*texel;
    float2 slope=float2(dot(normal,x.xyz),-dot(normal,y.xyz))*radius;
    float incidence=-dot(normal,z.xyz)*512;
    // Clamping the denominator to .2 leaves half the slope uncompensated
    // on a receiver with N.L=.1. Use the true plane up to near-parallel light.
    slope*=sign(incidence)/max(.01,abs(incidence));
    float bias=pitch*(.55+.28*length(slope))+.004+min(.06,Lights.y*p.z*p.z);
    float2 grid=center/texel;
    // At a displaced tap the receiver moves away from the light by slope*delta.
    // Compensate on the receiver side or the plane casts periodic stripes on itself.
    // Evaluate the same texel centres as the receiver moves. A sliding
    // point-sampled spiral changes taps abruptly, especially on thin leaves.
    // The two separable tents have unit area at every fractional position.
    float2 origin=floor(grid-.5)-.5;
    float shadow=0;
    float grazing=smoothstep(.01,.055,abs(incidence));
    [loop]for(int j=0;j<16;j++) {
        float row=floor(float(j)*.25);
        float2 tap=origin+float2(float(j)-4*row,row);
        float2 delta=tap-grid;
        float d=tex2Dlod(map,float4(tap*texel,0,0)).r;
        // Terrain already rejects close contacts. At a crease the reconstructed
        // normal can cross grazing incidence, but a distant blocker still casts.
        float separation=(q.z-abs(d))*512;
        float contact=d<0 ? 0 : 1-smoothstep(.35,1.1,separation);
        float gap=separation+contact*(dot(slope,delta*pitch)-bias);
        float hit=d<0 ? .8*smoothstep(.72,4.4,gap) : smoothstep(0,pitch*.68,gap)*lerp(1,grazing,contact);
        if(actor)hit*=1-smoothstep(5,9,gap);
        float2 narrow=saturate(1-abs(delta));
        float2 wide=.25*(2-abs(delta));
        float penumbra=saturate(.22+softness*(.53+.48*smoothstep(0,actor?2:4,gap)));
        shadow+=hit*lerp(narrow.x*narrow.y,wide.x*wide.y,penumbra);
    }
    return shadow*(1-smoothstep(.80,.99,edge));
}
float4 ShadowVisibility(float2 uv, bool screen) {
    float2 maskUV=uv;
    // A half-resolution mask straddles four depth texels. Reconstruct the ray
    // through the actual point sample for both the position and the tangents.
    uv=(floor(uv/Texels.xy+.001)+.5)*Texels.xy;
    float3 p=PointAt(uv);
    if(p.z>max(Coverage.w,Vertical.w) || p.z<=0)return float4(0,0,0,2048);
    float ix,iy;
    float3 dx=ClosestTangent(uv,float2(Texels.x,0),p,ix);
    float3 dy=ClosestTangent(uv,float2(0,Texels.y),p,iy);
    float3 normal=normalize(cross(dx,dy)+float3(0,1e-10,0));
    if(dot(normal,p)>0)normal=-normal;
    float grass=0;
    // Depth tangents straddle blades even in the holes between them.
    [branch]if(GrassSettings.w>.5) {
        float2 d=Texels.xy*.5;
        float cover=tex2Dlod(GrassCoverage,float4(uv+d,0,0)).r+
                    tex2Dlod(GrassCoverage,float4(uv-d,0,0)).r+
                    tex2Dlod(GrassCoverage,float4(uv+float2(d.x,-d.y),0,0)).r+
                    tex2Dlod(GrassCoverage,float4(uv+float2(-d.x,d.y),0,0)).r;
        grass=.5*cover;
    }
    float unstable=max(max(ix,iy),smoothstep(.05,.70,grass));
    normal=normalize(lerp(normal,Vertical.xyz,unstable)+float3(0,1e-6,0));
    float world=0,actors=0;
    bool inShadowRange=dot(p,p)<Coverage.w*Coverage.w && Control.x>0;
    [branch]if(!screen && inShadowRange && Lights.z>.5)
        world=FilterMap(Source,p,normal,WorldRows[0],WorldRows[1],WorldRows[2],Coverage.x,Control.y,false);
    [branch]if(!screen && inShadowRange && Lights.w>.5)
        actors=FilterMap(Extra,p,normal,ActorRows[0],ActorRows[1],ActorRows[2],Coverage.y,Control.y*.85,true);
    // Trace short contacts toward the sun in view space. A finite slab
    // rejects unrelated foreground geometry at depth discontinuities.
    [branch]if(screen && inShadowRange) {
        float3 sun=-512*WorldRows[2].xyz;
        float bias=.014+p.z*.001;
        float3 start=p+normal*bias;
        [loop]for(int k=1;k<=8;k++) {
            float t=.043*k*k;
            float3 q=start+sun*t;
            if(q.z<=.01)break;
            float2 at=(q.xy/q.z-Screen.zw)/Screen.xy;
            if(any(abs(at-.5)>.5))break;
            float gap=q.z-DepthAt(at);
            float hit=smoothstep(bias,2*bias,gap)*(1-smoothstep(.13+.14*t,.28+.26*t,gap));
            world=max(world,hit*(1-.28*t));
        }
        world*=.85*smoothstep(-.15,.22,dot(normal,sun))*(1-.6*unstable);
    }
    float facing=smoothstep(-.46,.65,-512*dot(normal,WorldRows[2].xyz));
    // Use the sign of depth to mark animated coverage. Never accumulate
    // an actor, its previous footprint or a newly revealed receiver.
    [branch]if(!screen && History.x>0 && actors==0 && inShadowRange) {
        float4 prior=tex2Dlod(PreviousMask,float4(maskUV,0,0));
        // Some DX9 devices truncate rather than round the FP16 depth.
        if(abs(prior.w-p.z)<max(.003,p.z*.0011))
            world=lerp(world,prior.x,History.x);
    }
    return float4(max(world,actors),facing,saturate(dot(normal,Vertical.xyz)),actors>0 ? -p.z : p.z);
}
float4 ShadowVisibilityPS(float2 uv:TEXCOORD0):COLOR0 { return ShadowVisibility(uv,false); }
float4 ShadowContactPS(float2 uv:TEXCOORD0):COLOR0 { return ShadowVisibility(uv,true); }
float4 ShadowResolvePS(float2 uv:TEXCOORD0):COLOR0 {
    float4 base=tex2Dlod(Source,float4(uv,0,0));
    float3 p=PointAt(uv);
    float distance=length(p);
    if(distance>=max(Coverage.w,Vertical.w) || p.z<=0)return base;
    float2 rot=float2(1,0);
    float radius=clamp(Coverage.z*Camera.y/(2*Texels.w*p.z),1.6,14);
    // Neighboring blades at different depths share the same tree shadow.
    // Avoid dropping it when a blade falls between half-resolution samples.
    float grass=GrassSettings.w>.5 ? tex2Dlod(GrassCoverage,float4(uv,0,0)).r : 0;
    float rejection=lerp(1,.18,smoothstep(.05,.70,grass));
    // On a receding plane one row can span several world units. In economy
    // mode a fixed depth tolerance rejects every other row, including its
    // nearest mask sample. Measure one screen step on the continuous side
    // of each axis so a foreground silhouette cannot open the depth gate.
    [branch]if(Texels.w>1.1*Texels.y) {
        float2 x=float2(Texels.x,0),y=float2(0,Texels.y);
        float dx=min(abs(DepthAt(uv+x)-p.z),abs(DepthAt(uv-x)-p.z));
        float dy=min(abs(DepthAt(uv+y)-p.z),abs(DepthAt(uv-y)-p.z));
        float stepZ=min(dx+dy,.12*p.z);
        rejection=min(rejection,1/(1+6*stepZ));
    }
    float3 sum=0,weight=0;
    // Keep the receiver texture sharp. Filter only visibility and diffuse response,
    // with an explicit depth rejection across silhouettes and thin geometry.
    int samples=History.w>.5 ? 6 : 12;
    [loop]for(int i=0;i<samples;i++){
        float f=float(i)/samples;
        float2 delta=Texels.zw*rot*radius*f;
        float4 tap=tex2Dlod(Extra,float4(uv+delta,0,0));
        float3 w=exp2(-abs(p.z-abs(tap.w))*rejection*float3(8,5,5)-float3(10,1.8,1.8)*f*f);
        sum+=w*tap.xyz;weight+=w;
        rot=float2(-.73736888*rot.x-.67549029*rot.y,.67549029*rot.x-.73736888*rot.y);
    }
    float3 light=sum/max(weight,.0001);
    float shade=light.x*Control.x;
    float dusk=Control.w;
    float3 key=lerp(float3(.63,.53,.34),float3(.95,.50,.105),dusk);
    float3 sky=lerp(float3(.51,.60,.77),float3(.60,.54,.72),dusk)+.045*light.z;
    float3 bounce=float3(.133,.093,.032)*(1-light.z);
    float facing=.34+.66*light.y;
    float3 sun=sky+bounce+key*facing;
    float3 moon=float3(.91,.97,1.16)+.68*float3(.77,.98,1.24)*facing;
    float3 lit=lerp(1,lerp(sun,moon,Lights.x),Control.z);
    float3 loss=lerp(float3(.56,.51,.38),float3(.49,.43,.32),Lights.x);
    float shadowFade=1-smoothstep(.66*Coverage.w,Coverage.w,distance);
    float lightFade=1-smoothstep(.66,1,distance/max(1,Vertical.w));
    float3 gain=lerp(1,lit,lightFade)*(1-loss*shade*shadowFade);
    float confidence=saturate(weight.x*3);
    float3 shaded=base.rgb*lerp(1,gain,confidence);
    [branch]if(MistControl.x>.5) {
        // Mist writes no depth. Keep the receiver's shadow on the ground,
        // but return lost light in proportion to visible ribbon opacity.
        float a=tex2Dlod(MistCoverage,float4(uv,0,0)).a;
        float shadow=saturate(shade*shadowFade)*confidence;
        float core=saturate(2.4*a);
        shaded+=shadow*core*max(0,base.rgb-shaded);
        // A brighter center fades smoothly to the native colored fringe.
        shaded+=shadow*core*core*.21*sqrt(base.rgb)*(1-saturate(shaded));
    }
    return float4(shaded,base.a);
}
