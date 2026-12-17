#pragma once
#include <emmintrin.h>
#include <cstring>
#include <atomic>
#include "engine_switch.hpp"
namespace motion {
// Run the original compatibility checks even when the game starts with
// acceleration off. Installed math entry points otherwise pass through.
inline thread_local bool validating = false;
inline bool accelerated() {
    return performance::engineEnabled() || validating;
}
struct Q {
    float x, y, z, w;
};
struct M {
    float f[16];
};
using SL = Q *(WINAPI *)(Q *, const Q *, const Q *, float);
using YPR = M *(WINAPI *)(M *, float, float, float);
inline SL original = nullptr;
inline YPR rotate = nullptr;
// Exact D3DX component cache. It never uses the identity of a mutable clip
// as its key, and never keeps pointers into the host. Output may alias an input.
inline Q *WINAPI blend(Q *out, const Q *from, const Q *to, float t) {
    if (!accelerated() || !out || !from || !to || !(t >= 0 && t <= 1))
        return original(out, from, to, t);
    struct Entry {
        Q a, b, value;
        unsigned time, mode;
    };
    struct Stats {
        unsigned trials, hits, skip;
    };
    static thread_local Entry entries[1024]{};
    static thread_local Stats stats{};
    if (stats.skip) {
        --stats.skip;
        return original(out, from, to, t);
    }
    if (stats.trials >= 256) {
        const bool pause = stats.hits < 96;
        stats = {0, 0, pause ? 4096u : 0u};
    }
    unsigned time, x, y;
    memcpy(&time, &t, 4);
    memcpy(&x, &from->x, 4);
    memcpy(&y, &to->y, 4);
    auto &e = entries[(time * 0x85ebca6bu + x * 0x27d4eb2du + y * 0x9e3779b9u) >> 22];
    unsigned short cw;
    __asm fnstcw cw
    unsigned mode = (unsigned(cw) << 16) | (_mm_getcsr() & 0xffc0u) | 1u;
    ++stats.trials;
    if (e.mode == mode && e.time == time && !memcmp(&e.a, from, 16) && !memcmp(&e.b, to, 16)) {
        *out = e.value;
        ++stats.hits;
        return out;
    }
    Q a0 = *from, b0 = *to;
    auto result = original(out, from, to, t);
    if (result == out)
        e = {a0, b0, *out, time, mode};
    return result;
}
struct Rotation {
    unsigned key[3];
    unsigned mode;
    M result;
};
inline thread_local Rotation table[64]{};
struct Rate {
    unsigned samples = 0, hits = 0, pause = 0;
};
inline thread_local Rate rate;
inline M *WINAPI angles(M *out, float yaw, float pitch, float roll) {
    if (!accelerated() || !out)
        return rotate(out, yaw, pitch, roll);
    if (rate.pause) {
        --rate.pause;
        return rotate(out, yaw, pitch, roll);
    }
    if (++rate.samples == 257) {
        if (rate.hits < 64)
            rate.pause = 4096;
        rate.samples = 1;
        rate.hits = 0;
    }
    unsigned a, b, c;
    memcpy(&a, &yaw, 4);
    memcpy(&b, &pitch, 4);
    memcpy(&c, &roll, 4);
    auto &e = table[(a * 2654435761u + b * 2246822519u + c * 3266489917u) >> 26];
    unsigned short cw;
    __asm fnstcw cw
    unsigned mode = (unsigned(cw) << 16) | (_mm_getcsr() & 0xffc0u) | 1u;
    if (e.mode == mode && e.key[0] == a && e.key[1] == b && e.key[2] == c) {
        ++rate.hits;
        *out = e.result;
        return out;
    }
    auto r = rotate(out, yaw, pitch, roll);
    if (r == out)
        e = {{a, b, c}, mode, *out};
    return r;
}
}
