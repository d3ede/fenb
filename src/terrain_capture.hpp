#pragma once
#include "common.hpp"

namespace terrain_capture {
// Terrain and props can use different local origins in the same camera.
// Undo the view translation in world space before culling or caching a mesh.
inline bool compatible(const D3DMATRIX &view, const D3DMATRIX &projection,
                       const D3DMATRIX &mainView, const D3DMATRIX &mainProjection) {
    for (int i=0;i<4;++i) for (int j=0;j<4;++j) {
        if (!(std::abs(projection.m[i][j]-mainProjection.m[i][j])<=.00001f)) return false;
        if (i<3 && j<3 && !(std::abs(view.m[i][j]-mainView.m[i][j])<=.00001f)) return false;
    }
    return true;
}
inline void alignWorld(D3DMATRIX &world, const D3DMATRIX &view, const D3DMATRIX &mainView) {
    if (view._41==mainView._41 && view._42==mainView._42 && view._43==mainView._43) return;
    for (int i=0;i<3;++i)
        world.m[3][i]+=(view._41-mainView._41)*mainView.m[i][0]+
                       (view._42-mainView._42)*mainView.m[i][1]+
                       (view._43-mainView._43)*mainView.m[i][2];
}

// The native two-UV terrain layout has no vertex colour. On opaque base
// atlases, multiplying the second texture by current alpha keeps its coverage.
inline bool coverage(IDirect3DDevice9 *device, bool &mask) {
    DWORD op=0,a=0,b=0;
    mask=false;
    if (FAILED(device->GetTextureStageState(1,D3DTSS_ALPHAOP,&op))) return false;
    if (op==D3DTOP_DISABLE) return true;
    if (op!=D3DTOP_SELECTARG1 && op!=D3DTOP_SELECTARG2 && op!=D3DTOP_MODULATE) return false;
    if (FAILED(device->GetTextureStageState(1,op==D3DTOP_SELECTARG2?D3DTSS_ALPHAARG2:D3DTSS_ALPHAARG1,&a))) return false;
    if (op==D3DTOP_MODULATE) {
        if (FAILED(device->GetTextureStageState(1,D3DTSS_ALPHAARG2,&b))) return false;
        if (b==D3DTA_TEXTURE) std::swap(a,b);
        if (a!=D3DTA_TEXTURE || (b!=D3DTA_CURRENT && b!=D3DTA_DIFFUSE)) return false;
    }
    mask=a==D3DTA_TEXTURE;
    return mask || a==D3DTA_CURRENT;
}
} // namespace terrain_capture
