#pragma once
#include "common.hpp"
#include <cstdio>
#include <cwchar>
// Only linked into the opt-in pose profiling DLL. A bounded experiment starts
// on activation. Runs on the owner thread, after the previous batch joined.
namespace render_pose {
// Read-only, process-scoped signal held by the collector. No commands,
// paths, input events or shared settings cross this boundary.
inline bool profileRequested() {
    static thread_local ULONGLONG next{};
    static thread_local bool requested{};
    const auto t=GetTickCount64();
    if(t>=next) {
        next=t+500;
        wchar_t name[80]{};
        std::swprintf(name,80,L"Local\\FENB.PoseProfile.%lu",GetCurrentProcessId());
        HANDLE event=OpenEventW(SYNCHRONIZE,FALSE,name);
        requested=event && WaitForSingleObject(event,0)==WAIT_OBJECT_0;
        if(event)CloseHandle(event);
    }
    return requested;
}
struct ProfileFrame {
    long long snapshot{}, submit{}, owner{}, wait{}, lookup{}, copy{}, native{}, paletteHit{}, paletteMiss{}, paletteDirect{};
    unsigned objects{}, queued{}, jobs{}, hits{}, repeats{}, fallback{}, checked{}, paletteHits{}, paletteMisses{},
             hitSamples{}, missSamples{}, directSamples{}, copiedBytes{};
};
struct Profile {
    // Mirrored orders balance early and late position. N retains hook overhead.
    static constexpr char order[]="NCWPFFPWCN";
    static constexpr unsigned capacity=8192;
    ProfileFrame frame{};
    struct Row { ProfileFrame data; long long end; int focused; };
    std::array<Row,capacity> rows{};
    unsigned count{}, step{}, sequence{};
    long long hz{}, start{};
    bool running{};
    char mode='F';
    static long long now() {
        LARGE_INTEGER t{};
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    }
    void begin() {
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        hz=frequency.QuadPart;
        count=step=sequence=0;
        start=now();
        frame={};
        mode=order[step];
        running=true;
    }
    bool workers() const { return mode=='W' || mode=='P' || mode=='F'; }
    bool reuse() const { return mode=='C' || mode=='P' || mode=='F'; }
    bool palette() const { return mode=='C' || mode=='F'; }
    void finishFrame() {
        if(!running)return;
        auto t=now();
        if(t-start>=hz*3 && count<capacity) {
            DWORD pid{};
            GetWindowThreadProcessId(GetForegroundWindow(),&pid);
            rows[count++]={frame,t,int(pid==GetCurrentProcessId())};
        }
        frame={};
        if(t-start<hz*23)return;
        write();
        if(++step==sizeof(order)-1) {
            mode='F';
            running=false;
            return;
        }
        mode=order[step];
        count=0;
        start=now(); // Keep log writes outside the next sample.
    }
    void write() noexcept {
        try {
            std::string block;
            block.reserve(200*count);
            for(unsigned i=0;i<count;++i) {
                const auto &[v,end,focus]=rows[i];
                char text[768]{};
                std::snprintf(text,sizeof text,
                    "FENB_POSE,%lu,%lld,%u,%c,%u,%d,%lld,%lld,"
                    "%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,"
                    "%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld",
                    GetCurrentProcessId(),start,step,mode,i,focus,hz,end,
                    v.objects,v.queued,v.jobs,v.hits,v.repeats,v.fallback,v.checked,
                    v.paletteHits,v.paletteMisses,v.hitSamples,v.missSamples,v.directSamples,v.copiedBytes,
                    v.snapshot,v.submit,v.owner,v.wait,v.lookup,v.copy,v.native,
                    v.paletteHit,v.paletteMiss,v.paletteDirect);
                if(i)block+='\n';
                block+=text;
            }
            if(count)Log(block.c_str());
        } catch(...) { /* Leave a missing block rather than interrupt a frame. */ }
    }
};
inline Profile profile;
struct Timed {
    long long &total;
    long long start=Profile::now();
    ~Timed(){total+=Profile::now()-start;}
};
}
