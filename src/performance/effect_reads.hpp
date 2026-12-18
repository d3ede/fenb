#pragma once
#include "../common.hpp"

namespace performance {
// A single-threaded hardware device can inspect thousands of draws with the
// same camera and material state. The forwarding layer ends a run on every
// unknown command. Only scalar native state survives. Resources, shader
// constants, vertex data and each object's world matrix are read afresh.
class EffectReads {
    struct Snapshot {
        IDirect3DDevice9 *device;
        DWORD known[8], render[256], format, frequency;
        DWORD stageMask[5], stage[5][32], samplerMask[4], sampler[4][16];
        DWORD lights, lightData, undefinedLights;
        BOOL enabled[8];
        D3DLIGHT9 light[8];
        DWORD flags;
        D3DSURFACE_DESC output;
        D3DMATRIX matrices[8];
        D3DVIEWPORT9 viewport;
        void reset(IDirect3DDevice9 *d) noexcept {
            device = d;
            std::fill_n(known, 8, 0u);
            std::fill_n(stageMask, 5, 0u);
            std::fill_n(samplerMask, 4, 0u);
            flags = lights = lightData = undefinedLights = 0;
        }
    };
    static inline constinit thread_local Snapshot state{};
    static inline constinit thread_local bool reading = false;
    static inline constinit thread_local unsigned depth = 0;
    enum : DWORD {
        Format = 1,
        Frequency = 2,
        NoVS = 4,
        NoPS = 8,
        Viewport = 16,
        World = 32,
        View = 64,
        Projection = 128,
        Target = 8192
    };

  public:
    EffectReads(IDirect3DDevice9 *d, bool enabled) noexcept {
        if (++depth != 1 || !enabled) {
            barrier();
            return;
        }
        if (state.device != d)
            state.reset(d);
        state.flags &= ~World;
        reading = true;
    }
    EffectReads(const EffectReads &) = delete;
    ~EffectReads() {
        reading = false;
        --depth;
    }
    // A temporary FENB override is invisible to subsequent native draws.
    // Read through the real device until the current draw is restored.
    static bool enabled(IDirect3DDevice9 *d) noexcept { return reading && state.device == d; }
    static void invalidate() noexcept { reading = false; }
    static void barrier() noexcept {
        state.device = nullptr;
        reading = false;
    }
    static void renderWrite(D3DRENDERSTATETYPE t) noexcept {
        const auto i = unsigned(t);
        if (reading || i >= 256) return barrier();
        state.known[i / 32] &= ~(1u << (i % 32));
    }
    static void stageWrite(DWORD slot, D3DTEXTURESTAGESTATETYPE t) noexcept {
        const unsigned i = unsigned(t) - 1;
        if (reading || slot >= 5 || i >= 32) return barrier();
        state.stageMask[slot] &= ~(1u << i);
    }
    static void samplerWrite(DWORD slot, D3DSAMPLERSTATETYPE t) noexcept {
        const unsigned i = unsigned(t);
        if (reading || slot >= 4 || i >= 16) return barrier();
        state.samplerMask[slot] &= ~(1u << i);
    }

    class Input {
        IDirect3DDevice9 *d;
        Snapshot *snapshot() const {
            return enabled(d) ? &state : nullptr;
        }

      public:
        explicit Input(IDirect3DDevice9 *dev)
            : d(dev) {}
        HRESULT GetTextureStageState(DWORD slot, D3DTEXTURESTAGESTATETYPE t, DWORD *value) const {
            auto *p = snapshot();
            const auto i = unsigned(t) - 1;
            if (!p || slot >= 5 || i >= 32)
                return d->GetTextureStageState(slot, t, value);
            const DWORD bit = 1u << i;
            if (p->stageMask[slot] & bit) {
                *value = p->stage[slot][i];
                return D3D_OK;
            }
            const auto hr = d->GetTextureStageState(slot, t, value);
            if (hr == D3D_OK) {
                p->stage[slot][i] = *value;
                p->stageMask[slot] |= bit;
            }
            return hr;
        }
        HRESULT GetSamplerState(DWORD slot, D3DSAMPLERSTATETYPE t, DWORD *value) const {
            auto *p = snapshot();
            const auto i = unsigned(t);
            if (!p || slot >= 4 || i >= 16)
                return d->GetSamplerState(slot, t, value);
            const DWORD bit = 1u << i;
            if (p->samplerMask[slot] & bit) {
                *value = p->sampler[slot][i];
                return D3D_OK;
            }
            const auto hr = d->GetSamplerState(slot, t, value);
            if (hr == D3D_OK) {
                p->sampler[slot][i] = *value;
                p->samplerMask[slot] |= bit;
            }
            return hr;
        }
        HRESULT GetLightEnable(DWORD i, BOOL *value) const {
            auto *p = snapshot();
            if (!p || i >= 8) return d->GetLightEnable(i, value);
            // An unallocated fixed-function slot reports INVALIDCALL until
            // SetLight or LightEnable defines it. Both calls end the run.
            // Keep the HRESULT, leave the output alone and retry other errors.
            if (p->undefinedLights & (1u << i)) return D3DERR_INVALIDCALL;
            if (p->lights & (1u << i)) {
                *value = p->enabled[i];
                return D3D_OK;
            }
            const auto hr = d->GetLightEnable(i, value);
            if (hr == D3D_OK) {
                p->enabled[i] = *value;
                p->lights |= 1u << i;
            } else if (hr == D3DERR_INVALIDCALL)
                p->undefinedLights |= 1u << i;
            return hr;
        }
        HRESULT GetLight(DWORD i, D3DLIGHT9 *value) const {
            auto *p = snapshot();
            if (!p || i >= 8) return d->GetLight(i, value);
            if (p->lightData & (1u << i)) {
                *value = p->light[i];
                return D3D_OK;
            }
            const auto hr = d->GetLight(i, value);
            if (hr == D3D_OK) {
                p->light[i] = *value;
                p->lightData |= 1u << i;
            }
            return hr;
        }
        HRESULT GetRenderState(D3DRENDERSTATETYPE t, DWORD *value) const {
            auto *p = snapshot();
            const auto i = unsigned(t);
            if (!p || i >= 256)
                return d->GetRenderState(t, value);
            auto &word = p->known[i / 32];
            const DWORD bit = 1u << (i % 32);
            if (word & bit) {
                *value = p->render[i];
                return D3D_OK;
            }
            const auto hr = d->GetRenderState(t, value);
            if (hr == D3D_OK) {
                p->render[i] = *value;
                word |= bit;
            }
            return hr;
        }
        HRESULT GetTransform(D3DTRANSFORMSTATETYPE t, D3DMATRIX *value) const {
            auto *p = snapshot();
            unsigned i = t == D3DTS_WORLD ? 0 : t == D3DTS_VIEW ? 1 : t == D3DTS_PROJECTION ? 2 :
                         (t >= D3DTS_TEXTURE0 && t <= D3DTS_TEXTURE4 ? 3 + unsigned(t - D3DTS_TEXTURE0) : 8);
            if (!p || i >= 8)
                return d->GetTransform(t, value);
            const DWORD bit = World << i;
            if (p->flags & bit) {
                *value = p->matrices[i];
                return D3D_OK;
            }
            const auto hr = d->GetTransform(t, value);
            if (hr == D3D_OK) {
                p->matrices[i] = *value;
                p->flags |= bit;
            }
            return hr;
        }
        // FENB isolates and restores the original RT during internal passes.
        // SetRenderTarget, Clear, reset, state blocks and every scene change
        // discard the descriptor. No reference is kept alive across draws.
        HRESULT GetOutput(D3DSURFACE_DESC *out) const {
            auto *p = snapshot();
            if (p && (p->flags & Target)) {
                *out = p->output;
                return D3D_OK;
            }
            Com<IDirect3DSurface9> target;
            auto hr = d->GetRenderTarget(0, target.out());
            if (FAILED(hr) || !target.p) return D3DERR_INVALIDCALL;
            hr = target->GetDesc(out);
            if (p && hr == D3D_OK) {
                p->output = *out;
                p->flags |= Target;
            }
            return hr;
        }
        HRESULT GetViewport(D3DVIEWPORT9 *value) const {
            auto *p = snapshot();
            if (p && (p->flags & Viewport)) {
                *value = p->viewport;
                return D3D_OK;
            }
            const auto hr = d->GetViewport(value);
            if (p && hr == D3D_OK) {
                p->viewport = *value;
                p->flags |= Viewport;
            }
            return hr;
        }
        HRESULT GetFVF(DWORD *value) const {
            auto *p = snapshot();
            if (p && (p->flags & Format)) {
                *value = p->format;
                return D3D_OK;
            }
            const auto hr = d->GetFVF(value);
            if (p && hr == D3D_OK) {
                p->format = *value;
                p->flags |= Format;
            }
            return hr;
        }
        HRESULT GetStreamSourceFreq(UINT slot, UINT *value) const {
            auto *p = snapshot();
            if (slot == 0 && p && (p->flags & Frequency)) {
                *value = p->frequency;
                return D3D_OK;
            }
            const auto hr = d->GetStreamSourceFreq(slot, value);
            if (slot == 0 && p && hr == D3D_OK) {
                p->frequency = *value;
                p->flags |= Frequency;
            }
            return hr;
        }
        HRESULT GetPixelShader(IDirect3DPixelShader9 **out) const {
            auto *p = snapshot();
            if (p && (p->flags & NoPS)) {
                *out = nullptr;
                return D3D_OK;
            }
            const auto hr = d->GetPixelShader(out);
            if (p && hr == D3D_OK && !*out)
                p->flags |= NoPS;
            return hr;
        }
        HRESULT GetVertexShader(IDirect3DVertexShader9 **out) const {
            auto *p = snapshot();
            if (p && (p->flags & NoVS)) {
                *out = nullptr;
                return D3D_OK;
            }
            const auto hr = d->GetVertexShader(out);
            if (p && hr == D3D_OK && !*out)
                p->flags |= NoVS;
            return hr;
        }
    };
};
}
