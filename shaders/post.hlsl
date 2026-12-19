sampler2D Scene : register(s0);
sampler2D Glow : register(s1);
sampler2D Exposure : register(s2);
sampler2D MeanLuminance : register(s3);
float4 Bloom : register(c0); // strength, threshold (linear), knee, radius
float4 Grade : register(c1); // exposure, contrast, saturation, gamma
float4 Balance : register(c2); // temperature, tint, shadows, highlights
float4 Options : register(c3); // bloom enabled, color enabled, detail strength, texture contrast
float4 Step : register(c4);
float4 Automatic : register(c5);
sampler2D FrostArt : register(s4);
float4 Frost : register(c6); // enabled, aspect, width, height

// Scene is the graded/antialiased world, Glow is particle-only RGB and
// Exposure is the unfiltered scene including the same visible particles.
float ParticlePeak(float3 c) { return max(max(c.r,c.g),c.b); }
float4 ParticleResolve(float2 uv:TEXCOORD0):COLOR0 {
    float4 base=tex2D(Scene,uv);
    float3 light=tex2D(Glow,uv).rgb;
    float3 original=tex2D(Exposure,uv).rgb;
    // Follow the current world color even when later opaque draws hid a particle.
    float3 visible=min(light,original);
    float strength=ParticlePeak(visible);
    float3 background=original-visible;
    float delta=ParticlePeak(abs(original-base.rgb));
    // Recover faint colored edges when grading or DoF suppressed their
    // strongest channel. A dark scene with intact detail needs no boost.
    float lost=ParticlePeak(max(0,original-base.rgb)*visible)/max(strength,.001);
    float recovery=smoothstep(.025,.20,lost);
    float weight=smoothstep(.001,lerp(.12,.075,recovery),strength)*(.90+.08*smoothstep(.02,.16,delta));
    float edge=max(ParticlePeak(abs(ddx(light))),ParticlePeak(abs(ddy(light))));
    weight=lerp(weight,.96,smoothstep(.015,.14,edge)*smoothstep(.004,.07,strength));
    // On bright backgrounds, additive blending can push a colored stroke
    // to white. Reduce only the competing background channels. Limit the
    // change by visible energy so the fading fringe cannot form a dark rim.
    float wash=smoothstep(.18,.68,ParticlePeak(background))*smoothstep(.06,.46,strength);
    float3 hue=visible/max(strength,.001);
    float3 color=original-min(.60*strength,.55*wash*background*(1-hue));
    float3 over=max(0,color-.88);
    float3 soft=min(.88,color)+.12*over/(.12+over);
    color=lerp(color,soft,max(.18*smoothstep(.6,1.1,strength),wash*.75));
    return float4(lerp(base.rgb,color,weight),base.a);
}

// Recover one bit per read-only Z comparison. The color target retains the
// previous prefix when the comparison fails. Prefixes use exact binary fractions.
float4 DepthControl : register(c7); // next bit, 2^-precision, sample count
float4 DepthStep(float2 uv : TEXCOORD0, out float z : DEPTH) : COLOR0 {
    float prefix = tex2D(Scene, uv).r + DepthControl.x;
    z = prefix + prefix * DepthControl.y;
    return prefix * DepthControl.z;
}

float4 DepthSample(float2 uv : TEXCOORD0) : COLOR0 {
    float prefix = tex2D(Scene, uv).r;
    return (prefix + prefix * DepthControl.y) * DepthControl.z;
}

// Some D3D9On12 devices support MSAA on G16R16F but not R32F. Each
// half-float represents every signed integer from -2048 to 2047 exactly.
float UnpackPrefix(float2 uv) {
    float2 parts = frac(tex2D(Scene, uv).rg / 4096.0);
    return parts.x + parts.y / 4096.0;
}

float4 DepthPackedStep(float2 uv : TEXCOORD0, out float z : DEPTH) : COLOR0 {
    float prefix = UnpackPrefix(uv) + DepthControl.x;
    z = prefix + prefix * DepthControl.y;
    float2 parts = float2(floor(prefix * 4096.0), frac(prefix * 4096.0) * 4096.0);
    parts -= step(2048.0, parts) * 4096.0;
    return float4(parts * DepthControl.z, 0, 0);
}

float4 DepthUnpack(float2 uv : TEXCOORD0) : COLOR0 {
    float prefix = UnpackPrefix(uv);
    return prefix + prefix * DepthControl.y;
}

float4 Bright(float2 uv : TEXCOORD0) : COLOR0 {
    float3 a = tex2D(Scene, uv + Step.xy * float2(-.5,-.5)).rgb;
    float3 b = tex2D(Scene, uv + Step.xy * float2( .5,-.5)).rgb;
    float3 c = tex2D(Scene, uv + Step.xy * float2(-.5, .5)).rgb;
    float3 d = tex2D(Scene, uv + Step.xy * float2( .5, .5)).rgb;
    float3 rgb = pow(max((a+b+c+d)*.25, 0), 2.2);
    float luma = max(rgb.r, max(rgb.g, rgb.b));
    float soft = clamp(luma - Bloom.y + Bloom.z, 0, 2 * Bloom.z);
    soft = soft * soft / (4 * Bloom.z + 0.00001);
    float weight = max(luma - Bloom.y, soft) / max(luma, .00001);
    return float4(rgb * weight, 1);
}
float4 Blur(float2 uv : TEXCOORD0) : COLOR0 {
    float2 offset = Step.xy * Bloom.w;
    float3 c = tex2D(Scene, uv).rgb * .2270270270;
    c += tex2D(Scene, uv + offset * 1.3846153846).rgb * .3162162162;
    c += tex2D(Scene, uv - offset * 1.3846153846).rgb * .3162162162;
    c += tex2D(Scene, uv + offset * 3.2307692308).rgb * .0702702703;
    c += tex2D(Scene, uv - offset * 3.2307692308).rgb * .0702702703;
    return float4(c, 1);
}
float4 Composite(float2 uv : TEXCOORD0) : COLOR0 {
    float4 source = tex2D(Scene, uv);
    // Two-scale detail enhancement in the existing pass. Fine edges and broader
    // texture shading are separate bands; no synthetic grain or retained history.
    [branch] if (Options.z > 0) {
        const float3 lumaWeights = float3(.2126,.7152,.0722);
        float center = dot(source.rgb, lumaWeights);
        // Explicit LOD is required for texture reads inside an SM3 dynamic branch.
        float north = dot(tex2Dlod(Scene, float4(uv - float2(0, Step.y), 0, 0)).rgb, lumaWeights);
        float south = dot(tex2Dlod(Scene, float4(uv + float2(0, Step.y), 0, 0)).rgb, lumaWeights);
        float west = dot(tex2Dlod(Scene, float4(uv - float2(Step.x, 0), 0, 0)).rgb, lumaWeights);
        float east = dot(tex2Dlod(Scene, float4(uv + float2(Step.x, 0), 0, 0)).rgb, lumaWeights);
        float low = min(center, min(min(north, south), min(west, east)));
        float high = max(center, max(max(north, south), max(west, east)));
        float span = high - low;
        float nearMean = (north + south + west + east) * .25;
        float edgeGuard = 1 - smoothstep(.12, .30, span);
        float fine = (center - nearMean) * 1.25 * smoothstep(.003, .015, span);
        float textureBand = 0;
        [branch] if (Options.w > 0) {
            // Four diagonal samples cover the scale of painted stone/wood detail.
            // Skipping this band retains the four-read fine-detail mode.
            float2 radius = Step.xy * 3.5;
            float a = dot(tex2Dlod(Scene, float4(uv + radius, 0, 0)).rgb, lumaWeights);
            float b = dot(tex2Dlod(Scene, float4(uv - radius, 0, 0)).rgb, lumaWeights);
            float c = dot(tex2Dlod(Scene, float4(uv + radius * float2(-1,1), 0, 0)).rgb, lumaWeights);
            float d = dot(tex2Dlod(Scene, float4(uv + radius * float2(1,-1), 0, 0)).rgb, lumaWeights);
            low = min(low, min(min(a,b), min(c,d)));
            high = max(high, max(max(a,b), max(c,d)));
            float wideSpan = high - low;
            float structure = smoothstep(.008, .04, wideSpan) * (1 - smoothstep(.30,.65,wideSpan));
            // Reject samples across large brightness discontinuities. A plain
            // wide blur would emboss silhouettes and lay halos over flat surfaces.
            float4 samples = float4(a,b,c,d);
            float4 weights = saturate(1 - abs(samples-center)/.12);
            float wideMean = (center+dot(samples,weights))/(1+dot(weights,1));
            textureBand = (nearMean - wideMean) * 1.4 * Options.w * structure;
        }
        float tones = smoothstep(.015,.08,center) * (1 - smoothstep(.86,.99,center));
        float correction = (fine + textureBand) * Options.z * edgeGuard * tones;
        // Keep painted midtones and soft shading, including with old saved strengths.
        correction = clamp(correction, -.045 * Options.z, .045 * Options.z);
        float margin = (high-low) * .08;
        correction = clamp(correction, low-center-margin, high-center+margin);
        correction = clamp(correction, -min(source.r,min(source.g,source.b)),
                            1-max(source.r,max(source.g,source.b)));
        source.rgb += correction;
    }
    float3 rgb = pow(max(source.rgb, 0), 2.2);
    if (Automatic.y > .5) {
        // Adapt one scalar pivot from world-only log luminance. The same hue-preserving curve
        // acts on every mesh, including skinned characters and unlit props, without screen halos.
        float pivot=clamp(exp2(-tex2D(MeanLuminance,float2(.5,.5)).r),.02,.18);
        float luma=dot(rgb,float3(.2126,.7152,.0722));
        float mapped=pivot*pow(max(.000001,luma)/pivot,1-.55*Automatic.z);
        rgb*=clamp(mapped/max(.000001,luma),.45,3.5);
    }
    // Keep the sharp core of emissive art; bloom belongs around it, not on top of it again.
    float bloomRoom=1-smoothstep(.35,.95,max(source.r,max(source.g,source.b)));
    if (Options.x > .5) rgb += tex2D(Glow, uv).rgb * (Bloom.x*bloomRoom);
    if (Automatic.x > .5) rgb *= exp2(tex2D(Exposure,float2(.5,.5)).r);
    if (Options.y > .5) {
        rgb *= exp2(Grade.x);
        rgb *= float3(1 + Balance.x*.18, 1 + Balance.y*.12, 1 - Balance.x*.18);
        float luma = dot(rgb, float3(.2126,.7152,.0722));
        rgb += Balance.z * pow(saturate(1-luma), 2) * .25;
        rgb += Balance.w * pow(saturate(luma), 2) * .25;
    }
    rgb = pow(saturate(rgb), 1/2.2);
    if (Options.y > .5) {
        rgb = (rgb - .5) * Grade.y + .5;
        float gray = dot(rgb, float3(.2126,.7152,.0722));
        rgb = lerp(gray.xxx, rgb, Grade.z);
        rgb = pow(saturate(rgb), 1/Grade.w);
    }
    [branch] if(Frost.x>.5) {
        float edge=min(min(uv.x,1-uv.x),min(uv.y,1-uv.y));
        float2 p=uv*float2(Frost.y,1)*2.8;
        float lod=max(0,log2(512*2.8/max(1,Frost.w)));
        float3 ice=tex2Dlod(FrostArt,float4(p,0,lod)).rgb;
        float crystal=smoothstep(.56,.88,dot(ice,float3(.22,.62,.16)));
        float rim=1-smoothstep(.005,.085+crystal*.025,edge);
        float corner=pow(abs(uv.x-.5)*abs(uv.y-.5)*4,2);
        // Keep the translucent gaps faint so the blue-white crystals read separately.
        float alpha=rim*(.025+.26*crystal+.025*corner);
        rgb=lerp(rgb,lerp(float3(.42,.70,.94),float3(.80,.93,1),crystal),alpha);
    }
    return float4(saturate(rgb), source.a);
}

