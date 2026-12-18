#pragma once
#include "mesh_bounds.hpp"
#include "effect_stats.hpp"

namespace performance {
// A conservative projection of a local AABB. Support only the standard
// left-handed perspective matrix. In particular neither an orthographic
// shadow pass nor a custom vertex shader may use the main camera's planes.
inline bool outsideView(const grass_bounds::Box &box, const D3DMATRIX &world,
                        const D3DMATRIX &view, const D3DMATRIX &p) noexcept {
    if (!box.valid || world._14 || world._24 || world._34 || !(std::abs(world._44-1) < .001f) ||
        view._14 || view._24 || view._34 || view._44 != 1 ||
        !(p._11 > 0 && p._11 < 32 && p._22 > 0 && p._22 < 32 && p._33 >= 1 && p._33 < 2 && p._43 < 0) ||
        p._12 || p._13 || p._14 || p._21 || p._23 || p._24 || p._31 || p._32 ||
        p._34 != 1 || p._41 || p._42 || p._44) return false;

    // Transform intervals in two steps. The extra space after a rotation
    // costs some rejects but covers all corners, shear and negative scaling.
    float lo[3], hi[3], error[3];
    for (unsigned j = 0; j < 3; ++j) {
        float a = world.m[3][j], b = a, magnitude = std::abs(a);
        for (unsigned i = 0; i < 3; ++i) {
            const float x = box.lo[i] * world.m[i][j], y = box.hi[i] * world.m[i][j];
            a += std::min(x,y);
            b += std::max(x,y);
            magnitude += std::max(std::abs(x),std::abs(y));
        }
        // Also bound the error if the driver pre-composes world and view.
        if (!(magnitude < 1e12f && a <= b)) return false;
        lo[j] = a;
        hi[j] = b;
        error[j] = magnitude;
    }
    float low[3], high[3];
    for (unsigned j = 0; j < 3; ++j) {
        float a = world._44 * view.m[3][j], b = a, magnitude = std::abs(a);
        for (unsigned i = 0; i < 3; ++i) {
            const float x = lo[i] * view.m[i][j], y = hi[i] * view.m[i][j];
            a += std::min(x,y);
            b += std::max(x,y);
            magnitude += error[i] * std::abs(view.m[i][j]);
        }
        if (!(magnitude < 1e12f && a <= b)) return false;
        const float guard = .05f + magnitude * .00001f;
        low[j] = a - guard;
        high[j] = b + guard;
    }
    // One separating plane must exclude the entire volume. Leave near/far
    // clipping to D3D (depth conventions vary), plus 1% at screen edges.
    const float w = high[2] * 1.01f;
    return w < 0 || low[0]*p._11 > w || high[0]*p._11 < -w ||
                    low[1]*p._22 > w || high[1]*p._22 < -w;
}

inline bool rejectRigid(IDirect3DDevice9 *d, const SurfaceDraw &draw) {
    if (draw.type != D3DPT_TRIANGLELIST || !draw.primitives || !draw.vertices) return false;
    ++visibilityStats.tested;
    Com<IDirect3DVertexBuffer9> vb;
    UINT offset=0, stride=0;
    if (FAILED(d->GetStreamSource(0, vb.out(), &offset, &stride)) || !vb.p || stride!=32) return false;
    Com<grass_bounds::Bounds> bounds;
    bounds.p = grass_bounds::get(vb.p);
    grass_bounds::Box box;
    if (!bounds.p || !meshBounds(*bounds.p, offset, stride, draw, box)) return false;
    ++visibilityStats.bounded;
    D3DMATRIX world{}, view{}, projection{};
    if (FAILED(d->GetTransform(D3DTS_WORLD, &world)) || FAILED(d->GetTransform(D3DTS_VIEW, &view)) ||
        FAILED(d->GetTransform(D3DTS_PROJECTION, &projection)) || !outsideView(box,world,view,projection))
        return false;
    DWORD state=0;
    UINT frequency=0;
    if (FAILED(d->GetRenderState(D3DRS_CLIPPING,&state)) || !state ||
        FAILED(d->GetRenderState(D3DRS_VERTEXBLEND,&state)) || state != D3DVBF_DISABLE ||
        FAILED(d->GetRenderState(D3DRS_INDEXEDVERTEXBLENDENABLE,&state)) || state ||
        FAILED(d->GetRenderState(D3DRS_FILLMODE,&state)) || state != D3DFILL_SOLID ||
        FAILED(d->GetStreamSourceFreq(0,&frequency)) || frequency != 1) return false;
    ++visibilityStats.rejected;
    return true;
}
}
