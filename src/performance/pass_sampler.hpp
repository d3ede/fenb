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

class PassSampler {
    using P = PassTotals;
    P total;
    LONGLONG ticks[P::Count]{};
    DWORD calls[P::Count]{};
    DWORD fvf = 0;
    bool sampling = false, started = false, known = false, back = false;

  public:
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
        auto hr = submit();
        ticks[group] += fphase::clock() - at;
        ++calls[group];
        return hr;
    }
    void publish(P &out, bool valid, LONGLONG frequency) {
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
        }
        for (auto &t : ticks) t = 0;
        for (auto &c : calls) c = 0;
    }
};
}
