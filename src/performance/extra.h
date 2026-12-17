#pragma once
#include "matrices.h"
namespace motion {
inline YPR nativeTranslation = nullptr;
inline M *WINAPI translation(M *out, float x, float y, float z) {
    if (!accelerated() || !out)
        return nativeTranslation(out, x, y, z);
    _mm_storeu_ps(out->f, _mm_setr_ps(1, 0, 0, 0));
    _mm_storeu_ps(out->f + 4, _mm_setr_ps(0, 1, 0, 0));
    _mm_storeu_ps(out->f + 8, _mm_setr_ps(0, 0, 1, 0));
    _mm_storeu_ps(out->f + 12, _mm_setr_ps(x, y, z, 1));
    return out;
}
inline bool validTranslation() {
    for (float v : {-0.0f, 0.0f, 0.25f, 22.0f, -1074.f, 1.e-33f}) {
        M ref{}, out{};
        if (nativeTranslation(&ref, v, -v, v * 17.f) != &ref)
            return false;
        translation(&out, v, -v, v * 17.f);
        if (memcmp(&out, &ref, sizeof out))
            return false;
    }
    return true;
}
using ToQ = Q *(WINAPI *)(Q *, const M *);
inline ToQ nativeToQ = nullptr;
struct LocalRotation {
    M input;
    Q result;
    unsigned csr;
};
inline Q *WINAPI toQ(Q *out, const M *m) {
    if (!accelerated() || !out || !m)
        return nativeToQ(out, m);
    static thread_local LocalRotation cache[256]{};
    auto &e = cache[(unsigned(UINT_PTR(m) >> 4) * 2654435761u) >> 24];
    unsigned short control;
    __asm fnstcw control
    auto csr = (_mm_getcsr() & 0xffc0u) | (unsigned(control) << 16) | 1u;
    if (e.csr == csr && !memcmp(&e.input, m, sizeof(M))) {
        *out = e.result;
        return out;
    }
    auto copy = *m;
    auto r = nativeToQ(out, m);
    if (r == out)
        e = {copy, *out, csr};
    return r;
}
}
namespace motion {
inline YPR nativeScaling = nullptr;
inline M *WINAPI scaling(M *out, float x, float y, float z) {
    if (!accelerated() || !out)
        return nativeScaling(out, x, y, z);
    _mm_storeu_ps(out->f, _mm_setr_ps(x, 0, 0, 0));
    _mm_storeu_ps(out->f + 4, _mm_setr_ps(0, y, 0, 0));
    _mm_storeu_ps(out->f + 8, _mm_setr_ps(0, 0, z, 0));
    _mm_storeu_ps(out->f + 12, _mm_setr_ps(0, 0, 0, 1));
    return out;
}
inline bool validScaling() {
    for (float v : {-0.0f, 0.0f, 0.25f, 22.0f, -1074.f, 1.e-33f}) {
        M ref{}, out{};
        if (nativeScaling(&ref, v, -v, v * 17.f) != &ref)
            return false;
        scaling(&out, v, -v, v * 17.f);
        if (memcmp(&out, &ref, sizeof out))
            return false;
    }
    return true;
}
}
