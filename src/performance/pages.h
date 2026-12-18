// FENB: managed, write-only skinned mesh vertex pages.
// No substituted draw calls, shaders, states, indices or texture ordering.
#pragma once
#include <memory>
#include "submission_stats.hpp"
#include "effect_stats.hpp"
#include "pass_sampler.hpp"
#include "upload_cache.hpp"
#include "phase_metrics.hpp"
#include <atomic>
#ifdef FENB_FRAME_LAB
#include "session.hpp"
#endif
namespace pages {
using VB = IDirect3DVertexBuffer9;
using Dev = IDirect3DDevice9;
constexpr UINT skin = D3DFVF_XYZB3 | D3DFVF_LASTBETA_UBYTE4 | D3DFVF_NORMAL | D3DFVF_TEX1;
constexpr UINT stride = 44, maxMesh = 256 * 1024, pageBytes = 1024 * 1024, maxBytes = 24 * 1024 * 1024;
struct Pool;
struct Slab {
    VB *gpu = nullptr;
    UINT bytes = 0, live = 0;
};
struct Buffer final : VB {
    Pool *bank;
    VB *actual;
    UINT size;
    std::atomic<ULONG> refs{1};
    Buffer *next = nullptr, *prevQ = nullptr, *nextQ = nullptr;
    Slab *page = nullptr;
    UINT offset = 0;
    unsigned paletteRows = 0;
    unsigned long long uploadGeneration = 0;
    bool queued = false, locked = false, used = false, retired = false;
    std::unique_ptr<BYTE[]> upload;
    void *target = nullptr;
    UINT start = 0, bytes = 0;
    Buffer(Pool *b, VB *a, UINT n) : bank(b), actual(a), size(n) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **) override;
    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++refs;
    }
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(Dev **) override;
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID g, const void *p, DWORD n, DWORD f) override {
        return actual->SetPrivateData(g, p, n, f);
    }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID g, void *p, DWORD *n) override {
        return actual->GetPrivateData(g, p, n);
    }
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID g) override {
        return actual->FreePrivateData(g);
    }
    DWORD STDMETHODCALLTYPE SetPriority(DWORD n) override {
        return actual->SetPriority(n);
    }
    DWORD STDMETHODCALLTYPE GetPriority() override {
        return actual->GetPriority();
    }
    void STDMETHODCALLTYPE PreLoad() override {
        actual->PreLoad();
    }
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override {
        return actual->GetType();
    }
    HRESULT STDMETHODCALLTYPE GetDesc(D3DVERTEXBUFFER_DESC *d) override {
        return actual->GetDesc(d);
    }
    HRESULT STDMETHODCALLTYPE Lock(UINT, UINT, void **, DWORD) override;
    HRESULT STDMETHODCALLTYPE Unlock() override;
};
// No external control or disk logging. A bounded history for hitch analysis.
// Times in microseconds, measured between consecutive Present returns.
struct SlowFrame {
    DWORD frame, total, scene, present, focus, created, poses, indexed, built, textures;
};
static_assert(sizeof(SlowFrame) == 40);
struct Status {
    LONG sequence;
    DWORD version, enabled, frames, candidates, shared, ordinary, rollbacks, created;
    DWORD resident, pending, pages, resources, poseCalls, poseHits, resetCount, flags;
    DWORD nativePoses, mouseBound, merges;
    DWORD poseReady, submitted, completed, accepted, verified, wrong, skips, batches;
    DWORD currentQueued, currentReady, currentUsed;
    performance::DrawStats draw;
    DWORD slowVersion, slowCount;
    SlowFrame slow[256];
    fphase::Extension detail;
    performance::EffectStats effects;
    performance::PassTotals passes;
    performance::FanStats fans;
    performance::TrailStats trails;
    performance::VisibilityStats visibility;
    performance::ObjectTotals objects;
};
static_assert(offsetof(Status, detail) == 2641 * 4);
static_assert(offsetof(Status, draw) == 31 * 4);
static_assert(offsetof(Status, passes) == offsetof(Status, detail) + sizeof(fphase::Extension) + 12 * 4);
static_assert(offsetof(Status, fans) == offsetof(Status, passes) + 14 * 4);
struct Pool {
    Dev *owner, *inner;
    unsigned mouseBound = 0, merges = 0;
    DWORD tid = GetCurrentThreadId();
    bool supported = false, stopped = false, lost = false, scheduled = false, opened = false;
    Buffer *queue = nullptr, *tail = nullptr;
    Buffer *buckets[4096]{};
    unsigned resident = 0, pending = 0, allocated = 0, resources = 0, age = 0;
    unsigned candidates = 0, draws = 0, ordinary = 0, rollbacks = 0, created = 0, resets = 0, frames = 0;
    unsigned calls = 0, hits = 0;
    HANDLE mapping = nullptr;
    Status *status = nullptr;
    LARGE_INTEGER frequency{};
    LONGLONG previous = 0, sceneAt = 0, sceneTicks = 0;
    DWORD lastCreated = 0, lastPoses = 0, lastDraws = 0, lastBuilt = 0, textureCreates = 0;
    Pool(Dev *d, Dev *raw) : owner(d), inner(raw) {
        QueryPerformanceFrequency(&frequency);
    }
    static LONGLONG now() {
        LARGE_INTEGER t{};
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    }
#ifdef FENB_FRAME_LAB
    DWORD lastPosesCached=0;
#endif
    fphase::History history;
    performance::PassSampler passes;
    void beginTiming() {
        if (!sceneAt) {
            sceneAt = now();
            history.openScene(sceneAt);
        }
    }
    void closeTiming() {
        if (sceneAt) {
            const auto t = now();
            sceneTicks += t - sceneAt;
            history.closeScene(t);
            sceneAt = 0;
        }
    }
    void presented(LONGLONG entered, HRESULT hr) {
        const auto end = now();
        auto &stats = performance::draws;
        const bool valid = previous && end > previous && frequency.QuadPart > 0 && SUCCEEDED(hr) && !sceneAt;
        int slot = -1;
        if (status)
            InterlockedIncrement(&status->sequence);
        if (status && valid && end - previous >= frequency.QuadPart / 60) {
            DWORD active = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &active);
            auto us = [&](LONGLONG ticks) -> DWORD {
                double v = double(ticks) * 1000000.0 / double(frequency.QuadPart);
                return v >= 4294967295.0 ? 0xffffffffu : DWORD(v);
            };
            SlowFrame event{frames,
                            us(end - previous),
                            us(sceneTicks),
                            us(end - entered),
                            DWORD(active == GetCurrentProcessId()),
                            created - lastCreated,
                            calls - lastPoses,
                            stats.indexed - lastDraws,
                            stats.outfitBuilt - lastBuilt,
                            textureCreates};
            slot = int(status->slowCount++ % 256);
            status->slow[slot] = event;
        }
        if (status) {
            passes.publish(status->passes, valid, frequency.QuadPart, &status->objects);
            history.finish(status->detail, end, valid ? end - previous : 0, frequency.QuadPart, frames, slot);
            InterlockedIncrement(&status->sequence);
        }
#ifdef FENB_FRAME_LAB
        if(status) lab::session.samples(status->objects.calls,status->objects.times);
        if(status) lab::session.end(history.last,valid ? DWORD(std::min(4294967295.,(end-previous)*1e6/frequency.QuadPart)) : 0,
            (frames-1)%31==7,calls-lastPoses,hits-lastPosesCached,status->submitted,status->accepted);
        lastPosesCached=hits;
#endif
        previous = SUCCEEDED(hr) && !sceneAt ? end : 0;
        sceneTicks = 0;
        textureCreates = 0;
        lastCreated = created;
        lastPoses = calls;
        lastDraws = stats.indexed;
        lastBuilt = stats.outfitBuilt;
    }
    ~Pool() {
        if (status)
            UnmapViewOfFile(status);
        if (mapping)
            CloseHandle(mapping);
    }
    void open() {
        opened = true;
        wchar_t name[80]{};
        wsprintfW(name, L"Local\\FENBPerformance1_%lu", GetCurrentProcessId());
        mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Status), name);
        if (!mapping || GetLastError() == ERROR_ALREADY_EXISTS)
            return;
        status = static_cast<Status *>(
            MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Status)));
    }
    void endFrame(bool isOn, unsigned n, unsigned reused) {
        scheduled = false;
        ++frames;
        calls += n;
        hits += reused;
        if (!opened)
            open();
        if (!status)
            return;
        InterlockedIncrement(&status->sequence);
        status->version = 1;
        status->enabled = isOn && supported && !stopped && !lost;
        status->frames = frames;
        status->candidates = candidates;
        status->shared = draws;
        status->ordinary = ordinary;
        status->rollbacks = rollbacks;
        status->created = created;
        status->resident = resident;
        status->pending = pending;
        status->pages = allocated;
        status->resources = resources;
        status->poseCalls = calls;
        status->poseHits = hits;
        status->resetCount = resets;
        status->nativePoses = performance::nativePoses();
        status->mouseBound = mouseBound;
        status->merges = merges;
        status->poseReady = isOn && skeleton::parallel::permit && !skeleton::state.rejected;
        if (auto q = skeleton::parallel::jobs) {
            status->currentQueued = q->live.queued;
            status->currentReady = q->live.ready;
            status->currentUsed = q->live.accepted;
            status->submitted = q->submitted + q->live.queued;
            status->completed = q->completed;
            status->accepted = q->accepted;
            status->verified = q->verified;
            status->wrong = q->wrong;
            status->skips = q->skips;
            status->batches = q->batches;
        }
        status->slowVersion = 1;
        status->draw = performance::draws;
        status->effects = performance::effectStats;
        status->fans = performance::fanStats;
        status->trails = performance::trailStats;
        status->visibility = performance::visibilityStats;
        status->flags = unsigned(supported) | (unsigned(stopped) << 1) | (unsigned(lost) << 2);
        InterlockedIncrement(&status->sequence);
    }
    static unsigned hash(VB *ptr) {
        return (unsigned(uintptr_t(ptr)) >> 4) & 4095u;
    }
    Buffer *lookup(VB *ptr) const {
        if (!ptr)
            return nullptr;
        for (Buffer *b = buckets[hash(ptr)]; b; b = b->next)
            if (b == ptr)
                return b;
        return nullptr;
    }
    void wrap(VB **ptr, UINT size) {
        if (!supported || lost || stopped || !ptr || !*ptr || !size || size % stride || size > maxMesh ||
            resources >= 4096 || size > maxBytes - resident - pending)
            return;
        Buffer *b = new (std::nothrow) Buffer(this, *ptr, size);
        if (!b)
            return;
        owner->AddRef();
        ++resources;
        ++created;
        auto &slot = buckets[hash(b)];
        b->next = slot;
        slot = b;
        *ptr = b;
    }
    void enqueue(Buffer *b) {
        if (!b->upload || b->queued || b->page || b->retired || b->size > maxBytes - resident - pending) {
            b->upload.reset();
            b->retired = true;
            return;
        }
        b->prevQ = tail;
        if (tail)
            tail->nextQ = b;
        else
            queue = b;
        tail = b;
        b->queued = true;
        pending += b->size;
    }
    void dequeue(Buffer *b) {
        if (!b->queued)
            return;
        if (b->prevQ)
            b->prevQ->nextQ = b->nextQ;
        else
            queue = b->nextQ;
        if (b->nextQ)
            b->nextQ->prevQ = b->prevQ;
        else
            tail = b->prevQ;
        b->prevQ = b->nextQ = nullptr;
        b->queued = false;
        pending -= b->size;
        if (!pending)
            age = 0;
    }
    void halt() {
        stopped = true;
        while (queue) {
            auto b = queue;
            dequeue(b);
            b->upload.reset();
            b->retired = true;
        }
    }
    void beforeReset() {
        history.reset();
        performance::PassTotals ignored;
        passes.publish(ignored, false, 0);
        previous = sceneAt = sceneTicks = 0;
        ++resets;
        scheduled = false;
        lost = true;
    }
    // Emitted in small batches on the render thread, also after login and teleports.
    void begin() {
        if (scheduled || !queue || !supported || stopped || lost)
            return;
        scheduled = true;
        if (pending < pageBytes / 4 && ++age < 24)
            return;
        age = 0;
        fphase::Scope phase(fphase::Geometry);
        UINT bytes = 0;
        for (auto b = queue; b && b->size <= pageBytes - bytes; b = b->nextQ)
            bytes += b->size;
        if (!bytes || !queue->nextQ)
            return;
        auto page = new (std::nothrow) Slab;
        if (!page) {
            halt();
            return;
        }
        auto r =
            inner->CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, skin, D3DPOOL_MANAGED, &page->gpu, nullptr);
        void *data = nullptr;
        if (SUCCEEDED(r) && page->gpu)
            r = page->gpu->Lock(0, bytes, &data, 0);
        if (FAILED(r) || !data) {
            if (page->gpu)
                page->gpu->Release();
            delete page;
            halt();
            return;
        }
        UINT cursor = 0;
        for (Buffer *b = queue; b && cursor < bytes; b = b->nextQ) {
            memcpy(static_cast<BYTE *>(data) + cursor, b->upload.get(), b->size);
            cursor += b->size;
        }
        if (FAILED(page->gpu->Unlock())) {
            page->gpu->Release();
            delete page;
            halt();
            return;
        }
        page->bytes = bytes;
        ++allocated;
        cursor = 0;
        while (queue && cursor < bytes) {
            auto b = queue;
            dequeue(b);
            b->offset = cursor;
            b->page = page;
            cursor += b->size;
            ++page->live;
            if (!b->paletteRows)
                b->upload.reset();
        }
        resident += bytes;
    }
    HRESULT bind(UINT stream, VB *ptr, UINT off, UINT step, bool enable) {
        auto b = lookup(ptr);
        if (!b)
            return inner->SetStreamSource(stream, ptr, off, step);
        if (!stream && !off && step == stride) {
            ++candidates;
            if (enable && b->page && !b->retired && !b->locked && !stopped && !lost) {
                performance::bindingRange = {b->paletteRows, b->size / stride, b->upload.get(),
                                             b->uploadGeneration};
                auto r = inner->SetStreamSource(0, b->page->gpu, b->offset, stride);
                performance::bindingRange = {};
                if (SUCCEEDED(r)) {
                    b->used = true;
                    ++draws;
                    return r;
                }
                ++rollbacks;
                halt();
            }
            ++ordinary;
        }
        return inner->SetStreamSource(stream, b->actual, off, step);
    }
    void recover(VB **out, UINT *off) {
        if (!out || !*out || !off)
            return;
        for (auto first : buckets)
            for (auto b = first; b; b = b->next) {
                if (b->actual == *out) {
                    b->AddRef();
                    (*out)->Release();
                    *out = b;
                    return;
                }
                if (b->page && b->page->gpu == *out && b->offset == *off) {
                    b->AddRef();
                    (*out)->Release();
                    *out = b;
                    *off = 0;
                    return;
                }
            }
    }
    // Never change a stream bound by another owner.
    void detach(Buffer *b) {
        if (!b->used || !b->page || lost || tid != GetCurrentThreadId())
            return;
        VB *p = nullptr;
        UINT off = 0, step = 0;
        if (SUCCEEDED(inner->GetStreamSource(0, &p, &off, &step)) && p == b->page->gpu && off == b->offset &&
            step == stride) {
            if (FAILED(inner->SetStreamSource(0, b->actual, 0, stride)))
                halt();
        }
        if (p)
            p->Release();
        b->used = false;
    }
    void retire(Buffer *b) {
        if (b->queued) {
            dequeue(b);
            b->upload.reset();
        }
        if (!b->retired)
            ++rollbacks;
        b->retired = true;
        detach(b);
    }
    void erase(Buffer *b) {
        detach(b);
        dequeue(b);
        auto slot = &buckets[hash(b)];
        while (*slot && *slot != b)
            slot = &(*slot)->next;
        if (*slot)
            *slot = b->next;
        --resources;
        if (auto p = b->page) {
            if (!--p->live) {
                resident -= p->bytes;
                --allocated;
                p->gpu->Release();
                delete p;
            }
        }
    }
};
inline HRESULT Buffer::QueryInterface(REFIID id, void **pp) {
    if (!pp)
        return E_POINTER;
    if (id == __uuidof(IUnknown) || id == __uuidof(IDirect3DResource9) || id == __uuidof(VB)) {
        *pp = static_cast<VB *>(this);
        AddRef();
        return S_OK;
    }
    auto r = actual->QueryInterface(id, pp);
    if (SUCCEEDED(r))
        bank->retire(this);
    return r;
}
inline ULONG Buffer::Release() {
    auto n = --refs;
    if (!n) {
        auto dev = bank->owner;
        bank->erase(this);
        actual->Release();
        delete this;
        dev->Release();
    }
    return n;
}
inline HRESULT Buffer::GetDevice(Dev **p) {
    if (!p)
        return D3DERR_INVALIDCALL;
    *p = bank->owner;
    (*p)->AddRef();
    return D3D_OK;
}
inline HRESULT Buffer::Lock(UINT off, UINT n, void **data, DWORD flags) {
    if (locked)
        return D3DERR_INVALIDCALL;
    auto r = actual->Lock(off, n, data, flags);
    if (FAILED(r))
        return r;
    locked = true;
    if (retired)
        return r;
    // Only intercept unambiguous managed WRITEONLY uploads. Never read a WRITEONLY allocation.
    if (bank->tid != GetCurrentThreadId() || !data || !*data || flags || off >= size || n > size - off ||
        (!page && (off || (n && n != size) || bank->stopped))) {
        bank->retire(this);
        return r;
    }
    if (queued)
        bank->dequeue(this);
    bytes = n ? n : size - off;
    start = off;
    upload.reset(new (std::nothrow) BYTE[bytes]);
    if (!upload) {
        bank->retire(this);
        return r;
    }
    target = *data;
    *data = upload.get();
    return r;
}
inline HRESULT Buffer::Unlock() {
    if (!locked)
        return actual->Unlock();
    locked = false;
    if (!target)
        return actual->Unlock();
    // Validate the actual two SHORT blend indices before permitting a packed
    // palette. Partial writes revoke the bound until a full upload is observed.
    paletteRows = 0;
    if (!start && bytes == size) {
        int high = -1;
        for (unsigned i = 0; i < bytes; i += stride) {
            short bone[2];
            memcpy(bone, upload.get() + i + 20, sizeof bone);
            if (bone[0] < 0 || bone[1] < 0 || bone[0] > 93 || bone[1] > 93 || bone[0] % 3 || bone[1] % 3) {
                high = -1;
                break;
            }
            high = std::max(high, int(std::max(bone[0], bone[1])));
        }
        if (high >= 0) {
            paletteRows = unsigned(high) + 3;
            uploadGeneration = uploadGeneration ? performance::uploadId()
                                                : performance::uploads.identify(upload.get(), size, true);
        }
    }
    memcpy(target, upload.get(), bytes);
    target = nullptr;
    auto r = actual->Unlock();
    if (FAILED(r) || retired) {
        bank->retire(this);
        upload.reset();
        return r;
    }
    if (!page) {
        bank->enqueue(this);
        return r;
    }
    // Keep aliases, state blocks and previously bound ranges coherent on partial rewrites.
    void *dst = nullptr;
    auto m = page->gpu->Lock(offset + start, bytes, &dst, 0);
    if (SUCCEEDED(m) && dst) {
        memcpy(dst, upload.get(), bytes);
        m = page->gpu->Unlock();
    }
    if (FAILED(m) || !dst)
        bank->retire(this);
    if (retired || !paletteRows)
        upload.reset();
    return r;
}
} // namespace pages
