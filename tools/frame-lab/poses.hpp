#pragma once
#include "performance/skeleton.h"
#include <memory>

// Exercise the same worker implementation with recorded inputs. Never replace
// draw constants with replay output. A changed pose cannot change the image.
namespace pose_lab {
using Queue=skeleton::parallel::CurrentQueue;
using Task=skeleton::parallel::Task;
static std::unique_ptr<Queue> queue;
static std::vector<std::vector<const Packet*>> jobs;
static bool disabled=false;
static unsigned total=0, mismatch=0, onTime=0, fallback=0;
static motion::M consumed[48];
static void load(Task &t,const Packet &p) {
    t.count=int(p.b);
    t.t=std::bit_cast<float>(p.c);
    unsigned short cw;
    __asm fnstcw cw
    t.fp=(unsigned(cw)<<16)|(_mm_getcsr()&0xffc0u);
    auto j=value<Joint>(p);
    for(int k=0;k<t.count;++k){
        t.src[k].parent=j[k].parent;
        t.src[k].animated=j[k].animated!=0;
        memcpy(&t.src[k].rest,j[k].values,sizeof(t.src[k].rest));
    }
}
static void init() {
    disabled=GetEnvironmentVariableW(L"FENB_REPLAY_NO_POSES",nullptr,0)!=0;
    for(auto &frame:frames){
        auto &v=jobs.emplace_back();
        for(auto *p:frame)if(p->op==Bones){
            REQUIRE(p->b>=8&&p->b<=48&&p->a==v.size()+1&&p->a<=512&&p->size==p->b*sizeof(Joint));
            auto t=std::bit_cast<float>(p->c);
            REQUIRE(t>=0&&t<1);
            auto data=value<Joint>(*p);
            for(unsigned k=0;k<p->b;++k)
                REQUIRE(data[k].parent>=-1&&data[k].parent<int(k)&&data[k].animated<=1);
            v.push_back(p);++total;
        }
    }
    if(!total||disabled)return;
    auto module=LoadLibraryExW(L"d3dx9_43.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    REQUIRE(module);
    motion::original=(motion::SL)GetProcAddress(module,"D3DXQuaternionSlerp");
    motion::nativeRot=(motion::Rot)GetProcAddress(module,"D3DXMatrixRotationQuaternion");
    motion::nativeTranslation=(motion::YPR)GetProcAddress(module,"D3DXMatrixTranslation");
    motion::nativeMul=(motion::Mul)GetProcAddress(module,"D3DXMatrixMultiply");
    REQUIRE(motion::original&&motion::nativeRot&&motion::nativeTranslation&&motion::nativeMul);
    queue=std::make_unique<Queue>();
    // Verify once, outside measurement. Report any departure from the game.
    for(const auto &v:jobs)for(auto p:v){
        Task t;load(t,*p);t.run();
        if(poseHash(t.result,p->b*64)!=p->d)++mismatch;
    }
}
static void dispatch(unsigned index) {
    if(!queue)return;
    const auto &v=jobs[index];
    for(unsigned i=0;i<v.size() && i<Queue::width*Queue::groups;i+=Queue::width){
        auto &g=queue->chunks[i/Queue::width];
        if(g.pending.load(std::memory_order_acquire))continue;
        g.count=std::min(unsigned(v.size())-i,Queue::width);
        for(unsigned j=0;j<g.count;++j){
            auto &e=g.entries[j];
            e.key.destination=const_cast<Packet*>(v[i+j]);
            load(e.task,*v[i+j]);
        }
        if(!g.launch())g.count=0;
    }
}
static void use(const Packet &p) {
    if(!queue)return;
    const unsigned i=p.a-1;
    Task local;
    const Task *src=nullptr;
    if(i<Queue::width*Queue::groups){
        const auto &g=queue->chunks[i/Queue::width];
        const unsigned j=i%Queue::width;
        if(!g.pending.load(std::memory_order_acquire)&&j<g.count&&g.entries[j].key.destination==&p)
            src=&g.entries[j].task;
    }
    if(!src){load(local,p);local.run();src=&local;++fallback;}
    else ++onTime;
    memcpy(consumed,src->result,p.b*64);
    static volatile float sink=0;
    sink=consumed[p.b-1].f[12];
}
static void finish() {
    if(queue)for(auto &g:queue->chunks)while(g.pending.load(std::memory_order_acquire))Sleep(1);
    printf("poses=%u mismatched=%u ready=%u fallback=%u disabled=%u\n",total,mismatch,onTime,fallback,unsigned(disabled));
}
}
