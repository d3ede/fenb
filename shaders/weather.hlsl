// Shared camera, depth reconstruction and scene lighting come from scene.hlsl.
// Seconds wrap at 512. Translation rates and angular frequencies use whole
// cycles in that interval, so freezing the daylight clock never freezes wind.
float4 Weather : register(c84); // seconds, mode (1 rain, 2 snow, 3 sand), intensity, lamp count
float4 WeatherLight : register(c85); // ambient, lamp strength, ripple strength, existing pools
float4 WeatherSun : register(c86); // world-space sun direction and daylight
float4 WeatherLamps[4] : register(c87);
static const float WeatherTau = 6.28318530718;

float WeatherPhase(float cycles) { return frac(Weather.x * (cycles / 512.0)) * WeatherTau; }
float WeatherHeat(float3 v) {
    float heat = 0;
    [unroll] for (int i=0; i<4; ++i) {
        float3 delta = v - WeatherLamps[i].xyz;
        heat += (i < Weather.w) * saturate(1 - dot(delta,delta) / 46);
    }
    return saturate(heat * WeatherLight.y);
}
bool InsideWeather(float2 uv) { return all(uv>=Viewport.xy) && all(uv<Viewport.xy+Viewport.zw); }

struct WeatherVertex {
    float4 position : POSITION;
    float2 corner : TEXCOORD0;
    float4 tint : COLOR0;
    float2 depthBlur : TEXCOORD1;
};

WeatherVertex WeatherVS(float3 seed : POSITION, float2 corner : TEXCOORD0) {
    WeatherVertex o;
    float a=frac(dot(seed,float3(41,17,31))), b=frac(dot(seed,float3(11,53,7)));
    float3 span=float3(32,18,32);
    // Fold in world space, not in screen coordinates. Fade the boundary
    // on all axes before wrapping to the other side of the camera.
    bool snow=Weather.y==2, sand=Weather.y==3;
    float gust=sin(WeatherPhase(53)+seed.z*1.6);
    float spin=WeatherPhase(139+floor(b*137))+seed.x*29;
    float3 rates=sand?float3(137+floor(a*42),0,44):
        snow?float3(9+floor(a*5),-18-floor(b*23),4):float3(22,-211-floor(a*110),9);
    float3 motion=frac(rates*(Weather.x/512))*span;
    float3 wind=float3(.92,0,.39);
    if(snow) motion+=wind*(.77*gust+.22*sin(spin))+float3(0,.075*sin(spin),.17*cos(spin));
    else if(sand) motion.y+=.31*sin(spin)+.25*gust;
    else motion+=wind*(.97*gust);
    float3 offset=(frac(seed+(motion-Eye.xyz)/span+.5)-.5)*span;
    float3 v=mul(offset,(float3x3)View);
    float3 fade=saturate((.5-abs(offset/span))*9);
    float alpha=fade.x*fade.y*fade.z*smoothstep(.72,2.1,v.z);
    float px=max(0,v.z)*Texel.y*2/(Camera.y*Viewport.w);
    float heat=WeatherHeat(v);
    float light=WeatherLight.x;
    float blur=0;
    float3 tint;
    if(snow) {
        blur=1-smoothstep(1.7,4.7,v.z);
        v.xy+=corner*max(1.36*px,(.009+.035*a*a)*(1+blur));
        alpha*=(.45+.53*a)*(.74+.26*abs(sin(spin)))*(1-.65*blur);
        tint=lerp(float3(.82,.91,1)*(.74+.26*light),float3(1,.89,.67),heat);
    } else {
        float3 travel=sand?wind+float3(0,.09*sin(spin),0):float3(.136+.049*gust,-1,.056);
        float2 axis=mul(travel,(float3x3)View).xy;
        float2 side=float2(axis.y,-axis.x)/max(.15,length(axis));
        float halfLength=sand?.028+.048*a:.085+.086*a;
        float halfWidth=sand?.004+.007*b:.002+.003*b;
        v.xy+=corner.y*axis*halfLength+corner.x*side*max(halfWidth,px*1.12);
        if(sand) {
            tint=lerp(float3(.42,.265,.146),float3(1,.862,.59),step(.35,b))*(.44+.56*light);
            alpha*=(.18+.32*a)*(.78+.22*gust);
        } else {
            alpha*=(.14+.32*b)*(1-.51*smoothstep(5,16,v.z));
            tint=lerp(float3(.72,.83,.96)*(.60+.40*light),float3(1,.87,.63),heat);
        }
    }
    float2 ndc=v.xy*Camera.xy;
    // ProjectionOffset includes the off-centre projection and viewport origin.
    ndc+=(ProjectionOffset.xy-Viewport.xy)*float2(2,-2)/Viewport.zw*v.z;
    o.position=float4(ndc,v.z*.5,v.z);
    o.corner=corner;
    o.tint=float4(tint,alpha*min(1,Weather.z*6));
    o.depthBlur=float2(v.z,blur);
    return o;
}

float4 WeatherPS(float2 corner:TEXCOORD0,float4 tint:COLOR0,float2 depthBlur:TEXCOORD1,
                 float2 pixel:VPOS):COLOR0 {
    float2 uv=(pixel+.5)*Texel.xy;
    float a=saturate((Z(uv)-depthBlur.x)*5);
    float r2=dot(corner,corner);
    if(Weather.y==2)
        a*=lerp(1-smoothstep(.035,.87,r2),exp2(-r2*6),depthBlur.y);
    else
        a*=(1-smoothstep(.03,1,abs(corner.x)))*(1-smoothstep(.22,1,abs(corner.y)));
    return float4(tint.rgb,tint.a*a);
}

// A small impact and its expanding wave share one world-space clock.
// Reject walls and silhouette discontinuities before applying any distortion.
float4 WeatherAirPS(float2 uv:TEXCOORD0):COLOR0 {
    float4 src=tex2D(Image,uv);
    float z=Z(uv);
    float3 view=Point(uv,z);
    float3 p=mul((float3x3)View,view);
    float3 dx=ddx(p), dy=ddy(p);
    if(!InsideWeather(uv)) return src;
    float light=WeatherLight.x;
    float mist=(1-exp2(-max(z-4,0)*.014))*(Weather.y==2?.37:.26);
    float3 fog=Weather.y==2?float3(.76,.826,.914):float3(.569,.637,.739);
    float3 color=src.rgb;
    if(Weather.y==1 && z<35) {
        float3 n=cross(dx,dy);
        float flat=smoothstep(.56,.91,abs(n.y)/max(.000001,length(n)))*
                   (1-smoothstep(.12,.42,max(length(dx),length(dy))));
        float2 xz=Eye.xz+p.xz;
        // Rotate the sampling grid and vary impact location and timing on every strike.
        float2 grid=float2(dot(xz,float2(.8,.6)),dot(xz,float2(-.6,.8)))*1.63;
        float2 cell=floor(grid);
        float seed=PuddleHash(cell);
        float tick=Weather.x*(576+floor(seed*420))/512+seed;
        float age=frac(tick);
        float2 offset=cell+fmod(floor(tick),576+floor(seed*420));
        float strike=PuddleHash(offset+23);
        float2 local=frac(grid)-.5-(float2(strike,PuddleHash(offset+7))-.5)*.52;
        float r=length(local);
        float ring=1-smoothstep(.012,.065,abs(r-.22*age));
        float splash=exp2(-r*r*132)*(1-smoothstep(.025,.25,age));
        float wet=flat*(1-smoothstep(18,35,z))*Weather.z;
        float impact=step(frac(strike*43),.64*Weather.z);
        float pulse=ring*(1-age)*WeatherLight.z*impact;
        float2 shift=local/max(.03,r)*Texel.xy*pulse*wet*1.7;
        float2 tap=uv+shift;
        if(InsideWeather(tap) && abs(Z(tap)-z)<.12)
            color=lerp(color,tex2Dlod(Image,float4(tap,0,0)).rgb,wet);
        float heat=WeatherHeat(view);
        float3 flash=lerp(float3(.71,.81,.94)*(.43+.57*light),float3(1,.77,.48),heat);
        color+=flash*wet*(splash*impact*.31+pulse*.15);
        // Keep the existing reflection/puddle solution when it owns the surface.
        float sheen=wet*(1-WeatherLight.w)*(.36+.64*PuddleNoise(xz*.83));
        color=lerp(color,color*.79+flash*(.035+.16*heat),sheen);
        float drift=PuddleNoise(xz*.38-float2(sin(WeatherPhase(19))*2,cos(WeatherPhase(19))));
        mist+=flat*.089*smoothstep(.37,.72,drift);
    }
    return float4(lerp(color,fog*(.33+.67*light),mist*Weather.z),src.a);
}

// Integrate wind-blown density only up to the nearest opaque surface.
// The shared seamless cloud tile is sampled along two skew world planes.
float4 WeatherDustPS(float2 uv:TEXCOORD0):COLOR0 {
    float4 src=tex2D(Image,uv);
    if(!InsideWeather(uv))return src;
    float z=Z(uv);
    float3 ray=mul((float3x3)View,Point(uv,1));
    float3 dir=normalize(ray);
    float limit=min(107,z*length(ray));
    float sun=pow(saturate(dot(dir,WeatherSun.xyz)),12)*WeatherSun.w;
    float attenuation=1;
    float3 fog=0;
    float gust=.5+.5*cos(WeatherPhase(47));
    float time=Weather.x/512;
    float2 wind=float2(time*48,time*17);
    [loop] for(int i=0;i<10;i++) {
        float u=(i+.5)*.1;
        float d=limit*u*u;
        float3 p=Eye.xyz+dir*d;
        float2 st=p.xz*.011-wind;
        float mass=tex2Dlod(Rays,float4(st+float2(.004,.012)*p.y,0,0)).r;
        float detail=tex2Dlod(Rays,float4(st*2+float2(-.008,.037)*p.y,0,0)).r;
        float billow=smoothstep(.32,.68,.65*mass+.35*detail+.11*gust-.06);
        float density=.003+(.012+.031*gust)*billow;
        float falloff=exp2(-max(0,dir.y*d-2)*.103);
        float a=1-exp2(-density*falloff*limit*u*.2*Weather.z*smoothstep(1.6,8,d));
        float3 tint=lerp(float3(.936,.78,.575),float3(.638,.458,.304),billow*.78);
        fog+=attenuation*a*(tint+float3(.159,.153,.127)*sun);
        attenuation*=1-a;
    }
    // Perspective-correct streaks follow the visible terrain instead of
    // running over upright objects, walls, or the sky.
    float3 hit=ray*min(z,150);
    float3 n=cross(ddx(hit),ddy(hit));
    float horizontal=smoothstep(.49,.91,abs(n.y)/max(length(n),.00001));
    float2 xz=hit.xz+Eye.xz;
    float2 flow=float2(dot(xz,float2(.92,.39)),dot(xz,float2(-.39,.92)));
    float r=tex2Dlod(Rays,float4(flow*float2(.016,.14)-float2(time*79,0),0,0)).r;
    float slip=horizontal*smoothstep(.363,.723,r)*(.18+.34*gust)*Weather.z*
               smoothstep(1,5,z)*(1-smoothstep(22,54,z));
    float daylight=.27+.73*WeatherLight.x;
    float3 color=lerp(src.rgb,float3(.929,.766,.537)*daylight,slip)*attenuation+fog*daylight;
    return float4(color,src.a);
}
