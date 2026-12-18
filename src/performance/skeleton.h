#pragma once
#include <memory>
#include <cmath>
#include "../native_patch.hpp"
#include "extra.h"
#ifdef FENB_FRAME_LAB
#include "session.hpp"
#endif
namespace skeleton {
struct Clip {
    BYTE pad0[8];
    int frames;
    BYTE pad1[0x54 - 12];
    int bones;
    BYTE pad2[0x64 - 0x58];
    const void *channels;
    const void *hierarchy;
};
static_assert(offsetof(Clip, bones) == 0x54 && offsetof(Clip, channels) == 0x64 &&
              offsetof(Clip, hierarchy) == 0x68);
struct Key {
    Clip *current;
    Clip *prior;
    const void *channels, *parents, *oldChannels;
    void *destination;
    int count, next, anchor, mix;
    float phase, weight;
    unsigned fp;
};
static_assert(sizeof(Key) == 52);
#include "pose_jobs.inc"
struct Row {
    unsigned stamp;
    Key key;
};
struct Store {
    Row rows[512]{};
    BYTE matrices[512][64 * 64];
};
struct State {
    unsigned serial = 1;
    bool scene = false, busy = false, rejected = false;
    unsigned checks = 0;
    unsigned calls = 0, hits = 0, cold = 0, validated = 0;
    std::unique_ptr<Store> data;
    void advance() {
        parallel::advance(serial, calls);
        if (!++serial) {
            data.reset();
            serial = 1;
        }
        if (cold)
            --cold;
        else if (calls >= 64 && (hits + validated) * 10 < calls)
            cold = 90;
        calls = hits = validated = 0;
    }
};
inline thread_local State state;
inline void *sampler = nullptr;
inline unsigned int keyBits(float x) {
    unsigned int v;
    memcpy(&v, &x, 4);
    return v;
}
inline bool eligible(Clip *c, void *out, Clip *old, float phase, int next, int anchor, int mix,
                     float weight) {
    if (!out || !c || c->bones < 1 || c->bones > 64 || !c->channels || !c->hierarchy || c->frames < 1 ||
        c->frames > 100000 || !(phase >= 0 && phase < float(c->frames)) || next < 0 || next >= c->frames)
        return false;
    return !mix || (old && old->channels && old->bones >= c->bones && anchor >= 0 && anchor < old->frames &&
                    weight >= 0 && weight <= 1);
}
template <class Evaluate>
inline void sample(Clip *c, void *out, Clip *old, float phase, int next, int anchor, int mix, float weight,
                   Evaluate evaluate) {
#ifdef FENB_FRAME_LAB
    lab::Session::TimePoses trace(lab::session);
#endif
    auto &s = state;
    if (!old)
        old = c;
    if (!s.scene || s.busy || s.rejected || s.cold ||
        !eligible(c, out, old, phase, next, anchor, mix, weight)) {
        evaluate();
        return;
    }
    if (!s.data) {
        s.data.reset(new (std::nothrow) Store);
        if (!s.data) {
            s.cold = 90;
            evaluate();
            return;
        }
    }
    unsigned short cw;
    __asm fnstcw cw
    Key key{c,
            old,
            c->channels,
            c->hierarchy,
            old->channels,
            out,
            c->bones,
            next,
            anchor,
            mix,
            phase,
            weight,
            (unsigned(cw) << 16) | (_mm_getcsr() & 0xffc0u)};
    auto bucket = (((unsigned(uintptr_t(out)) >> 4) * 2654435761u) ^ (keyBits(phase) * 2246822519u)) >> 25;
    auto &bank = *s.data;
    unsigned slot = 512;
    ++s.calls;
    // Overflow goes to a second independent set only when all four ways are live.
    for (unsigned probe = 0; probe < 2 && slot == 512; ++probe) {
        if (probe) {
            unsigned h = unsigned(uintptr_t(out)) ^ (keyBits(phase) * 0x9e3779b9u);
            h ^= h >> 16;
            h *= 0x85ebca6bu;
            h ^= h >> 13;
            bucket = (bucket + 1 + (h % 127)) & 127;
        }
        for (unsigned i = bucket * 4; i < bucket * 4 + 4; i++) {
            const auto &row = bank.rows[i];
            if (row.stamp != s.serial) {
                slot = i;
                break;
            }
            if (!memcmp(&row.key, &key, sizeof key)) {
                // Validate against the client on warm-up and periodically thereafter.
                const unsigned candidate = s.checks++;
                if (candidate < 16 || !(candidate & 4095)) {
                    s.busy = true;
                    evaluate();
                    s.busy = false;
                    if (memcmp(out, bank.matrices[i], key.count * 64))
                        s.rejected = true;
                    else
                        ++s.validated;
                    return;
                }
                memcpy(out, bank.matrices[i], key.count * 64);
                ++s.hits;
                return;
            }
        }
    }
    auto stamp = s.serial;
    s.busy = true;
    parallel::evaluate(key, stamp, out, evaluate);
#ifdef FENB_FRAME_LAB
    // Record the non-blended work only once. The bytes are owned by this
    // thread. Mixed, wrapping or invalid input remains visible in telemetry.
    if(lab::captureInputs && !mix && key.count>=8 && key.count<=48 &&
       next==int(phase)+1 && next<c->frames) {
        parallel::Task input;
        input.count=key.count;
        if(parallel::input(input,key,int(phase),false)){
            tape::Joint data[48]{};
            for(int j=0;j<key.count;++j){
                auto &b=input.src[j];
                data[j].parent=b.parent;data[j].animated=b.animated;
                memcpy(data[j].values,&b.rest,b.animated?sizeof(b.key):sizeof(b.rest));
            }
            lab::savePose(data,unsigned(key.count),phase-float(int(phase)),tape::poseHash(out,key.count*64));
        }
    }
#endif
    s.busy = false;
    if (slot < 512 && s.serial == stamp && s.scene) {
        memcpy(bank.matrices[slot], out, key.count * 64);
        bank.rows[slot] = {stamp, key};
    }
}
// The two model samplers use different ABIs. The original implementation
// still evaluates every miss. The two renderer call sites share this cache.
__declspec(noinline) inline void evaluateX(Clip *clip, void *output, Clip *previous, float phase, int next,
                                           int anchor, int mix, float weight) {
    __asm {
        push weight
        push mix
        push anchor
        push next
        push previous
        push output
        mov ecx,clip
        movss xmm3,phase
        call sampler
    }
}
inline void __fastcall modelX(Clip *c, void *, void *output, Clip *prior, int next, int anchor, int mix,
                              float weight) {
    float phase;
    __asm movss phase,xmm3
    sample(c, output, prior, phase, next, anchor, mix, weight,
           [&]() { evaluateX(c, output, prior, phase, next, anchor, mix, weight); });
}
using Standard = void(__thiscall *)(Clip *, void *, Clip *, float, int, int, int, float);
inline void __fastcall modelS(Clip *c, void *, void *output, Clip *prior, float phase, int next, int anchor,
                              int mix, float weight) {
    sample(c, output, prior, phase, next, anchor, mix, weight, [&]() {
        reinterpret_cast<Standard>(sampler)(c, output, prior, phase, next, anchor, mix, weight);
    });
}
#include "animation_match.inc"
inline native_patch::Set links[2];
inline void connect(BYTE *text, unsigned bytes, uintptr_t base) {
    if (sampler || !text)
        return;
    auto m = locate(text, bytes, base);
    if (!m.function || (!m.model[0] && !m.model[1]))
        return;
    sampler = m.function;
    // Only these two verified callers use the adapter. Leave the sampler
    // entry and all direct users in other modules untouched.

    for (int i = 0; i < 2; ++i)
        if (m.model[i]) {
            try {
                BYTE expected[5] = {0xe8};
                DWORD diff = uintptr_t(m.function) - uintptr_t(m.model[i] + 5);
                memcpy(expected + 1, &diff, 4);
                void *callback = m.abi->xmm ? (void *)&modelX : (void *)&modelS;
                if (links[i].call(m.model[i], expected, callback) && links[i].apply())
                    parallel::permit = true;
            } catch (...) {
                links[i].clear();
            }
        }
}
}
