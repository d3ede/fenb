#pragma once
#include "native_binding.hpp"
#include <array>
#include <bit>
#include <cfenv>
#include <cstdio>
#include <xmmintrin.h>
#ifdef FENB_POSE_PROFILE
#include "pose_profile.hpp"
#endif

// Render-only acceleration. The world update, hand/weapon queries and D3D
// device remain on their original thread, including all animation events.
namespace render_pose {
// Comparing two matrices and copying two outputs costs more than D3DX on
// the measured client. Leave those two native call sites alone in release.
#if defined(FENB_DIAGNOSTICS) || defined(FENB_POSE_PROFILE)
inline constexpr bool interceptPalette=true;
#else
inline constexpr bool interceptPalette=false;
#endif
using Matrix = D3DMATRIX;
using Multiply = Matrix *(WINAPI *)(Matrix *, const Matrix *, const Matrix *);
using Transpose = Matrix *(WINAPI *)(Matrix *, const Matrix *);
using Sampler = void (*)(void *,float,void *,void *,int,int,int,float);
template<class T> T read(const void *p,size_t off) {
    T v;
    std::memcpy(&v,static_cast<const unsigned char *>(p)+off,sizeof v);
    return v;
}

struct Keyframe { float q[4], t[3]; };
struct Track { const Keyframe *keys; Matrix fixed; };
struct Link { unsigned parent,index; unsigned char unused[224]; };
struct Clip {
    unsigned char unused[0x54];
    int count;
    unsigned char gap[12];
    Track *tracks;
    Link *links;
};
static_assert(sizeof(Track)==68 && sizeof(Link)==232 && offsetof(Clip,tracks)==0x64);
struct Inputs {
    void *model, *skeleton, *motion, *output, *old;
    const Track *tracks;
    const Link *links;
    int count, frames, next, anchor;
    unsigned phase, blend;
    bool operator==(const Inputs &) const = default;
};
inline bool capture(void *model,void *table,Inputs &k) {
    if(!model || read<void *>(model,0)!=table || read<int>(model,0xe4))return false;
    k.model=model;
    k.motion=read<void *>(model,0x108);
    k.skeleton=read<void *>(model,0x100);
    k.output=read<void *>(model,0x118);
    k.old=read<void *>(model,0x104);
    k.anchor=read<int>(model,0x114);
    k.phase=read<unsigned>(model,0xa0);
    k.blend=read<unsigned>(model,0xe8);
    k.frames=read<int>(model,0xa8);
    const float frame=std::bit_cast<float>(k.phase);
    if(!k.motion || !k.output || !k.skeleton || k.frames<1 || k.frames>100000 ||
       !(frame>=0 && frame<float(k.frames)) || !std::isfinite(std::bit_cast<float>(k.blend)))return false;
    k.count=read<int>(k.motion,0x54);
    k.tracks=read<const Track *>(k.motion,0x64);
    k.links=read<const Link *>(k.motion,0x68);
    if(!k.tracks || !k.links || k.count<1 || k.count>256 || read<int>(k.skeleton,0x44)<k.count ||
       read<int>(k.motion,8)!=k.frames)return false;
    k.next=int(frame)+1;
    if(k.next==k.frames)k.next=(read<unsigned>(model,0xb4)&4)?0:k.frames-1;
    return true;
}

// The verified non-blend path only reads two keys per animated track,
// a local transform per static track and a parent index per joint. Copy
// these on the owner. Workers never follow pointers into mutable game data.
struct Pose {
    Inputs input{};
    std::vector<std::array<Keyframe,2>> keys;
    std::vector<Track> tracks;
    std::vector<Link> links;
    std::vector<Matrix> joints;
    bool snapshot(const Inputs &k) {
        const int first=int(std::bit_cast<float>(k.phase));
        keys.resize(k.count);
        tracks.resize(k.count);
        links.resize(k.count);
        joints.resize(k.count);
        for(int i=0;i<k.count;++i) {
            const auto &l=k.links[i];
            if(l.parent && l.index>=unsigned(i))return false;
            links[i].parent=l.parent;
            links[i].index=l.index;
            const auto &t=k.tracks[i];
            tracks[i].keys=nullptr;
            if(t.keys) {
                keys[i]={t.keys[first],t.keys[k.next]};
                tracks[i].keys=keys[i].data();
            } else tracks[i].fixed=t.fixed;
        }
        input=k;
        return true;
    }
    bool unchanged(const Inputs &k) const {
        if(!(k==input))return false;
        const int first=int(std::bit_cast<float>(k.phase));
        for(int i=0;i<k.count;++i) {
            const auto &l=k.links[i];
            if(l.parent!=links[i].parent || (l.parent && l.index!=links[i].index))return false;
            const auto &t=k.tracks[i];
            if(bool(t.keys)!=bool(tracks[i].keys))return false;
            if(t.keys) {
                if(std::memcmp(t.keys+first,&keys[i][0],sizeof(Keyframe)) ||
                   std::memcmp(t.keys+k.next,&keys[i][1],sizeof(Keyframe)))return false;
            } else if(std::memcmp(&t.fixed,&tracks[i].fixed,sizeof(Matrix)))return false;
        }
        return true;
    }
    void evaluate(Sampler sample) {
        Clip clip{};
        clip.count=input.count;
        clip.tracks=tracks.data();
        clip.links=links.data();
        const float frame=std::bit_cast<float>(input.phase);
        sample(&clip,frame-float(int(frame)),joints.data(),nullptr,1,0,0,0.f);
    }
};

#if FENB_NATIVE_X86_ASM
inline void *entry=nullptr;
// Keep the caller's ECX / XMM3 ABI separate from FPS Unlock. A real call
// boundary prevents the compiler from keeping live values in volatile registers.
__declspec(noinline) inline void sampleNative(void *motion,float frame,void *output,void *oldMotion,
                                              int next,int anchor,int blending,float blend) {
    __asm {
        push blend
        push blending
        push anchor
        push next
        push oldMotion
        push output
        mov ecx,motion
        movss xmm3,frame
        call entry
    }
}
#endif

struct Palette {
    unsigned epoch{};
    Matrix inverse, pose, product, packed;
};
struct Diagnostics {
#ifdef FENB_DIAGNOSTICS
    unsigned frames{}, queued{}, hits{}, misses{}, mismatch{}, packedHits{}, packedMisses{}, repeated{};
    long long wait{};
    void report() {
        if(++frames<300)return;
        LARGE_INTEGER hz{};
        QueryPerformanceFrequency(&hz);
        char line[320]{};
        std::snprintf(line,sizeof line,
            "Pose verification (300 frames): queued=%u hits=%u repeated=%u fallback=%u palette=%u/%u mismatch=%u wait_ms=%.3f",
            queued,hits,repeated,misses,packedHits,packedHits+packedMisses,mismatch,1000.*wait/hz.QuadPart);
        Log(line);
        *this={};
    }
#endif
};
class Batch {
    static constexpr unsigned limit=384;
    std::array<unsigned,1024> index{};
    std::vector<Pose> poses;
    unsigned count{};
    std::atomic<unsigned> cursor{};
    std::fenv_t environment{};
    unsigned mxcsr{};
    unsigned short x87{};
    static unsigned short precision() {
#if FENB_NATIVE_X86_ASM
        unsigned short controlWord;
        __asm { fnstcw controlWord }
        return controlWord;
#else
        return 0;
#endif
    }
    bool compatible() const {
        return !((_mm_getcsr()^mxcsr)&~63u) && x87==precision();
    }
    PTP_WORK work{};
    bool pending{}, primed{};
    Sampler sample{};
    void *table{};
    unsigned epoch{};
    std::vector<Palette> cache;
    static unsigned bucket(void *p) {return ((uintptr_t(p)>>4)*2654435761u)>>22;}
    void calculate() {
        for(;;) {
            const unsigned start=cursor.fetch_add(4,std::memory_order_relaxed);
            if(start>=count)return;
            for(unsigned i=start;i<std::min(start+4,count);++i)poses[i].evaluate(sample);
        }
    }
    static void CALLBACK worker(PTP_CALLBACK_INSTANCE,void *data,PTP_WORK) {
        auto &b=*static_cast<Batch *>(data);
        std::fenv_t previous{};
        if(std::fegetenv(&previous))return;
        const auto csr=_mm_getcsr();
        if(!std::fesetenv(&b.environment)) {
            _mm_setcsr(b.mxcsr);
            if(b.compatible())b.calculate();
        }
        std::fesetenv(&previous);
        _mm_setcsr(csr);
    }
  public:
    Diagnostics stats;
#if defined(FENB_DIAGNOSTICS) || defined(FENB_POSE_PROFILE)
    std::array<bool,limit> used{};
#endif
    Batch()=default;
    Batch(const Batch &)=delete;
    ~Batch() { stop(); }
    void finish() {
        if(!pending)return;
#ifdef FENB_POSE_PROFILE
        const auto start=Profile::now();
#endif
        calculate();
#ifdef FENB_POSE_PROFILE
        auto joined=Profile::now();
        profile.frame.owner+=joined-start;
#endif
#ifdef FENB_DIAGNOSTICS
        LARGE_INTEGER a{},b{};
        QueryPerformanceCounter(&a);
#endif
        WaitForThreadpoolWorkCallbacks(work,FALSE);
#ifdef FENB_POSE_PROFILE
        profile.frame.wait+=Profile::now()-joined;
#endif
#ifdef FENB_DIAGNOSTICS
        QueryPerformanceCounter(&b);
        stats.wait+=b.QuadPart-a.QuadPart;
#endif
        pending=false;
    }
    void clear() {
        finish();
        count=0;
        index.fill(0);
        if(!++epoch) {cache.clear();++epoch;}
    }
    void stop() {
        clear();
        if(work)CloseThreadpoolWork(work);
        work=nullptr;
        primed=false;
        std::vector<Pose>().swap(poses);
        std::vector<Palette>().swap(cache);
    }
    void prepare(void **objects,size_t size,void *modelTable,Sampler sampler) noexcept {
        clear();
        if(!objects || !size || size>5000 || !modelTable || !sampler)return;
#ifdef FENB_POSE_PROFILE
        profile.frame.objects+=size;
        if(profile.mode=='N')return;
        used.fill(false);
        const auto snapshot=Profile::now();
#endif
        sample=sampler;
        table=modelTable;
        try {
            if constexpr(interceptPalette)if(cache.empty())cache.resize(4096);
            if(poses.empty())poses.resize(limit);
            for(size_t i=0;i<size && count<limit;++i) {
                const auto actor=objects[i];
                if(!actor || read<unsigned>(actor,0x170)!=5)continue;
                void *model=read<void *>(actor,0x178);
                Inputs k;
                if(!capture(model,table,k))continue;
                unsigned slot=bucket(model);
                while(index[slot] && poses[index[slot]-1].input.model!=model)slot=(slot+1)%index.size();
                if(!index[slot] && poses[count].snapshot(k))index[slot]=++count;
            }
        } catch(...) { clear();return; }
#ifdef FENB_POSE_PROFILE
        profile.frame.snapshot+=Profile::now()-snapshot;
        profile.frame.queued+=count;
#endif
        if(!count)return;
#ifdef FENB_DIAGNOSTICS
        stats.queued+=count;
        used.fill(false);
#endif
        cursor=0;
        mxcsr=_mm_getcsr();
        x87=precision();
        // D3DX may resolve its math implementation on the first invocation.
        // Prime it once, serially, before any worker can enter it.
        if(!primed) {
            poses[0].evaluate(sample);
            cursor=1;
            primed=true;
        }
        if(count>=8
#ifdef FENB_POSE_PROFILE
           && profile.workers()
#endif
           && !std::fegetenv(&environment)) {
#ifdef FENB_POSE_PROFILE
            Timed timing{profile.frame.submit};
#endif
            if(!work)work=CreateThreadpoolWork(worker,this,nullptr);
            if(work) {
                pending=true;
#ifdef FENB_POSE_PROFILE
                profile.frame.jobs+=3;
#endif
                for(int n=0;n<3;++n)SubmitThreadpoolWork(work);
                return;
            }
        }
#ifdef FENB_POSE_PROFILE
        Timed timing{profile.frame.owner};
#endif
        calculate();
    }
    const Pose *lookup(void *model,float phase,void *motion,void *out,void *old,int next,
                       int anchor,int blending,float blend) {
        if(!count || blending || !compatible())return nullptr;
        unsigned slot=bucket(model);
        while(index[slot]) {
            const auto &p=poses[index[slot]-1];
            if(p.input.model==model) {
                Inputs k;
                if(!capture(model,table,k) || motion!=k.motion || out!=k.output || old!=k.old ||
                   next!=k.next || anchor!=k.anchor || std::bit_cast<unsigned>(phase)!=k.phase ||
                   std::bit_cast<unsigned>(blend)!=k.blend || !p.unchanged(k))return nullptr;
                finish();
#ifdef FENB_POSE_PROFILE
                const auto n=index[slot]-1;
                if(used[n]) {
                    if(!profile.reuse())return nullptr;
                    ++profile.frame.repeats;
                }
                used[n]=true;
                ++profile.frame.hits;
#endif
#ifdef FENB_DIAGNOSTICS
                if(used[index[slot]-1])++stats.repeated;
                used[index[slot]-1]=true;
#endif
                return &p;
            }
            slot=(slot+1)%index.size();
        }
        return nullptr;
    }
    void pack(Matrix *temp,Matrix *packed,const Matrix *a,const Matrix *b,Multiply multiply,Transpose flip) {
#ifdef FENB_POSE_PROFILE
        // Sample one in 64 operations. A QPC pair per bone skews the cache test.
        const bool measure=(++profile.sequence&63)==0;
        const auto start=measure ? Profile::now() : 0;
        auto &f=profile.frame;
        if(!profile.palette()) {
            multiply(temp,a,b);
            *packed=*temp;
            flip(packed,packed);
            if(measure){f.paletteDirect+=Profile::now()-start;++f.directSamples;}
            return;
        }
#endif
        Palette *p=interceptPalette && count && compatible() ? &cache[((uintptr_t(b)>>6)^(uintptr_t(a)>>4))&4095] : nullptr;
        const bool hit=p && p->epoch==epoch && !std::memcmp(&p->inverse,a,sizeof(Matrix)) &&
                       !std::memcmp(&p->pose,b,sizeof(Matrix));
#ifndef FENB_DIAGNOSTICS
        if(hit) {
            *temp=p->product;
            *packed=p->packed;
#ifdef FENB_POSE_PROFILE
            ++f.paletteHits;
            if(measure){f.paletteHit+=Profile::now()-start;++f.hitSamples;}
#endif
            return;
        }
#endif
        multiply(temp,a,b);
        *packed=*temp;
        flip(packed,packed);
#ifdef FENB_DIAGNOSTICS
        if(hit) {
            ++stats.packedHits;
            if(std::memcmp(&p->product,temp,sizeof(Matrix)) || std::memcmp(&p->packed,packed,sizeof(Matrix)))
                ++stats.mismatch;
        } else ++stats.packedMisses;
#endif
        if(p && !hit) *p={epoch,*a,*b,*temp,*packed};
#ifdef FENB_POSE_PROFILE
        ++f.paletteMisses;
        if(measure){f.paletteMiss+=Profile::now()-start;++f.missSamples;}
#endif
    }
};

struct Binding {
    void *table{}, *sampler{};
    unsigned char *calls[2]{}, *palettes[2]{};
    Multiply multiply{};
    Transpose flip{};
    explicit operator bool() const { return table && sampler && calls[0] && calls[1] &&
        palettes[0] && palettes[1] && multiply && flip; }
};

inline Binding discover() {
#if FENB_NATIVE_X86_ASM
    auto module=native_patch::image();
    const auto &abi=native_binding::cached;
    if(!abi.valid || abi.module!=module)return {};
    client_detail::Image image(module);
    auto *base=reinterpret_cast<unsigned char *>(module);
    Binding b;
    b.table=abi.address(0x7b7f70);
    b.sampler=abi.address(0x35ab60);
    const auto sampler=abi.rva(0x35ab60);
    if(!b.table || !sampler ||
       !image.bytes(sampler+0x1a,"8B 59 54") ||
       !image.bytes(sampler+0x35,"8B 71 68") ||
       !image.bytes(sampler+0x43,"8B 79 64") ||
       !image.bytes(sampler+0x4f4,"8B 9D 58 FF FF FF 83 3B 00 74 1E 8B 43 04 C1 E0 06") ||
       !image.bytes(sampler+0x51d,"0F 10 45 B8 81 C3 E8 00 00 00") ||
       !image.bytes(sampler+0x58f,"C2 18 00"))return {};
    const DWORD model[]={
        image.find("FF B7 E4 00 00 00 FF B7 14 01 00 00 50 FF B7 04 01 00 00 FF B7 18 01 00 00 E8 ?? ?? ?? ?? 8B 87 00 01 00 00"),
        image.find("FF B6 E4 00 00 00 FF B6 14 01 00 00 50 FF B6 04 01 00 00 FF B6 18 01 00 00 E8 ?? ?? ?? ?? 8B 03 C1 E0 06")};
    const DWORD skin[]={
        image.find("8B 4C B9 10 C1 E1 06 8D 04 11 50 8B 85 5C FF FF FF 03 C1 50 8D 85 78 FF FF FF 50 FF 15"),
        image.find("8B 4C 9F 18 8B 85 6C FF FF FF C1 E1 06 03 C1 50 8B 85 5C FF FF FF 03 C1 50 8D 85 78 FF FF FF 50 FF 15")};
    const auto dll=GetModuleHandleW(L"d3dx9_43.dll");
    if(!dll)return {};
    // Never dispatch through a substituted math import on a pool thread.
    auto mathImport=[&](DWORD offset,const char *op,const char *name) {
        const auto address=GetProcAddress(dll,name);
        const auto slot=image.relative(image.value(sampler+offset+2));
        return address && slot && image.bytes(sampler+offset,op) &&
               image.value(slot)==reinterpret_cast<uintptr_t>(address);
    };
    if(!mathImport(0x114,"FF 15","D3DXQuaternionSlerp") ||
       !mathImport(0x215,"FF 15","D3DXMatrixTranslation") ||
       !mathImport(0x226,"FF 15","D3DXMatrixRotationQuaternion") ||
       !mathImport(0x22c,"8B 3D","D3DXMatrixMultiply") ||
       !mathImport(0x511,"FF 15","D3DXMatrixMultiply"))return {};
    b.multiply=reinterpret_cast<Multiply>(GetProcAddress(dll,"D3DXMatrixMultiply"));
    b.flip=reinterpret_cast<Transpose>(GetProcAddress(dll,"D3DXMatrixTranspose"));
    for(int i=0;i<2;++i) {
        const DWORD call=model[i]+25, block=skin[i]+(i?32:27);
        if(!model[i] || !skin[i] || call+5+image.value(call+1)!=sampler ||
           !image.bytes(call-80,i?"F3 0F 10 9E A0 00 00 00":"F3 0F 10 9F A0 00 00 00") ||
           !image.bytes(block,"FF 15 ?? ?? ?? ?? 0F 10 85 78 FF FF FF 8D 45 B8 50 0F 11 45 B8 50 0F 10 45 88 0F 11 45 C8 0F 10 45 98 0F 11 45 D8 0F 10 45 A8 0F 11 45 E8 FF 15 ?? ?? ?? ?? 6A 03 8D 45 B8 50"))return {};
        const auto mul=image.relative(image.value(block+2)), tr=image.relative(image.value(block+48));
        if(!mul || !tr || image.value(mul)!=reinterpret_cast<uintptr_t>(b.multiply) ||
           image.value(tr)!=reinterpret_cast<uintptr_t>(b.flip))return {};
        b.calls[i]=base+call;
        b.palettes[i]=base+block;
    }
    return b;
#else
    return {};
#endif
}

struct Controller {
    Batch batch;
    Binding binding;
    native_patch::Set patches;
    DWORD owner{};
    bool installed{}, rendering{}, rejected{}, validating{};
    unsigned checks{};
#ifdef FENB_POSE_PROFILE
    bool profiled{};
#endif
    bool available() const { return installed && owner==GetCurrentThreadId() && !rejected; }
    bool active() const { return available() && rendering; }
    void end() {
        batch.clear();
        rendering=false;
    }
    void disable() {
        if(!installed || rendering)return;
        batch.stop();
        patches.clear();
        installed=false;
    }
    bool enable();
};
inline Controller control;
#if FENB_NATIVE_X86_ASM
inline void __stdcall dispatch(void *model,float phase,void *motion,void *out,void *old,int next,
                               int anchor,int blending,float blend) {
    auto &c=control;
#ifdef FENB_POSE_PROFILE
    if(!c.available()) {
        sampleNative(motion,phase,out,old,next,anchor,blending,blend);
        return;
    }
    auto &f=profile.frame;
    const auto lookup=Profile::now()-f.owner-f.wait;
#endif
    const auto *p=c.available() ? c.batch.lookup(model,phase,motion,out,old,next,anchor,blending,blend) : nullptr;
#ifdef FENB_POSE_PROFILE
    f.lookup+=Profile::now()-f.owner-f.wait-lookup;
#endif
#ifdef FENB_DIAGNOSTICS
    // Always return the original result, even if a discrepancy is detected.
    sampleNative(motion,phase,out,old,next,anchor,blending,blend);
    if(c.available()) {
        auto &stats=c.batch.stats;
        if(!p)++stats.misses;
        else {
            ++stats.hits;
            if(std::memcmp(out,p->joints.data(),sizeof(Matrix)*p->input.count))++stats.mismatch;
        }
    }
#else
    if(!p || c.validating) {
#ifdef FENB_POSE_PROFILE
        if(p)++f.checked;else ++f.fallback;
        Timed timing{f.native};
#endif
        sampleNative(motion,phase,out,old,next,anchor,blending,blend);
        if(p) {
            if(std::memcmp(out,p->joints.data(),sizeof(Matrix)*p->input.count)) {
                c.rejected=true;
                Log("Animation optimization: pose verification failed, restoring native path.");
            } else if(++c.checks>=256)c.validating=false;
        }
    } else {
#ifdef FENB_POSE_PROFILE
        f.copiedBytes+=sizeof(Matrix)*p->input.count;
        Timed timing{f.copy};
#endif
        std::memcpy(out,p->joints.data(),sizeof(Matrix)*p->input.count);
    }
#endif
}
// Insert model, phase and motion ahead of the six original stack arguments.
// The stdcall return pops all nine, leaving exactly the original RET 24 stack.
__declspec(naked) inline void modelRender() {
    __asm {
        pop eax
        push ecx
        sub esp,4
        movss dword ptr [esp],xmm3
        push edi
        push eax
        jmp dispatch
    }
}
__declspec(naked) inline void attachmentRender() {
    __asm {
        pop eax
        push ecx
        sub esp,4
        movss dword ptr [esp],xmm3
        push esi
        push eax
        jmp dispatch
    }
}
// The two guarded blocks use adjacent stack matrices at EBP-88h and EBP-48h.
// Preserve both originals and leave the device upload completely untouched.
inline void WINAPI pack(Matrix *temp,const Matrix *inverse,const Matrix *pose) {
    auto &c=control;
    Matrix *packed=reinterpret_cast<Matrix *>(reinterpret_cast<unsigned char *>(temp)+sizeof(Matrix));
    if(c.available() && !c.validating)c.batch.pack(temp,packed,inverse,pose,c.binding.multiply,c.binding.flip);
    else {
        c.binding.multiply(temp,inverse,pose);
        *packed=*temp;
        c.binding.flip(packed,packed);
    }
}
#endif

inline bool Controller::enable() {
#if FENB_NATIVE_X86_ASM
    if(installed)return true;
    if(rejected || !binding)return false;
    const auto current=discover();
    if(!current || current.sampler!=binding.sampler || current.table!=binding.table)return false;
    entry=current.sampler;
    binding=current;
    owner=GetCurrentThreadId();
    for(int i=0;i<2;++i) {
        auto *site=binding.palettes[i];
        unsigned char replacement[52]{};
        std::memset(replacement,0x90,sizeof replacement);
        replacement[0]=0xe8;
        const DWORD delta=DWORD(reinterpret_cast<uintptr_t>(&pack)-reinterpret_cast<uintptr_t>(site)-5);
        std::memcpy(replacement+1,&delta,4);
        replacement[5]=0xeb;
        replacement[6]=45;
        if(!patches.call(binding.calls[i],binding.calls[i],
                         reinterpret_cast<void *>(i?attachmentRender:modelRender)) ||
           (interceptPalette && !patches.add(site,site,replacement,sizeof replacement))) {
            patches.clear();
            return false;
        }
    }
    if(!patches.apply()) {patches.clear();return false;}
    checks=0;
#ifdef FENB_POSE_PROFILE
    profiled=false;
    profile.running=false;
    profile.mode='F';
#endif
#ifndef FENB_DIAGNOSTICS
    validating=true;
#endif
    installed=true;
#endif
    return installed;
}
} // namespace render_pose
