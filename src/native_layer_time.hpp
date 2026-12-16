#pragma once
#include "native_binding.hpp"
#include "hybrid_time.hpp"

// CSky and the terrain cloud plane use separate texture-transform offsets.
// Advance all six by elapsed time, rather than by the number of render passes.
namespace native_layer_time {
// Cloud rendering has no dependency on CMover's member layout. Resolve only
// this adapter's generated probes so a changed actor ABI cannot disable it.
inline constexpr DWORD References[]={0x38975a,0x3897ef,0x3897f7,0x2f8d3c,0x2f8d50,0x2f8d6c,0x2f8d80,0x2f8d94,
    0x9abbe8,0x9abbec,0x84215c,0x842158,0x842164,0x842160,0x7b9c7c,0x7b9c80,0x7b9c84};
using Binding=native_binding::Subset<References>;
inline constexpr DWORD Sky[]={0x38975a,0x3897ef,0x3897f7,0x9abbe8,0x9abbec,0x7b9c7c};
inline constexpr DWORD Terrain[]={0x2f8d3c,0x2f8d50,0x2f8d6c,0x2f8d80,0x2f8d94,
    0x84215c,0x842158,0x842164,0x842160,0x7b9c80,0x7b9c84};
inline native_patch::Set skyPatches,terrainPatches;
inline hybrid_time::Clock fallbackClock;
inline float *offsets[6]{},*increments[6]{};
inline double phases[6]{};
inline float written[6]{};
inline uint64_t serial=0;
inline bool installed=false,started=false;
inline void reset() { started=false;serial=0;fallbackClock.reset(); }
inline void beginFrame(const hybrid_time::Frame &frame) {
    if(!installed || !frame.active || frame.thread!=GetCurrentThreadId() ||
       (started && serial==frame.serial) || !std::isfinite(frame.ticks) || frame.ticks<0 || frame.ticks>16)return;
    for(size_t i=0;i<std::size(offsets);++i) {
        if(!offsets[i] || !std::isfinite(*offsets[i]))continue;
        if(!started || *offsets[i]!=written[i])phases[i]=*offsets[i];
        phases[i]+=double(*increments[i])*frame.ticks;written[i]=*offsets[i]=float(phases[i]);
    }
    serial=frame.serial;started=true;
}
inline void advanceFallback(int64_t now,int64_t frequency) {
    auto frame=fallbackClock.advance(now,frequency);frame.thread=GetCurrentThreadId();beginFrame(frame);
}
template<const auto &Group> bool installGroup(HMODULE module,const client_detail::Image &image,
        native_patch::Set &patches,size_t first,size_t end) {
    native_binding::Subset<Group> scan;
    if(!scan.discover(module,image))return false;
    constexpr DWORD stores[]={0x3897ef,0x3897f7,0x2f8d50,0x2f8d6c,0x2f8d80,0x2f8d94};
    constexpr DWORD rates[]={0x7b9c7c,0x7b9c80,0x7b9c84};
    constexpr float expected[]={.0002f,.001f,.0015f};
    const unsigned char nop[8]={0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90};
    for(size_t i=first;i<end;++i) {
        auto *rate=reinterpret_cast<float *>(scan.address(rates[i/2]));
        auto *offset=scan.address(References[8+i]);
        if(!rate || !offset || *rate!=expected[i/2])return false;
        unsigned char store[8]={0xf3,0x0f,0x11,static_cast<unsigned char>(i==0?0x0d:i==1?0x15:0x05)};
        std::memcpy(store+4,&offset,4);
        if(!patches.add(scan.address(stores[i]),store,nop,8))return false;
    }
    if(!patches.apply())return false;
    for(size_t i=first;i<end;++i) {
        offsets[i]=reinterpret_cast<float *>(scan.address(References[8+i]));
        increments[i]=reinterpret_cast<float *>(scan.address(rates[i/2]));
    }
    return true;
}
inline bool install() {
    if(installed)return true;
    auto module=native_patch::image();client_detail::Image image(module);
    if(!installGroup<Sky>(module,image,skyPatches,0,2))skyPatches.clear();
    if(!installGroup<Terrain>(module,image,terrainPatches,2,6))terrainPatches.clear();
    reset();installed=offsets[0] || offsets[2];return installed;
}
inline void uninstall() { installed=false;skyPatches.clear();terrainPatches.clear();reset();std::fill(std::begin(offsets),std::end(offsets),nullptr);std::fill(std::begin(increments),std::end(increments),nullptr); }
}
