#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "common.hpp"
#include "format.hpp"
#include "performance/phase_metrics.hpp"
#include <d3d9.h>
#include <cstdio>
#include <cmath>
#include <algorithm>
#include <memory>
#include <cwchar>

namespace lab {
inline thread_local bool captureInputs=false;
void savePose(const tape::Joint *,unsigned,float,DWORD) noexcept;
// One row per Present interval. All render counters come from the game-facing
// proxy. GPU query spans overlap CPU time. No resource data in this file.
struct Row {
    fphase::Row phases;
    DWORD wall, ms, flags, gpu, worldGpu, overlayGpu;
    DWORD targets, offscreen, screen, terrain, rigid, programmable, fans, other, triangles;
    DWORD worldCalls, renderStates, binds, constants, transforms, resets;
    DWORD poses, hits, queued, accepted, trailScopes, tapeFrame;
    float facing[3];
    DWORD poseTime, poseSamples;
    DWORD postGpu,postTicks,offscreenTicks;
    DWORD sampledCalls[13],sampledUs[13];
};
static_assert(sizeof(Row)==sizeof(fphase::Row)+61*4);
enum : DWORD { Focus=1, Fx=2, Capture=4, Sampled=8, View=16, Warm=32, Write=64, Invalid=128 };
struct Queries {
    IDirect3DQuery9 *q[6]{};
    bool pending=false, open=false, split=false, post=false;
    unsigned row=0;
    void release() {
        for(auto &a:q)if(a){a->Release();a=nullptr;}
        pending=open=split=false;
    }
    bool make(IDirect3DDevice9 *d) {
        for(int i=0;i<6;i++){
            const auto type=i==0?D3DQUERYTYPE_TIMESTAMPDISJOINT:i==1?D3DQUERYTYPE_TIMESTAMPFREQ:D3DQUERYTYPE_TIMESTAMP;
            if(FAILED(d->CreateQuery(type,&q[i])))return false;
        }
        return true;
    }
    void begin(unsigned i) {
        if(pending||open||!q[0])return;
        if(FAILED(q[0]->Issue(D3DISSUE_BEGIN)))return;
        if(FAILED(q[2]->Issue(D3DISSUE_END))){q[0]->Issue(D3DISSUE_END);return;}
        open=true;row=i;split=post=false;
    }
    void mark(){
        if(open&&!split)split=SUCCEEDED(q[3]->Issue(D3DISSUE_END));
    }
    void marked(){
        if(open&&split&&!post)post=SUCCEEDED(q[5]->Issue(D3DISSUE_END));
    }
    void finish(){
        if(!open)return;
        open=false;
        const auto a=q[4]->Issue(D3DISSUE_END);
        const auto b=q[1]->Issue(D3DISSUE_END);
        const auto c=q[0]->Issue(D3DISSUE_END);
        pending=SUCCEEDED(a)&&SUCCEEDED(b)&&SUCCEEDED(c);
    }
    void poll(Row *rows){
        if(!pending)return;
        BOOL changed=TRUE;UINT64 v[6]{};
        // Never block, flush the driver or reuse a pending query.
        for(int j=0;j<6;++j){
            if((j==3&&!split)||(j==5&&!post))continue;
            const auto hr=j?q[j]->GetData(&v[j],8,0):q[j]->GetData(&changed,4,0);
            if(hr==S_FALSE)return;
            if(FAILED(hr)){pending=false;return;}
        }
        pending=false;
        if(changed||!v[1]||v[4]<=v[2])return;
        auto us=[&](UINT64 n){return DWORD(std::min(4294967295.,double(n)*1e6/double(v[1])+.5));};
        auto &r=rows[row];
        r.gpu=us(v[4]-v[2]);
        if(split&&v[2]<=v[3]&&v[3]<=v[4]){
            r.worldGpu=us(v[3]-v[2]);
            if(post&&v[5]>=v[3]&&v[5]<=v[4]){
                r.postGpu=us(v[5]-v[3]);
                r.overlayGpu=us(v[4]-v[5]);
            }
        }
    }
};
struct Session {
    static constexpr unsigned limit=16384;
    std::unique_ptr<Row[]> data;
    IDirect3DDevice9 *device=nullptr;
    DWORD thread=0,lastCheck=0,start=0,seconds=0,cool=0;
    DWORD index=0,prevQueued=0,prevUsed=0;
    wchar_t file[MAX_PATH]{},tmp[MAX_PATH]{},trigger[MAX_PATH]{};
    Queries queries[8];
    Queries *active=nullptr;
    bool dirty=true,back=false,layout=false,vs=false,gpu=false;
    DWORD fvf=0;
    LONGLONG offStart=0;
    struct Post {
        Session &s;
        LONGLONG at=0;
        explicit Post(Session &v):s(v){
            if(!s.mine())return;
            at=fphase::clock();
            if(s.active)s.active->mark();
        }
        ~Post(){
            if(!at||!s.mine())return;
            if(s.active)s.active->marked();
            s.now->postTicks+=DWORD(fphase::clock()-at);
        }
    };
    void target(){
        if(!mine())return;
        if(offStart)now->offscreenTicks+=DWORD(fphase::clock()-offStart);
        offStart=0;dirty=true;
    }
    DWORD lastCalls[13]{},lastUs[13]{};
    void samples(const DWORD *calls,const DWORD *times){
        if(!mine())return;
        for(int i=0;i<13;++i){
            if(index){
                now->sampledCalls[i]=calls[i]-lastCalls[i];
                now->sampledUs[i]=times[i]-lastUs[i];
            }
            lastCalls[i]=calls[i];lastUs[i]=times[i];
        }
    }
    Row *now=nullptr;
    struct TimePoses {
        LONGLONG at=0;
        Row *row=nullptr;
        explicit TimePoses(Session &s) {
            if(s.mine()){row=s.now;at=fphase::clock();}
        }
        ~TimePoses(){
            if(!at)return;
            row->poseTime+=DWORD(fphase::clock()-at);
            ++row->poseSamples;
        }
    };
    bool mine() const { return now && thread==GetCurrentThreadId(); }
    void release(){
        for(auto &q:queries){q.finish();q.release();}
        active=nullptr;gpu=false;
    }
    bool paths(const wchar_t *root){
        if(!*root||wcslen(root)+26>=MAX_PATH)return false;
        swprintf_s(trigger,L"%s\\FENB-profile.once",root);
        swprintf_s(file,L"%s\\FENB-profile.bin",root);
        swprintf_s(tmp,L"%s\\FENB-profile.tmp",root);
        return true;
    }
    void close() noexcept {
        if(!data)return;
        now=nullptr;offStart=0;
        for(auto &q:queries)q.poll(data.get());
        release();
        FILE *f=nullptr;
        if(index && !_wfopen_s(&f,tmp,L"wbx")){
            LARGE_INTEGER freq; QueryPerformanceFrequency(&freq);
            DWORD h[]={0x31424c46,sizeof(Row),index,GetCurrentProcessId(),DWORD(freq.QuadPart)};
            bool ok=fwrite(h,sizeof h,1,f)==1 && fwrite(data.get(),sizeof(Row),index,f)==index;
            if(fclose(f)||!ok||!MoveFileW(tmp,file))DeleteFileW(tmp);
        }
        data.reset();device=nullptr;thread=index=0;
    }
    void begin(IDirect3DDevice9 *d){
        if(!mine()||device!=d)return;
        target();layout=false;
        if(gpu&&!active){
            auto &q=queries[index%8];q.poll(data.get());q.begin(index);
            if(q.open)active=&q;
        }
    }
    void format(DWORD value) {
        if(mine()&&layout)fvf=value;
    }
    void shader(bool activeShader) {
        if(mine()&&layout)vs=activeShader;
    }
    void draw(IDirect3DDevice9 *d,bool indexed,DWORD type,UINT n) {
        if(!mine()||device!=d)return;
        if(dirty) {
            IDirect3DSurface9 *a=nullptr,*b=nullptr;
            back=SUCCEEDED(d->GetRenderTarget(0,&a))&&a&&
                 SUCCEEDED(d->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&b))&&a==b;
            if(a)a->Release();if(b)b->Release();
            if(!back)offStart=fphase::clock();
            dirty=false;
        }
        if(!layout) {
            IDirect3DVertexShader9 *s=nullptr;
            vs=SUCCEEDED(d->GetVertexShader(&s))&&s;
            if(s)s->Release();
            fvf=0;d->GetFVF(&fvf);layout=true;
        }
        auto &r=*now;
        if(type>=D3DPT_TRIANGLELIST&&type<=D3DPT_TRIANGLEFAN)r.triangles+=n;
        if(fphase::timer.active==fphase::Gather)++r.worldCalls;
        if(!back){++r.offscreen; return;}
        if(!vs&&(fvf&D3DFVF_POSITION_MASK)==D3DFVF_XYZRHW){++r.screen;return;}
        if(vs)++r.programmable;
        else if(indexed&&fvf==0x212)++r.terrain;
        else if(indexed&&fvf==0x112)++r.rigid;
        else if(!indexed&&type==D3DPT_TRIANGLEFAN&&n==2&&fvf==0x102)++r.fans;
        else ++r.other;
        if(!(r.flags&View) && (r.terrain||r.rigid||r.worldCalls)) {
            D3DMATRIX m{};
            if(SUCCEEDED(d->GetTransform(D3DTS_VIEW,&m))){
                r.facing[0]=m._13;r.facing[1]=m._23;r.facing[2]=m._33;r.flags|=View;
            }
        }
    }
    void boundary(IDirect3DDevice9 *d,const wchar_t *root,bool fx,bool capture,DWORD number) noexcept {
        DWORD t=GetTickCount();
        if(!data) {
            if(lastCheck&&t-lastCheck<250)return;
            lastCheck=t;
            if(!paths(root)||GetFileAttributesW(trigger)==INVALID_FILE_ATTRIBUTES||
               GetFileAttributesW(file)!=INVALID_FILE_ATTRIBUTES||GetFileAttributesW(tmp)!=INVALID_FILE_ATTRIBUTES)return;
            FILE *f=nullptr;
            if(_wfopen_s(&f,trigger,L"rb"))return;
            unsigned s=45;fscanf_s(f,"%u",&s);fclose(f);
            data.reset(new(std::nothrow) Row[limit]{});
            if(!data||!DeleteFileW(trigger)){data.reset();return;}
            device=d;thread=GetCurrentThreadId();index=cool=0;start=t;seconds=std::clamp(s,1u,90u);
            gpu=true;
            for(auto &q:queries)if(!q.make(d)){release();break;}
            return;
        }
        if(!mine()||device!=d)return;
        target();
        if(active){active->finish();active=nullptr;}
        auto &r=*now;
        DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);
        if(pid==GetCurrentProcessId())r.flags|=Focus;
        if(fx)r.flags|=Fx;
        if(capture){r.flags|=Capture;r.tapeFrame=number;}
        r.ms=t-start;
    }
    void end(const fphase::Row &p,DWORD us,bool sampled,DWORD calls,DWORD hits,DWORD submitted,DWORD used) noexcept {
        if(!data||thread!=GetCurrentThreadId())return;
        if(now){
            now->phases=p;now->wall=us;
            if(!us)now->flags|=Invalid;
            if(sampled)now->flags|=Sampled;
            if(!(now->flags&Focus)||(now->flags&Capture))cool=now->ms+500;
            if(now->ms<cool||now->ms<500)now->flags|=Warm;
            now->poses=calls;now->hits=hits;now->queued=submitted-prevQueued;now->accepted=used-prevUsed;
            ++index;
            if(index>=limit||now->ms>=seconds*1000){close();return;}
        }
        prevQueued=submitted;prevUsed=used;
        now=&data[index];
    }
};
inline Session session;
}
