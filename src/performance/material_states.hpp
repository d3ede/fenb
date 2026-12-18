#pragma once
#include "../common.hpp"
#include <array>
#include "submission_stats.hpp"
#ifdef FENB_FRAME_LAB
#include "session.hpp"
#endif

namespace performance {
// State is local to one non-MT device. A valid entry represents a successful
// driver write inside the current interval. Never cache textures, draw calls,
// vendor extension commands or a failed setter.
// Exact mask for user-recorded state blocks. A Capture updates the values,
// never the mask. Unknown entries cannot become valid by applying the block.
struct RecordedStates {
    struct Field {
        unsigned short slot;
        bool known;
        DWORD value;
    };
    Field fields[576]{};
    unsigned count = 0;
    bool complete = false, valid = false, scalar = false, captured = false;
    // Exact equality for custom blocks that only contain supported scalar fields.
    std::array<DWORD, 18> mask{};
    static inline constinit thread_local DWORD otherCommands = 0;
    DWORD mark = 0;
    void put(unsigned slot, DWORD value) {
        for (unsigned i = 0; i < count; ++i)
            if (fields[i].slot == slot) {
                fields[i].value = value;
                return;
            }
        mask[slot / 32] |= 1u << (slot % 32);
        fields[count++] = {static_cast<unsigned short>(slot), true, value};
    }
};
class MaterialStates {
    struct Entry {
        DWORD epoch = 0, value = 0;
    };
    static constexpr unsigned stageBase = 256, samplerBase = stageBase + 8 * 16;
    std::array<Entry, samplerBase + 16 * 12> entries{};
    DWORD epoch = 1, hits = 0;
    const DWORD owner = GetCurrentThreadId();
    RecordedStates recording;
    bool writing = false;

    template <class Write> HRESULT apply(unsigned slot, DWORD value, Write write) {
        if (GetCurrentThreadId() != owner) {
            invalidate();
            return write();
        }
        if (writing) {
            const auto result = write();
            if (result == D3D_OK)
                recording.put(slot, value);
            else
                recording.valid = false;
            return result;
        }
        auto &cachedState = entries[slot];
        if (cachedState.epoch == epoch && cachedState.value == value) {
            ++hits;
            return D3D_OK;
        }
        const HRESULT result = write();
        cachedState = {result == D3D_OK ? epoch : 0u, value};
        return result;
    }

    IUnknown *device = nullptr;
    static inline constinit thread_local MaterialStates *front = nullptr;
    static bool known(IUnknown *d, unsigned slot, DWORD value) {
#ifdef FENB_FRAME_LAB
        // Let redundant commands reach the recorder and the inner state cache.
        if(lab::captureInputs)return false;
#endif
        auto *p = front;
        if (!p || p->device != d || p->writing || pendingRestore)
            return false;
        const auto &e = p->entries[slot];
        if (e.epoch != p->epoch || e.value != value)
            return false;
        ++p->hits;
        return true;
    }

  public:
    // The outer geometry proxy can answer exact hits from the very same
    // shadow. An untracked state never has a valid epoch. No second cache.
    static inline constinit thread_local void *pendingRestore = nullptr;
    static inline constinit thread_local IDirect3DDevice9 *pendingFan = nullptr;
    ~MaterialStates() {
        detach();
    }
    void detach() {
        if (front == this)
            front = nullptr;
        device = nullptr;
    }
    void attach(IUnknown *d) {
        if (GetCurrentThreadId() == owner) {
            device = d;
            front = this;
        }
    }
    static bool repeat(IUnknown *d, D3DRENDERSTATETYPE t, DWORD v) {
        // An apparent hit may cancel a not-yet-observed particle reset.
        return !pendingFan && unsigned(t) < stageBase && known(d, unsigned(t), v);
    }
    static bool repeat(IUnknown *d, DWORD i, D3DTEXTURESTAGESTATETYPE t, DWORD v) {
        return i < 8 && t >= D3DTSS_COLOROP && t <= D3DTSS_ALPHAARG2 &&
               known(d, stageBase + 16 * i + unsigned(t), v);
    }
    static bool repeat(IUnknown *d, DWORD i, D3DSAMPLERSTATETYPE t, DWORD v) {
        return i < 16 && t >= D3DSAMP_ADDRESSU && t <= D3DSAMP_MAXANISOTROPY &&
               known(d, samplerBase + 12 * i + unsigned(t), v);
    }
    void begin() {
        recording.count = 0;
        recording.complete = false;
        recording.valid = true;
        recording.mask.fill(0);
        recording.scalar = true;
        recording.mark = RecordedStates::otherCommands;
        writing = true;
        ++draws.recording;
    }
    void end(RecordedStates *out) {
        if (out) {
            recording.scalar =
                recording.scalar && recording.count && recording.mark == RecordedStates::otherCommands;
            *out = recording;
        }
        writing = false;
    }
    bool matches(const RecordedStates &b) const {
        if (!b.valid || !b.scalar || writing || owner != GetCurrentThreadId())
            return false;
        for (unsigned i = 0; i < b.count; i++) {
            const auto &f = b.fields[i];
            const auto &cachedState = entries[f.slot];
            if (!f.known || cachedState.epoch != epoch || cachedState.value != f.value)
                return false;
        }
        return true;
    }
    void save(RecordedStates &b) const {
        if (b.complete) {
            b.count = 0;
            for (unsigned i = 0; i < entries.size(); i++)
                if (entries[i].epoch == epoch)
                    b.fields[b.count++] = {static_cast<unsigned short>(i), true, entries[i].value};
        } else
            for (unsigned i = 0; i < b.count; i++) {
                auto &field = b.fields[i];
                auto &cachedState = entries[field.slot];
                field.known = cachedState.epoch == epoch;
                field.value = cachedState.value;
            }
    }
    void restore(const RecordedStates *b) {
        ++draws.blockApplies;
        if (writing)
            recording.valid = false;
        if (!b || !b->valid || writing || owner != GetCurrentThreadId()) {
            ++draws.unknownBlocks;
            invalidate();
            return;
        }
        if (b->complete) {
            ++draws.fullRestores;
            invalidate();
        } else
            ++draws.partialRestores;
        for (unsigned i = 0; i < b->count; i++) {
            auto &f = b->fields[i];
            entries[f.slot] = {f.known ? epoch : 0u, f.value};
        }
    }
    void invalidate() {
        draws.stateHits += hits;
        hits = 0;
        if (!++epoch) {
            entries = {};
            ++epoch;
        }
    }

    template <class Write> HRESULT set(Write write, D3DRENDERSTATETYPE state, DWORD value) {
        if (state == D3DRS_SRCBLEND &&
            (value == D3DBLEND_BOTHSRCALPHA || value == D3DBLEND_BOTHINVSRCALPHA)) {
            if (writing)
                recording.valid = false;
            invalidate();
            return write();
        }
        switch (state) {
        case D3DRS_FILLMODE:
        case D3DRS_STENCILENABLE:
        case D3DRS_CLIPPING:
        case D3DRS_CLIPPLANEENABLE:
        case D3DRS_VERTEXBLEND:
        case D3DRS_INDEXEDVERTEXBLENDENABLE:
        case D3DRS_COLORWRITEENABLE:
        case D3DRS_ZENABLE:
        case D3DRS_ZWRITEENABLE:
        case D3DRS_ZFUNC:
        case D3DRS_ALPHATESTENABLE:
        case D3DRS_ALPHAFUNC:
        case D3DRS_ALPHAREF:
        case D3DRS_ALPHABLENDENABLE:
        case D3DRS_SRCBLEND:
        case D3DRS_DESTBLEND:
        case D3DRS_CULLMODE:
        case D3DRS_FOGENABLE:
        case D3DRS_SPECULARENABLE:
        case D3DRS_LIGHTING:
            return apply(unsigned(state), value, write);
        default:
            if (writing)
                recording.scalar = false;
            return write();
        }
    }

    template <class Write>
    HRESULT set(Write write, DWORD stage, D3DTEXTURESTAGESTATETYPE state, DWORD value) {
        if (stage < 8) {
            if (state >= D3DTSS_COLOROP && state <= D3DTSS_ALPHAARG2)
                return apply(stageBase + 16 * stage + unsigned(state), value, write);
            if (state == D3DTSS_TEXCOORDINDEX || state == D3DTSS_TEXTURETRANSFORMFLAGS)
                return apply(stageBase + 16 * stage + (state == D3DTSS_TEXCOORDINDEX ? 7 : 8), value, write);
        }
        if (writing)
            recording.scalar = false;
        return write();
    }

    template <class Write> HRESULT set(Write write, DWORD sampler, D3DSAMPLERSTATETYPE state, DWORD value) {
        if (sampler >= 16 || state < D3DSAMP_ADDRESSU || state > D3DSAMP_MAXANISOTROPY) {
            if (writing)
                recording.scalar = false;
            return write();
        }
        return apply(samplerBase + 12 * sampler + unsigned(state), value, write);
    }
};
}
