#pragma once
#include "submission_blocks.hpp"

namespace performance {
// A queued native fan always has XYZ/UV, a null VS/PS and the original
// texture combiner. A styled fan hides a temporary VS/PS, sampler override
// and sometimes a managed stream. Check the original bindings in that case.
// Never carry a raw COM pointer across a command or extend a model scope.
struct FanInputs {
    // Native effects restore depth writes/lighting between parts, then
    // immediately disable them again. A null declaration followed by the
    // same FVF has the same property. Keep only these three independent
    // changes. The first observer (including another proxy) drains them
    // through the normal state trackers before it can see the device.
    enum : unsigned { depth=1, light=2, declaration=4 };
    static inline constinit thread_local unsigned changes=0;
    static bool set(IDirect3DDevice9 *owner,unsigned bit,bool active) {
        if (MaterialStates::pendingFan && MaterialStates::pendingFan!=owner) return false;
        changes=active ? changes|bit : changes&~bit;
        MaterialStates::pendingFan=changes ? owner : nullptr;
        return true;
    }
    static __declspec(noinline) void drain() {
        auto *owner=MaterialStates::pendingFan;
        unsigned flags=changes;
        changes=0;
        MaterialStates::pendingFan=nullptr;
        Runtime::finishFans();
        Submission::barrier();
        if (flags&depth) owner->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
        if (flags&light) owner->SetRenderState(D3DRS_LIGHTING,TRUE);
        if (flags&declaration) owner->SetVertexDeclaration(nullptr);
    }
    static bool scalar(IDirect3DDevice9 *owner,IDirect3DDevice9 *d,D3DRENDERSTATETYPE key,DWORD value) {
        switch (key) {
        case D3DRS_ZENABLE:
        case D3DRS_ALPHABLENDENABLE:
        case D3DRS_ALPHATESTENABLE:
        case D3DRS_CULLMODE:
        case D3DRS_SRCBLEND:
        case D3DRS_DESTBLEND:
        case D3DRS_BLENDOP: {
            DWORD state=0;
            return SUCCEEDED(d->GetRenderState(key,&state)) && value==state;
        }
        case D3DRS_ZWRITEENABLE:
        case D3DRS_LIGHTING: {
            DWORD state=0;
            if (value>1 || FAILED(d->GetRenderState(key,&state)) || state>1) return false;
            if (state) return value==state;
            return set(owner,key==D3DRS_LIGHTING ? light : depth,value!=0);
        }
        default: return false;
        }
    }
    static bool stage(IDirect3DDevice9 *d,DWORD index,D3DTEXTURESTAGESTATETYPE key,DWORD value) {
        DWORD state=0;
        return index<2 && key>=D3DTSS_COLOROP && key<=D3DTSS_ALPHAARG2 &&
               SUCCEEDED(d->GetTextureStageState(index,key,&state)) && value==state;
    }
    static bool texture(IDirect3DDevice9 *d,Runtime *fx,DWORD stage,IDirect3DBaseTexture9 *texture) {
        if (stage>1) return false;
        if (!stage && fx) return fx->sameFanTexture(texture);
        Com<IDirect3DBaseTexture9> current;
        return SUCCEEDED(d->GetTexture(stage,current.out())) && texture==current.p;
    }
    static bool stream(Submission &batch,Runtime *fx,UINT index,IDirect3DVertexBuffer9 *vb,UINT offset,UINT stride) {
        return !index && !offset && stride==20 && (fx ? fx->sameFanStream(vb) : batch.fanStream(vb));
    }
};
}
