#pragma once
#include "state_guard.hpp"
#include <generated/shaders.hpp>

namespace depth_detail {
inline constexpr auto intz = D3DFORMAT(MAKEFOURCC('I', 'N', 'T', 'Z'));
inline constexpr auto resz = D3DFORMAT(MAKEFOURCC('R', 'E', 'S', 'Z'));

inline bool setup(IDirect3DDevice9 *d) {
    return SUCCEEDED(d->SetVertexShader(nullptr)) && SUCCEEDED(d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1)) &&
           SUCCEEDED(d->SetStreamSourceFreq(0, 1)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_STENCILENABLE, FALSE)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_CLIPPLANEENABLE, 0)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_FOGENABLE, FALSE)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_DEPTHBIAS, 0)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, 0)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, TRUE)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_MULTISAMPLEMASK, 0xffffffff)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_WRAP0, 0)) &&
           SUCCEEDED(d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE)) &&
           SUCCEEDED(d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT)) &&
           SUCCEEDED(d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT)) &&
           SUCCEEDED(d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE));
}

struct Vertex {
    float x, y, z, w, u, v;
};
inline bool draw(IDirect3DDevice9 *d, UINT width, UINT height) {
    float x = float(width) - .5f, y = float(height) - .5f;
    const Vertex quad[] = {
        {-.5f, -.5f, 0, 1, 0, 0}, {x, -.5f, 0, 1, 1, 0}, {-.5f, y, 0, 1, 0, 1}, {x, y, 0, 1, 1, 1}};
    return SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex)));
}

// AMD Advanced DX9 Capabilities, "Multisampled Depth Buffer Resolve".
// The point commits sampler 0 without touching any client color, depth or stencil.
inline bool resolve(IDirect3DDevice9 *d, IDirect3DTexture9 *destination, IDirect3DPixelShader9 *shader) {
    const Vertex point{0, 0, 0, 1, 0, 0};
    return SUCCEEDED(d->SetRenderState(D3DRS_ZENABLE, FALSE)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_COLORWRITEENABLE, 0)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_POINTSIZE, 0x3f800000)) &&
           SUCCEEDED(d->SetPixelShader(shader)) && SUCCEEDED(d->SetTexture(0, destination)) &&
           SUCCEEDED(d->DrawPrimitiveUP(D3DPT_POINTLIST, 1, &point, sizeof(point))) &&
           SUCCEEDED(d->SetRenderState(D3DRS_POINTSIZE, 0x7fa05000)) &&
           SUCCEEDED(d->SetRenderState(D3DRS_POINTSIZE, 0x3f800000)) && SUCCEEDED(d->SetTexture(0, nullptr));
}

// Some drivers accept the POINTSIZE token but leave the texture untouched.
// Verify two known values on private surfaces once per format and sample mode.
inline bool verifyResz(IDirect3DDevice9 *d, const D3DSURFACE_DESC &desc, IDirect3DPixelShader9 *shader) {
    StateGuard state(d);
    if (!state.valid())
        return false;
    if (!state.detachExtraTargets() || FAILED(d->SetDepthStencilSurface(nullptr)))
        return false;
    Com<IDirect3DSurface9> color, depth, sample, read;
    Com<IDirect3DTexture9> texture;
    constexpr UINT n = 8;
    constexpr auto fmt = D3DFMT_A8R8G8B8;
    const float pass[] = {0, 0, 1, 0};
    D3DRECT right{4, 0, 8, 8};
    if (FAILED(d->CreateRenderTarget(n, n, fmt, desc.MultiSampleType, desc.MultiSampleQuality, FALSE,
                                     color.out(), nullptr)) ||
        FAILED(d->CreateDepthStencilSurface(n, n, desc.Format, desc.MultiSampleType, desc.MultiSampleQuality,
                                            FALSE, depth.out(), nullptr)) ||
        FAILED(d->CreateTexture(n, n, 1, D3DUSAGE_DEPTHSTENCIL, intz, D3DPOOL_DEFAULT, texture.out(),
                                nullptr)) ||
        FAILED(d->CreateRenderTarget(n, n, fmt, D3DMULTISAMPLE_NONE, 0, FALSE, sample.out(), nullptr)) ||
        FAILED(d->CreateOffscreenPlainSurface(n, n, fmt, D3DPOOL_SYSTEMMEM, read.out(), nullptr)) ||
        FAILED(d->SetRenderTarget(0, color)) || FAILED(d->SetDepthStencilSurface(depth)) ||
        FAILED(d->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, .25f, 0)) ||
        FAILED(d->Clear(1, &right, D3DCLEAR_ZBUFFER, 0, .75f, 0)) ||
        FAILED(d->SetPixelShaderConstantF(7, pass, 1)) || !resolve(d, texture, shader) ||
        FAILED(d->SetDepthStencilSurface(nullptr)) || FAILED(d->SetRenderTarget(0, sample)) ||
        FAILED(d->SetRenderState(D3DRS_COLORWRITEENABLE, 15)) || FAILED(d->SetTexture(0, texture)) ||
        !draw(d, n, n) || FAILED(d->GetRenderTargetData(sample, read)))
        return false;
    D3DLOCKED_RECT lock{};
    if (FAILED(read->LockRect(&lock, nullptr, D3DLOCK_READONLY)))
        return false;
    const auto *pixels = static_cast<const DWORD *>(lock.pBits);
    bool valid = std::abs(int(pixels[1] & 255) - 64) <= 1 && std::abs(int(pixels[6] & 255) - 191) <= 1;
    read->UnlockRect();
    return valid;
}

// Standard D3D9 fallback for drivers without a working INTZ resolve.
// The depth buffer is read-only. Only private color targets are resolved.
class Comparison {
    Com<IDirect3DSurface9> scratch_, output_, packedSurface_;
    Com<IDirect3DTexture9> packed_;
    Com<IDirect3DPixelShader9> step_, unpack_;
    float samples_ = 1;

  public:
    bool create(IDirect3DDevice9 *d, const D3DSURFACE_DESC &s, Com<IDirect3DTexture9> &texture) {
        if (s.MultiSampleType == D3DMULTISAMPLE_NONMASKABLE)
            return false;
        samples_ = float(std::max(1u, UINT(s.MultiSampleType)));
        if (FAILED(d->CreateTexture(s.Width, s.Height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_R32F, D3DPOOL_DEFAULT,
                                    texture.out(), nullptr)) ||
            FAILED(texture->GetSurfaceLevel(0, output_.out())))
            return false;
        if (SUCCEEDED(d->CreateRenderTarget(s.Width, s.Height, D3DFMT_R32F, s.MultiSampleType,
                                            s.MultiSampleQuality, FALSE, scratch_.out(), nullptr)))
            return SUCCEEDED(d->CreatePixelShader(ShaderDepthStep, step_.out()));
        return SUCCEEDED(d->CreateRenderTarget(s.Width, s.Height, D3DFMT_G16R16F, s.MultiSampleType,
                                               s.MultiSampleQuality, FALSE, scratch_.out(), nullptr)) &&
               SUCCEEDED(d->CreateTexture(s.Width, s.Height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_G16R16F,
                                          D3DPOOL_DEFAULT, packed_.out(), nullptr)) &&
               SUCCEEDED(packed_->GetSurfaceLevel(0, packedSurface_.out())) &&
               SUCCEEDED(d->CreatePixelShader(ShaderDepthPackedStep, step_.out())) &&
               SUCCEEDED(d->CreatePixelShader(ShaderDepthUnpack, unpack_.out()));
    }
    size_t scratchBytes(UINT w, UINT h) const {
        return size_t(w) * h * 4 * (UINT(samples_) + unsigned(packed_.p != nullptr));
    }

    bool capture(IDirect3DDevice9 *d, IDirect3DTexture9 *texture, IDirect3DPixelShader9 *sample, UINT width,
                 UINT height, unsigned bits) {
        // Only sample zero receives writes. Undo the MSAA color average in the
        // shader so edge pixels never contain an average of unrelated depths.
        if (FAILED(d->SetRenderTarget(0, scratch_)) ||
            FAILED(d->SetRenderState(D3DRS_COLORWRITEENABLE, 15)) ||
            FAILED(d->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1, 0)) ||
            FAILED(d->SetRenderState(D3DRS_MULTISAMPLEMASK, 1)) ||
            FAILED(d->SetRenderState(D3DRS_ZENABLE, TRUE)) ||
            FAILED(d->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL)) || FAILED(d->SetPixelShader(step_)))
            return false;
        float control[] = {.5f, 1.f / float(1u << bits), samples_, 0};
        auto *prefix = packed_.p ? packed_.p : texture;
        auto *surface = packed_.p ? packedSurface_.p : output_.p;
        for (unsigned i = 0; i <= bits; ++i) {
            if (FAILED(d->SetTexture(0, nullptr)) ||
                FAILED(d->StretchRect(scratch_, nullptr, surface, nullptr, D3DTEXF_NONE)) ||
                FAILED(d->SetTexture(0, prefix)))
                return false;
            if (i == bits && (FAILED(d->SetRenderState(D3DRS_ZENABLE, FALSE)) ||
                              FAILED(d->SetPixelShader(packed_.p ? unpack_.p : sample))))
                return false;
            if (i == bits && packed_.p &&
                (FAILED(d->SetDepthStencilSurface(nullptr)) || FAILED(d->SetRenderTarget(0, output_))))
                return false;
            if (FAILED(d->SetPixelShaderConstantF(7, control, 1)) || !draw(d, width, height))
                return false;
            control[0] *= .5f;
        }
        return SUCCEEDED(d->SetTexture(0, nullptr)) &&
               (packed_.p || SUCCEEDED(d->StretchRect(scratch_, nullptr, output_, nullptr, D3DTEXF_NONE)));
    }
};
} // namespace depth_detail
