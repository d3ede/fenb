#pragma once
#include "common.hpp"
#include "native_binding.hpp"
#include "native_patch.hpp"
#include "hybrid_time.hpp"
#include "native_world.hpp"
#include "native_window_layout.hpp"
#include "native_camera.hpp"
#include <ctime>
#include <mmsystem.h>

// Split native application services from the continuous world update. The main
// FPS adapter owns the outer clock and calls these stages in reference order.
namespace native_app {
template<class T> inline T &field(void *p,size_t at) { return *reinterpret_cast<T *>(static_cast<char *>(p)+at); }
using Receive=void(__thiscall *)(void *);
using Control=int(__thiscall *)(void *,int,int,int);
using PreviewMove=void(__thiscall *)(void *,void *,float,int);
using TimerExpired=BOOL(__thiscall *)(void *);
using TargetCheck=int(__thiscall *)(void *,void *);
using TargetRequest=int(__thiscall *)(void *,void *);
inline Receive originalReceive=nullptr;
inline Control originalControl=nullptr;
inline TargetCheck canTarget=nullptr;
inline TargetRequest requestTarget=nullptr;
inline void *networkClients[3]{};
inline DWORD *nativeMilliseconds=nullptr,*nativeSeconds=nullptr;
inline DWORD *processCounter=nullptr;
inline void **previewSlot=nullptr,**playerSlot=nullptr;
inline native_binding::Set patches,controlPatches,previewPatches;
inline bool active=false,hasReceived=false;
inline uint64_t receivedSerial=0;
inline bool onThread() { return active && hybrid_time::frame.active && hybrid_time::frame.thread==GetCurrentThreadId(); }
inline void updateClocks() {
    if(!onThread()) return;
    if(nativeMilliseconds) *nativeMilliseconds=timeGetTime();
    if(nativeSeconds) *nativeSeconds=DWORD(std::time(nullptr));
}
inline void receiveAll() {
    if(!onThread() || !originalReceive || (hasReceived && receivedSerial==hybrid_time::frame.serial)) return;
    hasReceived=true;receivedSerial=hybrid_time::frame.serial;
    for(void *client:networkClients) if(client) originalReceive(client);
}
inline void __fastcall receiveHook(void *client,void *) {
    if(onThread() && hybrid_time::frame.stage==hybrid_time::Stage::Legacy) { receiveAll();return; }
    originalReceive(client);
}
inline void previewCall(void *model,void *sound,float speed,int extra) {
    if(onThread() && hybrid_time::frame.stage==hybrid_time::Stage::Legacy) return;
    auto move=reinterpret_cast<PreviewMove>(field<void **>(model,0)[21]);
    move(model,sound,speed,extra);
}
// Replace only PUSH 0 (sound) + the three-byte virtual call. The caller has
// already pushed speed and extra. Fastcall consumes those two values (RET 8),
// while the native CMP and its incoming null-model branch remain intact.
inline void __fastcall previewNoSound(void *model,void *,float speed,int extra) {
    previewCall(model,nullptr,speed,extra);
}
inline void preview() {
    if(!onThread() || !previewSlot || !*previewSlot) return;
    hybrid_time::Scope continuous(hybrid_time::Stage::World);
    previewCall(*previewSlot,nullptr,1.f,0);
}

// This is the exact predicate selecting native ControlPlayer in CWndWorld's
// original Process. Other branches issue skills, auto-attacks or item commands;
// those branches remain in the legacy UI path and must not be cancelled here.
inline bool permitsHeldInput(void *window,void *player,void *world) {
    if(!window || !player || !world || (field<DWORD>(player,4)&1u) || field<void *>(player,0x16c)!=world) return false;
    auto *action=field<void *>(player,native_binding::cached.layout.action);
    if(!action) return false;
    const auto &layout=native_window_layout::current;
    const bool left=field<unsigned char>(window,0x45)!=0,selected=field<DWORD>(window,layout.selected)!=0;
    if(field<DWORD>(action,8)&0x108u) return !(left && selected);
    if(field<DWORD>(window,layout.command)!=UINT32_MAX) return false;
    const bool autoAttack=field<DWORD>(window,layout.autoAttack)!=0;
    if((left || autoAttack) && field<DWORD>(player,native_binding::cached.layout.goal)!=5) {
        bool expired=false;
        if(selected && !autoAttack) {
            void *timer=static_cast<char *>(window)+layout.timer;
            auto timeout=reinterpret_cast<TimerExpired>(field<void **>(timer,0)[2]);
            expired=timeout(timer)==TRUE;
        }
        if(!(autoAttack || (selected && expired))) return false;
        return field<void *>(world,native_binding::cached.layout.selection)==nullptr;
    }
    return true;
}
inline int __fastcall controlHook(void *window,void *,int flags,int mouseX,int mouseY) {
    if(onThread() && hybrid_time::frame.stage==hybrid_time::Stage::Legacy) return 0;
    return originalControl(window,flags,mouseX,mouseY);
}
inline void heldInput() {
    if(!onThread() || !originalControl || !playerSlot) return;
    void *window=native_world::activeWndWorld(),*world=native_world::getWorld(),*player=*playerSlot;
    if(!permitsHeldInput(window,player,world)) return;
    hybrid_time::Scope input(hybrid_time::Stage::Input);
    originalControl(window,0,field<int>(window,0xa8),field<int>(window,0xac));
}

struct AutoAttack {
    void *window=nullptr,*player=nullptr,*world=nullptr,*action=nullptr,*model=nullptr,*motion=nullptr;
    DWORD target=0;
};
inline bool ordinaryAttack(DWORD state) {
    const DWORD attack=state&0xff0000u;
    return attack>=0x10000u && attack<=0x80000u;
}
inline bool autoAttackContext(void *window,void *player,void *world) {
    if(!window || !player || !world || !field<DWORD>(window,native_window_layout::current.autoAttack) ||
       field<DWORD>(window,native_window_layout::current.command)!=UINT32_MAX || (field<DWORD>(player,4)&1u) ||
       field<void *>(player,0x16c)!=world || field<DWORD>(player,native_binding::cached.layout.goal)!=0) return false;
    auto action=field<void *>(player,native_binding::cached.layout.action);
    return action && !(field<DWORD>(action,8)&0x108u);
}
inline AutoAttack captureAutoAttack() {
    if(!onThread() || !requestTarget || !canTarget || !playerSlot) return {};
    auto window=native_world::activeWndWorld(),player=*playerSlot,world=native_world::getWorld();
    if(!autoAttackContext(window,player,world)) return {};
    auto action=field<void *>(player,native_binding::cached.layout.action);
    if(!ordinaryAttack(field<DWORD>(action,4))) return {};
    auto model=field<void *>(player,0x178);
    if(!model || !field<void *>(model,0x108)) return {};
    return {window,player,world,action,model,field<void *>(model,0x108),field<DWORD>(player,native_binding::cached.layout.target)};
}
inline void continueAutoAttack(const AutoAttack &before) {
    if(!before.player || !onThread() || !playerSlot || *playerSlot!=before.player ||
       native_world::activeWndWorld()!=before.window || native_world::getWorld()!=before.world ||
       !autoAttackContext(before.window,before.player,before.world) ||
       field<void *>(before.player,native_binding::cached.layout.action)!=before.action || (field<DWORD>(before.action,4)&0xff0000u) ||
       field<void *>(before.player,0x178)!=before.model || field<void *>(before.model,0x108)!=before.motion ||
       !field<int>(before.model,0x9c)) return;
    // Native CWndWorld::Process runs world -> target request. The hybrid UI
    // runs only on legacy ticks, so a fractional world update can otherwise
    // finish an attack, select idle on the next render and only then requeue
    // auto-attack. Complete that same native request immediately after world.
    // Never replay a skill, click, movement goal or request for a changed target.
    auto target=field<void *>(before.world,native_binding::cached.layout.selection);
    if(!target || (field<DWORD>(target,4)&1u) || field<DWORD>(target,0x170)!=5 ||
       field<void *>(target,0x16c)!=before.world || field<DWORD>(target,0x2d4)!=before.target) return;
    hybrid_time::Scope input(hybrid_time::Stage::Input);
    if(canTarget(before.player,target)) requestTarget(before.window,target);
}
inline TargetCheck targetCheck(HMODULE image,const unsigned char *call) {
    client_detail::Image scan(image);
    const DWORD site=scan.relative(DWORD(reinterpret_cast<uintptr_t>(call)));
    if(!site || !scan.bytes(site,"E8 ?? ?? ?? ??"))return nullptr;
    const DWORD target=DWORD(site+5+int32_t(scan.value(site+1)));
    // Both inspected implementations retain ECX=this, one stack argument and
    // the native target-permission checks; the new build realigns its stack.
    const DWORD old=scan.find("55 8B EC 83 EC 08 53 8B D9 56 57 6A 51 8D 8B ?? 03 00 00 89 5D FC E8 ?? ?? ?? ?? 85 C0 75 2C 8B 7D 08 33 F6 8B 83 6C 01 00 00");
    const DWORD updated=scan.find(native_binding::cached.layout.expanded() ?
        "53 8B DC 83 EC 08 83 E4 F8 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 83 EC 08 56 57 8B F9 6A 51 89 7D F8 8D 8F ?? 03 00 00 E8 ?? ?? ?? ?? 85 C0 75 2F 8B 87 6C 01 00 00 33 F6 8B 7B 08" :
        "53 8B DC 83 EC 08 83 E4 F8 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 83 EC 08 56 57 8B F9 6A 51 89 7D FC 8D 8F ?? 03 00 00 E8 ?? ?? ?? ?? 85 C0 75 2F 8B 87 6C 01 00 00 33 F6 8B 7B 08");
    if(!target || (target!=updated && (native_binding::cached.layout.expanded() || target!=old)))return nullptr;
    if(scan.value(target+(target==old?15:36))!=native_binding::cached.layout.action+0x4c)return nullptr;
    return reinterpret_cast<TargetCheck>(reinterpret_cast<unsigned char *>(image)+target);
}
inline bool installControls(HMODULE image,native_binding::Image &scan);
inline bool install() {
    if(active) return true;
#if !FENB_NATIVE_X86_ASM
    return false;
#else
    auto image=native_patch::image();native_binding::Image scan(image);
    if(!scan.bytes(0x3c3510,"55 8B EC 83 EC 08 53 8B D9 83 7B 04 00 75 07")) return false;
    networkClients[0]=scan.address(0x868f90);networkClients[1]=scan.address(0x82cc70);networkClients[2]=scan.address(0x82a620);
    nativeMilliseconds=reinterpret_cast<DWORD *>(scan.address(0x841cd0));nativeSeconds=reinterpret_cast<DWORD *>(scan.address(0x841cd4));
    processCounter=reinterpret_cast<DWORD *>(scan.address(0x841d04));
    playerSlot=reinterpret_cast<void **>(scan.address(0x841ccc));
    const unsigned char receive0[]={0xe8,0xf8,0x8c,0x2e,0x00},receive1[]={0xe8,0x8c,0x8c,0x2e,0x00},receive2[]={0xe8,0x82,0x8c,0x2e,0x00};
    if(native_binding::cached.ready(native_binding::Part::Receive) &&
        patches.call(scan.address(0xda813),receive0,reinterpret_cast<void *>(&receiveHook)) &&
        patches.call(scan.address(0xda87f),receive1,reinterpret_cast<void *>(&receiveHook)) &&
        patches.call(scan.address(0xda889),receive2,reinterpret_cast<void *>(&receiveHook)) && patches.apply())
        originalReceive=reinterpret_cast<Receive>(scan.address(0x3c3510));
    else patches.clear();
    const unsigned char oldPreview[]={0x6a,0,0xff,0x50,0x54};
    if(native_binding::cached.ready(native_binding::Part::Preview) &&
       previewPatches.call(scan.address(0xdabd0),oldPreview,reinterpret_cast<void *>(&previewNoSound)) &&
       previewPatches.apply())previewSlot=reinterpret_cast<void **>(scan.address(0x841e10));
    else previewPatches.clear();
    if(!installControls(image,scan)) {
        controlPatches.clear();native_camera::keys=nullptr;
        Log("FPS input: using native control and keyboard ticks.");
    }
    hasReceived=false;active=true;return true;
#endif
}
inline bool installControls(HMODULE image,native_binding::Image &scan) {
    if(!native_binding::cached.ready(native_binding::Part::Input) ||
       !scan.bytes(0x1506c0,"55 8B EC 83 E4 F8 56 8B 35 ?? ?? ?? ?? 57 8B F9 85 F6") ||
       !scan.bytes(0x13d340,"55 8B EC 83 E4 F0 83 EC 28 A1 ?? ?? ?? ?? 33 C4") ||
       !scan.calls(0x140982,0x13d340)) return false;
    native_window_layout::Layout windowLayout;
    const auto check=targetCheck(image,scan.address(0x140972));
    if(!check || !native_window_layout::discover(image,windowLayout))return false;
    const unsigned char control0[]={0xe8,0x22,0xfd,0x00,0x00},control1[]={0xe8,0xc8,0xfc,0x00,0x00};
    bool ok=controlPatches.call(scan.address(0x140999),control0,reinterpret_cast<void *>(&controlHook)) &&
        controlPatches.call(scan.address(0x1409f3),control1,reinterpret_cast<void *>(&controlHook));
    unsigned char oldKeyboard[7]={0x80,0x3d,0,0,0,0,0},newKeyboard[7]={0xe9,0,0,0,0,0x90,0x90};
    const uint32_t keyAddress=uint32_t(reinterpret_cast<uintptr_t>(scan.address(0x841d35))),keyboardOffset=uint32_t(scan.address(0x140ff0)-(scan.address(0x140dbb)+5));
    std::memcpy(oldKeyboard+2,&keyAddress,4);std::memcpy(newKeyboard+1,&keyboardOffset,4);
    ok=ok && controlPatches.add(scan.address(0x140dbb),oldKeyboard,newKeyboard,7);
    if(!ok || !native_camera::prepareControls(scan,controlPatches) || !controlPatches.apply())return false;
    native_window_layout::current=windowLayout;
    originalControl=reinterpret_cast<Control>(scan.address(0x1506c0));
    canTarget=check;requestTarget=reinterpret_cast<TargetRequest>(scan.address(0x13d340));
    return true;
}
inline void uninstall() {
    active=false;previewPatches.clear();controlPatches.clear();native_camera::keys=nullptr;patches.clear();hasReceived=false;receivedSerial=0;
    for(auto &client:networkClients) client=nullptr;
    nativeMilliseconds=nativeSeconds=processCounter=nullptr;previewSlot=playerSlot=nullptr;
    originalReceive=nullptr;originalControl=nullptr;canTarget=nullptr;requestTarget=nullptr;
}
}
