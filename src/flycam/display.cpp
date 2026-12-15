#include "client.hpp"
#include "scene_tags.hpp"
#include "particle_buffer.hpp"
#include "generated/sfx_catalog.hpp"
#include "generated/flycam_effects.hpp"
#include <cstdio>
#include <cstring>
#include <bcrypt.h>
#include "generated/overlay_catalog.hpp"

static bool hashCompressed(IDirect3DTexture9 *tex,const D3DSURFACE_DESC &info,BYTE *digest) {
    D3DLOCKED_RECT lock{};
    if(FAILED(tex->LockRect(0,&lock,nullptr,D3DLOCK_READONLY)))return false;
    BCRYPT_ALG_HANDLE alg=nullptr;
    BCRYPT_HASH_HANDLE hash=nullptr;
    bool ok=BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0&&
            BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)>=0;
    for(UINT i=0;ok&&i<(info.Height+3)/4;i++)
        ok=BCryptHashData(hash,static_cast<BYTE *>(lock.pBits)+lock.Pitch*i,((info.Width+3)/4)*(info.Format==D3DFMT_DXT1?8:16),0)>=0;
    ok=ok && BCryptFinishHash(hash,digest,32,0)>=0;
    if(hash)BCryptDestroyHash(hash);
    if(alg)BCryptCloseAlgorithmProvider(alg,0);
    tex->UnlockRect(0);
    return ok;
}

// A single elemental effect mixes dedicated and generic particle layers.
// A normal SfxTag selects shading, so it cannot exclude an equipment layer.
enum class Layer : DWORD { Other, Gear, Element, Shared };
static Layer gearTexture(IDirect3DTexture9 *tex) {
    constexpr GUID tag={0x41a3cc63,0x3461,0x47af,{0xab,0x04,0xc3,0x10,0x64,0xd4,0xc3,0x23}};
    DWORD kind=0,size=sizeof(kind);
    if(SUCCEEDED(tex->GetPrivateData(SfxTag,&kind,&size))&&size==4) {
        if(kind==9||kind==10)return Layer::Element;
        if(kind==7||kind==8)return Layer::Gear;
    }
    Layer layer=Layer::Other;
    size=sizeof(layer);
    if(SUCCEEDED(tex->GetPrivateData(tag,&layer,&size)))return layer;
    D3DSURFACE_DESC info{};
    BYTE digest[32]{};
    if(FAILED(tex->GetLevelDesc(0,&info))||info.Usage||info.Pool!=D3DPOOL_MANAGED||
       (info.Format!=D3DFMT_DXT1&&info.Format!=D3DFMT_DXT3&&info.Format!=D3DFMT_DXT5)||
       !hashCompressed(tex,info,digest))return Layer::Other;
    for(const auto &known:FlyCamEffects) {
        if(std::memcmp(known.hash,digest,sizeof(digest)))continue;
        layer=known.shared?Layer::Shared:Layer::Element;
        break;
    }
    if(layer==Layer::Other)for(const auto &known:SfxIdentities) {
        if(known.kind<7||known.kind>10||std::memcmp(known.hash,digest,sizeof(digest)))continue;
        layer=known.kind>=9?Layer::Element:Layer::Gear;
        break;
    }
    tex->SetPrivateData(tag,&layer,sizeof(layer),0);
    return layer;
}
bool Runtime::equipmentDraw(ParticleDraw draw) {
    using namespace flycam;
    if(game.owner!=this||game.foreignDepth||!game.live())return false;
    DWORD blend=0,write=1,depth=0,fvf=0;
    if(FAILED(device->GetFVF(&fvf))||(fvf!=0x102&&fvf!=0x142)||
       FAILED(device->GetRenderState(D3DRS_ALPHABLENDENABLE,&blend))||!blend||
       FAILED(device->GetRenderState(D3DRS_ZWRITEENABLE,&write))||write||
       FAILED(device->GetRenderState(D3DRS_ZENABLE,&depth))||!depth)return false;
    Com<IDirect3DBaseTexture9> base;
    if(FAILED(device->GetTexture(0,base.out()))||!base.p||base->GetType()!=D3DRTYPE_TEXTURE)return false;
    const auto layer=gearTexture(static_cast<IDirect3DTexture9 *>(base.p));
    // A client upload can be converted to RGBA or lack a catalog identity.
    // Only fall back for the short additive quads and wind ribbons worn
    // by the player. A nearby opaque object or alpha decal is not enough.
    const bool fallback=layer==Layer::Other||(layer==Layer::Shared&&!elementFrames);
    const bool quad=draw.primitives==2 && (draw.type==D3DPT_TRIANGLEFAN ||
        draw.type==D3DPT_TRIANGLESTRIP || (draw.type==D3DPT_TRIANGLELIST&&draw.indices&&draw.vertices==4));
    const bool ribbon=draw.type==D3DPT_TRIANGLESTRIP&&draw.primitives==40&&draw.data&&fvf==0x102;
    if(fallback) {
        DWORD src=0,dst=0,op=0;
        if((!quad&&!ribbon)||FAILED(device->GetRenderState(D3DRS_DESTBLEND,&dst))||dst!=D3DBLEND_ONE||
           FAILED(device->GetRenderState(D3DRS_SRCBLEND,&src))||(src!=D3DBLEND_ONE&&src!=D3DBLEND_SRCALPHA)||
           FAILED(device->GetRenderState(D3DRS_BLENDOP,&op))||op!=D3DBLENDOP_ADD)return false;
    }
    D3DMATRIX m{};
    if(FAILED(device->GetTransform(D3DTS_WORLD,&m)))return false;
    // Some effects use absolute vertices with an identity world transform.
    particle_buffer::Snapshot snapshot{};
    if(!draw.data)particle_buffer::read(device,draw.buffered,draw,snapshot);
    Vec local{};
    if(draw.data) {
        if((draw.type!=D3DPT_TRIANGLEFAN&&draw.type!=D3DPT_TRIANGLESTRIP&&draw.type!=D3DPT_TRIANGLELIST)||
           !draw.primitives||draw.primitives>128||draw.stride!=(fvf==0x102?20u:24u))return false;
        // Indexed UP calls can reuse the same four vertices for six indices.
        // Never walk past the caller's declared vertex range.
        if(draw.indices&&(draw.minVertex||!draw.vertices||draw.vertices>384))return false;
        const UINT n=draw.indices?draw.vertices:
            draw.type==D3DPT_TRIANGLELIST?3*draw.primitives:draw.primitives+2;
        for(UINT i=0;i<n;++i) {
            Vec v;std::memcpy(&v,static_cast<const BYTE *>(draw.data)+i*draw.stride,sizeof(v));
            local=local+v;
        }
        local=local*(1.f/n);
    } else if(!m._41&&!m._42&&!m._43)return false;
    const Vec center{m._41+local.x*m._11+local.y*m._21+local.z*m._31,
                     m._42+local.x*m._12+local.y*m._22+local.z*m._32,
                     m._43+local.x*m._13+local.y*m._23+local.z*m._33};
    const auto player=at<Vec>(game.self,0x160);
    auto nearby=[&](Vec p) {
        const auto delta=p-player;
        return delta.y>(fallback?.12f:-.6f)&&delta.y<(fallback?2.45f:3.2f)&&
               delta.x*delta.x+delta.z*delta.z<(fallback?1.69f:2.25f);
    };
    // A long ribbon's centroid can trail the emitter by several metres.
    if(!nearby(center)&&!(ribbon&&(m._41||m._42||m._43)&&nearby({m._41,m._42,m._43})))return false;
    // A confirmed element also admits non-additive shared art for two frames.
    if(layer==Layer::Element)elementFrames=2;
    return true;
}

bool Runtime::beginSky(D3DMATRIX &saved) {
    if(ending||hud)return false;
    DWORD fvf=0,z=1,write=1;
    if(FAILED(device->GetFVF(&fvf))||fvf!=0x142||
       FAILED(device->GetRenderState(D3DRS_ZENABLE,&z))||z||
       FAILED(device->GetRenderState(D3DRS_ZWRITEENABLE,&write))||write||
       FAILED(device->GetTransform(D3DTS_VIEW,&saved))||
       std::abs(saved._41)+std::abs(saved._42)+std::abs(saved._43)>.001f)return false;
    D3DMATRIX lens{};
    if(FAILED(device->GetTransform(D3DTS_PROJECTION,&lens))||std::abs(lens._34-1)>.001f)return false;
    Com<IDirect3DSurface9> target,back;
    if(FAILED(device->GetRenderTarget(0,target.out()))||
       FAILED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.out()))||target.p!=back.p)return false;
    // Apply rotation before the inner renderer samples the panorama for water.
    const auto sky=flight.viewMatrix(true);
    return SUCCEEDED(device->SetTransform(D3DTS_VIEW,&sky));
}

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
    BYTE digest[32]{};
    if(!hashCompressed(tex,info,digest))return false;
    for(auto &known:OverlayHashes)if(!std::memcmp(known,digest,sizeof(digest)))match=1;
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

// An RHW draw is not a permanent end-of-world marker. Only resume for
// geometry from the flight camera, never a portrait or inventory preview.
static bool resumesScene(IDirect3DDevice9 *device,IDirect3DSurface9 *back,const flycam::Flight &flight) {
    DWORD fvf=0,depth=0;
    if(FAILED(device->GetFVF(&fvf))||(fvf&D3DFVF_POSITION_MASK)==D3DFVF_XYZRHW||
       FAILED(device->GetRenderState(D3DRS_ZENABLE,&depth))||!depth)return false;
    D3DMATRIX projection{},view{};
    D3DVIEWPORT9 vp{};
    D3DSURFACE_DESC info{};
    if(FAILED(device->GetTransform(D3DTS_PROJECTION,&projection))||
       std::abs(projection._34-1)>.001f||std::abs(projection._44)>.001f||
       FAILED(device->GetViewport(&vp))||vp.X||vp.Y||FAILED(back->GetDesc(&info))||
       vp.Width!=info.Width||vp.Height!=info.Height||
       FAILED(device->GetTransform(D3DTS_VIEW,&view)))return false;
    const auto camera=flight.viewMatrix(false);
    for(int row=0;row<4;++row)for(int col=0;col<4;++col)
        if(std::abs(view.m[row][col]-camera.m[row][col])>.001f)return false;
    return fvf!=0x112||!marker(device);
}

bool Runtime::hideDraw(bool up,bool indexed,ParticleDraw draw) {
    if(!active||ending)return false;
    auto skip=[&] {
        // Match DrawPrimitiveUP / DrawIndexedPrimitiveUP binding side effects.
        if(up){device->SetStreamSource(0,nullptr,0,0);if(indexed)device->SetIndices(nullptr);}
        return true;
    };
    if(flight.invisible && (!indexed||!up||draw.indices) && equipmentDraw(draw))return skip();
    if(!flight.clean)return false;
    DWORD depth=0,write=0,fvf=0;
    bool arrow=false,overlay=false;
    if(!hud) {
        if(FAILED(device->GetRenderState(D3DRS_ZENABLE,&depth))||FAILED(device->GetFVF(&fvf)))return false;
        overlay=(fvf&D3DFVF_POSITION_MASK)==D3DFVF_XYZRHW;
        arrow=fvf==0x112&&marker(device);
        if(!overlay&&!arrow&&(world||!depth))return false;
    }
    Com<IDirect3DSurface9> target,back;
    if(FAILED(device->GetRenderTarget(0,target.out()))||
       FAILED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.out()))||target.p!=back.p)return false;
    if(hud&&resumesScene(device,back,flight)) {
        // Restoring the terrain-only copy at Present would erase later objects.
        // The next HUD pass will take a fresh copy including those objects.
        hud=validCapture=false;
        world=true;
        return false;
    }
    if(!hud) {
        if(!world&&!overlay&&!arrow) {
            D3DMATRIX projection{};
            if(depth&&SUCCEEDED(device->GetRenderState(D3DRS_ZWRITEENABLE,&write))&&write&&
               SUCCEEDED(device->GetTransform(D3DTS_PROJECTION,&projection))&&
               std::abs(projection._34-1)<.001f&&std::abs(projection._44)<.001f)world=true;
            return false;
        }
        if(arrow)return skip();
        if(FAILED(device->GetRenderState(D3DRS_COLORWRITEENABLE,&write))||!(write&7))return false;
        Com<IDirect3DVertexShader9> shader;
        if(FAILED(device->GetVertexShader(shader.out()))||shader.p)return false;
        // At the zenith a buff icon may be the first UI draw, without
        // opaque terrain. Do not latch on a sun quad or visibility probe
        // that precedes the world, or the rest of the scene would vanish.
        if(!world||depth) {
            DWORD blend=0,dst=0;
            Com<IDirect3DBaseTexture9> texture;
            if(!(fvf&D3DFVF_TEXCOUNT_MASK)||
               FAILED(device->GetRenderState(D3DRS_ALPHABLENDENABLE,&blend))||!blend||
               FAILED(device->GetRenderState(D3DRS_DESTBLEND,&dst))||dst!=D3DBLEND_INVSRCALPHA||
               FAILED(device->GetTexture(0,texture.out()))||!texture.p)return false;
        }
        // Depth-tested labels can be interleaved with world geometry. Drop
        // just this draw without taking a full-size copy for every label.
        if(world&&depth)return skip();
        hud=true;
        D3DSURFACE_DESC info{};
        if(finish(device)&&SUCCEEDED(back->GetDesc(&info))) {
            if(!capture.p)device->CreateRenderTarget(info.Width,info.Height,info.Format,info.MultiSampleType,
                                                    info.MultiSampleQuality,FALSE,capture.out(),nullptr);
            validCapture=capture.p&&SUCCEEDED(device->StretchRect(back,nullptr,capture,nullptr,D3DTEXF_NONE));
        }
    }
    // Keep pre-Present screenshots clean too. The snapshot also covers late
    // overlays drawn via another device path before our Present callback.
    return skip();
}

void Runtime::show() {
    until=Clock::now()+std::chrono::milliseconds(1700);
    std::swprintf(caption,std::size(caption),L"Z / X   %.2f    ·    FOV   %.0f°    ·    R   %.2f×    ·    V   %ls    ·    J   %ls",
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
