#pragma once
#include "motion.h"
namespace motion {
using Mul = M *(WINAPI *)(M *, const M *, const M *);
using Rot = M *(WINAPI *)(M *, const Q *);
using Tr = M *(WINAPI *)(M *, const M *);
inline Mul nativeMul = nullptr;
inline Rot nativeRot = nullptr;
inline Tr nativeTr = nullptr;
inline M *WINAPI multiply(M *out, const M *a, const M *b) {
    if (!accelerated() || !out || !a || !b)
        return nativeMul(out, a, b);
    const auto x = _mm_loadu_ps(b->f), y = _mm_loadu_ps(b->f + 4), z = _mm_loadu_ps(b->f + 8),
               w = _mm_loadu_ps(b->f + 12);
    auto row = [&](int i) {
        const auto r = _mm_loadu_ps(a->f + i);
        const auto rx = _mm_mul_ps(_mm_shuffle_ps(r, r, 0), x);
        const auto ry = _mm_mul_ps(_mm_shuffle_ps(r, r, 85), y);
        const auto rz = _mm_mul_ps(_mm_shuffle_ps(r, r, 170), z);
        const auto rw = _mm_mul_ps(_mm_shuffle_ps(r, r, 255), w);
        // D3DX9_43 SSE2 groups the outer rows in pairs, middle rows sequentially.
        const auto xy = _mm_add_ps(rx, ry);
        _mm_storeu_ps(out->f + i, (i == 0 || i == 12) ? _mm_add_ps(xy, _mm_add_ps(rz, rw))
                                                      : _mm_add_ps(_mm_add_ps(xy, rz), rw));
    };
    row(0);
    row(4);
    row(8);
    row(12);
    return out;
}
inline M *WINAPI transpose(M *out, const M *a) {
    if (!accelerated() || !out || !a)
        return nativeTr(out, a);
    auto x = _mm_loadu_ps(a->f), y = _mm_loadu_ps(a->f + 4), z = _mm_loadu_ps(a->f + 8),
         w = _mm_loadu_ps(a->f + 12);
    _MM_TRANSPOSE4_PS(x, y, z, w);
    _mm_storeu_ps(out->f, x);
    _mm_storeu_ps(out->f + 4, y);
    _mm_storeu_ps(out->f + 8, z);
    _mm_storeu_ps(out->f + 12, w);
    return out;
}
template <bool full> inline M *WINAPI makeRotation(M *out, const Q *q) {
    if (!accelerated() || !out || !q)
        return nativeRot(out, q);
    auto v = _mm_loadu_ps(&q->x);
    auto twice = _mm_add_ps(v, v);
    auto yzx = _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 0, 2, 1));
    auto diag = _mm_mul_ps(v, twice);
    auto pair1 = _mm_shuffle_ps(diag, diag, _MM_SHUFFLE(3, 0, 0, 1));
    auto pair2 = _mm_shuffle_ps(diag, diag, _MM_SHUFFLE(3, 1, 2, 2));
    auto sub = [](__m128 first, __m128 second) {
        return _mm_cvtpd_ps(
            _mm_sub_pd(_mm_sub_pd(_mm_set1_pd(1.0), _mm_cvtps_pd(first)), _mm_cvtps_pd(second)));
    };
    auto diff =
        full ? _mm_movelh_ps(sub(pair1, pair2), sub(_mm_movehl_ps(pair1, pair1), _mm_movehl_ps(pair2, pair2)))
             : _mm_sub_ps(_mm_sub_ps(_mm_set1_ps(1.f), pair1), pair2);
    auto prod = _mm_mul_ps(yzx, twice);
    auto wt = _mm_mul_ps(_mm_shuffle_ps(v, v, 255), _mm_shuffle_ps(twice, twice, _MM_SHUFFLE(3, 1, 0, 2)));
    auto pos = _mm_add_ps(prod, wt), neg = _mm_sub_ps(prod, wt);
    alignas(16) float d[4], p[4], n[4];
    _mm_store_ps(d, diff);
    _mm_store_ps(p, pos);
    _mm_store_ps(n, neg);
    *out = M{{d[0], p[0], n[2], 0, n[0], d[1], p[1], 0, p[2], n[1], d[2], 0, 0, 0, 0, 1}};
    return out;
}

inline Rot rotation = makeRotation<true>;
inline Rot findRotation(Rot originalFn) {
    unsigned seed = 83;
    bool wide = true, shorter = true;
    for (int i = 0; i < 96; i++) {
        auto value = [&]() {
            seed = 1664525u * seed + 1013904223u;
            return float(seed >> 8) / 8388608.f - 1.f;
        };
        Q q = {value(), value(), value(), value()};
        M ref, x, y;
        if (originalFn(&ref, &q) != &ref)
            return nullptr;
        makeRotation<true>(&x, &q);
        makeRotation<false>(&y, &q);
        wide &= !memcmp(&x, &ref, sizeof x);
        shorter &= !memcmp(&y, &ref, sizeof y);
    }
    return wide ? makeRotation<true> : shorter ? makeRotation<false> : nullptr;
}

inline bool checkMatrices(bool mul) {
    unsigned seed = 57;
    auto value = [&]() {
        seed = 1664525u * seed + 1013904223u;
        return float(seed >> 8) / 8388608.f - 1.f;
    };
    for (int i = 0; i < 64; i++) {
        M a, b, ref, test;
        for (float &x : a.f)
            x = value();
        for (float &x : b.f)
            x = value();
        test = a;
        if (mul) {
            if (nativeMul(&ref, &a, &b) != &ref)
                return false;
            multiply(&test, &test, &b);
        } else {
            if (nativeTr(&ref, &a) != &ref)
                return false;
            transpose(&test, &test);
        }
        if (memcmp(&ref, &test, sizeof ref))
            return false;
    }
    return true;
}
struct V {
    float x, y, z;
};
using Transform = V *(WINAPI *)(V *, const V *, const M *);
inline Transform nativeVec = nullptr;
inline V *WINAPI vec(V *out, const V *v, const M *m) {
    if (!accelerated() || !out || !v || !m)
        return nativeVec(out, v, m);
    auto x = _mm_mul_ps(_mm_set1_ps(v->x), _mm_loadu_ps(m->f));
    auto y = _mm_mul_ps(_mm_set1_ps(v->y), _mm_loadu_ps(m->f + 4));
    auto z = _mm_mul_ps(_mm_set1_ps(v->z), _mm_loadu_ps(m->f + 8));
    auto w = _mm_loadu_ps(m->f + 12);
    auto r = _mm_add_ps(_mm_add_ps(x, y), _mm_add_ps(z, w));
    auto h = _mm_shuffle_ps(r, r, 255);
    const auto absH = _mm_andnot_ps(_mm_set1_ps(-0.0f), h);
    if (!(_mm_cvtss_f32(absH) > 1.e-18f && _mm_cvtss_f32(absH) < 1.e18f))
        return nativeVec(out, v, m);
    auto inv = _mm_rcp_ps(h);
    auto u = _mm_mul_ps(r, _mm_sub_ps(_mm_add_ps(inv, inv), _mm_mul_ps(_mm_mul_ps(h, inv), inv)));
    alignas(16) float tmp[4];
    _mm_store_ps(tmp, u);
    memcpy(out, tmp, 12);
    return out;
}

inline bool checkVector() {
    unsigned seed = 137;
    auto value = [&]() {
        seed = 1664525u * seed + 1013904223u;
        return float(seed >> 8) / 8388608.f - 1.f;
    };
    for (int i = 0; i < 96; i++) {
        M a;
        for (auto &x : a.f)
            x = value();
        if (i % 2 == 0) {
            a.f[3] = a.f[7] = a.f[11] = 0;
            a.f[15] = 1;
        }
        V v = {value(), value(), value()}, ref, tmp = v;
        if (nativeVec(&ref, &v, &a) != &ref)
            return false;
        vec(&tmp, &tmp, &a);
        if (memcmp(&ref, &tmp, sizeof tmp))
            return false;
    }
    return true;
}
}
