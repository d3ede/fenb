#pragma once
#include "native_binding.hpp"
#include "hybrid_time.hpp"

// CSfxModel::Process advances particle motion, keyframes and expiry by one
// native tick. Some callers live in Render, others in the continuous world.
// Share a per-model budget across those callers and every pass of one frame.
namespace native_sfx_time {
template<class T> T &field(void *p,size_t at) { return *reinterpret_cast<T *>(static_cast<char *>(p)+at); }
using Process=BOOL(__thiscall *)(void *);
using Destroy=void *(__thiscall *)(void *,unsigned);
inline Process original=nullptr;
inline Destroy originalDestroy=nullptr;
inline native_binding::Set patches;
inline native_patch::Set renderPatches;
inline size_t timedSites=0;
inline bool renderOnly=false;
inline bool installed=false;
inline uint64_t serial=0;
inline DWORD thread=0;
inline unsigned budget=0;
struct Clock { uint64_t serial=0;unsigned used=0;bool ended=false;WORD endFrame=0;void *asset=nullptr; };
inline std::unordered_map<void *,Clock> clocks;
inline std::mutex mutex;
inline void reset() { std::lock_guard lock(mutex);clocks.clear();budget=0;thread=0;serial=0; }
inline void beginFrame(const hybrid_time::Frame &frame) {
    std::lock_guard lock(mutex);
    if(clocks.size()>65536)clocks.clear();
    serial=frame.serial;thread=frame.thread;budget=std::min(frame.legacy,16u);
}
inline void beginFallback(unsigned steps) {
    if(renderOnly)beginFrame({.legacy=steps,.serial=serial+1,.thread=GetCurrentThreadId()});
}
inline bool active() {
    if(!installed || thread!=GetCurrentThreadId())return false;
    return renderOnly || (hybrid_time::frame.active && hybrid_time::frame.thread==thread && hybrid_time::frame.serial==serial);
}
inline BOOL __fastcall processHook(void *model,void *) {
    if(!active())return original(model);
    unsigned count=renderOnly ? budget : hybrid_time::frame.stage==hybrid_time::Stage::Legacy ? 1u :
        hybrid_time::frame.stage==hybrid_time::Stage::World ? hybrid_time::frame.legacy : budget;
    count=std::min(count,budget);
    for(unsigned i=0;i<count;++i) {
        {
            std::lock_guard lock(mutex);auto &clock=clocks[model];
            if(clock.serial!=serial) { clock.serial=serial;clock.used=0;clock.ended=false; }
            auto asset=field<void *>(model,0xe8);
            if(clock.asset!=asset || field<WORD>(model,0x150)!=clock.endFrame)clock.ended=false;
            clock.asset=asset;
            if(clock.used>=budget || clock.ended)return FALSE;
            ++clock.used;
        }
        const BOOL ended=original(model);
        if(ended) {
            std::lock_guard lock(mutex);
            if(auto found=clocks.find(model);found!=clocks.end()) {
                found->second.ended=true;found->second.endFrame=field<WORD>(model,0x150);
            }
            return ended; // Native caller owns looping, model replacement and deletion.
        }
    }
    return FALSE;
}
inline void *__fastcall destroyHook(void *model,void *,unsigned flags) {
    { std::lock_guard lock(mutex);clocks.erase(model); }
    return originalDestroy(model,flags);
}
// In fixed-step mode the game already advances world effects on native ticks.
// Only the two equipment arrays and the attached render layer need a budget.
inline constexpr DWORD RenderSites[]={0x35ec9d,0x35ecff,0x362aca};
inline constexpr DWORD RenderReferences[]={0x352380,0x34f230,0x7b73f4,RenderSites[0],RenderSites[1],RenderSites[2]};
inline constexpr DWORD RenderModel[]={0x352380,0x34f230,0x7b73f4};
template<DWORD Site> inline constexpr DWORD RenderCall[]={0x352380,Site};
template<DWORD Site> bool installRenderCall(HMODULE image,const client_detail::Image &scan,unsigned char *process) {
    native_binding::Subset<RenderCall<Site>> binding;
    if(!binding.discover(image,scan) || binding.address(0x352380)!=process)return false;
    auto *site=binding.address(Site);
    unsigned char expected[5]={0xe8};
    const uint32_t delta=uint32_t(uintptr_t(process)-uintptr_t(site)-5);
    std::memcpy(expected+1,&delta,4);
    return renderPatches.call(site,expected,reinterpret_cast<void *>(&processHook));
}
inline bool installFallback() {
    if(installed)return renderOnly;
    auto image=native_patch::image();
    client_detail::Image scan(image);
    native_binding::Subset<RenderModel> binding;
    if(!binding.discover(image,scan))return false;
    const DWORD name=scan.string(".?AVCSfxModel@@");
    const DWORD table=name>=8?scan.typeTable(name-8):0;
    auto *base=reinterpret_cast<unsigned char *>(image);
    if(!table || binding.address(0x7b73f4)!=base+table ||
       scan.value(table)!=uintptr_t(binding.address(0x34f230)))return false;
    auto *process=binding.address(0x352380);
    renderPatches.clear();
    size_t accepted=0;
    for(auto add:{&installRenderCall<RenderSites[0]>,&installRenderCall<RenderSites[1]>,&installRenderCall<RenderSites[2]>})
        if(add(image,scan,process))++accepted;
    if(!accepted)return false;
    original=reinterpret_cast<Process>(process);
    originalDestroy=reinterpret_cast<Destroy>(binding.address(0x34f230));
    if(!renderPatches.pointer(reinterpret_cast<void **>(base+table),binding.address(0x34f230),
                              reinterpret_cast<void *>(&destroyHook)) || !renderPatches.apply()) {
        renderPatches.clear();original=nullptr;originalDestroy=nullptr;return false;
    }
    timedSites=accepted;reset();renderOnly=true;installed=true;return true;
}
inline bool install() {
    if(installed)return !renderOnly;
    native_binding::Image scan(native_patch::image());
    if(!scan.bytes(0x352380,"55 8B EC 83 E4 F8 83 EC 6C 53 8B D9 33 D2 56") ||
       !scan.bytes(0x34f230,"55 8B EC 6A FF 68 ?? ?? ?? ?? 64 A1") ||
       !scan.bytes(0x837fbc,"?? ?? ?? ?? ?? ?? ?? ?? 2E 3F 41 56 43 53 66 78 4D 6F 64 65 6C 40 40 00"))return false;
    auto table=reinterpret_cast<void **>(scan.address(0x7b73f4));
    auto locator=table ? field<void *>(table-1,0) : nullptr;
    if(!table || table[0]!=scan.address(0x34f230) || !locator || field<void *>(locator,12)!=scan.address(0x837fbc))return false;
    original=reinterpret_cast<Process>(scan.address(0x352380));originalDestroy=reinterpret_cast<Destroy>(table[0]);
    patches.clear();
    size_t accepted=0;
    for(DWORD site:native_binding::catalog::sfxProcessCalls) {
        if(!scan.calls(site,0x352380))continue;
        unsigned char call[5]={0xe8};const uint32_t offset=0x352380u-site-5u;std::memcpy(call+1,&offset,4);
        if(patches.call(scan.address(site),call,reinterpret_cast<void *>(&processHook)))++accepted;
    }
    if(!accepted || !patches.pointer(table,table[0],reinterpret_cast<void *>(&destroyHook)) || !patches.apply()) { patches.clear();return false; }
    timedSites=accepted;reset();installed=true;Log("Native SFX timing: shared legacy budgets installed for world, attachment and render-driven effects.");return true;
}
inline void uninstall() {
    installed=false;timedSites=0;renderOnly=false;renderPatches.clear();patches.clear();
    reset();original=nullptr;originalDestroy=nullptr;
}
}
