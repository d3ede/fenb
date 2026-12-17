#pragma once
#include "submission.hpp"
#include "../runtime.hpp"

namespace performance {
// Common text pass: Capture(A), Apply(B), draw, Apply(A), Capture(A), Apply(B).
// A restored immediately before its own recapture is unchanged. If the next
// block overwrites exactly A's fields, the intervening restore is also dead.
// Every other observable call, including Release and Reset, drains it first.
struct BlockFlow {
    Runtime *owner;
    IDirect3DStateBlock9 *block;
    RecordedStates *record;
    static BlockFlow &pending() {
        static thread_local BlockFlow state{};
        return state;
    }
    static void settle() {
        if (!MaterialStates::pendingRestore)
            return;
        auto &p = pending();
        MaterialStates::pendingRestore = nullptr;
        Submission::barrier();
        const auto hr = p.block->Apply();
        p.owner->stateBlockApplied(SUCCEEDED(hr) ? p.record : nullptr);
        if (FAILED(hr)) {
            ++draws.failures;
            p.record->valid = false;
        }
    }
    static HRESULT capture(Runtime *owner, IDirect3DStateBlock9 *real, RecordedStates &state) {
        if (MaterialStates::pendingRestore && MaterialStates::pendingRestore == owner &&
            pending().block == real) {
            ++draws.skippedCaptures;
            return D3D_OK;
        }
        settle();
        Submission::barrier();
        auto hr = real->Capture();
        if (SUCCEEDED(hr) && owner)
            owner->captured(state);
        else
            state.valid = false;
        return hr;
    }
    static HRESULT apply(Runtime *owner, IDirect3DStateBlock9 *real, RecordedStates &state) {
        if (owner && owner->canStreamParticleFan() && owner->bypassDrawEffects() && state.scalar &&
            state.valid) {
            if (MaterialStates::pendingRestore && MaterialStates::pendingRestore == owner &&
                pending().record->mask == state.mask) {
                ++draws.skippedApplies;
                MaterialStates::pendingRestore = nullptr;
            } else
                settle();
            if (owner->matches(state)) {
                ++draws.skippedApplies;
                return D3D_OK;
            }
            if (state.captured) {
                pending() = {owner, real, &state};
                MaterialStates::pendingRestore = owner;
                return D3D_OK;
            }
        } else
            settle();
        if (state.scalar && state.valid)
            Submission::barrier();
        else
            Submission::opaque();
        const auto hr = real->Apply();
        if (owner)
            owner->stateBlockApplied(SUCCEEDED(hr) ? &state : nullptr);
        return hr;
    }
};
}
