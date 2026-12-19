#include "effects.hpp"
#include <generated/shaders.hpp>
#include <generated/ice_texture.hpp>
#include "understory.hpp"

bool Effects::makeTexture(UINT w, UINT h, IDirect3DTexture9 **t, IDirect3DSurface9 **s) {
    if (FAILED(device_->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, t,
                                      nullptr)))
        return false;
    if (FAILED((*t)->GetSurfaceLevel(0, s))) {
        Drop(*t);
        return false;
    }
    return true;
}
bool Effects::shaders() {
    if (shaderFailure_)
        return false;
    if (bright_ && blur_ && composite_)
        return true;
    if (FAILED(device_->CreatePixelShader(ShaderBright, &bright_)) ||
        FAILED(device_->CreatePixelShader(ShaderBlur, &blur_)) ||
        FAILED(device_->CreatePixelShader(ShaderComposite, &composite_))) {
        Drop(bright_);
        Drop(blur_);
        Drop(composite_);
        shaderFailure_ = true;
        Log("Effects disabled: Shader Model 3.0 shaders unavailable.");
        return false;
    }
    return true;
}
void Effects::invalidate() {
    releaseTargets();
    scene_.invalidate();
}
void Effects::idle(const Settings &s) {
    if (!s.enabled || (!s.sky && !s.terrainClouds && s.nightFoliage <= 0)) {
        invalidate();
        return;
    }
    releaseTargets();
    scene_.releasePost();
}
void Effects::releaseTargets() {
    Drop(frameSurface_);
    Drop(frame_);
    for (int i = 0; i < 2; ++i) {
        Drop(bloomSurface_[i]);
        Drop(bloom_[i]);
    }
    Drop(bright_);
    Drop(blur_);
    Drop(composite_);
    particleResolve_.out();
    resolvedSurface_.out();
    resolved_.out();
    width_ = height_ = bw_ = bh_ = 0;
    bytes_ = 0;
    frost_.out();frostBytes_=0;frostAttempted_=false;
    scale_ = 0;
    shaderFailure_ = false;
}
bool Effects::prepare(IDirect3DSurface9 *backbuffer, const Settings &settings) {
    if (!settings.enabled || !settings.postEnabled()) {
        idle(settings);
        return false;
    }
    D3DSURFACE_DESC desc{};
    if (FAILED(backbuffer->GetDesc(&desc)))
        return false;
    int scale = settings.bloom ? settings.bloomScale : 0;
    if (width_ != desc.Width || height_ != desc.Height || scale_ != scale) {
        releaseTargets();
        width_ = desc.Width;
        height_ = desc.Height;
        scale_ = scale;
        if (!makeTexture(width_, height_, &frame_, &frameSurface_)) {
            invalidate();
            return false;
        }
        bytes_ = size_t(width_) * height_ * 4;
        if (scale) {
            bw_ = std::max(1u, width_ / scale);
            bh_ = std::max(1u, height_ / scale);
            for (int i = 0; i < 2; ++i)
                if (!makeTexture(bw_, bh_, &bloom_[i], &bloomSurface_[i])) {
                    invalidate();
                    return false;
                }
            bytes_ += size_t(bw_) * bh_ * 8;
        }
    }
    if (!shaders())
        return false;
    if(!settings.frostVignette){frost_.out();frostBytes_=0;frostAttempted_=false;}
    else if(!frostAttempted_){
        frostAttempted_=true;
        if(understory::UploadTexture(device_,IceTextureData,frost_))frostBytes_=sizeof(IceTextureData)-128;
    }
    // Driver color/depth resolves can use internal draws too. Isolate them from
    // the host's occlusion sample mask and clipping before taking snapshots.
    device_->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    device_->SetRenderState(D3DRS_MULTISAMPLEMASK, 0xffffffff);
    device_->SetRenderState(D3DRS_WRAP0, 0);
    // Color-only resolve. BeginScene restrictions apply to depth/stencil copies,
    // which FENB does not perform. This also supports the pre-HUD scene boundary.
    if (FAILED(device_->StretchRect(backbuffer, nullptr, frameSurface_, nullptr, D3DTEXF_NONE)))
        return false;
    scene_.prepare(width_, height_, settings);
    return true;
}
void Effects::pass(IDirect3DSurface9 *target, UINT w, UINT h, IDirect3DPixelShader9 *shader,
                   IDirect3DTexture9 *input, IDirect3DTexture9 *second) {
    // Unbind samplers BEFORE a texture becomes a render target (ping-pong hazard).
    device_->SetTexture(0, nullptr);
    device_->SetTexture(1, nullptr);
    device_->SetTexture(3, nullptr);
    device_->SetRenderTarget(0, target);
    D3DVIEWPORT9 vp{0, 0, w, h, 0, 1};
    device_->SetViewport(&vp);
    device_->SetPixelShader(shader);
    device_->SetTexture(0, input);
    device_->SetTexture(1, second);
    if (shader == composite_)
        device_->SetTexture(3, scene_.balanceHistory());
    device_->SetTexture(4,shader==composite_?frost_.p:nullptr);
    struct Vertex {
        float x, y, z, rhw, u, v;
    };
    // D3D9 pixel centers require the half-pixel correction.
    Vertex v[] = {{-.5f, -.5f, 0, 1, 0, 0},
                  {float(w) - .5f, -.5f, 0, 1, 1, 0},
                  {-.5f, float(h) - .5f, 0, 1, 0, 1},
                  {float(w) - .5f, float(h) - .5f, 0, 1, 1, 1}};
    device_->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(Vertex));
}
void Effects::draw(IDirect3DSurface9 *backbuffer, const Settings &s, IDirect3DTexture9 *grassMask,
                   ParticleMasks masks) {
    device_->SetVertexShader(nullptr);
    device_->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    device_->SetRenderState(D3DRS_ZENABLE, FALSE);
    device_->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device_->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device_->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device_->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    device_->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device_->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device_->SetRenderState(D3DRS_LIGHTING, FALSE);
    device_->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device_->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device_->SetRenderState(D3DRS_CLIPPING, FALSE);
    device_->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    device_->SetRenderState(D3DRS_MULTISAMPLEMASK, 0xffffffff);
    device_->SetRenderState(D3DRS_WRAP0, 0);
    device_->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    device_->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
    device_->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    for (DWORD i = 0; i < 10; ++i) {
        device_->SetSamplerState(i, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        device_->SetSamplerState(i, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        device_->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        device_->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        device_->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        device_->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    device_->SetSamplerState(4,D3DSAMP_ADDRESSU,D3DTADDRESS_MIRROR);
    device_->SetSamplerState(4,D3DSAMP_ADDRESSV,D3DTADDRESS_MIRROR);
    device_->SetSamplerState(4,D3DSAMP_MIPFILTER,D3DTEXF_LINEAR);
    device_->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    device_->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    // Keep linear filtering on the coverage mask for subpixel grass edges.
    device_->SetTexture(8,grassMask);
    auto *processed = scene_.process(frame_, s, grassMask!=nullptr, masks.mist);
    device_->SetTexture(8,nullptr);
    auto *exposure = scene_.exposure(processed, s);
    device_->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    device_->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    device_->SetTexture(2, exposure);
    device_->SetSamplerState(2, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    device_->SetSamplerState(2, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    device_->SetSamplerState(3, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    device_->SetSamplerState(3, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    device_->SetTexture(3, nullptr);
    float c[5][4] = {{s.bloomStrength, std::pow(s.threshold, 2.2f), s.knee, s.radius},
                     {s.exposure, s.contrast, s.saturation, s.gamma},
                     {s.temperature, s.tint, s.shadows, s.highlights},
                     {s.bloom ? 1.f : 0.f, s.color ? 1.f : 0.f,
                      s.sharpening ? s.sharpeningStrength : 0.f, s.textureContrast},
                     {0, 0, 0, 0}};
    device_->SetPixelShaderConstantF(0, &c[0][0], 5);
    float automatic[] = {exposure && s.adaptation ? 1.f : 0.f,
                         s.lightingBalance && scene_.balanceHistory() ? 1.f : 0.f, s.lightingBalanceStrength,
                         0};
    device_->SetPixelShaderConstantF(5, automatic, 1);
    const float frost[]={s.frostVignette&&frost_.p?1.f:0.f,float(width_)/std::max(1u,height_),float(width_),float(height_)};
    device_->SetPixelShaderConstantF(6,frost,1);
    if (s.bloom) {
        float step[4] = {1.f / width_, 1.f / height_, 0, 0};
        device_->SetPixelShaderConstantF(4, step, 1);
        pass(bloomSurface_[0], bw_, bh_, bright_, processed);
        step[0] = 1.f / bw_;
        step[1] = 0;
        device_->SetPixelShaderConstantF(4, step, 1);
        pass(bloomSurface_[1], bw_, bh_, blur_, bloom_[0]);
        step[0] = 0;
        step[1] = 1.f / bh_;
        device_->SetPixelShaderConstantF(4, step, 1);
        pass(bloomSurface_[0], bw_, bh_, blur_, bloom_[1]);
    }
    // Blur overwrites c4 with bloom-sized offsets. Sharpening always uses scene pixels.
    float sceneStep[4] = {1.f / width_, 1.f / height_, 0, 0};
    device_->SetPixelShaderConstantF(4, sceneStep, 1);
    // Leave the backbuffer untouched until the last pass. Only allocate
    // another full-size target for frames that actually have particles.
    const bool protect=masks.skills &&
        (particleResolve_.p || SUCCEEDED(device_->CreatePixelShader(ShaderParticleResolve,particleResolve_.out()))) &&
        (resolvedSurface_.p || makeTexture(width_,height_,resolved_.out(),resolvedSurface_.out()));
    auto *finalSurface=protect ? resolvedSurface_.p : backbuffer;
    auto *finalImage=resolved_.p;
    bool refreshOriginal=(s.dof && s.dofRadius>0) || (s.weatherEnabled() && processed==frame_);
    if ((s.fxaa || s.smaa) && scene_.postSurface()) {
        auto *graded = processed == frame_ ? scene_.postTexture() : frame_;
        auto *gradedSurface = processed == frame_ ? scene_.postSurface() : frameSurface_;
        pass(gradedSurface, width_, height_, composite_, processed, bloom_[0]);
        refreshOriginal |= graded==frame_;
        if (!scene_.antialias(graded, finalSurface, s) && protect) {
            device_->StretchRect(gradedSurface,nullptr,backbuffer,nullptr,D3DTEXF_NONE);
            finalImage=nullptr;
        }
    } else
        pass(finalSurface, width_, height_, composite_, processed, bloom_[0]);
    if (protect && finalImage) {
        // DoF and the AA input can borrow frame_. Recover the original only
        // after their final read, including the MSAA color resolve.
        for (DWORD i=0;i<3;++i) device_->SetTexture(i,nullptr);
        if (!refreshOriginal || SUCCEEDED(device_->StretchRect(backbuffer,nullptr,frameSurface_,nullptr,D3DTEXF_NONE))) {
            device_->SetTexture(2,frame_);
            pass(backbuffer,width_,height_,particleResolve_,finalImage,masks.skills);
        } else {
            device_->StretchRect(finalSurface,nullptr,backbuffer,nullptr,D3DTEXF_NONE);
        }
    }
    for (DWORD i = 0; i < 8; ++i)
        device_->SetTexture(i, nullptr);
}
