#include "common.hpp"
#include "mod_update.hpp"
#include "settings.hpp"
#include "version.hpp"
#include "state_guard.hpp"
#include "generated/shaders.hpp"
#include "refinement_preview.hpp"
#include "skate_preview.hpp"
#include "particle_buffer.hpp"
#include "scene_tags.hpp"
#include "gdiplus_compat.hpp"
#include <cstdio>
#include <cstring>
#include <psapi.h>

namespace {
int failures=0;
bool previewSand=false;
DWORD previewTerrain=0, previewFog=0;
bool previewWind=false;
bool Check(bool ok,const char* name) { printf("%s: %s\n",ok?"PASS":"FAIL",name); if(!ok)++failures; return ok; }
LRESULT CALLBACK Wnd(HWND h,UINT m,WPARAM w,LPARAM l) {
    if(m==WM_CLOSE){DestroyWindow(h);return 0;}
    if(m==WM_DESTROY){PostQuitMessage(0);return 0;}
    return DefWindowProcW(h,m,w,l);
}
std::wstring Directory() {
    wchar_t path[32768]{};GetModuleFileNameW(nullptr,path,32768);std::wstring p(path);
    return p.substr(0,p.find_last_of(L"\\/")+1);
}
void Pump() {MSG msg;while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){TranslateMessage(&msg);DispatchMessageW(&msg);}}
SIZE_T PrivateBytes() {
    PROCESS_MEMORY_COUNTERS_EX counters{};counters.cb=sizeof(counters);
    GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),sizeof(counters));
    return counters.PrivateUsage;
}
DWORD Sample(IDirect3DDevice9* dev,IDirect3DSurface9* source,UINT x,UINT y) {
    D3DSURFACE_DESC d{};source->GetDesc(&d);Com<IDirect3DSurface9> copy;
    if(FAILED(dev->CreateOffscreenPlainSurface(d.Width,d.Height,d.Format,D3DPOOL_SYSTEMMEM,copy.out(),nullptr)))return 0;
    if(FAILED(dev->GetRenderTargetData(source,copy)))return 0;
    D3DLOCKED_RECT l{};if(FAILED(copy->LockRect(&l,nullptr,D3DLOCK_READONLY)))return 0;
    DWORD pixel=*reinterpret_cast<DWORD*>(static_cast<BYTE*>(l.pBits)+y*l.Pitch+x*4);
    copy->UnlockRect();return pixel&0xffffff;
}
void Hotkey(HWND window,bool right,bool repeat=false,bool release=true) {
    BYTE previous[256]{},keys[256]{};GetKeyboardState(previous);
    keys[VK_SHIFT]=0x80;keys[right?VK_RSHIFT:VK_LSHIFT]=0x80;keys[VK_RETURN]=0x80;
    SetKeyboardState(keys);
    SendMessageW(window,WM_KEYDOWN,VK_RETURN,1 | (repeat?(1LL<<30):0));
    if(release)SendMessageW(window,WM_KEYUP,VK_RETURN,static_cast<LPARAM>(0xC0000001u));
    SendMessageW(window,WM_CHAR,'\r',1);
    SetKeyboardState(previous);
}
void EffectsHotkey(HWND window) {
    BYTE previous[256]{},keys[256]{};GetKeyboardState(previous);
    keys[VK_SHIFT]=keys[VK_RSHIFT]=0x80;SetKeyboardState(keys);
    SendMessageW(window,WM_KEYDOWN,VK_F12,1);
    SendMessageW(window,WM_KEYUP,VK_F12,static_cast<LPARAM>(0xC0000001u));
    SetKeyboardState(previous);
}
bool Screenshot(IDirect3DDevice9* dev,IDirect3DSurface9* source,const wchar_t* path) {
    D3DSURFACE_DESC d{};source->GetDesc(&d);
    Com<IDirect3DSurface9> copy;
    if(FAILED(dev->CreateOffscreenPlainSurface(d.Width,d.Height,d.Format,D3DPOOL_SYSTEMMEM,copy.out(),nullptr)))return false;
    if(FAILED(dev->GetRenderTargetData(source,copy)))return false;
    D3DLOCKED_RECT lock{};if(FAILED(copy->LockRect(&lock,nullptr,D3DLOCK_READONLY)))return false;
    Gdiplus::GdiplusStartupInput input;ULONG_PTR token=0;Gdiplus::GdiplusStartup(&token,&input,nullptr);
    UINT count=0,size=0;Gdiplus::GetImageEncodersSize(&count,&size);std::vector<unsigned char> data(size);
    auto* enc=reinterpret_cast<Gdiplus::ImageCodecInfo*>(data.data());Gdiplus::GetImageEncoders(count,size,enc);
    CLSID png{};for(UINT i=0;i<count;++i)if(wcscmp(enc[i].MimeType,L"image/png")==0)png=enc[i].Clsid;
    bool ok=false;
    {Gdiplus::Bitmap image(d.Width,d.Height,lock.Pitch,PixelFormat32bppRGB,(BYTE*)lock.pBits);ok=image.Save(path,&png,nullptr)==Gdiplus::Ok;}
    Gdiplus::GdiplusShutdown(token);copy->UnlockRect();return ok;
}
// Deliberately desaturate the world. The ring and spark should retain
// their colors even with optional styling disabled and no catalog entry.
bool ParticleFrame(IDirect3DDevice9 *d, bool visible, DWORD background=0xff1a3456) {
    Com<IDirect3DTexture9> art;
    if (FAILED(d->CreateTexture(128,128,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,art.out(),nullptr))) return false;
    D3DLOCKED_RECT lock{};
    if (FAILED(art->LockRect(0,&lock,nullptr,0))) return false;
    for (int y=0;y<128;++y) for (int x=0;x<128;++x) {
        float u=x-63.5f,v=y-63.5f,r=std::hypot(u,v);
        float ring=std::exp(-std::pow((r-44)*.35f,2.f));
        float spark=std::exp(-r*.08f)*std::exp(-std::min(std::abs(u),std::abs(v))*.25f);
        DWORD shade=DWORD(255*std::max(ring,spark));
        reinterpret_cast<DWORD*>(static_cast<BYTE*>(lock.pBits)+lock.Pitch*y)[x]=0xff000000|shade*0x010101;
    }
    art->UnlockRect(0);
    if (FAILED(d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,background,1,0)) ||
        FAILED(d->BeginScene())) return false;
    D3DMATRIX id{};
    id._11=id._22=id._33=id._44=1;
    auto p=id;p._34=1;p._43=-.1f;p._44=0;
    auto world=id,view=id;
    if(previewWind) {
        world._41=5262;world._42=70;world._43=9044;
        view._41=-world._41;view._42=-world._42;view._43=-world._43;
    }
    d->SetTransform(D3DTS_WORLD,&world);d->SetTransform(D3DTS_VIEW,&view);d->SetTransform(D3DTS_PROJECTION,&p);
    d->SetRenderState(D3DRS_ZENABLE,TRUE);d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
    d->SetRenderState(D3DRS_LIGHTING,FALSE);d->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
    d->SetTexture(0,nullptr);
    d->SetFVF(D3DFVF_XYZ|D3DFVF_DIFFUSE);
    struct V {float x,y,z;DWORD color;};
    V marker[]={{3,3,1,0xffffffff},{4,3,1,0xffffffff},{3,4,1,0xffffffff}};
    bool ok=SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,1,marker,sizeof(V)));
    if (previewTerrain) {
        // Terrain fog only, with no tagged sand emitter in the scene.
        struct Ground {float x,y,z,nx,ny,nz,u,v,s,t;};
        Ground ground[]={{3,3,1},{4,3,1},{3,4,1}};
        ok &= SUCCEEDED(art->SetPrivateData(MaterialTag,&previewTerrain,sizeof(previewTerrain),0));
        d->SetTexture(0,art);
        d->SetFVF(0x212);
        d->SetRenderState(D3DRS_FOGENABLE,previewFog!=0);
        d->SetRenderState(D3DRS_FOGVERTEXMODE,D3DFOG_LINEAR);
        d->SetRenderState(D3DRS_FOGCOLOR,previewFog);
        ok &= SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,1,ground,sizeof(Ground)));
        d->SetRenderState(D3DRS_FOGENABLE,FALSE);
        d->SetRenderState(D3DRS_FOGVERTEXMODE,D3DFOG_NONE);
    }
    if (visible) {
        d->SetFVF(D3DFVF_XYZ|D3DFVF_DIFFUSE|D3DFVF_TEX1);
        d->SetTexture(0,art);
        d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
        d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_ONE);
        d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_MODULATE);
        d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
        d->SetTextureStageState(0,D3DTSS_COLORARG2,D3DTA_DIFFUSE);
        struct Q {float x,y,z;DWORD color;float u,v;};
        for (int i=0;i<2;++i) {
            const float x=i-.5f;
            DWORD c=i?0xff1040ff:0xffff7508;
            Q q[]={{x-.5f,.8f,1,c,0,0},{x+.5f,.8f,1,c,1,0},{x-.5f,-.8f,1,c,0,1},{x+.5f,-.8f,1,c,1,1}};
            ok &= SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,q,sizeof(Q)));
        }
        if (previewSand) {
            // A separate tagged sprite exercises the same draw boundary as a desert emitter.
            Com<IDirect3DTexture9> dust;
            DWORD tag=2;
            if (FAILED(d->CreateTexture(128,128,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,dust.out(),nullptr)))
                return false;
            dust->SetPrivateData(SfxTag,&tag,sizeof(tag),0);
            dust->SetPrivateData(SandTag,&tag,sizeof(tag),0);
            d->SetTexture(0,dust);
            Q puff[]={{-.1f,.1f,1,0,0,0},{.1f,.1f,1,0,1,0},{-.1f,-.1f,1,0,0,1},{.1f,-.1f,1,0,1,1}};
            ok &= SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,puff,sizeof(Q)));
            d->SetTexture(0,art);
        }
        if (previewWind) {
            // Neither size nor blend state identifies a native wind object.
            d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
            d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG2);
            d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
            d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE);
            constexpr DWORD green=0xff00ff00;
            Q quad[]={{-.12f,.1f,0,green,0,0},{.12f,.1f,0,green,1,0},
                      {-.12f,-.1f,0,green,0,1},{.12f,-.1f,0,green,1,1}};
            for(float size : {4.f,1.f}) {
                auto sprite=world;
                sprite._11=sprite._22=size;
                sprite._41+=size>1?-.6f:.6f;sprite._43+=1;
                d->SetTransform(D3DTS_WORLD,&sprite);
                ok &= SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(Q)));
            }
            d->SetTransform(D3DTS_WORLD,&world);
            d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_ONE);
            d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_MODULATE);
        }
        // Same geometry and blend as the skills, but the center ring is an
        // elemental weapon ribbon. It must keep the world's normal grading.
        DWORD ribbon=9;
        ok &= SUCCEEDED(art->SetPrivateData(SfxTag,&ribbon,sizeof(ribbon),0));
        const DWORD cyan=0xff12ecff;
        Q gear[]={{-.2f,.32f,1,cyan,0,0},{.2f,.32f,1,cyan,1,0},
                  {-.2f,-.32f,1,cyan,0,1},{.2f,-.32f,1,cyan,1,1}};
        ok &= SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,gear,sizeof(Q)));
    }
    d->SetTexture(0,nullptr);
    d->SetRenderState(D3DRS_ZENABLE,FALSE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
    d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
    d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE);
    d->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE);
    struct H {float x,y,z,w;DWORD c;};
    H hud[]={{4,4,0,1,0xff22cc77},{40,4,0,1,0xff22cc77},{4,16,0,1,0xff22cc77},{40,16,0,1,0xff22cc77}};
    ok &= SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,hud,sizeof(H)));
    return SUCCEEDED(d->EndScene()) && ok;
}
// Close layers of armor against a cyan aura. Keep the receiver uniform so
// any dark bands between the overlapping edges come from scene processing.
bool OcclusionFrame(IDirect3DDevice9 *d) {
    D3DMATRIX id{};
    id._11=id._22=id._33=id._44=1;
    auto projection=id;
    projection._11=1.1f;projection._22=1.76f;
    projection._33=200.f/199.9f;projection._34=1;projection._43=-.1f*projection._33;projection._44=0;
    if(FAILED(d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xff88aacc,1,0)) ||
       FAILED(d->BeginScene()))return false;
    d->SetTransform(D3DTS_WORLD,&id);
    d->SetTransform(D3DTS_VIEW,&id);
    d->SetTransform(D3DTS_PROJECTION,&projection);
    d->SetFVF(D3DFVF_XYZ|D3DFVF_DIFFUSE);
    d->SetRenderState(D3DRS_LIGHTING,FALSE);
    d->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
    d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE);
    auto strip=[&](float x,float width,float slope,float z,DWORD color) {
        struct V {float x,y,z;DWORD color;};
        const float k=z/352.f;
        const V v[]={{x*k,.5f*z,z,color},{(x+width)*k,.5f*z,z,color},
                     {(x+slope)*k,-.5f*z,z,color},{(x+slope+width)*k,-.5f*z,z,color}};
        return SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,v,sizeof(V)));
    };
    bool ok=strip(-300,280,0,2.2f,0xff387894) && strip(-20,290,0,2.2f,0xff60d8fc);
    for(int i=0;i<4;++i)
        ok &= strip(-278.f+i*62,38,66,1.96f,0xff32547c);
    ok &= strip(65,118,60,1.96f,0xff32547c);
    // A coplanar highlight only 20 code values above the surrounding armor.
    ok &= strip(118,22,44,1.96f,0xff466890);
    return SUCCEEDED(d->EndScene()) && ok && SUCCEEDED(d->Present(nullptr,nullptr,nullptr,nullptr));
}
void Scene(IDirect3DDevice9* dev,IDirect3DSurface9* surface,UINT width,UINT height) {
    dev->ColorFill(surface,nullptr,D3DCOLOR_XRGB(35,39,57));
    // A repeatable stylized scene for checking bloom, color, and the overlay.
    for(int i=0;i<12;++i){
        RECT r{LONG(i*width/12),LONG(height*.60f-(i%4)*25),LONG((i+1)*width/12+2),LONG(height)};
        dev->ColorFill(surface,&r,D3DCOLOR_XRGB(38+i*4,44+i*3,65+i*5));
    }
    RECT moon{LONG(width*.77f),45,LONG(width*.77f+46),91};
    dev->ColorFill(surface,&moon,D3DCOLOR_XRGB(249,232,255));
    // A real world draw (fully clipped) distinguishes this frame from UI-only screens.
    StateGuard state(dev);
    if(state.valid()){
        state.isolateTargets();dev->SetRenderTarget(0,surface);
        if(SUCCEEDED(dev->BeginScene())){
            D3DMATRIX identity{};identity._11=identity._22=identity._33=identity._44=1;
            auto perspective=identity;perspective._33=perspective._34=1;perspective._43=-.1f;perspective._44=0;
            dev->SetTransform(D3DTS_WORLD,&identity);dev->SetTransform(D3DTS_VIEW,&identity);dev->SetTransform(D3DTS_PROJECTION,&perspective);
            dev->SetVertexShader(nullptr);dev->SetPixelShader(nullptr);dev->SetFVF(D3DFVF_XYZ|D3DFVF_DIFFUSE);
            dev->SetRenderState(D3DRS_LIGHTING,FALSE);dev->SetRenderState(D3DRS_ZENABLE,TRUE);dev->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
            struct V{float x,y,z;DWORD color;};V marker[]={{3,3,.5f,0xffffffff},{4,3,.5f,0xffffffff},{3,4,.5f,0xffffffff}};
            dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST,1,marker,sizeof(V));dev->EndScene();
        }
    }
}
bool ParticleFanSubmission(IDirect3DDevice9 *d, DWORD fvf) {
    StateGuard saved(d);
    if (!saved.valid())
        return false;
    Com<IDirect3DSurface9> target, read;
    Com<IDirect3DVertexBuffer9> fan, other;
    Com<IDirect3DIndexBuffer9> indices;
    const UINT stride = fvf == 0x102 ? 20 : 24;
    if (FAILED(d->CreateRenderTarget(32, 32, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, target.out(),
                                     nullptr)) ||
        FAILED(d->CreateOffscreenPlainSurface(32, 32, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, read.out(),
                                              nullptr)) ||
        FAILED(d->CreateVertexBuffer(4 * stride, D3DUSAGE_WRITEONLY, fvf, D3DPOOL_SYSTEMMEM, fan.out(),
                                     nullptr)) ||
        FAILED(d->CreateVertexBuffer(4 * stride, D3DUSAGE_WRITEONLY, fvf, D3DPOOL_SYSTEMMEM, other.out(),
                                     nullptr)) ||
        FAILED(d->CreateIndexBuffer(12, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, indices.out(),
                                    nullptr)))
        return false;
    saved.isolateTargets();
    d->SetDepthStencilSurface(nullptr);
    d->SetRenderTarget(0, target);
    D3DMATRIX identity{};
    identity._11 = identity._22 = identity._33 = identity._44 = 1;
    for (auto state : {D3DTS_WORLD, D3DTS_VIEW, D3DTS_PROJECTION})
        d->SetTransform(state, &identity);
    d->SetVertexShader(nullptr);
    d->SetPixelShader(nullptr);
    d->SetFVF(fvf);
    d->SetRenderState(D3DRS_ZENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_LIGHTING, FALSE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetRenderState(D3DRS_TEXTUREFACTOR, 0xff6497ca);
    d->SetTexture(0, nullptr);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, fvf == 0x142 ? D3DTA_DIFFUSE : D3DTA_TFACTOR);
    d->SetIndices(indices);
    auto bound = [&](IDirect3DVertexBuffer9 *expected) {
        Com<IDirect3DVertexBuffer9> stream;
        Com<IDirect3DIndexBuffer9> current;
        UINT start = 9, actualStride = 0;
        return SUCCEEDED(d->GetStreamSource(0, stream.out(), &start, &actualStride)) &&
               stream.p == expected && start == 0 && actualStride == stride &&
               SUCCEEDED(d->GetIndices(current.out())) && current.p == indices.p;
    };
    std::array<BYTE, 96> data{};
    for (UINT i = 0; i < 4; i++) {
        const float xyz[] = {i == 1 || i == 2 ? .8f : -.8f, i < 2 ? .8f : -.8f, .5f};
        std::memcpy(data.data() + i * stride, xyz, sizeof(xyz));
        const DWORD color = 0xff286dc5u + i * 0x001d0a07u;
        if (fvf == 0x142)
            std::memcpy(data.data() + i * stride + 12, &color, sizeof(color));
    }
    using Pixels = std::array<DWORD, 32 * 32>;
    auto render = [&](bool immediate, Pixels &pixels) {
        if (FAILED(d->SetStreamSource(0, fan, 0, stride)) ||
            FAILED(d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff0c202a, 1, 0)) || FAILED(d->BeginScene()))
            return false;
        const auto hr = immediate ? d->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, 2, data.data(), stride)
                                  : d->DrawPrimitive(D3DPT_TRIANGLEFAN, 0, 2);
        const auto end = d->EndScene();
        if (FAILED(hr) || FAILED(end) || (!immediate && !bound(fan)) ||
            FAILED(d->GetRenderTargetData(target, read)))
            return false;
        D3DLOCKED_RECT lock{};
        if (FAILED(read->LockRect(&lock, nullptr, D3DLOCK_READONLY)))
            return false;
        for (UINT y = 0; y < 32; y++)
            std::memcpy(pixels.data() + 32 * y, static_cast<BYTE *>(lock.pBits) + y * lock.Pitch,
                        32 * sizeof(DWORD));
        return SUCCEEDED(read->UnlockRect());
    };
    Pixels initial{}, reference{}, actual{};
    for (bool partial : {false, true}) {
        if (partial) {
            const float moved = .45f;
            std::memcpy(data.data(), &moved, sizeof(moved));
        }
        const UINT bytes = partial ? sizeof(float) : 4 * stride;
        void *write = nullptr;
        if (FAILED(fan->Lock(0, bytes, &write, 0)))
            return false;
        std::memcpy(write, data.data(), bytes);
        if (FAILED(fan->Unlock()) || !render(true, reference) || !render(false, actual) ||
            reference != actual || (actual[16 * 32 + 16] & 0xffffffu) == 0x0c202a)
            return false;
        if (partial && actual == initial)
            return false;
        initial = actual;
    }
    // Restore a complete upload, then ensure our internal stream restore is
    // never recorded into the client's custom state block.
    void *write = nullptr;
    if (FAILED(fan->Lock(0, 0, &write, 0)))
        return false;
    std::memcpy(write, data.data(), 4 * stride);
    if (FAILED(fan->Unlock()) || FAILED(d->BeginScene()) || FAILED(d->BeginStateBlock()))
        return false;
    d->SetRenderState(D3DRS_TEXTUREFACTOR, 0xff8a919c);
    const HRESULT recordedDraw = d->DrawPrimitive(D3DPT_TRIANGLEFAN, 0, 2);
    Com<IDirect3DStateBlock9> block;
    const HRESULT recorded = d->EndStateBlock(block.out());
    const HRESULT end = d->EndScene();
    return SUCCEEDED(recordedDraw) && SUCCEEDED(recorded) && SUCCEEDED(end) &&
           SUCCEEDED(d->SetStreamSource(0, other, 0, stride)) && SUCCEEDED(block->Apply()) && bound(other);
}
}
int main(int argc,char** argv) {
    if (argc > 1 && (!strcmp(argv[1], "--update-contract") ||
                     !strcmp(argv[1], "--diagnostic-update-contract"))) {
        const auto dll = LoadLibraryW((Directory() + L"FENB.dll").c_str());
        if (!Check(dll != nullptr, "load local FENB module")) return 2;
        const auto describe = reinterpret_cast<mod_update::GetInfo>(GetProcAddress(dll, "FlyffMod_GetUpdateInfo"));
        if (!Check(describe != nullptr, "modloader update export")) return 2;
        mod_update::Info info{};
        info.abi = mod_update::Abi;
        Check(!describe(nullptr) && !describe(&info), "reject null and wrong descriptor size");
        info.size = sizeof(info);
        ++info.abi;
        Check(!describe(&info), "reject unknown update ABI");
        info.abi = mod_update::Abi;
        if (!strcmp(argv[1], "--diagnostic-update-contract")) {
            Check(!describe(&info) && !info.build, "diagnostic module declines enrollment");
        } else {
            Check(describe(&info) && info.size == sizeof(info) && info.abi == mod_update::Abi &&
                info.build == FENBUpdateBuild &&
                !wmemcmp(info.manifestUrl, mod_update::ManifestUrl, std::size(mod_update::ManifestUrl)),
                "release module advertises build and HTTPS manifest");
        }
        FreeLibrary(dll);
        return failures ? 1 : 0;
    }
    if(argc>1 && (!strcmp(argv[1],"--skate-preview") || !strcmp(argv[1],"--skate-capture")))
        return skate_preview::run(!strcmp(argv[1],"--skate-capture"),Wnd,Screenshot);
    if(argc>1 && (!strcmp(argv[1],"--refinement-preview") || !strcmp(argv[1],"--refinement-capture")))
        return RefinementPreview(!strcmp(argv[1],"--refinement-capture"));
    if(argc>1 && !strcmp(argv[1],"--refinement-day-capture"))
        return RefinementPreview(true,false,false,true);
    if(argc>1 && (!strcmp(argv[1],"--refinement-speed-preview") || !strcmp(argv[1],"--refinement-speed-capture")))
        return RefinementPreview(!strcmp(argv[1],"--refinement-speed-capture"),true);
    if(argc>1 && (!strcmp(argv[1],"--refinement-jump-preview") || !strcmp(argv[1],"--refinement-jump-capture")))
        return RefinementPreview(!strcmp(argv[1],"--refinement-jump-capture"),false,true);
    bool interactive=argc>1 && strcmp(argv[1],"--preview")==0;
    bool aaTest=argc>1 && strcmp(argv[1],"--aa-test")==0;
    bool aoTest=argc>1 && strcmp(argv[1],"--ao-test")==0;
    bool weatherTest=argc>1 && !strcmp(argv[1],"--weather-test");
    bool particleTest=weatherTest || (argc>1 && strcmp(argv[1],"--particle-test")==0);
    auto dir=Directory(); auto config=dir+L"FENB.ini";
    Settings saved;saved.load(config);
    Settings test; test.openOnStart=!aaTest && !aoTest;test.exposure=.12f;
    if(particleTest){
        test.openOnStart=test.bloom=test.preciseWaterDepth=test.water=false;
        test.saturation=0;test.smaa=true;
        if (weatherTest) {test.weatherFX=true;test.color=false;}
    }
    if(aoTest){
        test.bloom=test.color=false;
        test.preciseWaterDepth=false; // Exercise the non-NVAPI D16 path.
        test.ssao=test.sceneQuality=test.smaa=true;
        test.aoStrength=1.9f;test.aoRadius=1.3f;test.aoBias=.045f;test.aoDistance=200;
    }
    test.save(config);
    HMODULE dll=LoadLibraryW((dir+L"FENB.dll").c_str());
    if(!Check(dll!=nullptr,"load local proxy"))return 2;
    using Create=IDirect3D9*(WINAPI*)(UINT);
    wchar_t system[MAX_PATH]{};GetSystemDirectoryW(system,MAX_PATH);wcscat_s(system,L"\\d3d9.dll");
    const auto native=LoadLibraryExW(system,nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto create=reinterpret_cast<Create>(GetProcAddress(native,"Direct3DCreate9"));
    using Wrap=void(WINAPI*)(IDirect3D9**);
    const auto wrap=reinterpret_cast<Wrap>(GetProcAddress(dll,"FlyffMod_WrapDirect3D9"));
    if(!Check(wrap!=nullptr,"modloader factory filter")) return 3;
    Com<IDirect3D9> d3d;d3d.p=create(D3D_SDK_VERSION);wrap(&d3d.p);
    if(!Check(d3d.p!=nullptr,"Direct3DCreate9"))return 3;
    IUnknown* identity=nullptr;d3d->QueryInterface(IID_IUnknown,(void**)&identity);
    Check(identity==d3d.p,"root COM identity");Drop(identity);
    HINSTANCE instance=GetModuleHandleW(nullptr);
    WNDCLASSW wc{};wc.lpfnWndProc=Wnd;wc.hInstance=instance;wc.lpszClassName=L"FENBPreview";wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));RegisterClassW(&wc);
    HWND window=CreateWindowW(wc.lpszClassName,L"FENB — DX9 preview",WS_OVERLAPPEDWINDOW,80,70,1180,850,nullptr,nullptr,instance,nullptr);
    if(interactive)ShowWindow(window,SW_SHOWNORMAL);
    D3DPRESENT_PARAMETERS pp{};pp.Windowed=TRUE;pp.SwapEffect=(interactive||aaTest)?D3DSWAPEFFECT_DISCARD:D3DSWAPEFFECT_COPY;pp.hDeviceWindow=window;
    pp.BackBufferFormat=D3DFMT_X8R8G8B8;pp.BackBufferWidth=1160;pp.BackBufferHeight=800;pp.BackBufferCount=1;
    pp.PresentationInterval=D3DPRESENT_INTERVAL_IMMEDIATE;
    pp.EnableAutoDepthStencil=TRUE;pp.AutoDepthStencilFormat=D3DFMT_D16;
    if(aoTest||particleTest){pp.BackBufferWidth=640;pp.BackBufferHeight=400;}
    Com<IDirect3DDevice9> dev;
    HRESULT hr=d3d->CreateDevice(0,D3DDEVTYPE_HAL,window,D3DCREATE_HARDWARE_VERTEXPROCESSING,&pp,dev.out());
    if(FAILED(hr))hr=d3d->CreateDevice(0,D3DDEVTYPE_HAL,window,D3DCREATE_SOFTWARE_VERTEXPROCESSING,&pp,dev.out());
    if(!Check(SUCCEEDED(hr),"create DX9 device"))return 4;
    if(weatherTest) {
        previewSand=true;
        Com<IDirect3DSurface9> back;
        Check(SUCCEEDED(dev->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.out())) &&
              ParticleFrame(dev,true) && ParticleFrame(dev,true),"draw sand and skills before HUD");
        if(back.p) {
            DWORD sky=Sample(dev,back,125,344);
            Check((sky>>16)>(sky&255),"replace tagged desert effect with warm dust");
            Check(Sample(dev,back,10,10)==0x22cc77,"keep HUD outside WeatherFX");
            if(argc>2 && !strcmp(argv[2],"--capture"))
                Check(Screenshot(dev,back,L"FENB-weather.png"),"save weather preview");
            previewSand=false;
            Check(ParticleFrame(dev,true) && Sample(dev,back,125,344)==0x1a3456,
                  "leave other particles and clear skies alone");
            previewTerrain=4;
            previewFog=0xffdabf9e;
            Check(ParticleFrame(dev,true) && Sample(dev,back,125,344)==0x1a3456,
                  "ignore warm fog over ordinary beach sand");
            previewTerrain=4|BaharaSand;
            previewFog=0;
            Check(ParticleFrame(dev,true) && Sample(dev,back,125,344)==0x1a3456,
                  "do not start a storm from terrain alone");
            previewFog=0xffaaccdd;
            Check(ParticleFrame(dev,true) && Sample(dev,back,125,344)==0x1a3456,
                  "ignore cool fog over dunes");
            previewFog=0xffdabf9e;
            Check(ParticleFrame(dev,true) && ParticleFrame(dev,true),"draw desert haze without a sprite");
            sky=Sample(dev,back,125,344);
            Check((sky>>16)>(sky&255) && Sample(dev,back,10,10)==0x22cc77,
                  "replace Bahara haze and preserve HUD");
            if(argc>2 && !strcmp(argv[2],"--capture"))
                Check(Screenshot(dev,back,L"FENB-haze.png"),"save haze preview");
            previewWind=true;
            previewFog=0;
            previewTerrain=4;
            auto green=[](DWORD rgb){return ((rgb>>8)&255)>180 && (rgb>>16)<65 && (rgb&255)<65;};
            Check(ParticleFrame(dev,true) && green(Sample(dev,back,128,200)) &&
                  green(Sample(dev,back,512,200)), "keep shared smoke without a verified desert");
            previewTerrain=4|BaharaSand;
            Check(ParticleFrame(dev,true) && ParticleFrame(dev,true),"draw Bahara wind with fog disabled");
            Check(green(Sample(dev,back,128,200)) && green(Sample(dev,back,512,200)),
                  "preserve large and small unrelated sprites in the wind field");
            sky=Sample(dev,back,125,344);
            Check((sky>>16)>(sky&255) && Sample(dev,back,10,10)==0x22cc77,
                  "show moving sand at a placed wind source without warm fog");
            if(argc>2 && !strcmp(argv[2],"--capture"))
                Check(Screenshot(dev,back,L"FENB-wind.png"),"save wind preview");
        }
        Drop(back.p);Drop(dev.p);saved.save(config);
        return failures?1:0;
    }
    if(particleTest){
        Com<IDirect3DSurface9> back;
        Check(SUCCEEDED(dev->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.out())) &&
              ParticleFrame(dev,true),"draw additive particles before HUD");
        if(back.p){
            if(argc>2 && !strcmp(argv[2],"--capture"))
                Check(Screenshot(dev,back,L"FENB-particles.png"),"save particle preview");
            auto gray=[](DWORD c){return c && (c>>16)==(c&255) && ((c>>8)&255)==(c&255);};
            const DWORD hot=Sample(dev,back,270,200),cold=Sample(dev,back,590,200);
            Check((hot>>16)>(hot&255)+100 && (cold&255)>(cold>>16)+100,"retain gold and blue through grading and SMAA");
            const DWORD gear=Sample(dev,back,320,156),world=Sample(dev,back,320,80);
            Check(gray(world),"keep world grading outside particles");
            Check(gray(gear) && (gear&255)>(world&255)+40,"keep elemental weapon glow in the graded world beside skills");
            Check(Sample(dev,back,10,10)==0x22cc77,"keep HUD outside particle resolve");
            Check(ParticleFrame(dev,true,0xffdbbd94),"draw additive particles on bright sand");
            const DWORD blue=Sample(dev,back,590,200);
            Check((blue&255)>(blue>>16)+65,"keep a blue stroke distinct on bright sand");
            const DWORD additive=Sample(dev,back,320,156);
            Check(gray(additive) && Sample(dev,back,10,10)==0x22cc77,
                  "keep ordinary equipment grading without a directional light");
            if(argc>2 && !strcmp(argv[2],"--capture"))
                Check(Screenshot(dev,back,L"FENB-particles-day.png"),"save daylight particle preview");
            D3DLIGHT9 sun{};
            sun.Type=D3DLIGHT_DIRECTIONAL;
            sun.Direction={0,-1,0};
            sun.Diffuse={.85f,.85f,.85f,1};
            Check(SUCCEEDED(dev->SetLight(0,&sun)) && SUCCEEDED(dev->LightEnable(0,TRUE)) &&
                  ParticleFrame(dev,true,0xffdbbd94),"draw a sunlit elemental ribbon");
            const DWORD compensated=Sample(dev,back,320,156);
            Check(gray(compensated) && (compensated&255)+5<(additive&255),
                  "reduce daylight washout before world grading");
            Check(Sample(dev,back,590,200)==blue && Sample(dev,back,10,10)==0x22cc77,
                  "isolate elemental blending from skills and HUD");
            if(argc>2 && !strcmp(argv[2],"--capture"))
                Check(Screenshot(dev,back,L"FENB-particles-sun.png"),"save elemental daylight preview");
            dev->LightEnable(0,FALSE);
            Check(ParticleFrame(dev,false) && gray(Sample(dev,back,270,200)),"clear particle coverage on a new world");
        }
        Drop(back.p);Drop(dev.p);saved.save(config);
        return failures?1:0;
    }
    if(aoTest){
        D3DADAPTER_IDENTIFIER9 adapter{};
        d3d->GetAdapterIdentifier(0,0,&adapter);
        printf("AO preview adapter: %s\n",adapter.Description);
        Com<IDirect3DSurface9> back;
        Check(SUCCEEDED(dev->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.out())) &&
              OcclusionFrame(dev) && OcclusionFrame(dev),"draw layered AO scene");
        if(back.p){
            if(argc>2 && !strcmp(argv[2],"--capture"))
                Check(Screenshot(dev,back,L"FENB-ao.png"),"save AO preview");
            const DWORD contact=Sample(dev,back,125,200)&255, glow=Sample(dev,back,408,200)&255;
            printf("AO blue at contact %lu/148, aura %lu/252\n",contact,glow);
            Check(contact>=100 && contact<146,"retain contact shadow without blackening armor");
            Check(glow>=235,"preserve the bright aura beside the silhouette");
            unsigned blended=0;
            for(UINT y=197;y<=204;++y){
                DWORD blue=Sample(dev,back,460,y)&255;
                blended+=blue>125 && blue<143;
            }
            printf("SMAA intermediate samples on dim diagonal: %u/8\n",blended);
            Check(blended>=3,"smooth low-contrast steps under the aura");
            Check((Sample(dev,back,470,200)&255)==144,"retain the flat highlight interior");
        }
        Drop(back.p);Drop(dev.p);saved.save(config);
        return failures?1:0;
    }
    Com<IDirect3D9> parent;dev->GetDirect3D(parent.out());Check(parent.p==d3d.p,"GetDirect3D returns wrapped identity");Drop(parent.p);
    Com<IDirect3DTexture9> texture;
    Check(SUCCEEDED(dev->CreateTexture(16,16,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,texture.out(),nullptr)),"create wrapped texture");
    Com<IDirect3DDevice9> resourceDevice;texture->GetDevice(resourceDevice.out());
    Check(resourceDevice.p==dev.p,"resource GetDevice preserves wrapped identity");Drop(resourceDevice.p);
    Com<IDirect3DSurface9> level;texture->GetSurfaceLevel(0,level.out());
    Com<IDirect3DTexture9> container;level->GetContainer(IID_IDirect3DTexture9,(void**)container.out());
    Check(container.p==texture.p,"surface GetContainer preserves identity");Drop(container.p);Drop(level.p);
    bool bindingLifetime=true;
    for(unsigned i=0;i<96;++i) {
        Com<IDirect3DTexture9> transient;
        if(FAILED(dev->CreateTexture(4,4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,transient.out(),nullptr))) {bindingLifetime=false;break;}
        for(unsigned j=0;j<8;++j)bindingLifetime&=SUCCEEDED(dev->SetTexture(0,transient));
        Com<IDirect3DBaseTexture9> bound;
        bindingLifetime&=SUCCEEDED(dev->GetTexture(0,bound.out())) && bound.p==transient.p;
        bound.out();dev->SetTexture(0,nullptr);transient.out();
        bindingLifetime&=SUCCEEDED(dev->SetTexture(0,texture));
    }
    Check(bindingLifetime,"cached bindings retain COM identity across resource destruction and recreation");
    {
        Com<IDirect3DVertexBuffer9> fan;
        bool mirrored=SUCCEEDED(dev->CreateVertexBuffer(80,D3DUSAGE_WRITEONLY,0x102,D3DPOOL_SYSTEMMEM,fan.out(),nullptr));
        void *upload=nullptr;particle_buffer::Snapshot snapshot;DWORD size=sizeof(snapshot);
        mirrored=mirrored&&SUCCEEDED(fan->Lock(0,0,&upload,0));
        if(mirrored){memset(upload,0x5a,80);mirrored=SUCCEEDED(fan->Unlock())&&SUCCEEDED(fan->GetPrivateData(particle_buffer::Tag,&snapshot,&size))&&snapshot.size==80&&snapshot.bytes[79]==0x5a;}
        Check(mirrored,"native SFX fan upload mirrored through proxy without readback");
        if(mirrored){fan->Lock(0,20,&upload,0);memset(upload,0,20);fan->Unlock();size=sizeof(snapshot);Check(FAILED(fan->GetPrivateData(particle_buffer::Tag,&snapshot,&size)),"partial SFX fan mutation invalidates stale geometry");}
    }
    Check(ParticleFanSubmission(dev,0x102),"system-memory 80-byte particle fan matches immediate RGB and preserves bindings and state blocks");
    Check(ParticleFanSubmission(dev,0x142),"system-memory 96-byte colored fan matches immediate RGB after full and partial uploads");
    Com<IDirect3DSurface9> bb;dev->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,bb.out());
    Com<IDirect3DSwapChain9> chain;dev->GetSwapChain(0,chain.out());
    Com<IDirect3DDevice9> chainDevice;chain->GetDevice(chainDevice.out());Check(chainDevice.p==dev.p,"swap-chain device identity");Drop(chainDevice.p);
    auto recover=[&](){
        Drop(bb.p);Drop(chain.p);
        HRESULT cooperative=dev->TestCooperativeLevel();
        if(cooperative!=D3DERR_DEVICENOTRESET)return false;
        auto reset=pp;
        if(FAILED(dev->Reset(&reset)))return false;
        return SUCCEEDED(dev->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,bb.out())) &&
               SUCCEEDED(dev->GetSwapChain(0,chain.out()));
    };
    if(aaTest){
        unsigned resets=0;
        for(int samples:{2,4,8,-1,0}){
            DWORD quality=0;
            if(samples>0 && FAILED(d3d->CheckDeviceMultiSampleType(0,D3DDEVTYPE_HAL,pp.BackBufferFormat,
                                                   TRUE,D3DMULTISAMPLE_TYPE(samples),&quality)))continue;
            test.msaaSamples=samples;test.save(config);
            Sleep(550);
            Scene(dev,bb,1160,800);
            HRESULT result=dev->Present(nullptr,nullptr,nullptr,nullptr);
            Check(result==D3DERR_DEVICELOST,"MSAA requests host recovery after Present");
            if(result==D3DERR_DEVICELOST){Check(recover(),"host releases resources and resets MSAA");++resets;}
            D3DPRESENT_PARAMETERS actual{};if(chain.p)chain->GetPresentParameters(&actual);
            Check(actual.MultiSampleType==(samples>0?D3DMULTISAMPLE_TYPE(samples):D3DMULTISAMPLE_NONE),
                  "MSAA active samples match selected mode");
            Scene(dev,bb,1160,800);
            Check(SUCCEEDED(dev->Present(nullptr,nullptr,nullptr,nullptr)),"MSAA does not request repeated resets");
        }
        Check(resets>=3,"multiple live MSAA changes exercised");
        Drop(bb.p);Drop(chain.p);Drop(texture.p);Drop(dev.p);saved.save(config);
        return failures?1:0;
    }
    if(interactive){
        while(IsWindow(window)){
            Pump();
            if(!bb.p){recover();Sleep(8);continue;}
            Scene(dev,bb,1160,800);
            if(dev->Present(nullptr,nullptr,nullptr,nullptr)==D3DERR_DEVICELOST)recover();
            Sleep(8);
        }
        Drop(bb.p);Drop(chain.p);Drop(texture.p);Drop(dev.p);saved.save(config);return 0;
    }
    Com<IDirect3DSurface9> custom,depth;
    dev->CreateRenderTarget(320,200,D3DFMT_X8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,custom.out(),nullptr);
    dev->CreateDepthStencilSurface(320,200,D3DFMT_D16,D3DMULTISAMPLE_NONE,0,TRUE,depth.out(),nullptr);
    Com<IDirect3DPixelShader9> shader;dev->CreatePixelShader(ShaderComposite,shader.out());
    dev->SetRenderTarget(0,custom);dev->SetDepthStencilSurface(depth);
    D3DVIEWPORT9 vp{5,7,111,83,.1f,.9f};RECT rect{3,8,67,88};
    dev->SetViewport(&vp);dev->SetScissorRect(&rect);dev->SetRenderState(D3DRS_FILLMODE,D3DFILL_WIREFRAME);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);dev->SetRenderState(D3DRS_SRGBWRITEENABLE,TRUE);
    dev->SetPixelShader(shader);dev->SetTexture(0,texture);
    float constants[4]={.17f,.31f,.63f,.91f};dev->SetPixelShaderConstantF(0,constants,1);
    SIZE_T before=PrivateBytes();
    for(int frame=0;frame<4;++frame){Pump();Scene(dev,bb,pp.BackBufferWidth,pp.BackBufferHeight);hr=dev->Present(nullptr,nullptr,nullptr,nullptr);}
    printf("INFO: warm-up private commit delta at 1160x800 (effects + UI + driver): %.2f MiB\n",double(PrivateBytes()-before)/1048576.0);
    Check(SUCCEEDED(hr),"device Present with postprocessing and panel");
    DWORD state=0;dev->GetRenderState(D3DRS_FILLMODE,&state);Check(state==D3DFILL_WIREFRAME,"restore fill mode");
    dev->GetRenderState(D3DRS_ALPHABLENDENABLE,&state);Check(state==TRUE,"restore alpha blending");
    dev->GetRenderState(D3DRS_SRGBWRITEENABLE,&state);Check(state==TRUE,"restore sRGB state");
    D3DVIEWPORT9 gotVP{};dev->GetViewport(&gotVP);Check(memcmp(&vp,&gotVP,sizeof(vp))==0,"restore viewport");
    RECT gotRect{};dev->GetScissorRect(&gotRect);Check(EqualRect(&rect,&gotRect),"restore scissor");
    float gotConstants[4]{};dev->GetPixelShaderConstantF(0,gotConstants,1);Check(memcmp(constants,gotConstants,sizeof(constants))==0,"restore shader constants");
    Com<IDirect3DSurface9> gotTarget;dev->GetRenderTarget(0,gotTarget.out());Check(gotTarget.p==custom.p,"restore offscreen render target");Drop(gotTarget.p);
    dev->GetDepthStencilSurface(gotTarget.out());Check(gotTarget.p==depth.p,"restore depth surface");Drop(gotTarget.p);
    Com<IDirect3DBaseTexture9> gotTexture;dev->GetTexture(0,gotTexture.out());Check(gotTexture.p==texture.p,"restore texture binding");Drop(gotTexture.p);
    Com<IDirect3DPixelShader9> gotShader;dev->GetPixelShader(gotShader.out());Check(gotShader.p==shader.p,"restore pixel shader");Drop(gotShader.p);
    Check(Screenshot(dev,bb,(dir+L"FENB-panel.png").c_str()),"save actual DX9 panel screenshot");
    auto frameSample=[&](bool panel=false){Scene(dev,bb,pp.BackBufferWidth,pp.BackBufferHeight);dev->Present(nullptr,nullptr,nullptr,nullptr);return Sample(dev,bb,panel?540:316,panel?500:300);};
    // Sample the blank panel interior, away from rows that change on navigation.
    DWORD panelPixel=frameSample(true);
    Hotkey(window,true);DWORD hiddenPixel=frameSample(true);Check(hiddenPixel!=panelPixel,"Right Shift + Enter closes panel");
    Hotkey(window,false,false,false);Check(frameSample(true)==panelPixel,"Left Shift + Enter opens panel");
    Hotkey(window,false,true);Check(frameSample(true)==panelPixel,"Enter auto-repeat does not toggle panel");
    Hotkey(window,true);
    // Master state belongs to this running client, not external INI writes.
    EffectsHotkey(window);Sleep(500);frameSample();
    DWORD original=Sample(dev,bb,316,300);
    Check(original==0x232739,"disabled effects preserve source pixels");
    EffectsHotkey(window);Sleep(500);frameSample();
    test.enabled=false;test.bloom=false;test.color=true;test.exposure=1;test.save(config);Sleep(550);frameSample();
    DWORD graded=Sample(dev,bb,316,300);
    Check((graded&255)>(original&255),"shared exposure changes pixels without importing the master switch");
    test.color=false;test.bloom=true;test.threshold=.5f;test.bloomStrength=1;test.radius=2;test.save(config);Sleep(550);frameSample();
    DWORD glow=Sample(dev,bb,885,65);
    Check((glow&255)>(original&255),"bloom spreads outside bright geometry");
    Scene(dev,bb,pp.BackBufferWidth,pp.BackBufferHeight);
    Check(SUCCEEDED(chain->Present(nullptr,nullptr,nullptr,nullptr,0)),"implicit swap-chain Present");
    D3DPRESENT_PARAMETERS additionalParams=pp;additionalParams.BackBufferWidth=640;additionalParams.BackBufferHeight=480;
    Com<IDirect3DSwapChain9> additional;
    Check(SUCCEEDED(dev->CreateAdditionalSwapChain(&additionalParams,additional.out())),"create additional swap chain");
    if(additional.p){Com<IDirect3DSurface9> back;additional->GetBackBuffer(0,D3DBACKBUFFER_TYPE_MONO,back.out());Scene(dev,back,640,480);
        Check(SUCCEEDED(additional->Present(nullptr,nullptr,nullptr,nullptr,0)),"additional swap-chain Present");}
    Drop(additional.p);
    dev->SetRenderTarget(0,bb);dev->SetDepthStencilSurface(nullptr);dev->SetTexture(0,nullptr);dev->SetPixelShader(nullptr);
    Drop(custom.p);Drop(depth.p);Drop(shader.p);Drop(chain.p);Drop(bb.p);
    Hotkey(window,true); // Exercise font atlas / vertex buffer recreation with the panel visible.
    // COPY only permits one back buffer, so this deliberately fails Reset.
    auto invalid=pp;invalid.BackBufferCount=2;
    Check(FAILED(dev->Reset(&invalid)),"failed Reset handled");
    for(int i=0;i<6;++i){
        pp.BackBufferWidth=i%2?1160:1024;pp.BackBufferHeight=i%2?800:720;
        if(!Check(SUCCEEDED(dev->Reset(&pp)),"successful Reset / resize cycle"))break;
        Com<IDirect3DSurface9> current;dev->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,current.out());
        Scene(dev,current,pp.BackBufferWidth,pp.BackBufferHeight);
        Check(SUCCEEDED(dev->Present(nullptr,nullptr,nullptr,nullptr)),"draw after Reset");
        Check(Sample(dev,current,540,500)==panelPixel,"panel redraw after Reset");
    }
    Drop(texture.p);Drop(dev.p);
    Check(true,"device and UI teardown completed");
    using CreateEx=HRESULT(WINAPI*)(UINT,IDirect3D9Ex**);
    auto createEx=reinterpret_cast<CreateEx>(GetProcAddress(native,"Direct3DCreate9Ex"));
    using WrapEx=void(WINAPI*)(IDirect3D9Ex**);
    const auto wrapEx=reinterpret_cast<WrapEx>(GetProcAddress(dll,"FlyffMod_WrapDirect3D9Ex"));
    Check(wrapEx!=nullptr,"modloader Ex factory filter");
    Com<IDirect3D9Ex> ex;
    if(createEx&&SUCCEEDED(createEx(D3D_SDK_VERSION,ex.out()))){
        if(wrapEx) wrapEx(&ex.p);
        Com<IDirect3DDevice9Ex> dx;
        hr=ex->CreateDeviceEx(0,D3DDEVTYPE_HAL,window,D3DCREATE_HARDWARE_VERTEXPROCESSING,&pp,nullptr,dx.out());
        if(Check(SUCCEEDED(hr),"CreateDeviceEx")){
            Com<IDirect3DSurface9> back;dx->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.out());Scene(dx,back,pp.BackBufferWidth,pp.BackBufferHeight);
            Check(SUCCEEDED(dx->PresentEx(nullptr,nullptr,nullptr,nullptr,0)),"PresentEx");Drop(back.p);
            Check(SUCCEEDED(dx->ResetEx(&pp,nullptr)),"ResetEx");
        }
    }else puts("SKIP: DX9Ex unavailable");
    DestroyWindow(window);saved.save(config);
    printf("%s: %d failure(s)\n",failures?"FAILED":"PASSED",failures);
    return failures?1:0;
}
