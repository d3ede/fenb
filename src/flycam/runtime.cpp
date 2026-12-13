#include "client.hpp"
#include "proxy.hpp"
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
    if(!window||GetForegroundWindow()!=window)return false;
    flight=Flight{};
    try {
        if(!game.attach(this)){if(!game.owner)game.detach();return false;}
    } catch(...) {game.detach();return false;}
    active=true;held.fill(false);wheelDelta=0;ctrlWheel=false;
    last=Clock::now();
    D3DMATRIX projection{};
    if(SUCCEEDED(device->GetTransform(D3DTS_PROJECTION,&projection))&&projection._22>0)
        flight.nativeFov=2*std::atan(1/projection._22)/rad;
    GetCursorPos(&cursor);
    POINT p=center(window);SetCursorPos(p.x,p.y);
    arrow=SetCursor(nullptr);
    show();return true;
}
void Runtime::stop() {
    if(active) {
        game.neutral();game.detach();
        if(GetForegroundWindow()==window) {
            SetCursorPos(cursor.x,cursor.y);
            SetCursor(arrow);
        }
        active=false;
    }
    if(changedProjection) {
        D3DMATRIX actual{};
        if(SUCCEEDED(device->GetTransform(D3DTS_PROJECTION,&actual))&&!std::memcmp(&actual,&adjusted,sizeof(actual)))
            device->SetTransform(D3DTS_PROJECTION,&originalProjection);
        changedProjection=false;
    }
    capture.out();text.out();uploaded[0]=0;
    world=hud=validCapture=false;
}
LRESULT CALLBACK Runtime::input(HWND w,UINT msg,WPARAM key,LPARAM data,UINT_PTR id,DWORD_PTR user) {
    auto &r=*reinterpret_cast<Runtime *>(user);
    if(msg==WM_NCDESTROY||msg==WM_KILLFOCUS||(msg==WM_ACTIVATEAPP&&!key)) {
        r.stop();r.swallowC=false;
        if(msg==WM_NCDESTROY){RemoveWindowSubclass(w,input,id);r.window=nullptr;}
    }
    const bool press=msg==WM_KEYDOWN||msg==WM_SYSKEYDOWN;
    const bool release=msg==WM_KEYUP||msg==WM_SYSKEYUP;
    const bool first=press&&!(data&(1L<<30));
    if((press||release)&&key=='C'&&(r.swallowC||(press&&((data&(1L<<29))||down(VK_MENU))))) {
        if(first&&!r.swallowC) {
            if(r.active)r.stop();else r.start();
        }
        r.swallowC=press;
        return 0;
    }
    if(r.swallowC&&(msg==WM_SYSCHAR||msg==WM_CHAR))return 0;
    if(!r.active) {
        // Keys held on exit must not turn into a game command on autorepeat.
        if((press||release)&&key<256&&r.held[key]) {
            if(first)r.held[key]=false;
            else {if(release)r.held[key]=false;return 0;}
        }
        return DefSubclassProc(w,msg,key,data);
    }
    if(msg==WM_SETCURSOR){SetCursor(nullptr);return TRUE;}
    if(msg==WM_INPUT)return DefWindowProcW(w,msg,key,data);
    if(msg==WM_SYSKEYDOWN&&key==VK_TAB){r.stop();return DefSubclassProc(w,msg,key,data);}
    if(press&&key==VK_F4&&down(VK_MENU)){r.stop();return DefSubclassProc(w,msg,key,data);}
    auto &f=r.flight;
    if(press||release) {
        if(key<256)r.held[key]=press;
        if(key==VK_CONTROL) {
            if(first)r.descendAfter=Clock::now()+std::chrono::milliseconds(140);
            if(release)r.ctrlWheel=false;
        }
        if(first) {
            switch(key) {
            case 'H':
                f.clean=!f.clean;
                if(!f.clean){r.capture.out();r.validCapture=false;}
                break;
            case 'J': f.invisible=!f.invisible;break;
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
        if(alt||down(VK_CONTROL)||r.held[VK_CONTROL]) {
            r.ctrlWheel=!alt;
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
    if(!active||!m||state!=D3DTS_PROJECTION||std::abs(m->_34-1)>.001f||std::abs(m->_44)>.001f||m->_22<=0)return m;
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
    if(!window) {
        D3DDEVICE_CREATION_PARAMETERS cp{};
        if(FAILED(device->GetCreationParameters(&cp))||!cp.hFocusWindow||
           GetWindowThreadProcessId(cp.hFocusWindow,nullptr)!=GetCurrentThreadId())return;
        if(SetWindowSubclass(cp.hFocusWindow,input,UINT_PTR(this),DWORD_PTR(this)))window=cp.hFocusWindow;
    }
    if(!active)return;
    if(!game.live()||GetForegroundWindow()!=window||*game.camera==nullptr||
       game.cameraTable[1]!=reinterpret_cast<void *>(&view)){stop();return;}
    game.neutral();
    const auto now=Clock::now();
    const float dt=std::chrono::duration<float>(now-last).count();last=now;
    POINT p{},c=center(window);SetCursor(nullptr);
    if(GetCursorPos(&p)&&SetCursorPos(c.x,c.y))flight.mouse(float(p.x-c.x),float(p.y-c.y));
    const bool descend=held[VK_CONTROL]&&!ctrlWheel&&now>=descendAfter;
    if(flight.tick(dt,held['D']-held['A'],held[VK_SPACE]-descend,held['W']-held['S'],
                   held[VK_SHIFT],held['X']-held['Z']))show();
    restore();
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
