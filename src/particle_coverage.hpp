#pragma once
#include "draw_call.hpp"

// Accumulate the visible light of world particles with the client's blend
// factors and live depth test. Never derive coverage from scene brightness.
class ParticleCoverage {
    IDirect3DDevice9 *device_;
    Com<IDirect3DTexture9> texture_;
    Com<IDirect3DSurface9> surface_, samples_;
    D3DSURFACE_DESC desc_{};
    bool used_=false, failed_=false, mrt_=false, bound_=false;
    bool skills_=false, mist_=false;
    UINT slots_=0;
    DWORD write_=0;

    bool prepare(IDirect3DSurface9 *world) {
        if (used_) return true;
        if (failed_) return false;
        failed_=true;
        D3DSURFACE_DESC d{};
        if (FAILED(world->GetDesc(&d))) return false;
        if (!surface_.p || d.Width!=desc_.Width || d.Height!=desc_.Height ||
            d.Format!=desc_.Format || d.MultiSampleType!=desc_.MultiSampleType ||
            d.MultiSampleQuality!=desc_.MultiSampleQuality) {
            release();
            D3DCAPS9 caps{};
            if (FAILED(device_->GetDeviceCaps(&caps))) return false;
            slots_=std::min(4u,UINT(caps.NumSimultaneousRTs));
            mrt_=slots_>=2 && d.MultiSampleType==D3DMULTISAMPLE_NONE &&
                 (d.Format==D3DFMT_X8R8G8B8 || d.Format==D3DFMT_A8R8G8B8) &&
                 (caps.PrimitiveMiscCaps&D3DPMISCCAPS_MRTPOSTPIXELSHADERBLENDING) &&
                 (caps.PrimitiveMiscCaps&D3DPMISCCAPS_INDEPENDENTWRITEMASKS);
            if (FAILED(device_->CreateTexture(d.Width,d.Height,1,D3DUSAGE_RENDERTARGET,D3DFMT_A8R8G8B8,
                                              D3DPOOL_DEFAULT,texture_.out(),nullptr)) ||
                FAILED(texture_->GetSurfaceLevel(0,surface_.out())) ||
                (d.MultiSampleType!=D3DMULTISAMPLE_NONE &&
                 FAILED(device_->CreateRenderTarget(d.Width,d.Height,D3DFMT_A8R8G8B8,d.MultiSampleType,
                                                     d.MultiSampleQuality,FALSE,samples_.out(),nullptr)))) {
                release();
                return false;
            }
            desc_=d;
        }
        if (FAILED(device_->ColorFill(target(),nullptr,0))) return false;
        failed_=false;
        used_=true;
        return true;
    }
    IDirect3DSurface9 *target() const { return samples_.p ? samples_.p : surface_.p; }
    void release() {
        samples_.out();
        surface_.out();
        texture_.out();
        desc_={};
    }
  public:
    explicit ParticleCoverage(IDirect3DDevice9 *d):device_(d){}
    void reset() {
        unbind();
        release();
        skills_=mist_=used_=failed_=false;
    }
    void beginFrame(bool enabled) {
        unbind();
        // A Present followed by a full Clear starts two epochs before the
        // next particle. Keep the allocation across these empty intervals.
        if (!enabled) release();
        skills_=mist_=used_=failed_=false;
    }
    size_t bytes() const {
        return size_t(desc_.Width)*desc_.Height*4*(1+UINT(desc_.MultiSampleType));
    }
    bool available(IDirect3DSurface9 *world) {
        DWORD write=0;
        if (!world || FAILED(device_->GetRenderState(D3DRS_COLORWRITEENABLE,&write)) ||
            (write&7)!=7 || !prepare(world)) return false;
        for (UINT i=1;i<slots_;++i) {
            Com<IDirect3DSurface9> other;
            const HRESULT result=device_->GetRenderTarget(i,other.out());
            if (other.p || (FAILED(result) && result!=D3DERR_NOTFOUND)) return false;
        }
        return true;
    }
    bool bind() {
        if (!mrt_ || FAILED(device_->GetRenderState(D3DRS_COLORWRITEENABLE1,&write_)) ||
            FAILED(device_->SetRenderTarget(1,surface_))) return false;
        bound_=true;
        if (FAILED(device_->SetRenderState(D3DRS_COLORWRITEENABLE1,7))) {
            unbind();
            return false;
        }
        skills_=true;
        return true;
    }
    void unbind() {
        if (!bound_) return;
        device_->SetRenderTarget(1,nullptr);
        device_->SetRenderState(D3DRS_COLORWRITEENABLE1,write_);
        bound_=false;
    }
    // DX9 cannot rely on simultaneous blending with MSAA. Replay immediately,
    // before borrowed UP data or dynamic vertex buffers can change.
    void replay(IDirect3DSurface9 *world,DrawCall draw,bool mist=false) {
        D3DVIEWPORT9 vp{};
        RECT rect{};
        DWORD stencil=0,write=0;
        if (FAILED(device_->GetRenderState(D3DRS_STENCILENABLE,&stencil)) || stencil ||
            FAILED(device_->GetRenderState(D3DRS_COLORWRITEENABLE,&write)) ||
            FAILED(device_->GetViewport(&vp)) || FAILED(device_->GetScissorRect(&rect)) ||
            FAILED(device_->SetRenderTarget(0,target()))) return;
        if (SUCCEEDED(device_->SetViewport(&vp)) && SUCCEEDED(device_->SetScissorRect(&rect)) &&
            SUCCEEDED(device_->SetRenderState(D3DRS_COLORWRITEENABLE,mist?D3DCOLORWRITEENABLE_ALPHA:7)) &&
            SUCCEEDED(draw())) {
            if (mist) mist_=true;
            else skills_=true;
        }
        device_->SetRenderState(D3DRS_COLORWRITEENABLE,write);
        device_->SetRenderTarget(0,world);
        device_->SetViewport(&vp);
        device_->SetScissorRect(&rect);
    }
    ParticleMasks resolve() {
        if (!used_ || bound_) return {};
        if (samples_.p && FAILED(device_->StretchRect(samples_,nullptr,surface_,nullptr,D3DTEXF_NONE)))
            return {};
        return {skills_?texture_.p:nullptr,mist_?texture_.p:nullptr};
    }
};
