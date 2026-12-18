#pragma once
#include "phase_metrics.hpp"
#include <d3d9.h>

namespace performance {
// These are native calls above the optimizer. A draw can enqueue work which
// is paid for at a later state change. Timings are wall time inside the calls,
// including driver stalls, not GPU timestamps or a decomposition of a frame.
struct PassTotals {
    enum Group { Unknown, Offscreen, Screen, Fan, Mesh, Other, Count };
    DWORD magic = 0x31535046; // FPS1
    DWORD samples = 0, calls[Count]{}, us[Count]{};
};
static_assert(sizeof(PassTotals) == 14 * sizeof(DWORD));

// Exclusive Windows QPC time within the same sampled RenderObject calls.
// A state change can pay for earlier queued draws. Names describe the call
// which incurred the time, not necessarily the resource which caused it.
struct ObjectTotals {
    enum Group { Target, Fan, Rigid, Terrain, Decl, Draw, Transform, Texture, Stream,
                 State, Shader, Constants, Other, Count };
    DWORD magic = 0x324a424f; // OBJ2: exact counts, sampled setter durations
    DWORD samples=0, us=0, sorts=0, beforeSortUs=0, calls[Count]{}, times[Count]{};
};
static_assert(sizeof(ObjectTotals)==31*sizeof(DWORD));

class PassSampler {
    using P = PassTotals;
    P total;
    using O = ObjectTotals;
    O objects;
    LONGLONG objectTicks[O::Count]{};
    DWORD objectCalls[O::Count]{}, measured[O::Count]{};
    bool inside=false;
    static LONGLONG gathered(LONGLONG now) noexcept {
        const auto &t=fphase::timer;
        return t.elapsed[fphase::Gather]+(t.active==fphase::Gather ? now-t.mark : 0);
    }
    void charge(O::Group group, LONGLONG start, LONGLONG end) {
        ++measured[group];
        objectTicks[group]+=end-start;
        inside=false;
    }
    LONGLONG ticks[P::Count]{};
    DWORD calls[P::Count]{};
    DWORD fvf = 0;
    bool sampling = false, started = false, known = false, back = false;

    template<class F>
    __declspec(noinline) HRESULT timed(O::Group group, F &submit) {
        if (inside || fphase::timer.active!=fphase::Gather) return submit();
        // A busy RenderObject may have 130k setters. Time one in 32 with
        // a rotating phase. The draw timers and all call counts stay exact.
        const auto index=objectCalls[group]++;
        if ((index & 31u) != ((objects.samples*13u) & 31u)) return submit();
        inside=true;
        const auto start=gathered(fphase::clock());
        const auto hr=submit();
        charge(group,start,gathered(fphase::clock()));
        return hr;
    }
  public:
    // Keep exception frames and QPC calls out of ordinary unsampled setters.
    template<class F>
    __forceinline HRESULT command(O::Group group, F submit) {
        return sampling ? timed(group,submit) : submit();
    }
    void target(IDirect3DDevice9 *d) {
        if (!sampling)
            return;
        IDirect3DSurface9 *a = nullptr, *b = nullptr;
        known = SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &a)) && a &&
                SUCCEEDED(d->GetRenderTarget(0, &b)) && b;
        back = known && a == b;
        if (b) b->Release();
        if (a) a->Release();
    }
    void begin(IDirect3DDevice9 *d, DWORD frame) {
        // Sample whole scenes together. Do not retain any surface or query.
        if (frame % 31 != 7)
            return;
        started = sampling = true;
        target(d);
        if (FAILED(d->GetFVF(&fvf)))
            fvf = 0;
    }
    void end() { sampling = false; }
    void format(DWORD value) { fvf = value; }
    template<class F>
    HRESULT draw(D3DPRIMITIVETYPE kind, UINT n, bool indexed, F submit) {
        if (!sampling)
            return submit();
        // Treat screen space as a vertex format, not a claim that every
        // pretransformed polygon belongs to the UI (visibility probes also do).
        auto group = !known ? P::Unknown : !back ? P::Offscreen :
                     (fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW ? P::Screen :
                     !indexed && kind == D3DPT_TRIANGLEFAN && n == 2 && fvf == 0x102 ? P::Fan :
                     indexed ? P::Mesh : P::Other;
        auto at = fphase::clock();
        const bool measure=!inside && fphase::timer.active==fphase::Gather;
        const auto start=measure ? gathered(at) : 0;
        if (measure) inside=true;
        auto hr = submit();
        auto end=fphase::clock();
        if (measure) {
            auto g=group==P::Offscreen ? O::Target : group==P::Fan ? O::Fan :
                   group!=P::Mesh ? O::Draw : fvf==0x112 ? O::Rigid :
                   fvf==0x212 ? O::Terrain : !fvf ? O::Decl : O::Draw;
            ++objectCalls[g];
            charge(g,start,gathered(end));
        }
        ticks[group] += end - at;
        ++calls[group];
        return hr;
    }
    void publish(P &out, bool valid, LONGLONG frequency, O *detail=nullptr) {
        if (!started)
            return;
        sampling = started = false;
        if (valid && frequency > 0) {
            ++total.samples;
            for (unsigned i = 0; i < P::Count; ++i) {
                total.calls[i] += calls[i];
                total.us[i] += DWORD(double(ticks[i]) * (1000000. / double(frequency)) + .5);
            }
            out = total;
            const auto dt=fphase::timer.elapsed[fphase::Gather];
            if (detail && dt>0) {
                auto us=[frequency](LONGLONG t){return DWORD(double(t)*(1000000./frequency)+.5);};
                ++objects.samples;
                objects.us+=us(dt);
                if (fphase::timer.beforeSort>=0) {
                    ++objects.sorts;
                    objects.beforeSortUs+=us(fphase::timer.beforeSort);
                }
                LONGLONG rest=dt;
                for (unsigned i=0;i<O::Other;++i) {
                    const auto elapsed=measured[i] ? (objectTicks[i]*objectCalls[i])/measured[i] : 0;
                    objects.times[i]+=us(elapsed);
                    objects.calls[i]+=objectCalls[i];
                    rest-=elapsed;
                }
                if (rest>0) objects.times[O::Other]+=us(rest);
                *detail=objects;
            }
        }
        for (auto &t : objectTicks) t=0;
        for (auto &c : objectCalls) c=0;
        for (auto &c : measured) c=0;
        for (auto &t : ticks) t = 0;
        for (auto &c : calls) c = 0;
    }
};
}
