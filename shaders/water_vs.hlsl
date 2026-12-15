row_major float4x4 World : register(c0);
row_major float4x4 View : register(c4);
row_major float4x4 Projection : register(c8);
float4 EyeTime : register(c12);
float4 Waves : register(c13); // amplitude, wavelength, speed, range fog
row_major float4x4 WorldViewProjection : register(c14);
struct Input {float3 pos:POSITION;float3 normal:NORMAL;float4 color:COLOR0;float2 uv:TEXCOORD0;};
struct Output {float4 pos:POSITION;float2 uv:TEXCOORD0;float3 world:TEXCOORD1;float3 normal:TEXCOORD2;float fogDepth:TEXCOORD3;float4 color:COLOR0;float4 raster:TEXCOORD4;};
Output WaterVS(Input v){
    Output o;
    float3 w=mul(float4(v.pos,1),World).xyz;
    float k=6.2831853/Waves.y;
    float t=EyeTime.w*Waves.z;
    float a=dot(w.xz,float2(.8,.6))*k+t;
    float b=dot(w.xz,float2(-.4,.9165))*k*1.57-t*1.24;
    // Preserve Neuz positions exactly: independently lifted river tiles/skirts cannot stay welded.
    // Wave height changes the shading normal, never the shared mesh boundary or optical plane.
    float2 slope=Waves.x*k*(cos(a)*float2(.8,.6)+.628*cos(b)*float2(-.4,.9165));
    o.normal=normalize(float3(-slope.x,1,-slope.y));
    // Interpolate camera-relative positions to keep derivatives stable at Neuz world coordinates.
    o.world=w-EyeTime.xyz;o.uv=v.uv;o.color=v.color;
    float4 view=mul(float4(w,1),View);
    o.fogDepth=lerp(abs(view.z),length(view.xyz),Waves.w);o.pos=mul(float4(v.pos,1),WorldViewProjection);
    // Keep the small clip-space residual through perspective interpolation.
    // Subtracting two nearly unit window depths in the pixel shader loses it.
    o.raster=float4(mul(float4(o.world,0),View).xy,o.pos.w,o.pos.z-o.pos.w);
    return o;
}
