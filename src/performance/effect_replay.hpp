#pragma once
#include "../common.hpp"
#include "engine_switch.hpp"
#include <cstring>

namespace performance {
// Short-lived state for one FENB replay between StateGuards. Queued
// commands keep the COM objects alive. Never delay or reorder a draw.
class EffectReplay {
    IDirect3DDevice9 *d;
    bool enabled = false;
    DWORD rs[256], sampler[2][16], format;
    DWORD known[8], samplers[2];
    IDirect3DBaseTexture9 *textures[2];
    IDirect3DIndexBuffer9 *indices;
    IDirect3DVertexBuffer9 *stream;
    UINT offset, stride;
    unsigned valid;
    enum : unsigned { Fvf = 1, Stream = 2, Index = 4, Texture0 = 8 };
    // These are the only constant ranges written by the respective passes.
    // The large skin palette is written separately, outside the placement range.
    struct Constants {
        DWORD words[12 * 4];
        bool equal(const float *ptr, UINT count) const {
            return !memcmp(words, ptr, count * 16);
        }
        void set(const float *ptr, UINT count) {
            memcpy(words, ptr, count * 16);
        }
    };
    Constants vs, ps;
    UINT vsFirst, vsCount, psFirst, psCount;

    template <class Write>
    HRESULT scalar(DWORD &word, unsigned bit, DWORD &current, DWORD value, Write write) {
        const DWORD mask = 1u << bit;
        if ((word & mask) && current == value)
            return D3D_OK;
        const auto hr = write();
        if (hr == D3D_OK) {
            current = value;
            word |= mask;
        } else
            word &= ~mask;
        return hr;
    }

  public:
    explicit EffectReplay(IDirect3DDevice9 *real, bool buffered = true) : d(real) {
#ifdef FENB_ENGINE_OPTIMIZATIONS
        D3DDEVICE_CREATION_PARAMETERS p{};
        enabled = buffered && engineEnabled() && SUCCEEDED(real->GetCreationParameters(&p)) &&
                  !(p.BehaviorFlags & (D3DCREATE_MULTITHREADED | D3DCREATE_PUREDEVICE));
#else
        (void)buffered;
#endif
        invalidate();
    }
    void invalidate() {
        valid = vsCount = psCount = samplers[0] = samplers[1] = 0;
        std::fill_n(known, 8, 0u);
    }
    HRESULT SetRenderState(D3DRENDERSTATETYPE t, DWORD value) {
        auto call = [&] { return d->SetRenderState(t, value); };
        const auto s = unsigned(t);
        if (!enabled || s >= 256)
            return call();
        return scalar(known[s / 32], s % 32, rs[s], value, call);
    }
    HRESULT SetSamplerState(DWORD stage, D3DSAMPLERSTATETYPE t, DWORD value) {
        auto call = [&] { return d->SetSamplerState(stage, t, value); };
        if (!enabled || stage >= 2 || unsigned(t) >= 16)
            return call();
        return scalar(samplers[stage], unsigned(t), sampler[stage][t], value, call);
    }
    HRESULT SetTexture(DWORD stage, IDirect3DBaseTexture9 *texture) {
        if (!enabled || stage >= 2)
            return d->SetTexture(stage, texture);
        const auto bit = Texture0 << stage;
        if ((valid & bit) && textures[stage] == texture)
            return D3D_OK;
        const auto hr = d->SetTexture(stage, texture);
        if (hr == D3D_OK) {
            valid |= bit;
            textures[stage] = texture;
        } else
            valid &= ~bit;
        return hr;
    }
    HRESULT SetFVF(DWORD value) {
        if (enabled && (valid & Fvf) && format == value)
            return D3D_OK;
        const auto hr = d->SetFVF(value);
        if (hr == D3D_OK) {
            valid |= Fvf;
            format = value;
        } else
            valid &= ~Fvf;
        return hr;
    }
    HRESULT SetStreamSource(UINT slot, IDirect3DVertexBuffer9 *vb, UINT start, UINT bytes) {
        if (slot || !enabled)
            return d->SetStreamSource(slot, vb, start, bytes);
        if ((valid & Stream) && stream == vb && start == offset && stride == bytes)
            return D3D_OK;
        const auto hr = d->SetStreamSource(slot, vb, start, bytes);
        if (hr == D3D_OK) {
            valid |= Stream;
            stream = vb;
            offset = start;
            stride = bytes;
        } else
            valid &= ~Stream;
        return hr;
    }
    HRESULT SetIndices(IDirect3DIndexBuffer9 *ib) {
        if (enabled && (valid & Index) && indices == ib)
            return D3D_OK;
        const auto hr = d->SetIndices(ib);
        if (hr == D3D_OK) {
            valid |= Index;
            indices = ib;
        } else
            valid &= ~Index;
        return hr;
    }
    HRESULT SetVertexShaderConstantF(UINT first, const float *ptr, UINT count) {
        if (!enabled)
            return d->SetVertexShaderConstantF(first, ptr, count);
        if (count && count == vsCount && first == vsFirst && vs.equal(ptr, count))
            return D3D_OK;
        const auto hr = d->SetVertexShaderConstantF(first, ptr, count);
        vsCount = 0;
        if (hr == D3D_OK && count <= 12) {
            vsFirst = first;
            vsCount = count;
            vs.set(ptr, count);
        }
        return hr;
    }
    HRESULT SetPixelShaderConstantF(UINT first, const float *ptr, UINT count) {
        if (!enabled)
            return d->SetPixelShaderConstantF(first, ptr, count);
        if (count && count == psCount && first == psFirst && ps.equal(ptr, count))
            return D3D_OK;
        const auto hr = d->SetPixelShaderConstantF(first, ptr, count);
        psCount = 0;
        if (hr == D3D_OK && count <= 12) {
            psFirst = first;
            psCount = count;
            ps.set(ptr, count);
        }
        return hr;
    }
};
}
