#pragma once
#include <cstdio>
namespace trail_timing {
// Only the headless test explicitly enables these inclusive counters.
// Exclude the ten complete warm-up routes from every counter.
enum Step { Start, Reuse, ReuseTrail, Glow, Capture, Finish, Mesh, Merge, Submit, Draw, Count };
struct Counters {
    unsigned warm=0,frames=0;
    bool enabled=false,active=false;
    unsigned views=0;
    bool reverse=false;
    bool useBatch()const{
        if(!views)return true;
        const auto phase=(frames/views)%4;
        return (phase==1 || phase==2)!=reverse;
    }
    struct Sample { long long ticks=0; unsigned count=0; } data[Count];
    void init(){
        *this={};
        char value[8]{};
        if(GetEnvironmentVariableA("FENB_REPLAY_ALTERNATE",value,sizeof(value))==2 &&
           (value[0]=='A'||value[0]=='B') && value[1]>='1' && value[1]<='9'){
            views=value[1]-'0';
            reverse=value[0]=='B';
        }
        auto n=GetEnvironmentVariableA("FENB_REPLAY_TRAIL_WARMUP",value,sizeof(value));
        if(!n||n>=sizeof(value))return;
        for(unsigned i=0;i<n;++i){
            if(value[i]<'0'||value[i]>'9')return;
            warm=warm*10+(value[i]-'0');
        }
        enabled=true;
        active=!warm;
    }
    void present(){
        if(enabled || views)active=(++frames>=warm && enabled);
    }
    void report(){
        if(views)std::printf("alternate=%c%u presents=%u\n",reverse?'B':'A',views,frames);
        if(!active||frames<=warm)return;
        LARGE_INTEGER hz{};
        QueryPerformanceFrequency(&hz);
        const char* names[]={"start","reuse","reuseTrail","glow","capture","finish","mesh","merge","submit","draw"};
        for(unsigned i=0;i<Count;++i)
            std::printf("trail_%s frames=%u calls=%u us=%.3f\n",names[i],frames-warm,data[i].count,
                        data[i].ticks*1e6/hz.QuadPart);
        enabled=active=false;
    }
};
inline thread_local Counters stats;
struct Timer {
    Step step;
    LARGE_INTEGER start{};
    explicit Timer(Step s):step(s){if(stats.active)QueryPerformanceCounter(&start);}
    ~Timer(){
        if(!start.QuadPart)return;
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        auto &sample=stats.data[step];
        sample.ticks+=now.QuadPart-start.QuadPart;
        ++sample.count;
    }
};
}
