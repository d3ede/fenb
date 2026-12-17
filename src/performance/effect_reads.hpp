#pragma once
#include "../common.hpp"

namespace performance {
// Effects inspect the same original draw for terrain, shading, shadows and
// reflections. Only reuse successful scalar reads within that inspection.
// No COM object or result is kept across native draws or material changes.
class EffectReads {
    static inline constinit thread_local EffectReads *active = nullptr;
    EffectReads *outer;
    IDirect3DDevice9 *device;
    DWORD known[8], render[256], format, frequency;
    enum : DWORD {
        Format = 1,
        Frequency = 2,
        NoVS = 4,
        NoPS = 8,
        Viewport = 16,
        World = 32,
        View = 64,
        Projection = 128
    };
    DWORD flags;
    D3DMATRIX matrices[3];
    D3DVIEWPORT9 viewport;
    void clear() noexcept {
        std::fill_n(known, 8, 0u);
        flags = 0;
    }

  public:
    EffectReads(IDirect3DDevice9 *d, bool enabled) noexcept : outer(active), device(d) {
        if (enabled)
            clear();
        active = enabled ? this : nullptr;
    }
    EffectReads(const EffectReads &) = delete;
    ~EffectReads() {
        active = outer;
        if (outer)
            outer->clear();
    }
    static void invalidate() noexcept {
        if (active)
            active->clear();
    }

    class Input {
        IDirect3DDevice9 *d;
        EffectReads *cache;

      public:
        explicit Input(IDirect3DDevice9 *dev)
            : d(dev), cache(active && active->device == dev ? active : nullptr) {}
        HRESULT GetRenderState(D3DRENDERSTATETYPE t, DWORD *value) const {
            auto *p = cache;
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
            auto *p = cache;
            unsigned i = t == D3DTS_WORLD ? 0 : t == D3DTS_VIEW ? 1 : t == D3DTS_PROJECTION ? 2 : 3;
            if (!p || i == 3)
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
        HRESULT GetViewport(D3DVIEWPORT9 *value) const {
            auto *p = cache;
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
            auto *p = cache;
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
            auto *p = cache;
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
            auto *p = cache;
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
            auto *p = cache;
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
