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
    // The mask writes four disjoint constant ranges. A one-entry cache
    // would evict each range before the next patch can reuse it.
    struct Range {
        DWORD words[12];
    } surface[4];
    DWORD ranges;
    IDirect3DVertexDeclaration9 *layout;
    const float *bones;
    float view[16];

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
        valid = vsCount = psCount = samplers[0] = samplers[1] = ranges = 0;
        layout = nullptr;
        bones = nullptr;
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
    template<UINT First, UINT Slot, UINT Count>
    HRESULT surfaceConstant(const float *data) {
        static_assert((First == 0 && Slot == 0 && Count == 1) ||
                      (First == 59 && Slot == 1 && Count == 1) ||
                      (First == 61 && Slot == 2 && Count == 3) ||
                      (First == 11 && Slot == 3 && Count == 1));
        const auto mask = 1u << Slot;
        auto &range = surface[Slot];
        if (enabled && (ranges & mask) && !memcmp(data, range.words, Count * 16)) return D3D_OK;
        auto hr = d->SetPixelShaderConstantF(First, data, Count);
        ranges &= ~mask;
        if (enabled && hr == D3D_OK) {
            memcpy(range.words, data, Count * 16);
            ranges |= mask;
        }
        return hr;
    }
    HRESULT mirrorView(const float *data) {
        if (enabled && (ranges & 16) && !memcmp(view, data, sizeof view)) return D3D_OK;
        auto hr = d->SetVertexShaderConstantF(4, data, 4);
        ranges &= ~16u;
        if (enabled && hr == D3D_OK) {
            memcpy(view, data, sizeof view);
            ranges |= 16;
        }
        return hr;
    }
    // Shadow commands own their pose arrays for the duration of this replay.
    // Rigid casters also write c84+, so they cannot overwrite c0..c83.
    bool skin(IDirect3DVertexDeclaration9 *declaration, const float *data) {
        if (!enabled || layout != declaration) {
            layout = nullptr;
            if (FAILED(d->SetVertexDeclaration(declaration))) return false;
            layout = declaration;
            valid &= ~Fvf;
        }
        if (enabled && bones && !memcmp(bones, data, 84 * 16)) return true;
        bones = nullptr;
        if (FAILED(d->SetVertexShaderConstantF(0, data, 84))) return false;
        bones = data;
        return true;
    }
    void rigidLayout() { layout = nullptr; }
    HRESULT SetFVF(DWORD value) {
        rigidLayout();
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
