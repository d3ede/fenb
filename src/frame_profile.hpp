#pragma once
// Included only in the opt-in frame profiler. No game pointers are retained.
#include "common.hpp"
#include <array>
#include <cstdio>
#include <cwchar>
#include <cstdint>

namespace frame_profile {
using Tick=long long;
inline Tick now(){ LARGE_INTEGER t{}; QueryPerformanceCounter(&t);return t.QuadPart; }
inline unsigned long long cycles(){
    ULONG64 n=0;
    return QueryThreadCycleTime(GetCurrentThread(),&n)?n:0;
}
enum Stage { Gap, Move, Legacy, World, Movers, UpdateSfx, Items, OtherUpdate, Followers,
             Scene, Gather, Sort, Objects, Effects, Signs, Hud, Fenb, Present, Count };
inline constexpr const char *names[]={"gap","move","legacy","world","movers","updateSfx","items",
    "otherUpdate","followers","scene","gather","sort","objects","effects","signs","hud","fenb","present"};
enum Api { Draw, Fan, Indexed, Immediate, State, Bind, Transform, Constants, Buffer, Target, Other,
           Stream, Indices, Texture, Format, RenderState, Sampler, TextureStage, VertexConstants,
           LockVB, UnlockVB, LockIB, UnlockIB, Create, Ref, ApiCount };
inline constexpr const char *apis[]={"draw","fan","indexed","up","state","bind","transform","constants","buffer","target","other",
    "SetStreamSource","SetIndices","SetTexture","format","SetRenderState","SetSamplerState","SetTextureStageState",
    "SetVertexShaderConstantF","lockVB","unlockVB","lockIB","unlockIB","create","com"};
static_assert(std::size(names)==Count && std::size(apis)==ApiCount);
struct Row {
    Tick end{},duration{},time[Count]{},api[ApiCount]{},inStage[Count]{};
    unsigned long long totalCycles{},presentCycles{};
    unsigned calls[ApiCount]{},visits[Count]{},objects{},draws{},fans{},flags{},detail{};
    Tick lookup{},lock{},forward{};
    unsigned hits{},misses{},forwarded{};
};
struct Recorder {
    Row row{};
    Stage stage=Gap;
    Tick start{},previous{};
    unsigned long long initialCycles{},presentStart{};
    unsigned depth{};
    bool invalid{};
    void begin(Tick t,unsigned detail) {
        row={};row.detail=detail;
        stage=Gap;previous=start=t;
        depth=0;invalid=false;
        initialCycles=cycles();
    }
    void enter(Stage next,Tick t){
        row.time[stage]+=t-previous;
        previous=t;stage=next;
    }
    void change(Stage next){
        enter(next,now());
        ++row.visits[next];
    }
    void close(Tick t) {
        enter(Gap,t);
        row.end=t;row.duration=t-start;
        const auto last=cycles();
        if(initialCycles && last>=initialCycles)row.totalCycles=last-initialCycles;
    }
};
inline thread_local Recorder *active=nullptr;
struct Lookup {
    Recorder *r=active && active->row.detail==2?active:nullptr;
    Tick start=r?now():0;
    void locked(){if(r){++r->row.misses;r->row.lock+=now()-start;}}
    void hit(){if(r)++r->row.hits;}
    ~Lookup(){if(r)r->row.lookup+=now()-start;}
};
// Detail 1 measures entire wrappers. Detail 2 times downstream calls
// and resource lookup separately, without nesting timers in wrapper costs.
template<class F> inline HRESULT downstream(Api api,F call) {
    auto *r=active;
    if(!r || r->row.detail!=2)return call();
    ++r->row.calls[api];
    const auto stage=r->stage;
    const Tick t=now();
    const auto hr=call();
    const Tick dt=now()-t;
    r->row.api[api]+=dt;
    r->row.inStage[stage]+=dt;
    if(api<=Immediate){++r->row.forwarded;r->row.forward+=dt;}
    return hr;
}
inline void change(Stage s){if(active)active->change(s);}
struct Scope {
    Recorder *r=active;
    Stage parent=Gap;
    explicit Scope(Stage s){
        if(r){parent=r->stage;++r->depth;r->change(s);}
    }
    ~Scope(){if(r && r==active && r->depth){r->enter(parent,now());--r->depth;}}
};
inline void scene(){
    if(active && !active->depth && active->stage==Gap)change(Scene);
}
inline void hud(){
    if(active && !active->depth && (active->stage==Scene || active->stage==Gap))change(Hud);
}
inline void sorted(size_t n) {
    if(active && active->stage==Gather){
        active->row.objects+=unsigned(n);
        change(Objects);
    }
}
// D3D timings overlap the stage table. Instrument only a subset of frames.
// Count draws on all frames to compare scene composition between the two sets.
struct Call {
    Api api;
    Recorder *r=active;
    Tick started{};
    Stage stage{};
    explicit Call(Api a):api(a) {
        if(!r)return;
        if(a<=Immediate){++r->row.draws;if(a==Fan)++r->row.fans;}
        if(r->row.detail!=1)return;
        stage=r->stage;
        ++r->row.calls[a];
        started=now();
    }
    ~Call(){
        if(!started || r!=active)return;
        const Tick dt=now()-started;
        r->row.api[api]+=dt;
        r->row.inStage[stage]+=dt;
    }
};
inline void sending(){
    if(active){active->presentStart=cycles();change(Present);}
}
inline void returned(){
    if(active){
        change(Fenb);
        const auto end=cycles();
        if(active->presentStart && end>=active->presentStart)
            active->row.presentCycles+=end-active->presentStart;
    }
}
inline void invalidate(){if(active)active->invalid=true;}
struct Capture {
    static constexpr unsigned limit=4096;
    Recorder clock{};
    std::array<Row,limit> rows{};
    Tick hz{},origin{};
    unsigned count{},frame{};
    DWORD pid{},tid{};
    bool armed=true;
    ULONGLONG poll{};
    bool signal(){
        wchar_t name[80]{};
        std::swprintf(name,80,L"Local\\FENB.FrameProfile.%lu",GetCurrentProcessId());
        const HANDLE e=OpenEventW(SYNCHRONIZE,FALSE,name);
        if(!e)return false;
        const bool ok=WaitForSingleObject(e,0)==WAIT_OBJECT_0;
        CloseHandle(e);
        return ok;
    }
    bool write() noexcept {
        try {
            const auto base=ModuleDirectory()+L"FENB-frame-"+std::to_wstring(pid)+L"-"+std::to_wstring(origin);
            const auto tmp=base+L".tmp",final=base+L".csv";
            auto *out=_wfopen(tmp.c_str(),L"wbx");
            if(!out)return false;
            std::fprintf(out,"pid,tid,hz,index,end,ticks,flags,detail,objectCount,draws,fans,cycles,presentCycles,lookup,lookupToLock,hits,misses,forward,forwarded");
            for(auto name:names)std::fprintf(out,",%s,n_%s,dx_%s",name,name,name);
            for(auto api:apis)std::fprintf(out,",api_%s,calls_%s",api,api);
            for(unsigned k=0;k<count;++k){
                const auto &v=rows[k];
                std::fprintf(out,"\n%lu,%lu,%lld,%u,%lld,%lld,%u,%u,%u,%u,%u,%llu,%llu",
                    pid,tid,hz,k,v.end,v.duration,v.flags,v.detail,v.objects,v.draws,v.fans,v.totalCycles,v.presentCycles);
                std::fprintf(out,",%lld,%lld,%u,%u,%lld,%u",v.lookup,v.lock,v.hits,v.misses,v.forward,v.forwarded);
                for(int i=0;i<Count;++i)std::fprintf(out,",%lld,%u,%lld",v.time[i],v.visits[i],v.inStage[i]);
                for(int i=0;i<ApiCount;++i)std::fprintf(out,",%lld,%u",v.api[i],v.calls[i]);
            }
            std::fputc('\n',out);
            const bool error=std::ferror(out)!=0;
            if(std::fclose(out) || error)return false;
            return MoveFileW(tmp.c_str(),final.c_str())!=FALSE;
        }catch(...){return false;}
    }
    void boundary(unsigned flags) noexcept {
        const auto t=GetTickCount64();
        if(!active){
            if(t<poll)return;
            poll=t+250;
            if(!signal()){armed=true;return;}
            if(!armed)return;
            LARGE_INTEGER f{};QueryPerformanceFrequency(&f);hz=f.QuadPart;
            pid=GetCurrentProcessId();tid=GetCurrentThreadId();
            count=frame=0;origin=now();active=&clock;armed=false;
            clock.begin(origin,false);return;
        }
        auto end=now();
        if(clock.depth){clock.invalid=true;return;}
        clock.close(end);
        ++frame;
        if(end-origin>=hz*2){
            DWORD fg{};
            GetWindowThreadProcessId(GetForegroundWindow(),&fg);
            clock.row.flags=flags|(pid==fg?1u:0u)|(clock.invalid?32u:0u);
            rows[count++]=clock.row;
        }
        if(count==limit || end-origin>=hz*32 || (t>=poll && !signal())){
            active=nullptr;
            poll=t+250;
            if(count && !write())Log("Frame profile: failed to save capture.");
            return;
        }
        if(t>=poll)poll=t+250;
        clock.begin(end,frame%11==0?1u:frame%11==5?2u:0u);
    }
};
// A single presenting thread owns the recorder. Ignore other threads and
// devices. The first owner is released again when the signal goes away.
inline Capture capture;
inline std::atomic<DWORD> owner{};
inline const void *device=nullptr;
inline void release(const void *runtime) {
    if(owner.load()==GetCurrentThreadId() && device==runtime) {
        active=nullptr;device=nullptr;owner.store(0);
    }
}
inline void boundary(const void *runtime,unsigned flags) noexcept {
    const auto id=GetCurrentThreadId();
    DWORD current=owner.load();
    if(current!=id){
        if(current || !owner.compare_exchange_strong(current,id))return;
        device=runtime;
    }
    if(device!=runtime)return;
    capture.boundary(flags);
    if(!active){device=nullptr;owner.store(0);}
}
}
