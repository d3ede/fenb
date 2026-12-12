// Bounded world-space walking path. MAX blending joins capsules without
// deepening overlaps or making the result depend on movement direction.
sampler2D Ground:register(s0);
float4 Ends:register(c0); // world xz endpoints
float4 Marks:register(c1); // endpoint heights, endpoint remaining strengths
float4 Field:register(c2); // center xz, radius, inverse contact radius squared
float4 SnowPressurePS(float2 world:TEXCOORD0):COLOR0 {
    float2 span=Ends.zw-Ends.xy;
    float t=saturate(dot(world-Ends.xy,span)/max(dot(span,span),.000001));
    float2 delta=world-lerp(Ends.xy,Ends.zw,t);
    float reach=saturate(1-dot(delta,delta)*Field.w);
    float2 uv=.5+(world-Field.xy)*float2(1,-1)/(2*Field.z);
    float ground=tex2D(Ground,uv).r;
    float contact=step(abs(lerp(Marks.x,Marks.y,t)-ground),.65);
    float value=reach*reach*lerp(Marks.z,Marks.w,t)*contact;
    return float4(value,0,0,1);
}
