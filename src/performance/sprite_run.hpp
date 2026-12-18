#pragma once
#include "../particle_buffer.hpp"
#include <generated/sfx_shaders.hpp>
#include "effect_stats.hpp"

namespace performance {
// One native quad has already been submitted by the caller. Subsequent
// quads belong to the same fanOwner until a device or resource boundary.
// Do not use this for model trails, which build connected geometry instead.
class SpriteRun {
    static constexpr UINT capacity=64;
    static constexpr DWORD format=D3DFVF_XYZ|D3DFVF_TEX2|D3DFVF_TEXCOORDSIZE4(1);
    struct Point { float x,y,z,u,v; };
    struct Vertex { Point p; float w,depth,fade,phase; };
    static_assert(sizeof(Vertex)==36 && sizeof(Point)==20);
    struct Command { D3DMATRIX clip, view; float fade,phase; };
    Point corners[4];
    Command transforms[capacity];
    Vertex vertices[capacity*6];
    bool range=false;
    void expand(unsigned i) {
        const auto &s=transforms[i];
        auto out=vertices+i*6;
        for (unsigned j=0;j<4;++j) {
            const auto &p=corners[j];
            auto dot=[&](const D3DMATRIX &m,unsigned k) {
                return p.x*m.m[0][k]+p.y*m.m[1][k]+p.z*m.m[2][k]+m.m[3][k];
            };
            float depth=dot(s.view,2);
            if (range) {
                const float x=dot(s.view,0), y=dot(s.view,1);
                depth=std::sqrt(x*x+y*y+depth*depth);
            }
            out[j==3?5:j]={{dot(s.clip,0),dot(s.clip,1),dot(s.clip,2),p.u,p.v},
                           dot(s.clip,3),depth,s.fade,s.phase};
        }
        out[3]=out[0];
        out[4]=out[2];
    }
    Com<IDirect3DVertexShader9> vs;
    Com<IDirect3DPixelShader9> ps;
    bool enabled=false, failed=false;
    UINT count=0;

  public:
    void reset() {
        vs.out();
        ps.out();
        enabled=failed=false;
        count=0;
    }
    void begin(const particle_buffer::Snapshot &data,bool rangeFog) {
        if (failed || data.size!=80) return;
        memcpy(corners,data.bytes.data(),sizeof(corners));
        range=rangeFog;
        enabled=true;
    }
    bool append(const D3DMATRIX &clip,const D3DMATRIX &view,float fade,float phase) {
        if (!enabled || count==capacity) return false;
        transforms[count++]={clip,view,fade,phase};
        return true;
    }
    bool full() const { return count==capacity; }
    HRESULT flush(IDirect3DDevice9 *d, IDirect3DVertexBuffer9 *stream, IDirect3DVertexShader9 *oldVS,
                  IDirect3DPixelShader9 *oldPS, const float c[][4], bool end) {
        if (end) enabled=false;
        const auto n=count;
        count=0;
        if (!n) return D3D_OK;
        DWORD state=0;
        bool submitted=false;
        if (n>=4 && !failed &&
            SUCCEEDED(d->GetRenderState(D3DRS_FILLMODE,&state)) && state==D3DFILL_SOLID &&
            SUCCEEDED(d->GetRenderState(D3DRS_CLIPPLANEENABLE,&state)) && !state) {
            if ((!vs.p && FAILED(d->CreateVertexShader(ShaderSpriteVS,vs.out()))) ||
                (!ps.p && FAILED(d->CreatePixelShader(ShaderSpritePS,ps.out())))) {
                failed=true;
            } else {
                for (unsigned i=0;i<n;++i) expand(i);
                submitted=SUCCEEDED(d->SetFVF(format)) && SUCCEEDED(d->SetVertexShader(vs)) &&
                    SUCCEEDED(d->SetPixelShader(ps)) &&
                    SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,2*n,vertices,sizeof(Vertex)));
                auto a=d->SetStreamSource(0,stream,0,20);
                auto b=d->SetFVF(0x102);
                auto u=d->SetVertexShader(oldVS);
                auto v=d->SetPixelShader(oldPS);
                if (FAILED(a)||FAILED(b)||FAILED(u)||FAILED(v)) {
                    failed=true;
                    return D3DERR_DRIVERINTERNALERROR;
                }
                if (!submitted) failed=true;
            }
        }
        if (submitted) {
            visibilityStats.spriteSaved+=n-1;
            return D3D_OK;
        }
        // Short runs and unsupported devices retain all original draws.
        float constants[5][4];
        memcpy(constants,c+3,sizeof(constants));
        for (UINT i=0;i<n;++i) {
            constants[0][3]=transforms[i].fade;
            constants[4][3]=transforms[i].phase;
            if (FAILED(d->SetVertexShaderConstantF(0,&transforms[i].clip._11,4)) ||
                FAILED(d->SetVertexShaderConstantF(8,&transforms[i].view._11,4)) ||
                FAILED(d->SetPixelShaderConstantF(3,constants[0],5))) return D3DERR_DRIVERINTERNALERROR;
            auto hr=d->DrawPrimitive(D3DPT_TRIANGLEFAN,0,2);
            if (FAILED(hr)) return hr;
        }
        return D3D_OK;
    }
};
}
