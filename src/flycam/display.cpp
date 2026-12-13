#include "runtime.hpp"
#include <cstdio>
#include <cstring>
#include <bcrypt.h>
#include "generated/overlay_catalog.hpp"

// The two native 3D arrows precede the usual screen-space interface.
static bool marker(IDirect3DDevice9 *d) {
    DWORD test=0;
    Com<IDirect3DBaseTexture9> base;
    if(FAILED(d->GetRenderState(D3DRS_ALPHATESTENABLE,&test))||!test||
       FAILED(d->GetTexture(0,base.out()))||!base.p||base->GetType()!=D3DRTYPE_TEXTURE)return false;
    auto *tex=static_cast<IDirect3DTexture9 *>(base.p);
    D3DSURFACE_DESC info{};
    if(FAILED(tex->GetLevelDesc(0,&info))||info.Pool!=D3DPOOL_MANAGED||info.Format!=D3DFMT_DXT1||
       !((info.Width==64&&info.Height==64)||(info.Width==128&&info.Height==256)))return false;
    constexpr GUID tag={0x1ca7105d,0x7584,0x4509,{0x82,0xdb,0xf6,0x17,0xab,0xbc,0xbc,0x42}};
    DWORD match=0,bytes=sizeof(match);
    if(SUCCEEDED(tex->GetPrivateData(tag,&match,&bytes)))return match!=0;
    D3DLOCKED_RECT lock{};
    if(FAILED(tex->LockRect(0,&lock,nullptr,D3DLOCK_READONLY)))return false;
    BCRYPT_ALG_HANDLE alg=nullptr;
    BCRYPT_HASH_HANDLE hash=nullptr;
    BYTE digest[32]{};
    bool ok=BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0&&
            BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)>=0;
    for(UINT i=0;ok&&i<info.Height/4;i++)
        ok=BCryptHashData(hash,static_cast<BYTE *>(lock.pBits)+lock.Pitch*i,info.Width*2,0)>=0;
    if(ok&&BCryptFinishHash(hash,digest,sizeof(digest),0)>=0)
        for(auto &known:OverlayHashes)if(!std::memcmp(known,digest,sizeof(digest)))match=1;
    if(hash)BCryptDestroyHash(hash);
    if(alg)BCryptCloseAlgorithmProvider(alg,0);
    tex->UnlockRect(0);
    tex->SetPrivateData(tag,&match,sizeof(match),0);
    return match!=0;
}

// Notify inner renderers of the first HUD draw using a clipped RHW triangle.
// This lets them finish the world (including postprocessing) before our copy.
static bool finish(IDirect3DDevice9 *device) {
    Com<IDirect3DStateBlock9> saved;
    if(FAILED(device->CreateStateBlock(D3DSBT_ALL,saved.out())))return false;
    struct Vertex {float x,y,z,w;DWORD color;};
    const Vertex dummy[3]={{-8,-8,0,1,0},{-8,-8,0,1,0},{-8,-8,0,1,0}};
    bool ok=SUCCEEDED(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE))&&
            SUCCEEDED(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,1,dummy,sizeof(Vertex)));
    saved->Apply();
    return ok;
}
bool Runtime::hideDraw(bool up,bool indexed) {
    if(!active||!flight.clean||validCapture)return false;
    DWORD depth=0,write=0,fvf=0;
    bool arrow=false;
    if(!hud) {
        if(FAILED(device->GetRenderState(D3DRS_ZENABLE,&depth)))return false;
        if(world) {
            if(FAILED(device->GetFVF(&fvf)))return false;
            arrow=fvf==0x112&&marker(device);
            if(!arrow&&(depth||(fvf&D3DFVF_POSITION_MASK)!=D3DFVF_XYZRHW))return false;
        } else if(!depth)return false;
    }
    Com<IDirect3DSurface9> target,back;
    if(FAILED(device->GetRenderTarget(0,target.out()))||
       FAILED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.out()))||target.p!=back.p)return false;
    if(!hud) {
        if(!world) {
            D3DMATRIX projection{};
            if(depth&&SUCCEEDED(device->GetRenderState(D3DRS_ZWRITEENABLE,&write))&&write&&
               SUCCEEDED(device->GetTransform(D3DTS_PROJECTION,&projection))&&
               std::abs(projection._34-1)<.001f&&std::abs(projection._44)<.001f)world=true;
            return false;
        }
        if(arrow) {
            if(up){device->SetStreamSource(0,nullptr,0,0);if(indexed)device->SetIndices(nullptr);}
            return true;
        }
        if(FAILED(device->GetRenderState(D3DRS_COLORWRITEENABLE,&write))||!(write&7))return false;
        Com<IDirect3DVertexShader9> shader;
        if(FAILED(device->GetVertexShader(shader.out()))||shader.p)return false;
        hud=true;
        D3DSURFACE_DESC info{};
        if(finish(device)&&SUCCEEDED(back->GetDesc(&info))) {
            if(!capture.p)device->CreateRenderTarget(info.Width,info.Height,info.Format,info.MultiSampleType,
                                                    info.MultiSampleQuality,FALSE,capture.out(),nullptr);
            validCapture=capture.p&&SUCCEEDED(device->StretchRect(back,nullptr,capture,nullptr,D3DTEXF_NONE));
        }
    }
    // Suppress late draws on the primary target if a matching copy isn't supported.
    if(validCapture)return false;
    if(up){device->SetStreamSource(0,nullptr,0,0);if(indexed)device->SetIndices(nullptr);}
    return true;
}

void Runtime::show() {
    until=Clock::now()+std::chrono::milliseconds(1700);
    std::swprintf(caption,std::size(caption),L"Z / X   %.2f    ·    FOV   %.0f°    ·    Ctrl   %.2f×    ·    V   %ls    ·    J   %ls",
        flight.speed*(held[VK_SHIFT]?4:1),flight.fov?flight.fov:flight.nativeFov,
        flight.sensitivity,flight.smooth?L"●":L"○",flight.invisible?L"●":L"○");
}
namespace {
constexpr int width=640,height=48;
bool raster(IDirect3DDevice9 *device,const wchar_t *label,Com<IDirect3DTexture9> &texture) {
    BITMAPINFO info{};
    auto &header=info.bmiHeader;
    header.biSize=sizeof(header);header.biWidth=width;header.biHeight=-height;
    header.biPlanes=1;header.biBitCount=32;
    void *bits=nullptr;
    auto dc=CreateCompatibleDC(nullptr);
    auto bmp=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    auto font=CreateFontW(-16,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,
                          ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    bool ok=false;
    if(dc&&bmp&&font&&bits) {
        auto old=SelectObject(dc,bmp),prev=SelectObject(dc,font);
        RECT rect{0,0,width,height};
        std::memset(bits,0,width*height*4);
        SetTextColor(dc,RGB(255,255,255));SetBkMode(dc,TRANSPARENT);
        DrawTextW(dc,label,-1,&rect,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);GdiFlush();
        SelectObject(dc,prev);SelectObject(dc,old);
        if(!texture.p)device->CreateTexture(width,height,1,D3DUSAGE_DYNAMIC,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,texture.out(),nullptr);
        D3DLOCKED_RECT lock{};
        if(texture.p&&SUCCEEDED(texture->LockRect(0,&lock,nullptr,D3DLOCK_DISCARD))) {
            for(int y=0;y<height;y++) {
                auto row=reinterpret_cast<DWORD *>(static_cast<BYTE *>(lock.pBits)+lock.Pitch*y);
                for(int x=0;x<width;x++) {
                    const DWORD alpha=static_cast<DWORD *>(bits)[y*width+x]&255;
                    const float dx=std::max(0.f,std::abs(x-319.5f)-285),dy=y-23.5f;
                    row[x]=alpha?((alpha+((255-alpha)*165/255))<<24)|(alpha*0x010101):
                        dx*dx+dy*dy<400?0xa5101116:0;
                }
            }
            ok=SUCCEEDED(texture->UnlockRect(0));
        }
    }
    if(dc)DeleteDC(dc);
    if(font)DeleteObject(font);
    if(bmp)DeleteObject(bmp);
    return ok;
}
}
void Runtime::drawText() {
    if(!text.p||std::wcscmp(caption,uploaded)) {
        if(!raster(device,caption,text))return;
        std::wcscpy(uploaded,caption);
    }
    Com<IDirect3DStateBlock9> state;
    Com<IDirect3DSurface9> back,target;
    D3DSURFACE_DESC info{};
    if(FAILED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.out()))||
       FAILED(device->GetRenderTarget(0,target.out()))||target.p!=back.p||
       FAILED(back->GetDesc(&info))||FAILED(device->CreateStateBlock(D3DSBT_ALL,state.out()))||
       FAILED(device->BeginScene()))return;
    D3DVIEWPORT9 vp{0,0,info.Width,info.Height,0,1};
    device->SetViewport(&vp);
    device->SetPixelShader(nullptr);device->SetVertexShader(nullptr);
    device->SetFVF(D3DFVF_XYZRHW|D3DFVF_TEX1);
    for(auto key:{D3DRS_ZENABLE,D3DRS_ZWRITEENABLE,D3DRS_LIGHTING,D3DRS_FOGENABLE,D3DRS_STENCILENABLE,
                  D3DRS_ALPHATESTENABLE,D3DRS_SCISSORTESTENABLE,D3DRS_SEPARATEALPHABLENDENABLE})
        device->SetRenderState(key,0);
    device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE,15);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
    device->SetRenderState(D3DRS_BLENDOP,D3DBLENDOP_ADD);
    device->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
    device->SetTexture(0,text);
    device->SetTextureStageState(0,D3DTSS_TEXCOORDINDEX,0);
    device->SetTextureStageState(0,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_DISABLE);
    device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
    device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
    device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
    device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
    device->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE);
    device->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
    device->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
    const float w=std::min(float(info.Width),float(width)),x=(info.Width-w)*.5f-.5f,y=23.5f;
    struct Vertex {float x,y,z,w,u,v;};
    const Vertex verts[]={{x,y,0,1,0,0},{x+w,y,0,1,1,0},{x,y+height,0,1,0,1},{x+w,y+height,0,1,1,1}};
    device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,verts,sizeof(Vertex));
    device->EndScene();state->Apply();
}
