sampler2D OriginalWater : register(s0);
samplerCUBE SkyEnvironment : register(s2);
sampler2D IceArt : register(s4);
float4 EyeTime : register(c0);
float4 Surface : register(c1); // sky, reserved, reserved, native vertex lighting
float4 LightDir : register(c3);
float4 LightColor : register(c4);
float4 FogColor : register(c5);
float4 Fog : register(c6);
float4 FogExtra : register(c7);
float4 BodyAmbient : register(c18);
float4 BodyDiffuse : register(c19);

float4 IcePS(float2 uv:TEXCOORD0,float3 relative:TEXCOORD1,float3 normal:TEXCOORD2,
             float fogDepth:TEXCOORD3,float4 color:COLOR0):COLOR0 {
    float2 p=(relative+EyeTime.xyz).xz;
    // Authored crystals and snow retain their painted color; no tint-only recoloring.
    // Mirrored addressing avoids hard edges in the imported artwork.
    float2 q=p*.036;
    float3 art=tex2D(IceArt,q).rgb;
    float3 second=tex2D(IceArt,float2(q.x*.8-q.y*.6,q.x*.6+q.y*.8)*.71+.39).rgb;
    float3 body=lerp(art,second,.18);
    float scuff=smoothstep(.73,.92,dot(body,float3(.22,.62,.16)));
    float height=dot(art,float3(.22,.62,.16));
    float hx=dot(tex2D(IceArt,q+float2(.001953,0)).rgb,float3(.22,.62,.16));
    float hz=dot(tex2D(IceArt,q+float2(0,.001953)).rgb,float3(.22,.62,.16));
    float3 n=normalize(float3((height-hx)*.35,1,(height-hz)*.35));
    float3 light=normalize(LightDir.xyz+float3(0,.00001,0));
    float3 illumination=saturate(BodyAmbient.rgb+BodyDiffuse.rgb*saturate(dot(n,light)));
    float vertexPresent=step(.001,dot(color.rgb,1));
    float3 vertex=lerp(float3(1,1,1),color.rgb,vertexPresent);
    body*=illumination*lerp(vertex,lerp(float3(.8,.82,.85),1,vertex),Surface.w);
    float3 view=normalize(-relative);
    float fresnel=.035+.42*pow(1-saturate(abs(dot(n,view))),5);
    float3 reflected=reflect(-view,n);
    float3 sky=lerp(FogColor.rgb,float3(.4,.58,.72),saturate(reflected.y))*saturate(BodyAmbient.rgb+BodyDiffuse.rgb);
    if(Surface.x>.5)sky=texCUBE(SkyEnvironment,reflected).rgb;
    body=lerp(body,sky,fresnel*(1-scuff*.65));
    float sparkle=pow(saturate(dot(n,normalize(light+view))),42)*LightDir.w*(1-scuff)*.09;
    body+=LightColor.rgb*sparkle;
    if(Fog.x>.5){
        float visibility=Fog.y>2.5?saturate((Fog.w-fogDepth)/max(.0001,Fog.w-Fog.z)):
            Fog.y>1.5?exp(-pow(FogExtra.x*fogDepth,2)):exp(-FogExtra.x*fogDepth);
        body=lerp(FogColor.rgb,body,visibility);
    }
    return float4(body,tex2D(OriginalWater,uv).a*.985);
}
