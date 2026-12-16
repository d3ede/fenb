#include "frame_profile.hpp"
#include <cassert>
#include <numeric>
std::wstring ModuleDirectory(){return L".\\";}
void Log(const char *text){std::puts(text);}
using namespace frame_profile;
int main(){
    const auto name=L"Local\\FENB.FrameProfile."+std::to_wstring(GetCurrentProcessId());
    HANDLE e=CreateEventW(nullptr,TRUE,FALSE,name.c_str());
    assert(e);
    int rt=0,other=0;
    boundary(&rt,8);
    assert(!active);
    SetEvent(e);
    capture.poll=0;
    boundary(&rt,8);
    assert(active);
    boundary(&other,8);
    assert(!capture.frame);
    capture.origin-=3*capture.hz;
    for(int i=0;i<100;++i){
        { Scope move(Move);Scope world(World); Scope mover(Movers); }
        scene();
        {
            Scope render(Gather);sorted(72);
            { Scope sort(Sort); }
            { Scope effects(Effects);Call call(Fan);Sleep(1); }
            { Call draw(Indexed);Lookup sample;sample.hit();
              assert(downstream(Indexed,[]{return D3DERR_INVALIDCALL;})==D3DERR_INVALIDCALL); }
            { Call bind(Stream);assert(downstream(Stream,[]{return D3D_OK;})==D3D_OK); }
            { Lookup sample;sample.locked(); }
        }
        hud();
        { Call call(Immediate); }
        change(Fenb);sending();returned();
        if(i==99)invalidate();
        boundary(&rt,8);
        const auto &r=capture.rows[i];
        assert(r.objects==72 && r.draws==3 && r.fans==1 && r.visits[Present]==1);
        assert(std::accumulate(std::begin(r.time),std::end(r.time),Tick{})==r.duration);
        assert(r.time[Effects]>0 && bool(r.api[Fan])==(r.detail==1));
        assert(r.calls[Stream]==unsigned(r.detail!=0) && r.calls[Indexed]==unsigned(r.detail!=0));
        assert(r.forwarded==unsigned(r.detail==2) && r.hits==unsigned(r.detail==2));
        assert(r.api[Fan]==r.inStage[Effects]);
        assert(bool(r.flags&32)==(i==99));
    }
    ResetEvent(e);capture.poll=0;invalidate();
    change(Fenb);sending();returned();
    boundary(&rt,8);
    assert(!active && !owner && capture.count==101);
    CloseHandle(e);
    std::puts("PASS: disjoint phases, call groups, invalidation, signal and owner release");
}
