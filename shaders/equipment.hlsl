// Separate samplers retain the original DDS data, UVs, wrap and all mip levels.
// The third UV component is constant on each input triangle.
sampler2D item0 : register(s0);
sampler2D item1 : register(s1);
sampler2D item2 : register(s2);
float4 sampleItem(float3 uv) {
    float2 dx=ddx(uv.xy),dy=ddy(uv.xy);
    [branch] if(uv.z<.5) return tex2Dgrad(item0,uv.xy,dx,dy);
    [branch] if(uv.z<1.5) return tex2Dgrad(item1,uv.xy,dx,dy);
    return tex2Dgrad(item2,uv.xy,dx,dy);
}
// PS 2.0 keeps D3D9 vertex fog after the pixel shader. Use regular implicit
// sampling for all lanes and select the texel before the material operation.
float4 sampleFogItem(float3 uv) {
    float4 a=tex2D(item0,uv.xy), b=tex2D(item1,uv.xy), c=tex2D(item2,uv.xy);
    return uv.z<.5?a:(uv.z<1.5?b:c);
}

sampler2D item3 : register(s3);
sampler2D item4 : register(s4);
sampler2D item5 : register(s5);
float4 sampleWide(float3 uv) {
    float2 dx=ddx(uv.xy),dy=ddy(uv.xy);
    [branch] if(uv.z<.5) return tex2Dgrad(item0,uv.xy,dx,dy);
    [branch] if(uv.z<1.5) return tex2Dgrad(item1,uv.xy,dx,dy);
    [branch] if(uv.z<2.5) return tex2Dgrad(item2,uv.xy,dx,dy);
    [branch] if(uv.z<3.5) return tex2Dgrad(item3,uv.xy,dx,dy);
    [branch] if(uv.z<4.5) return tex2Dgrad(item4,uv.xy,dx,dy);
    return tex2Dgrad(item5,uv.xy,dx,dy);
}
float4 sampleFogWide(float3 uv) {
    float4 a=tex2D(item0,uv.xy), b=tex2D(item1,uv.xy), c=tex2D(item2,uv.xy);
    float4 d=tex2D(item3,uv.xy), e=tex2D(item4,uv.xy), f=tex2D(item5,uv.xy);
    return uv.z<2.5?(uv.z<.5?a:(uv.z<1.5?b:c)):(uv.z<3.5?d:(uv.z<4.5?e:f));
}

// Match the fixed-function color and alpha equations independently.
#define MAT(name, sampleFn, rgbValue, alphaValue) \
float4 name(float3 uv:TEXCOORD0,float4 diffuse:COLOR0):COLOR0 { \
    float4 t=sampleFn(uv); \
    return float4(rgbValue,alphaValue); \
}
float4 tint : register(c0);
#define MATERIALS(prefix, fn) \
MAT(prefix##Modulate,fn,t.rgb*diffuse.rgb,t.a*diffuse.a) \
MAT(prefix##TextureAlpha,fn,t.rgb*diffuse.rgb,t.a) \
MAT(prefix##Double,fn,saturate(2*t.rgb*diffuse.rgb),t.a*diffuse.a) \
MAT(prefix##DoubleAlpha,fn,saturate(2*t.rgb*diffuse.rgb),t.a) \
MAT(prefix##Texture,fn,t.rgb,t.a*diffuse.a) \
MAT(prefix##TextureOnly,fn,t.rgb,t.a) \
MAT(prefix##Quad,fn,saturate(4*t.rgb*diffuse.rgb),t.a*diffuse.a) \
MAT(prefix##QuadAlpha,fn,saturate(4*t.rgb*diffuse.rgb),t.a) \
MAT(prefix##Add,fn,saturate(t.rgb+diffuse.rgb),t.a*diffuse.a) \
MAT(prefix##AddAlpha,fn,saturate(t.rgb+diffuse.rgb),t.a) \
MAT(prefix##Factor,fn,tint.rgb,t.a*diffuse.a) \
MAT(prefix##FactorAlpha,fn,tint.rgb,t.a) \
MAT(prefix##Diffuse,fn,diffuse.rgb,t.a*diffuse.a) \
MAT(prefix##DiffuseAlpha,fn,diffuse.rgb,t.a)
MATERIALS(Equipment,sampleItem)
MATERIALS(EquipmentFog,sampleFogItem)
MATERIALS(EquipmentWide,sampleWide)
MATERIALS(EquipmentFogWide,sampleFogWide)
