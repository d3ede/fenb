#include "flycam/client.hpp"
#include "proxy.hpp"
#include "scene_tags.hpp"
#include "flycam/screenshot.hpp"
#include <wincodec.h>
#include <cassert>
#include <cstdio>

using namespace flycam;
static void motion() {
    for(int fps:{30,60,144,240}) {
        Flight f;assert(f.start({1,1,1},{1,1,2}));
        for(int i=0;i<fps;i++)f.tick(1.f/fps,0,0,1,false,0);
        assert(std::abs(f.eye.z-9)<.001f);
        f.smooth=true;
        for(int i=0;i<fps;i++)f.tick(1.f/fps,0,1,0,true,0);
        assert(std::abs(f.eye.y-(1+32*(1-.115f*(1-std::exp(-1/.115f)))))<.002f);
        f.mouse(100,99999);f.tick(.01f,0,0,0,false,0);
        assert(f.pitch<0&&f.pitch>f.tilt&&f.yaw>0&&f.yaw<f.aim);
        for(int i=0;i<fps*5;i++)f.tick(1.f/fps,0,0,0,false,1);
        assert(f.speed==128);
        for(int i=0;i<fps*5;i++)f.tick(1.f/fps,0,0,0,false,-1);
        assert(f.speed==.25f);
        f.nativeFov=65;f.wheel(80,true,false);assert(f.fov==15);
        f.wheel(-90,true,false);assert(f.fov==110);f.wheel(0,true,true);assert(!f.fov);
        f.wheel(90,false,false);assert(f.sensitivity==5);f.wheel(0,false,true);assert(f.sensitivity==1);
    }
    puts("PASS flight, 30-240 fps, acceleration, limits, damping, wheel reset");
}
static bool receivedView=false;
static void __thiscall fakeView(void *camera,void *,void *) {
    auto eye=at<Vec>(camera,4),look=at<Vec>(camera,0x90);
    receivedView=eye.x==4&&eye.y==9&&eye.z==12&&look.z==13&&game.vectors[1]==9;
}
static void binding(const wchar_t *path) {
    auto h=LoadLibraryExW(path,nullptr,DONT_RESOLVE_DLL_REFERENCES);
    assert(h&&game.discover(h));
    Runtime r(nullptr);
    alignas(16) BYTE actor[0x700]{},fx[0x700]{},cam[0x200]{},wnd[0x2400]{};
    void *player=actor,*camera=cam,*panel=wnd;
    game.player=&player;game.camera=&camera;game.panel=&panel;
    at<void *>(actor,0x16c)=wnd;
    at<void **>(cam,0)=game.cameraTable;
    at<Vec>(cam,0x90)={0,0,1};
    at<DWORD>(actor,0x2d4)=100;
    at<DWORD>(fx,0x170)=3;at<DWORD>(fx,0x5f8)=101;
    assert(hidden(actor,actor)&&!hidden(fx,actor));
    at<DWORD>(fx,0x5fc)=100;assert(hidden(fx,actor));
    at<DWORD>(wnd,game.layout.autoAttack)=1;
    game.keys['C']=1;
    auto previous=game.cameraTable[1];
    supported=true;
    assert(game.attach(&r));
    assert(!game.keys['C']&&!at<DWORD>(wnd,game.layout.autoAttack)&&at<DWORD>(wnd,game.layout.command)==UINT32_MAX);
    assert(game.cameraTable[1]==reinterpret_cast<void *>(&view));
    for(auto [table,original]:game.actors)assert(table[9]==reinterpret_cast<void *>(&render));
    game.transform=&fakeView;
    r.flight.eye={4,9,12};
    view(cam,nullptr,nullptr,wnd);
    assert(receivedView&&at<Vec>(cam,4).y==9&&game.vectors[1]==9);
    r.flight.yaw=rad*90;view(cam,nullptr,nullptr,wnd);
    assert(std::abs(game.vectors[6]-1)<.001f);
    game.finishFrame();
    assert(at<Vec>(cam,4).y==0&&at<Vec>(cam,0x90).z==1);
    view(cam,nullptr,nullptr,wnd);at<Vec>(cam,4).y=37;
    game.finishFrame();assert(at<Vec>(cam,4).y==37);
    game.detach();
    assert(game.cameraTable[1]==previous);
    for(auto [table,original]:game.actors)assert(table[9]==reinterpret_cast<void *>(original));
    printf("PASS camera, native input, self and attached effects, %u render callbacks restored\n",unsigned(game.actors.size()));
    supported=false;FreeLibrary(h);
}
static DWORD sample(IDirect3DDevice9 *d,const char *name,bool *lit=nullptr) {
    Com<IDirect3DSurface9> back,cpu;
    assert(SUCCEEDED(d->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.out())));
    D3DSURFACE_DESC info{};back->GetDesc(&info);
    assert(SUCCEEDED(d->CreateOffscreenPlainSurface(800,600,info.Format,D3DPOOL_SYSTEMMEM,cpu.out(),nullptr)));
    Com<IDirect3DSurface9> resolved;
    if(info.MultiSampleType) {
        assert(SUCCEEDED(d->CreateRenderTarget(800,600,info.Format,D3DMULTISAMPLE_NONE,0,FALSE,resolved.out(),nullptr)));
        assert(SUCCEEDED(d->StretchRect(back,nullptr,resolved,nullptr,D3DTEXF_NONE)));
    }
    assert(SUCCEEDED(d->GetRenderTargetData(resolved.p?resolved.p:back.p,cpu)));
    D3DLOCKED_RECT lock{};
    assert(SUCCEEDED(cpu->LockRect(&lock,nullptr,D3DLOCK_READONLY)));
    DWORD pixel=reinterpret_cast<DWORD *>(lock.pBits)[0]&0xffffff;
    if(lit) {
        *lit=false;
        for(UINT y=0;y<info.Height&&!*lit;y++) {
            auto row=reinterpret_cast<const DWORD *>(static_cast<const BYTE *>(lock.pBits)+y*lock.Pitch);
            for(UINT x=0;x<info.Width;x++)*lit|=bool(row[x]&0xffffff);
        }
    }
    if(name) {
        auto *file=fopen(name,"wb");assert(file);
        for(int i=0;i<100;i++)fwrite(static_cast<BYTE *>(lock.pBits)+lock.Pitch*i,4,800,file);
        fclose(file);
    }
    cpu->UnlockRect();
    return pixel;
}
// Optional local fixture. Each file contains a DDS copied into the test
// directory, with no asset data linked into the executable or DLL.
static void elementalLayers(IDirect3DDevice9 *d,Runtime *r,const D3DMATRIX &hand) {
    auto list=fopen("build/flycam/elements/list.txt","r");
    if(!list)return;
    unsigned tested=0;
    char name[256];
    while(fscanf(list,"%255s",name)==1) {
        auto file=fopen((std::string("build/flycam/elements/")+name).c_str(),"rb");assert(file);
        DWORD header[32];assert(fread(header,sizeof(header),1,file)==1);
        const auto format=D3DFORMAT(header[21]);
        const UINT w=header[4],h=header[3];
        Com<IDirect3DTexture9> tex;
        assert(SUCCEEDED(d->CreateTexture(w,h,1,0,format,D3DPOOL_MANAGED,tex.out(),nullptr)));
        D3DLOCKED_RECT lock{};
        assert(SUCCEEDED(tex->LockRect(0,&lock,nullptr,0)));
        const UINT bytes=((w+3)/4)*(format==D3DFMT_DXT1?8:16);
        for(UINT row=0;row<(h+3)/4;row++)
            assert(fread(static_cast<BYTE *>(lock.pBits)+row*lock.Pitch,bytes,1,file)==1);
        tex->UnlockRect(0);fclose(file);
        // FENB already classified many of these as regular particles.
        DWORD kind=1;tex->SetPrivateData(SfxTag,&kind,4,0);
        d->SetTexture(0,tex);
        const bool shared=std::strcmp(name,"sfx_dark_green_circle.dds")==0;
        r->elementFrames=0;
        if(shared)assert(!r->hideDraw(false,false));
        if(!std::strcmp(name,"fly_sfx_green_line_up.dds")) {
            assert(r->hideDraw(false,false)&&r->elementFrames==2);
            // Submit the real wind material through the proxy. The same
            // pixels must return after J, for both native and indexed quads.
            Com<IDirect3DStateBlock9> saved;
            assert(SUCCEEDED(d->CreateStateBlock(D3DSBT_ALL,saved.out())));
            auto view=hand;view._41=-hand._41;view._42=-hand._42;view._43=1-hand._43;
            d->SetTransform(D3DTS_VIEW,&view);
            d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
            d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_ONE);
            d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_ONE);
            const float quad[4][5]={{-1,1,0,0,0},{1,1,0,1,0},{1,-1,0,1,1},{-1,-1,0,0,1}};
            const WORD indices[]={0,1,2,0,2,3};
            for(bool indexed:{false,true})for(bool hidden:{false,true,false}){
                if(hidden!=r->flight.invisible) {
                    SendMessageW(r->window,WM_KEYDOWN,'J',0);
                    SendMessageW(r->window,WM_KEYUP,'J',0);
                }
                assert(r->flight.invisible==hidden);
                d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0,1,0);
                assert(SUCCEEDED(d->BeginScene()));
                const auto result=indexed?d->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST,0,4,2,indices,D3DFMT_INDEX16,quad,20):
                    d->DrawPrimitiveUP(D3DPT_TRIANGLEFAN,2,quad,20);
                assert(SUCCEEDED(result)&&SUCCEEDED(d->EndScene()));
                bool lit=false;
                sample(d,hidden?"build/flycam/wind-hidden.bgra":"build/flycam/wind-visible.bgra",&lit);
                assert(lit!=hidden);
            }
            SendMessageW(r->window,WM_KEYDOWN,'J',0);
            SendMessageW(r->window,WM_KEYUP,'J',0);
            assert(r->flight.invisible);
            saved->Apply();
        }
        r->elementFrames=1;
        float strip[42][5]{};
        assert(r->hideDraw(true,false,{D3DPT_TRIANGLESTRIP,40,strip,20}));
        assert(r->hideDraw(false,false));
        ++game.foreignDepth;assert(!r->hideDraw(false,false));--game.foreignDepth;
        auto distant=hand;distant._41+=6;d->SetTransform(D3DTS_WORLD,&distant);
        assert(!r->hideDraw(false,false));d->SetTransform(D3DTS_WORLD,&hand);
        ++tested;
    }
    fclose(list);assert(tested);
    printf("PASS %u elemental textures, native fans, ribbons and foreign actors\n",tested);
}
// A screen-space pass can split terrain from buildings and actors. Exercise
// both a depth-tested icon and an ordinary RHW draw, then a late UI preview.
static void splitWorld(IDirect3DDevice9 *d,Runtime *r) {
    const auto savedFlight=r->flight;
    r->flight.eye={7113,183,3212};
    r->flight.yaw=.31f;r->flight.pitch=-.22f;
    const auto camera=r->flight.viewMatrix(false);
    D3DMATRIX identity{};identity._11=identity._22=identity._33=identity._44=1;
    auto placement=identity;
    placement._41=r->flight.eye.x;placement._42=r->flight.eye.y;placement._43=r->flight.eye.z;
    struct Vertex {float x,y,z;DWORD color;};
    constexpr DWORD red=0xffea2416,blue=0xff2233bb,green=0xff18ed28;
    const Vertex terrain[]={{-20,20,8,blue},{20,20,8,blue},{-20,-20,8,blue},{20,-20,8,blue}};
    const Vertex building[]={{-8,8,4,red},{8,8,4,red},{-8,-8,4,red},{8,-8,4,red}};
    Com<IDirect3DTexture9> icon;
    assert(SUCCEEDED(d->CreateTexture(32,32,1,0,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,icon.out(),nullptr)));
    auto screen=[&](bool depth) {
        d->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX1);
        d->SetTexture(0,icon);
        d->SetRenderState(D3DRS_ZENABLE,depth);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
        d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
        d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_ONE);
        d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
        d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE);
        d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
        d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE);
        struct UI {float x,y,z,w;DWORD color;float u,v;};
        const UI quad[]={{-1,-1,0,1,green,0,0},{32,-1,0,1,green,1,0},
                         {-1,32,0,1,green,0,1},{32,32,0,1,green,1,1}};
        assert(SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(UI))));
    };
    auto geometry=[&] {
        d->SetTexture(0,nullptr);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
        d->SetRenderState(D3DRS_ZENABLE,TRUE);
        d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
        d->SetFVF(D3DFVF_XYZ|D3DFVF_DIFFUSE);
    };
    d->SetTransform(D3DTS_WORLD,&placement);
    for(bool drawTerrain:{false,true})for(bool depth:{false,true}) {
        d->SetTransform(D3DTS_VIEW,&camera);
        assert(SUCCEEDED(d->BeginScene()));
        d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xff29374b,1,0);
        if(drawTerrain) {
            geometry();
            assert(SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,terrain,sizeof(Vertex))));
        }
        assert(r->world==drawTerrain);
        screen(depth);
        if(drawTerrain&&depth)assert(!r->hud&&!r->validCapture);
        geometry();
        assert(SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,building,sizeof(Vertex))));
        assert(!r->hud&&!r->validCapture);
        screen(false);
        assert(r->hud&&r->validCapture);
        geometry();
        D3DVIEWPORT9 full{},portrait{0,0,96,96,0,1};
        d->GetViewport(&full);d->SetViewport(&portrait);
        assert(r->hideDraw(false,true)&&r->validCapture);
        d->SetViewport(&full);
        d->SetTransform(D3DTS_VIEW,&identity);
        assert(r->hideDraw(false,true)&&r->validCapture);
        assert(SUCCEEDED(d->EndScene()));
        auto visible=sample(d,nullptr);
        assert((visible>>16)>((visible>>8)&255)&&(visible>>16)>(visible&255));
        r->device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff123456,1,0);
        r->restore();
        assert(sample(d,nullptr)==visible);
        r->world=r->hud=r->validCapture=false;
    }
    // Prove the icon actually covers the sampled pixel with H off.
    Runtime::input(r->window,WM_KEYDOWN,'H',0,0,DWORD_PTR(r));
    assert(!r->flight.clean&&SUCCEEDED(d->BeginScene()));
    screen(false);
    assert(SUCCEEDED(d->EndScene()));
    assert(sample(d,nullptr)==(green&0xffffff));
    Runtime::input(r->window,WM_KEYDOWN,'H',0,0,DWORD_PTR(r));
    assert(r->flight.clean);
    geometry();
    r->flight=savedFlight;
    d->SetTransform(D3DTS_WORLD,&identity);
    puts("PASS clean frame retains late world geometry, hides labels and excludes UI previews");
}
static void screenshots(IDirect3DDevice9 *device) {
    // Exercise the alternate COM apartment used by some game overlays.
    const HRESULT apartment=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    assert(SUCCEEDED(apartment));
    const auto gameFolder=screenshot::directory();
    wchar_t cwd[32768]{},temp[32768]{};
    assert(GetCurrentDirectoryW(DWORD(std::size(cwd)),cwd));
    assert(GetTempPathW(DWORD(std::size(temp)),temp)&&SetCurrentDirectoryW(temp));
    assert(screenshot::directory()==gameFolder&&gameFolder.ends_with(L"\\Capture"));
    assert(SetCurrentDirectoryW(cwd));
    const std::wstring folder=L"build/flycam-f2-tests";
    const D3DRECT top{0,0,800,300},bottom{0,300,800,600};
    assert(SUCCEEDED(device->Clear(1,&top,D3DCLEAR_TARGET,0xff123456,1,0)));
    assert(SUCCEEDED(device->Clear(1,&bottom,D3DCLEAR_TARGET,0xffedcba9,1,0)));
    std::wstring first,second,failed;
    assert(screenshot::save(device,folder,first));
    assert(screenshot::save(device,folder,second));
    assert(first!=second && first.find(L"\\FlyCam_")!=std::wstring::npos && first.ends_with(L".png"));
    assert(!screenshot::save(device,first,failed)&&failed.empty());
    assert(!screenshot::save(nullptr,folder,failed)&&failed.empty());
    assert(sample(device,nullptr)==0x123456);
    {
        Com<IWICImagingFactory> factory;
        Com<IWICBitmapDecoder> decoder;
        Com<IWICBitmapFrameDecode> frame;
        Com<IWICFormatConverter> convert;
        assert(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(factory.out()))));
        assert(SUCCEEDED(factory->CreateDecoderFromFilename(first.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,decoder.out())));
        GUID container{};assert(SUCCEEDED(decoder->GetContainerFormat(&container))&&container==GUID_ContainerFormatPng);
        assert(SUCCEEDED(decoder->GetFrame(0,frame.out())));
        UINT width=0,height=0;assert(SUCCEEDED(frame->GetSize(&width,&height))&&width==800&&height==600);
        assert(SUCCEEDED(factory->CreateFormatConverter(convert.out())));
        assert(SUCCEEDED(convert->Initialize(frame,GUID_WICPixelFormat24bppBGR,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)));
        for(int y:{0,299,300,599}) {
            WICRect rect{0,y,800,1};BYTE row[2400]{};
            assert(SUCCEEDED(convert->CopyPixels(&rect,sizeof(row),sizeof(row),row)));
            const DWORD expected=y<300?0x123456:0xedcba9;
            for(int x=0;x<800;++x)assert((DWORD(row[x*3])|(DWORD(row[x*3+1])<<8)|(DWORD(row[x*3+2])<<16))==expected);
        }
    }
    assert(DeleteFileW(first.c_str())&&DeleteFileW(second.c_str()));
    assert(RemoveDirectoryW(folder.c_str()));
    CoUninitialize();
    puts("PASS FlyCam PNG, dimensions, RGB, row order, unique names, write failure, COM apartment and unchanged backbuffer");
}
static void graphics(bool ex,HMODULE fenb,bool msaa=false) {
    HWND w=CreateWindowW(L"STATIC",L"FlyCam",WS_OVERLAPPEDWINDOW,0,0,800,600,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(w);
    IDirect3D9 *factory=nullptr;
    if(ex) {
        IDirect3D9Ex *p=nullptr;assert(SUCCEEDED(Direct3DCreate9Ex(D3D_SDK_VERSION,&p)));factory=p;
    } else factory=Direct3DCreate9(D3D_SDK_VERSION);
    if(fenb) {
        auto wrap=GetProcAddress(fenb,ex?"FlyffMod_WrapDirect3D9Ex":"FlyffMod_WrapDirect3D9");assert(wrap);
        reinterpret_cast<void(WINAPI *)(IDirect3D9 **)>(wrap)(&factory);
    }
    if(ex){auto p=static_cast<IDirect3D9Ex *>(factory);Adopt(&p,nullptr);factory=p;}
    else Adopt(&factory,nullptr);
    D3DPRESENT_PARAMETERS pp{};pp.Windowed=TRUE;pp.SwapEffect=D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow=w;pp.BackBufferWidth=800;pp.BackBufferHeight=600;pp.BackBufferFormat=D3DFMT_X8R8G8B8;
    pp.EnableAutoDepthStencil=TRUE;pp.AutoDepthStencilFormat=D3DFMT_D16;
    if(msaa)pp.MultiSampleType=D3DMULTISAMPLE_4_SAMPLES;
    IDirect3DDevice9 *d=nullptr;
    if(ex) {
        IDirect3DDevice9Ex *p=nullptr;
        assert(SUCCEEDED(static_cast<IDirect3D9Ex *>(factory)->CreateDeviceEx(0,D3DDEVTYPE_HAL,w,D3DCREATE_HARDWARE_VERTEXPROCESSING,&pp,nullptr,&p)));
        d=p;
    } else assert(SUCCEEDED(factory->CreateDevice(0,D3DDEVTYPE_HAL,w,D3DCREATE_HARDWARE_VERTEXPROCESSING,&pp,&d)));
    Runtime *r=RuntimeFor(d);assert(r);
    assert(SUCCEEDED(d->Present(nullptr,nullptr,nullptr,nullptr))&&r->window==w);
    r->active=true;
    auto key=[&](UINT msg,WPARAM key,LPARAM data=0){return Runtime::input(w,msg,key,data,0,DWORD_PTR(r));};
    if(fenb&&GetPropW(w,L"Flyff.SettingsPanel.v1")) {
        std::puts("Testing FENB panel input during flight");
        BYTE saved[256]{},chord[256]{};
        assert(GetKeyboardState(saved));
        for(int i=0;i<4;++i) {
            chord[VK_SHIFT]=0x80;
            assert(SetKeyboardState(chord));
            SendMessageW(w,WM_KEYDOWN,VK_RETURN,1);
            chord[VK_SHIFT]=0;
            assert(SetKeyboardState(chord));
            SendMessageW(w,WM_KEYUP,VK_RETURN,0);
            assert(bool(GetPropW(w,L"Flyff.PanelInput.v1"))==!(i&1));
            if(!(i&1)){
                SendMessageW(w,WM_MOUSEMOVE,0,MAKELPARAM(155,132));
                SendMessageW(w,WM_KEYDOWN,'J',0);
                assert(r->syncPanel()&&!r->flight.invisible);
            }
        }
        assert(SetKeyboardState(saved));
        assert(!r->syncPanel());
    }
    key(WM_KEYDOWN,'W');
    r->flight.velocity={1,0,0};
    assert(SetPropW(w,L"Flyff.PanelInput.v1",w));
    SendMessageW(w,WM_KEYDOWN,'J',0);
    assert(r->panel&&!r->held['W']&&!r->flight.invisible&&!r->flight.velocity.x);
    RemovePropW(w,L"Flyff.PanelInput.v1");
    assert(!r->syncPanel()&&r->recenter);r->recenter=false;
    key(WM_KEYDOWN,'V');key(WM_KEYDOWN,'V',1<<30);assert(r->flight.smooth);
    key(WM_KEYDOWN,VK_F2);assert(r->screenshotRequested);
    r->screenshotRequested=false;
    key(WM_KEYDOWN,VK_F2,1<<30);key(WM_KEYUP,VK_F2);assert(!r->screenshotRequested);
    key(WM_KEYDOWN,VK_F2);assert(r->screenshotRequested);
    r->suspend();assert(!r->screenshotRequested);r->resume();key(WM_KEYUP,VK_F2);
    key(WM_KEYDOWN,'J');assert(r->flight.invisible);
    key(WM_KEYDOWN,'H');assert(r->flight.clean);
    key(WM_KEYDOWN,VK_CONTROL);key(WM_MOUSEWHEEL,MAKEWPARAM(0,120));
    assert(r->flight.sensitivity==1&&r->held[VK_CONTROL]);
    key(WM_KEYUP,VK_CONTROL);key(WM_KEYDOWN,'R');
    key(WM_MOUSEWHEEL,MAKEWPARAM(0,120));
    assert(r->flight.sensitivity>1&&!r->held[VK_CONTROL]);key(WM_MBUTTONDOWN,0);
    assert(r->flight.sensitivity==1);key(WM_KEYUP,'R');
    assert(GetPropW(w,L"Flyff.CleanFrame.v1")==r);
    for(auto button:{VK_PAUSE,VK_SNAPSHOT,VK_CANCEL}) {
        key(WM_KEYDOWN,button);key(WM_KEYUP,button);
        assert(!r->held[button]&&r->active&&!r->ending&&r->recenter);r->recenter=false;
    }
    key(WM_SYSKEYDOWN,VK_MENU);r->flight.nativeFov=70;
    key(WM_MOUSEWHEEL,MAKEWPARAM(0,120));assert(r->flight.fov==68);
    key(WM_MBUTTONDOWN,0);assert(r->flight.fov==0);key(WM_SYSKEYUP,VK_MENU);
    D3DMATRIX m{};m._11=1.5;m._22=2;m._33=1;m._34=1;m._43=-.1f;
    r->flight.fov=60;d->SetTransform(D3DTS_PROJECTION,&m);
    D3DMATRIX out{};d->GetTransform(D3DTS_PROJECTION,&out);
    assert(std::abs(out._22-std::sqrt(3.f))<.001f&&out._43==m._43);
    D3DMATRIX identity{};identity._11=identity._22=identity._33=identity._44=1;
    d->SetTransform(D3DTS_VIEW,&identity);
    d->SetFVF(0x142);d->SetRenderState(D3DRS_ZENABLE,FALSE);d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
    r->flight.eye={-20,4,30};
    for(float yaw:{-.75f,0.f,1.f}) {
        r->flight.yaw=yaw;r->flight.pitch=.31f;
        D3DMATRIX saved{},sky{};
        assert(r->beginSky(saved));d->GetTransform(D3DTS_VIEW,&sky);
        assert(!sky._41&&!sky._42&&!sky._43);
        assert(std::abs(sky._13-std::sin(yaw)*std::cos(.31f))<.00001f);
        const auto cam=r->flight.viewMatrix(false);
        assert(std::abs(cam._13-sky._13)<.00001f&&std::abs(cam._23-sky._23)<.00001f);
        d->SetTransform(D3DTS_VIEW,&saved);
    }
    // The native panorama is drawn with rotation only. A fixed caller
    // transform must still produce a different hemisphere after a yaw.
    {
        struct Sky {float x,y,z;DWORD color;float u,v;};
        constexpr DWORD red=0xffee1122,green=0xff11ee22;
        const Sky vertices[]={{-40,40,10,red,0,0},{0,40,10,red,0,0},{-40,-40,10,red,0,0},{0,-40,10,red,0,0},
                              {0,40,10,green,0,0},{40,40,10,green,0,0},{0,-40,10,green,0,0},{40,-40,10,green,0,0}};
        Com<IDirect3DVertexBuffer9> vb;
        assert(SUCCEEDED(d->CreateVertexBuffer(sizeof(vertices),D3DUSAGE_WRITEONLY,0x142,D3DPOOL_DEFAULT,vb.out(),nullptr)));
        void *bytes=nullptr;assert(SUCCEEDED(vb->Lock(0,0,&bytes,0)));
        std::memcpy(bytes,vertices,sizeof(vertices));vb->Unlock();
        d->SetStreamSource(0,vb,0,sizeof(Sky));d->SetTransform(D3DTS_WORLD,&identity);
        d->SetRenderState(D3DRS_LIGHTING,FALSE);d->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
        d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
        d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE);
        r->flight.pitch=0;
        for(float yaw:{0.f,1.f,0.f}) {
            r->flight.yaw=yaw;
            d->Clear(0,nullptr,D3DCLEAR_TARGET,0,1,0);
            assert(SUCCEEDED(d->BeginScene()));
            for(int i:{0,4})assert(SUCCEEDED(d->DrawPrimitive(D3DPT_TRIANGLESTRIP,i,2)));
            assert(SUCCEEDED(d->EndScene()));
            D3DMATRIX restored{};d->GetTransform(D3DTS_VIEW,&restored);
            assert(!std::memcmp(&restored,&identity,sizeof(identity)));
            auto pixel=sample(d,nullptr);
            assert(yaw==0 ? (pixel>>16)>((pixel>>8)&255) : (pixel>>16)<((pixel>>8)&255));
        }
        d->SetStreamSource(0,nullptr,0,0);
    }
    {
        alignas(16) BYTE actor[0x700]{};
        void *player=actor;game.self=player;game.player=&player;game.owner=r;game.thread=GetCurrentThreadId();
        at<Vec>(actor,0x160)={4,0,8};
        Com<IDirect3DTexture9> tex;
        assert(SUCCEEDED(d->CreateTexture(4,4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,tex.out(),nullptr)));
        d->SetTexture(0,tex);d->SetFVF(0x102);d->SetRenderState(D3DRS_ZENABLE,TRUE);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
        auto hand=identity;hand._41=4.5f;hand._42=1;hand._43=8;d->SetTransform(D3DTS_WORLD,&hand);
        // Converted textures have no DXT identity. Match only a close
        // additive emitter, and never an identified neighbour or a decal.
        float quad[4][5]{},ribbon[42][5]{};
        for(auto &v:ribbon)v[0]=-5;
        ParticleDraw fan{D3DPT_TRIANGLEFAN,2,quad,20};
        d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
        assert(!r->hideDraw(true,false,fan));
        d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_ONE);
        assert(r->hideDraw(true,false,fan));
        assert(r->hideDraw(true,false,{D3DPT_TRIANGLESTRIP,40,ribbon,20}));
        ++game.foreignDepth;assert(!r->hideDraw(true,false,fan));--game.foreignDepth;
        // World-space particle uploads have no translation on the draw.
        // Reusing the buffer for another actor must replace the old anchor.
        {
            Com<IDirect3DVertexBuffer9> buffer;
            assert(SUCCEEDED(d->CreateVertexBuffer(sizeof(quad),D3DUSAGE_WRITEONLY,0x102,
                                                   D3DPOOL_SYSTEMMEM,buffer.out(),nullptr)));
            d->SetTransform(D3DTS_WORLD,&identity);
            d->SetStreamSource(0,buffer,0,20);
            for(float x:{4.f,10.f,4.f}) {
                void *upload=nullptr;
                assert(SUCCEEDED(buffer->Lock(0,0,&upload,0)));
                for(auto &v:quad){v[0]=x;v[1]=1;v[2]=8;}
                std::memcpy(upload,quad,sizeof(quad));
                assert(SUCCEEDED(buffer->Unlock()));
                ParticleDraw buffered{D3DPT_TRIANGLEFAN,2};
                buffered.buffered={D3DPT_TRIANGLEFAN,0,2};
                assert(r->hideDraw(false,false,buffered)==(x==4));
            }
            d->SetStreamSource(0,nullptr,0,0);
            std::memset(quad,0,sizeof(quad));
        }
        auto distant=hand;distant._41+=4;d->SetTransform(D3DTS_WORLD,&distant);
        assert(!r->hideDraw(true,false,fan));
        d->SetTransform(D3DTS_WORLD,&hand);
        d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_ZERO);
        for(DWORD kind:{1u,7u,8u,9u,10u}) {
            tex->SetPrivateData(SfxTag,&kind,4,0);
            assert(r->hideDraw(false,false)==(kind!=1));
        }
        ++game.foreignDepth;assert(!r->hideDraw(false,false));--game.foreignDepth;
        if(!ex&&!msaa)elementalLayers(d,r,hand);
        hand._41+=4;d->SetTransform(D3DTS_WORLD,&hand);assert(!r->hideDraw(false,false));
        d->SetTransform(D3DTS_WORLD,&identity);d->SetTexture(0,nullptr);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);game.detach();game.player=nullptr;
    }
    splitWorld(d,r);
    assert(SUCCEEDED(d->BeginScene()));
    d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xff29374b,1,0);
    // The first buff icon can be submitted without terrain, even when
    // the client leaves depth testing enabled on the screen quad.
    assert(!r->world);
    Com<IDirect3DTexture9> iconTexture;
    assert(SUCCEEDED(d->CreateTexture(32,32,1,0,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,iconTexture.out(),nullptr)));
    d->SetTexture(0,iconTexture);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
    for(bool depth:{false,true}) {
        d->SetFVF(D3DFVF_XYZRHW|D3DFVF_TEX1);
        d->SetRenderState(D3DRS_ZENABLE,depth);
        float icon[24]={};
        d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_ONE);
        assert(!r->hideDraw(true,false)&&!r->hud);
        d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
        assert(SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,icon,24)));
        assert(r->hud&&r->validCapture);
        r->hud=r->world=r->validCapture=false;
    }
    d->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
    d->SetTexture(0,nullptr);iconTexture.out();
    float tri[9]={0,0,5,0,1,5,1,0,5};
    d->SetFVF(D3DFVF_XYZ);d->SetRenderState(D3DRS_ZENABLE,TRUE);d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
    d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,1,tri,12);
    assert(r->world);
    d->SetFVF(D3DFVF_XYZRHW);d->SetRenderState(D3DRS_ZENABLE,FALSE);
    float hud[12]={};d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,1,hud,16);
    assert(r->hud&&r->validCapture);
    key(WM_KEYDOWN,VK_PAUSE);
    assert(r->validCapture&&r->hideDraw(true,false));
    d->EndScene();
    auto color=sample(d,nullptr);
    // Mimic an unrelated late overlay drawn through a different device path.
    r->device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff123456,1,0);
    assert(sample(d,nullptr)==0x123456);
    r->restore();
    assert(sample(d,nullptr)==color);
    key(WM_KEYDOWN,'H');assert(!GetPropW(w,L"Flyff.CleanFrame.v1"));r->flight.nativeFov=60;r->show();r->drawText();
    assert(sample(d,ex?"build/flycam/ex.bgra":"build/flycam/base.bgra")==color);
    screenshots(d);
    key(WM_KEYDOWN,'W');
    key(WM_KEYDOWN,VK_F2);assert(r->screenshotRequested);
    key(WM_SYSKEYDOWN,'C',1<<29);
    assert(r->ending&&r->swallowC&&!r->screenshotRequested);r->present(nullptr);assert(!r->active);
    key(WM_SYSKEYDOWN,'C',(1<<29)|(1<<30));assert(!r->active);
    key(WM_SYSKEYUP,'C');assert(!r->swallowC);
    key(WM_KEYUP,'W');assert(!r->held['W']);
    d->GetTransform(D3DTS_PROJECTION,&out);assert(out._22==2);
    assert(SUCCEEDED(d->Present(nullptr,nullptr,nullptr,nullptr)));
    assert(r->window==w);
    r->active=true;
    // The game can keep presenting in the background while a capture
    // window has focus. Exercise that path with a live camera and player.
    BYTE keys[256]{};
    alignas(16) BYTE actor[0x700]{};
    void *table[]={nullptr,reinterpret_cast<void *>(&view)};
    void **cameraTable=table;
    void *player=actor,*camera=&cameraTable,*panel=nullptr;
    game.player=&player;game.self=player;game.owner=r;game.thread=GetCurrentThreadId();
    game.camera=&camera;game.cameraTable=table;game.keys=keys;game.panel=&panel;
    r->flight.clean=true;r->flight.yaw=.75f;r->flight.pitch=.15f;
    r->flight.speed=22;r->flight.sensitivity=2;r->resume();
    auto checkPose=[&]{
        const auto &f=r->flight;
        assert(r->active&&!r->ending&&f.clean&&f.smooth&&f.invisible);
        assert(f.eye.x==-20&&f.eye.y==4&&f.eye.z==30&&f.yaw==.75f&&f.pitch==.15f);
        assert(f.speed==22&&f.sensitivity==2&&f.fov==60&&GetPropW(w,L"Flyff.CleanFrame.v1")==r);
    };
    for(int i=0;i<5;++i){
        key(WM_KEYDOWN,'W');key(WM_KEYDOWN,VK_PAUSE);
        r->flight.velocity={1,2,3};r->flight.aim+=.12f;
        SendMessageW(w,WM_KILLFOCUS,0,0);
        SendMessageW(w,WM_ACTIVATEAPP,FALSE,0);
        key(WM_KEYDOWN,'J');key(WM_KEYDOWN,'X');
        keys['W']=1;
        assert(SUCCEEDED(d->Present(nullptr,nullptr,nullptr,nullptr)));
        assert(!keys['W']);
        assert(r->suspended&&!r->held['W']&&!r->cursorHides&&!GetPropW(w,L"Flyff.CameraInput.v1"));
        checkPose();
        r->resume();
        assert(!r->suspended&&r->recenter&&GetPropW(w,L"Flyff.CameraInput.v1")==r);
        r->flight.tick(2,0,0,0,false,0);
        checkPose();
    }
    assert(SUCCEEDED(r->device->CreateRenderTarget(800,600,pp.BackBufferFormat,pp.MultiSampleType,
        pp.MultiSampleQuality,FALSE,r->capture.out(),nullptr)));
    r->validCapture=true;
    key(WM_KEYDOWN,VK_PAUSE);SendMessageW(w,WM_SIZE,SIZE_MINIMIZED,0);
    assert(r->suspended&&r->capture.p);
    const auto reset=ex?static_cast<IDirect3DDevice9Ex *>(d)->ResetEx(&pp,nullptr):d->Reset(&pp);
    assert(SUCCEEDED(reset)&&r->suspended&&!r->capture.p);
    assert(SUCCEEDED(d->Present(nullptr,nullptr,nullptr,nullptr))&&r->suspended);
    checkPose();r->resume();checkPose();
    d->SetTransform(D3DTS_PROJECTION,&m);d->GetTransform(D3DTS_PROJECTION,&out);
    assert(std::abs(out._22-std::sqrt(3.f))<.001f);
    player=nullptr;
    r->present(nullptr); // No player after a world change: do not resume.
    game.player=game.camera=game.cameraTable=game.panel=nullptr;game.keys=nullptr;
    assert(!r->active&&!GetPropW(w,L"Flyff.CleanFrame.v1")&&!GetPropW(w,L"Flyff.CameraInput.v1"));
    d->Release();factory->Release();DestroyWindow(w);
    printf("PASS DX9%s FENB=%d MSAA=%d, projection, toggles, overlay, focus and reset persistence\n",ex?"Ex":"",bool(fenb),msaa);
}
int wmain(int argc,wchar_t **argv) {
    motion();
    if(argc>1&&*argv[1])binding(argv[1]);
    graphics(false,nullptr);graphics(true,nullptr);graphics(false,nullptr,true);
    auto fenb=LoadLibraryW(L"build/flycam/FENB.dll");
    if(fenb){graphics(false,fenb);graphics(true,fenb);graphics(true,fenb,true);}
    return 0;
}
