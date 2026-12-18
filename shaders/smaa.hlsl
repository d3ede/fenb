// SMAA 1x. See vendor/smaa/LICENSE.txt and UPSTREAM.md.
float4 Metrics : register(c0);
#define SMAA_RT_METRICS Metrics
#define SMAA_HLSL_3
// Use Ultra edge sensitivity for low-contrast contours under colored
// lighting. Keep the default High search distances and corner rounding.
#define SMAA_THRESHOLD 0.05
#include "../vendor/smaa/SMAA.hlsl"
sampler2D Image : register(s0);
sampler2D Second : register(s1);
sampler2D Search : register(s2);

float4 SMAAEdges(float2 uv : TEXCOORD0) : COLOR0 {
    float4 offset[3];
    SMAAEdgeDetectionVS(uv, offset);
    return float4(SMAAColorEdgeDetectionPS(uv, offset, Image), 0, 0);
}
float4 SMAAWeights(float2 uv : TEXCOORD0) : COLOR0 {
    float2 pixel;
    float4 offset[3];
    SMAABlendingWeightCalculationVS(uv, pixel, offset);
    return SMAABlendingWeightCalculationPS(uv, pixel, offset, Image, Second, Search, 0);
}
float4 SMAABlend(float2 uv : TEXCOORD0) : COLOR0 {
    float4 offset;
    SMAANeighborhoodBlendingVS(uv, offset);
    float4 color = SMAANeighborhoodBlendingPS(uv, offset, Image, Second);
    color.a = tex2D(Image, uv).a;
    return color;
}
