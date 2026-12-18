#pragma once
#include "../particle_buffer.hpp"
#include "effect_stats.hpp"
#include <cmath>

namespace performance {
// Consecutive, unlit native XYZ/UV quads. Keep the native texture combiner,
// alpha test, blending, depth, sampler, raster order and projection. Only
// alpha's texture factor moves to vertex color. All other states are barriers.
class ParticleBatch {
    struct Point { float x,y,z,u,v; } corner[4];
    struct Vertex { float x,y,z; DWORD tint; float u,v; };
    static_assert(sizeof(Point)==20 && sizeof(Vertex)==24);
    struct State { D3DMATRIX world; DWORD tint; };
    static constexpr unsigned capacity=64;
    State command[capacity];
    Vertex vertices[capacity*6];
    D3DMATRIX view;
    IDirect3DVertexBuffer9 *source=nullptr; // bound until the next submission barrier
    static bool affine(const D3DMATRIX &m) {
        return !m._14 && !m._24 && !m._34 && std::abs(m._44-1.f)<=.00001f;
    }
    void expand(const State &s, Vertex *out) const {
        const auto &m=s.world;
        // Some camera matrices accumulate a few ULPs in homogeneous W.
        // Normalize the affine product before using XYZ (implicit W=1).
        const float scale=1.f/(m._44*view._44);
        float rows[4][3];
        for(unsigned j=0;j<4;++j)
            for(unsigned k=0;k<3;++k)
                rows[j][k]=scale*(m.m[j][0]*view.m[0][k]+m.m[j][1]*view.m[1][k]+
                           m.m[j][2]*view.m[2][k]+m.m[j][3]*view.m[3][k]);
        for(unsigned i=0;i<4;++i) {
            const auto &v=corner[i];
            auto axis=[&](unsigned k){return v.x*rows[0][k]+v.y*rows[1][k]+v.z*rows[2][k]+rows[3][k];};
            out[i==3?5:i]={axis(0),axis(1),axis(2),s.tint,v.u,v.v};
        }
        out[3]=out[0]; out[4]=out[2];
    }
    static HRESULT apply(IDirect3DDevice9 *d,const State &s){
        auto hr=d->SetTransform(D3DTS_WORLD,&s.world);
        auto color=d->SetRenderState(D3DRS_TEXTUREFACTOR,s.tint);
        return FAILED(hr)?hr:color;
    }
  public:
    State current;
    unsigned count=0;
    bool full() const { return count==capacity; }
    bool bound(IDirect3DVertexBuffer9 *p) const { return p && p==source; }
    bool open(IDirect3DDevice9 *d) {
        DWORD fvf=0,value=0;
        if(FAILED(d->GetFVF(&fvf)) || fvf!=0x102) return false;
        auto state=[&](D3DRENDERSTATETYPE key,DWORD wanted) {
            return SUCCEEDED(d->GetRenderState(key,&value)) && value==wanted;
        };
        auto stage=[&](unsigned i,D3DTEXTURESTAGESTATETYPE key,DWORD wanted){
            return SUCCEEDED(d->GetTextureStageState(i,key,&value)) && value==wanted;
        };
        if(!state(D3DRS_FOGENABLE,FALSE) || !state(D3DRS_LIGHTING,FALSE) ||
           !state(D3DRS_ZWRITEENABLE,FALSE) || !state(D3DRS_ALPHABLENDENABLE,TRUE) ||
           !state(D3DRS_SPECULARENABLE,FALSE) || !state(D3DRS_CLIPPLANEENABLE,0) ||
           !state(D3DRS_VERTEXBLEND,D3DVBF_DISABLE) || !state(D3DRS_INDEXEDVERTEXBLENDENABLE,FALSE) ||
           !state(D3DRS_FILLMODE,D3DFILL_SOLID) || !state(D3DRS_SHADEMODE,D3DSHADE_GOURAUD) ||
           !stage(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1) || !stage(0,D3DTSS_COLORARG1,D3DTA_TEXTURE) ||
           !stage(0,D3DTSS_ALPHAOP,D3DTOP_MODULATE) || !stage(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE) ||
           !stage(0,D3DTSS_ALPHAARG2,D3DTA_TFACTOR) || !stage(0,D3DTSS_TEXCOORDINDEX,0) ||
           !stage(0,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_DISABLE) ||
           !stage(0,D3DTSS_RESULTARG,D3DTA_CURRENT) || !stage(1,D3DTSS_COLOROP,D3DTOP_DISABLE))return false;
        Com<IDirect3DVertexShader9> vs;
        Com<IDirect3DPixelShader9> ps;
        Com<IDirect3DVertexBuffer9> stream;
        UINT off=0,stride=0;
        D3DVERTEXBUFFER_DESC desc{};
        particle_buffer::Snapshot data;
        DWORD bytes=sizeof(data);
        if(FAILED(d->GetVertexShader(vs.out())) || vs.p || FAILED(d->GetPixelShader(ps.out())) || ps.p ||
           FAILED(d->GetTransform(D3DTS_VIEW,&view)) || !affine(view) ||
           FAILED(d->GetTransform(D3DTS_WORLD,&current.world)) || !affine(current.world) ||
           FAILED(d->GetRenderState(D3DRS_TEXTUREFACTOR,&current.tint)) ||
           FAILED(d->GetStreamSource(0,stream.out(),&off,&stride)) || !stream.p || off || stride!=sizeof(Point) ||
           FAILED(stream->GetDesc(&desc)) || desc.Size!=sizeof(corner) || desc.FVF!=fvf ||
           (desc.Pool!=D3DPOOL_SYSTEMMEM && desc.Pool!=D3DPOOL_MANAGED) || desc.Usage!=D3DUSAGE_WRITEONLY ||
           FAILED(stream->GetPrivateData(particle_buffer::Tag,&data,&bytes)) ||
           bytes!=sizeof(data) || data.size!=sizeof(corner))return false;
        memcpy(corner,data.bytes.data(),sizeof(corner));
        source=stream.p;
        return true;
    }
    bool append(){
        if(!affine(current.world) || full())return false;
        command[count++]=current;
        return true;
    }
    HRESULT finish(IDirect3DDevice9 *d,DWORD &saved) {
        const unsigned n=count;
        count=0;
        if(!n)return D3D_OK;
        bool sent=false;
        if(n>=3) {
            for(unsigned i=0;i<n;++i)expand(command[i],vertices+6*i);
            D3DMATRIX id{};
            id._11=id._22=id._33=id._44=1;
            source->AddRef();
            sent=SUCCEEDED(d->SetTransform(D3DTS_VIEW,&id)) &&
                 SUCCEEDED(d->SetTransform(D3DTS_WORLD,&id)) &&
                 SUCCEEDED(d->SetTextureStageState(0,D3DTSS_ALPHAARG2,D3DTA_DIFFUSE)) &&
                 SUCCEEDED(d->SetFVF(0x142)) &&
                 SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,2*n,vertices,sizeof(Vertex)));
            auto stream=d->SetStreamSource(0,source,0,sizeof(Point));
            source->Release();
            auto format=d->SetFVF(0x102);
            auto alpha=d->SetTextureStageState(0,D3DTSS_ALPHAARG2,D3DTA_TFACTOR);
            auto camera=d->SetTransform(D3DTS_VIEW,&view);
            if(FAILED(stream)||FAILED(format)||FAILED(alpha)||FAILED(camera)){
                apply(d,current);
                return D3DERR_DRIVERINTERNALERROR;
            }
        }
        HRESULT hr=D3D_OK;
        if(sent) {
            saved+=n-1;
            fanStats.nativeSaved+=n-1;
        }
        else for(unsigned i=0;i<n && SUCCEEDED(hr);++i){
            hr=apply(d,command[i]);
            if(SUCCEEDED(hr))hr=particle_buffer::drawSystemFan(d);
        }
        auto end=apply(d,current);
        return FAILED(hr)?hr:end;
    }
};
}
