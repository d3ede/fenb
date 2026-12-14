#pragma once
#include "render_pose.hpp"
#include <cassert>

// No game data required. Build a mutable actor and an immutable comparison
// copy for each pass so pointer equality alone cannot pass these checks.
namespace pose_checks {
using namespace render_pose;
template<class T> void put(void *p,size_t offset,T v) {
    std::memcpy(static_cast<unsigned char *>(p)+offset,&v,sizeof v);
}
inline std::atomic_uint samples{};
inline void sample(void *motion,float frame,void *output,void *,int next,int,int,float) {
    auto &clip=*static_cast<Clip *>(motion);
    auto *matrices=static_cast<Matrix *>(output);
    const int first=int(frame);
    for(int i=0;i<clip.count;++i) {
        const auto &track=clip.tracks[i];
        if(track.keys) {
            matrices[i]={};
            matrices[i]._41=track.keys[first].t[0]+(frame-first)*(track.keys[next].t[0]-track.keys[first].t[0]);
        } else matrices[i]=track.fixed;
        if(clip.links[i].parent)matrices[i]._41+=matrices[clip.links[i].index]._41;
    }
    ++samples;
}
inline unsigned products{};
inline Matrix *WINAPI mul(Matrix *out,const Matrix *l,const Matrix *r) {
    ++products;
    *out=*r;
    out->_11=l->_11+r->_11;
    return out;
}
inline Matrix *WINAPI transpose(Matrix *out,const Matrix *in) {
    *out=*in;
    std::swap(out->_41,out->_14);
    return out;
}
struct Actor {
    unsigned char object[0x190]{}, model[0x128]{}, skeleton[0x50]{};
    Matrix output[3]{};
    void init(void *table,Clip *motion) {
        put(object,0x170,5);
        put(object,0x178,static_cast<void *>(model));
        put(skeleton,0x44,3);
        put(model,0,table);
        put(model,0x100,static_cast<void *>(skeleton));
        put(model,0x108,motion);
        put(model,0x118,output);
        put(model,0xa0,2.25f);
        put(model,0xa8,3);
        put(model,0xb4,4);
    }
};
inline void run() {
    Batch batch;
    Keyframe frames[3]{};
    frames[0].t[0]=4;
    frames[2].t[0]=8;
    Track tracks[3]{};
    tracks[0].keys=frames;
    tracks[1].fixed._41=6;
    tracks[2].keys=frames;
    Link links[3]{};
    links[1].parent=links[2].parent=1;
    links[2].index=1;
    Clip motion{};
    put(&motion,8,3);
    motion.count=3;
    motion.links=links;
    motion.tracks=tracks;
    Actor actors[41];
    int table{};
    void *list[42];
    for(int i=0;i<41;++i) {
        actors[i].init(&table,&motion);
        list[i]=actors[i].object;
    }
    list[41]=list[0];
    auto &a=actors[0];
    auto find=[&](void *out,int next=0,int blend=0) {
        return batch.lookup(a.model,2.25f,&motion,out,nullptr,next,0,blend,0.f);
    };
    samples=0;
    batch.prepare(list,7,&table,sample);
    assert(samples==7 && find(a.output) && find(a.output)->joints[2]._41==20);
    assert(!find(a.output,2) && !find(a.output,0,1) && !find(actors[1].output));
    put(a.model,0xa0,2.5f);
    assert(!find(a.output));
    put(a.model,0xa0,2.25f);
    put(a.model,0x100,static_cast<void *>(actors[1].skeleton));
    assert(!find(a.output));
    put(a.model,0x100,static_cast<void *>(a.skeleton));
    tracks[1].fixed._41=7;
    assert(!find(a.output));
    tracks[1].fixed._41=6;
    links[2].index=0;
    assert(!find(a.output));
    links[2].index=1;
    samples=0;
    batch.prepare(list,42,&table,sample);
    frames[0].t[0]=44;
    assert(!find(a.output));
    batch.finish();
    frames[0].t[0]=4;
    assert(samples==41 && find(a.output)->joints[2]._41==20);
    Matrix l{},r{},product{},packed{};
    products=0;
    l._11=1;
    r._41=6;
    auto pack=[&]{batch.pack(&product,&packed,&l,&r,mul,transpose);};
    pack();
    packed={};
    pack();
    assert(packed._14==6 && packed._11==1);
#ifndef FENB_DIAGNOSTICS
    assert(products==(interceptPalette?1u:2u));
#endif
    r._41=9;
    pack();
    assert(packed._14==9);
    l._11=3;
    pack();
    assert(packed._11==3);
    batch.clear();
    assert(!find(a.output));
    links[1].index=1; // cyclic parent
    batch.prepare(list,42,&table,sample);
    assert(!find(a.output));
    links[1].index=0;
#ifdef FENB_POSE_PROFILE
    wchar_t signalName[80]{};
    std::swprintf(signalName,80,L"Local\\FENB.PoseProfile.%lu",GetCurrentProcessId());
    HANDLE signal=CreateEventW(nullptr,TRUE,TRUE,signalName);
    assert(signal && profileRequested());
    CloseHandle(signal);
    Sleep(510);
    assert(!profileRequested());
    // The W path may consume each result only once. Subsequent requests
    // must miss so the caller re-enters the original solver.
    for(char mode: {'N','C','W','P','F'}) {
        profile.mode=mode;
        profile.frame={};
        batch.prepare(list,42,&table,sample);
        const auto first=find(a.output);
        const auto repeated=find(a.output);
        assert(bool(first)==(mode!='N'));
        assert(bool(repeated)==profile.reuse());
        assert(profile.frame.jobs==(profile.workers()?3u:0u));
        assert(profile.frame.repeats==unsigned(profile.reuse()));
        products=0;
        pack();
        pack();
        assert(products==(profile.palette()?1u:2u));
        assert(profile.frame.paletteHits==unsigned(profile.palette()));
        batch.clear();
    }
    profile.begin();
    for(auto expected:std::string(Profile::order)) {
        assert(profile.mode==expected);
        profile.start-=24*profile.hz;
        profile.finishFrame();
    }
    assert(!profile.running && profile.mode=='F');
#endif
    put(a.model,0xe4,1);
    batch.prepare(list,42,&table,sample);
    assert(!find(a.output));
    put(a.model,0xe4,0);
    for(int n=0;n<40;++n) {
        batch.prepare(list,42,&table,sample);
        if(n%2)batch.stop();
        else batch.clear();
        assert(!find(a.output));
    }
    puts("PASS: frozen motion keys, cyclic parents, loop seam, blend fallback, matrix invalidation, duplicate actors and worker shutdown.");
}
} // namespace pose_checks
