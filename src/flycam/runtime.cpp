#include "client.hpp"
#include "proxy.hpp"
#include "screenshot.hpp"
#include <cstdio>

using namespace flycam;
namespace {
std::once_flag discover;
template<class T> void wrap(T **factory) noexcept {
    try {
        std::call_once(discover,[]{supported=game.discover(GetModuleHandleW(nullptr));});
        if(supported)Adopt(factory,nullptr);
    } catch(...) { OutputDebugStringW(L"FlyCam initialization failed"); }
}
POINT center(HWND w) {
    RECT rect{};GetClientRect(w,&rect);
    POINT p{rect.right/2,rect.bottom/2};ClientToScreen(w,&p);
    return p;
}
bool down(int key) {return (GetKeyState(key)&0x8000)!=0;}
}
extern "C" void WINAPI FlyffMod_WrapDirect3D9(IDirect3D9 **p) {wrap(p);}
extern "C" void WINAPI FlyffMod_WrapDirect3D9Ex(IDirect3D9Ex **p) {wrap(p);}

Runtime::~Runtime() {
    stop();
    if(window)RemoveWindowSubclass(window,input,UINT_PTR(this));
}
bool Runtime::start() {
    if(!window||GetForegroundWindow()!=window||IsIconic(window))return false;
    flight=Flight{};
    try {
        if(!game.attach(this)){if(!game.owner)game.detach();return false;}
    } catch(...) {game.detach();return false;}
    active=true;panelChord=panel=suspended=false;held.fill(false);wheelDelta=0;wheelZoom=ending=recenter=false;
    last=Clock::now();
    D3DMATRIX projection{};
    if(SUCCEEDED(device->GetTransform(D3DTS_PROJECTION,&projection))&&projection._22>0)
        flight.nativeFov=2*std::atan(1/projection._22)/rad;
    GetCursorPos(&cursor);
    arrow=GetCursor();
    hardwareCursor=device->ShowCursor(FALSE)!=FALSE;
    resume();
    POINT p=center(window);SetCursorPos(p.x,p.y);
    hideCursor();
    show();return true;
}
bool Runtime::syncPanel() {
    const bool open=window && GetPropW(window,L"Flyff.PanelInput.v1");
    if(open==panel)return open;
    panel=open;
    held.fill(false);wheelDelta=0;recenter=true;
    flight.direction=0;flight.repeat=0;flight.velocity={};
    flight.aim=flight.yaw;flight.tilt=flight.pitch;
    if(open) {
        screenshotRequested=false;
        while(cursorHides){ShowCursor(TRUE);--cursorHides;}
        if(!GetCursor())SetCursor(arrow?arrow:LoadCursorW(nullptr,MAKEINTRESOURCEW(32512)));
    }
    return open;
}
void Runtime::hideCursor() {
    // SetCursor alone loses to the client's next cursor update. Balance
    // only our own ShowCursor calls on exit, even with other overlays.
    CURSORINFO info{sizeof(CURSORINFO),0,nullptr,{}};
    if(!cursorHides || (GetCursorInfo(&info) && (info.flags&CURSOR_SHOWING))) {
        for(int i=0;i<32 && cursorHides<128;++i) {
            ++cursorHides;
            if(ShowCursor(FALSE)<0)break;
        }
    }
    SetCursor(nullptr);
}
void Runtime::syncCleanFrame() {
    if(!window)return;
    const auto name=L"Flyff.CleanFrame.v1";
    if(active && !ending && flight.clean)SetPropW(window,name,this);
    else if(GetPropW(window,name)==this)RemovePropW(window,name);
}
void Runtime::releaseInput() {
    if(window && GetPropW(window,L"Flyff.CameraInput.v1")==this) {
        RemovePropW(window,L"Flyff.CameraInput.v1");
        if(!suspended && GetForegroundWindow()==window && !IsIconic(window)) {
            SetCursorPos(cursor.x,cursor.y);
            SetCursor(arrow);
        }
    }
    while(cursorHides){ShowCursor(TRUE);--cursorHides;}
    syncCleanFrame();
}
void Runtime::suspend() {
    screenshotRequested=false;
    if(!active||ending||suspended)return;
    // Keep the pose and clean frame for screenshot tools. Never move or
    // hide the pointer in the window which took focus.
    suspended=true;
    held.fill(false);swallowC=false;wheelDelta=0;
    flight.direction=0;flight.repeat=0;flight.velocity={};
    flight.aim=flight.yaw;flight.tilt=flight.pitch;
    releaseInput();
}
void Runtime::resume() {
    suspended=false;recenter=true;last=Clock::now();
    SetPropW(window,L"Flyff.CameraInput.v1",this);
    syncCleanFrame();
}
void Runtime::beforeReset() {
    screenshotRequested=false;
    if(ending){stop();return;}
    suspend();
    elementFrames=0;
    releaseCapture();text.out();uploaded[0]=0;
    changedProjection=world=hud=false;
}
void Runtime::requestStop() {
    screenshotRequested=false;
    if(!active || ending)return;
    // Activation changes can re-enter a draw, a Reset or Present. Never
    // release COM objects or touch client camera data from that callback.
    ending=true;
    releaseInput();
}
void Runtime::releaseCapture() {
    capture.out();
    validCapture=false;
}
void Runtime::stop() {
    if(active) {
        requestStop();
        if(game.owner==this)game.detach();
        if(hardwareCursor){device->ShowCursor(TRUE);hardwareCursor=false;}
        active=ending=suspended=false;
    }
    if(changedProjection) {
        D3DMATRIX actual{};
        if(SUCCEEDED(device->GetTransform(D3DTS_PROJECTION,&actual))&&!std::memcmp(&actual,&adjusted,sizeof(actual)))
            device->SetTransform(D3DTS_PROJECTION,&originalProjection);
        changedProjection=false;
    }
    elementFrames=0;
    releaseCapture();text.out();uploaded[0]=0;
    world=hud=validCapture=false;
}
LRESULT CALLBACK Runtime::input(HWND w,UINT msg,WPARAM key,LPARAM data,UINT_PTR id,DWORD_PTR user) {
    auto &r=*reinterpret_cast<Runtime *>(user);
    if(msg==WM_NCDESTROY||msg==WM_KILLFOCUS||(msg==WM_ACTIVATEAPP&&!key)||
       (msg==WM_ACTIVATE&&LOWORD(key)==WA_INACTIVE)||(msg==WM_SIZE&&key==SIZE_MINIMIZED)) {
        if(msg==WM_NCDESTROY){
            r.requestStop();RemoveWindowSubclass(w,input,id);r.window=nullptr;
        } else r.suspend();
        r.swallowC=false;
    }
    const bool press=msg==WM_KEYDOWN||msg==WM_SYSKEYDOWN;
    const bool release=msg==WM_KEYUP||msg==WM_SYSKEYUP;
    const bool first=press&&!(data&(1L<<30));
    // Let the settings panel handle its shortcut, including Enter-up if
    // Shift was released first. Either subclass may see the message first.
    if(r.active&&!r.ending&&!r.suspended) {
        const bool panel=r.syncPanel();
        if(first && key==VK_RETURN)
            r.panelChord=GetPropW(w,L"Flyff.SettingsPanel.v1") &&
                         (down(VK_SHIFT)||down(VK_LSHIFT)||down(VK_RSHIFT)) &&
                         !down(VK_CONTROL)&&!down(VK_MENU);
        const bool shortcut=(press||release)&&key==VK_RETURN&&r.panelChord;
        if(shortcut&&release)r.panelChord=false;
        if(panel||shortcut)return DefSubclassProc(w,msg,key,data);
    }
    if((press||release)&&key=='C'&&(r.swallowC||(press&&((data&(1L<<29))||down(VK_MENU))))) {
        if(first&&!r.swallowC&&!r.ending) {
            if(r.active)r.requestStop();else r.start();
        }
        r.swallowC=press;
        return 0;
    }
    if(r.swallowC&&(msg==WM_SYSCHAR||msg==WM_CHAR))return 0;
    if(!r.active||r.ending) {
        // Keys held on exit must not turn into a game command on autorepeat.
        if((press||release)&&key<256&&r.held[key]) {
            if(first)r.held[key]=false;
            else {if(release)r.held[key]=false;return 0;}
        }
        return DefSubclassProc(w,msg,key,data);
    }
    if(msg==WM_SETCURSOR && !r.suspended){r.hideCursor();return TRUE;}
    if(msg==WM_INPUT)return DefWindowProcW(w,msg,key,data);
    if(msg==WM_SYSKEYDOWN&&key==VK_TAB){r.suspend();return DefSubclassProc(w,msg,key,data);}
    if(press&&key==VK_F4&&down(VK_MENU)){r.requestStop();return DefSubclassProc(w,msg,key,data);}
    if(r.suspended) {
        if((msg>=WM_KEYFIRST&&msg<=WM_KEYLAST)||(msg>=WM_MOUSEFIRST&&msg<=WM_MOUSELAST))return 0;
        return DefSubclassProc(w,msg,key,data);
    }
    auto &f=r.flight;
    if(press||release) {
        // A system screenshot may swallow the key-up or temporarily warp
        // the cursor. It is not a movement key or a native game command.
        if(key==VK_PAUSE||key==VK_SNAPSHOT||key==VK_CANCEL){r.recenter=true;return 0;}
        if(key<256)r.held[key]=press;
        if(first) {
            switch(key) {
            case VK_F2: r.screenshotRequested=true;return 0;
            case 'H':
                f.clean=!f.clean;
                r.syncCleanFrame();r.validCapture=false;
                break;
            case 'J': f.invisible=!f.invisible;r.elementFrames=0;break;
            case 'V': f.smooth=!f.smooth;break;
            case 'Z':case 'X':
                f.direction=int(r.held['X'])-int(r.held['Z']);
                f.accelerate(f.direction);f.repeat=.3f;break;
            case VK_SHIFT:break;
            default:return 0;
            }
            r.show();
        } else if(release&&key==VK_SHIFT)r.show();
        return 0;
    }
    if(msg==WM_MOUSEWHEEL||msg==WM_MBUTTONDOWN||msg==WM_MBUTTONDBLCLK) {
        const bool alt=down(VK_MENU)||r.held[VK_MENU];
        if(alt||r.held['R']) {
            if(alt!=r.wheelZoom)r.wheelDelta=0;
            r.wheelZoom=alt;
            const bool reset=msg!=WM_MOUSEWHEEL;
            r.wheelDelta=reset?0:r.wheelDelta+GET_WHEEL_DELTA_WPARAM(key);
            int steps=r.wheelDelta/WHEEL_DELTA;r.wheelDelta%=WHEEL_DELTA;
            if(steps||reset){f.wheel(steps,alt,reset);r.show();}
        }
        return 0;
    }
    if((msg>=WM_KEYFIRST&&msg<=WM_KEYLAST)||(msg>=WM_MOUSEFIRST&&msg<=WM_MOUSELAST)||
       (msg==WM_SYSCOMMAND&&(key&0xfff0)==SC_KEYMENU))return 0;
    return DefSubclassProc(w,msg,key,data);
}
const D3DMATRIX *Runtime::transform(D3DTRANSFORMSTATETYPE state,const D3DMATRIX *m,D3DMATRIX &out) {
    if(!active||ending||!m)return m;
    if(state==D3DTS_VIEW && game.owner==this && game.inView) {
        out=flight.viewMatrix(false);
        return &out;
    }
    if(state!=D3DTS_PROJECTION||std::abs(m->_34-1)>.001f||std::abs(m->_44)>.001f||m->_22<=0)return m;
    if(changedProjection&&!std::memcmp(m,&adjusted,sizeof(adjusted)))m=&originalProjection;
    originalProjection=*m;
    flight.nativeFov=2*std::atan(1/m->_22)/rad;
    changedProjection=flight.fov!=0;
    if(!changedProjection)return m;
    out=*m;out._22=1/std::tan(flight.fov*.5f*rad);out._11=m->_11*out._22/m->_22;
    adjusted=out;
    return &out;
}

void Runtime::present(IDirect3DSwapChain9 *chain) {
    if(chain) {
        Com<IDirect3DSwapChain9> main;
        if(FAILED(device->GetSwapChain(0,main.out()))||main.p!=chain)return;
    }
    if(ending){stop();return;}
    if(!window) {
        D3DDEVICE_CREATION_PARAMETERS cp{};
        if(FAILED(device->GetCreationParameters(&cp))||!cp.hFocusWindow||
           GetWindowThreadProcessId(cp.hFocusWindow,nullptr)!=GetCurrentThreadId())return;
        if(SetWindowSubclass(cp.hFocusWindow,input,UINT_PTR(this),DWORD_PTR(this)))window=cp.hFocusWindow;
    }
    if(!active)return;
    if(elementFrames)--elementFrames;
    if(game.owner==this)game.finishFrame();
    if(game.owner!=this||!game.live()||!*game.camera||at<void **>(*game.camera,0)!=game.cameraTable||
       game.cameraTable[1]!=reinterpret_cast<void *>(&view)){stop();return;}
    game.neutral();
    if(GetForegroundWindow()!=window||IsIconic(window)||GetFocus()!=window) {
        suspend();
        restore();
        world=hud=validCapture=false;
        return;
    }
    if(suspended)resume();
    const auto now=Clock::now();
    const float dt=std::chrono::duration<float>(now-last).count();last=now;
    if(syncPanel()) {
        // The panel may have been drawn by an outer presentation callback.
        world=hud=validCapture=false;
        return;
    }
    POINT p{},c=center(window);hideCursor();
    if(GetCursorPos(&p)&&SetCursorPos(c.x,c.y)&&!recenter&&dt<.25f)
        flight.mouse(float(p.x-c.x),float(p.y-c.y));
    recenter=false;
    const bool descend=held[VK_CONTROL];
    if(!flight.clean && capture.p)releaseCapture();
    if(flight.tick(dt,held['D']-held['A'],held[VK_SPACE]-descend,held['W']-held['S'],
                   held[VK_SHIFT],held['X']-held['Z']))show();
    restore();
    if(screenshotRequested) {
        screenshotRequested=false;
        try {
            std::wstring path;
            if(!screenshot::save(device,screenshot::directory(),path))OutputDebugStringW(L"FlyCam screenshot failed");
        } catch(...) {OutputDebugStringW(L"FlyCam screenshot failed");}
        last=Clock::now();
        recenter=true;
    }
    if(!flight.clean&&now<until)drawText();
    world=hud=validCapture=false;
}
void Runtime::restore() {
    if(flight.clean&&validCapture) {
        Com<IDirect3DSurface9> back;
        if(SUCCEEDED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.out())))
            device->StretchRect(capture,nullptr,back,nullptr,D3DTEXF_NONE);
    }
}
