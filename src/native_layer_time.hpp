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
struct Binding {
    HMODULE module=nullptr;
    std::array<native_binding::Point,std::size(References)> points{};
    size_t index(DWORD ref) const {
        return size_t(std::find(std::begin(References),std::end(References),ref)-std::begin(References));
    }
    unsigned char *address(DWORD ref) const {
        const auto i=index(ref);
        return i<points.size() && points[i].rva?reinterpret_cast<unsigned char *>(module)+points[i].rva:nullptr;
    }
    bool discover(HMODULE image) {
        module=image;points={};client_detail::Image scan(image);
        using namespace native_binding::catalog;
        for(size_t i=0;i<points.size();++i) {
            const auto spec=std::lower_bound(std::begin(specs),std::end(specs),References[i],
                [](const auto &s,DWORD ref) { return s.reference<ref; });
            if(spec==std::end(specs) || spec->reference!=References[i] ||
               (spec->kind!=Kind::Code && spec->kind!=Kind::Operand))return false;
            auto &p=points[i];p.anchor=scan.find(spec->probe);
            if(!p.anchor)return false;
            p.rva=spec->kind==Kind::Code?p.anchor+spec->offset:scan.relative(scan.value(p.anchor+spec->offset));
            constexpr DWORD access=IMAGE_SCN_MEM_READ|IMAGE_SCN_MEM_WRITE|IMAGE_SCN_MEM_EXECUTE;
            if(!p.rva || !scan.section(p.rva,4,spec->access,access&~spec->access))return false;
        }
        // Retain generated operand relationships within this adapter as well
        // as the exact store checks below; wildcard addresses are not trusted.
        for(const auto &check:checks) {
            const auto source=index(specs[check.source].reference),target=index(specs[check.target].reference);
            if(source==points.size() || target==points.size())continue;
            const DWORD at=points[source].anchor+check.offset;
            const DWORD actual=check.relative?DWORD(at+4+int32_t(scan.value(at))):scan.relative(scan.value(at));
            if(actual!=points[target].rva)return false;
        }
        return true;
    }
};
inline native_patch::Set patches;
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
        if(!std::isfinite(*offsets[i]))continue;
        if(!started || *offsets[i]!=written[i])phases[i]=*offsets[i];
        phases[i]+=double(*increments[i])*frame.ticks;written[i]=*offsets[i]=float(phases[i]);
    }
    serial=frame.serial;started=true;
}
inline void advanceFallback(int64_t now,int64_t frequency) {
    auto frame=fallbackClock.advance(now,frequency);frame.thread=GetCurrentThreadId();beginFrame(frame);
}
inline bool install() {
    if(installed)return true;
    Binding scan;if(!scan.discover(native_patch::image()))return false;
    offsets[0]=reinterpret_cast<float *>(scan.address(0x9abbe8));
    offsets[1]=reinterpret_cast<float *>(scan.address(0x9abbec));
    offsets[2]=reinterpret_cast<float *>(scan.address(0x84215c));offsets[3]=reinterpret_cast<float *>(scan.address(0x842158));
    offsets[4]=reinterpret_cast<float *>(scan.address(0x842164));offsets[5]=reinterpret_cast<float *>(scan.address(0x842160));
    increments[0]=increments[1]=reinterpret_cast<float *>(scan.address(0x7b9c7c));
    increments[2]=increments[3]=reinterpret_cast<float *>(scan.address(0x7b9c80));
    increments[4]=increments[5]=reinterpret_cast<float *>(scan.address(0x7b9c84));
    for(size_t i=0;i<std::size(offsets);++i)if(!offsets[i] || !increments[i])return false;
    if(*increments[0]!=.0002f || *increments[2]!=.001f || *increments[4]!=.0015f)return false;
    patches.clear();
    const unsigned char nop[8]={0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90};
    const DWORD stores[]={0x3897ef,0x3897f7,0x2f8d50,0x2f8d6c,0x2f8d80,0x2f8d94};
    for(size_t i=0;i<std::size(offsets);++i) {
        unsigned char store[8]={0xf3,0x0f,0x11,static_cast<unsigned char>(i==0?0x0d:i==1?0x15:0x05)};
        const uint32_t address=uint32_t(reinterpret_cast<uintptr_t>(offsets[i]));std::memcpy(store+4,&address,4);
        if(!patches.add(scan.address(stores[i]),store,nop,8)) { patches.clear();return false; }
    }
    if(!patches.apply()) { patches.clear();return false; }
    reset();installed=true;Log("Native cloud-layer timing: elapsed-time drift installed for sky and both terrain-cloud layers; render passes do not advance offsets.");return true;
}
inline void uninstall() { installed=false;patches.clear();reset();std::fill(std::begin(offsets),std::end(offsets),nullptr);std::fill(std::begin(increments),std::end(increments),nullptr); }
}
