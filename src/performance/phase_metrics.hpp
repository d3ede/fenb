#pragma once
#include <windows.h>
#include <cstdint>

// Per-render-thread measurements. No allocation, locks, cross-thread callbacks,
// filenames, raw input data or pointers in the mapped result. Times are exclusive:
// a resource created during World is charged to Resource rather than both.
namespace fphase {
enum Stage : unsigned {
    Outside,
    FrameMove,
    Receive,
    Legacy,
    Input,
    World,
    Mover,
    Animation,
    Followers,
    Camera,
    Message,
    MouseMove,
    Wait,
    Resource,
    Geometry,
    Scene,
    Gather,
    Sort,
    Signs,
    Effects,
    PoseJoin,
    Present,
    Fenb,
    Count
};
enum Counter : unsigned {
    LegacySteps,
    WorldSteps,
    Movers,
    Animations,
    Messages,
    MouseMoves,
    Textures,
    Buffers,
    SortItems,
    Counters
};
inline constinit thread_local DWORD aux[20]{};
// Secondary breakdown inside the phases above. Never add these durations
// to the frame total. Nested observed calls charge only their own time.
enum Detail : unsigned {
    HitTestMsg,
    SetCursorMsg,
    RawMsg,
    CaptureMsg,
    TimerMsg,
    NonClientMoveMsg,
    OtherMsg,
    CursorRead,
    ClientPoint,
    CursorMove,
    Capture,
    CursorShape,
    OpenFileCall,
    ReadFileCall,
    BlockingWait,
    FileTexture,
    MemoryTexture,
    LockEnter,
    EventWait,
    DetailCount
};
enum Metric : unsigned {
    PositionHits,
    ConversionHits,
    CaptureHits,
    BytesRead,
    IoReceive,
    IoRender,
    IoActors,
    WaitReceive,
    WaitRender,
    WaitActors,
    Metrics
};
struct DetailClock {
    LONGLONG ticks[DetailCount]{};
    DWORD calls[DetailCount]{}, values[Metrics]{};
    LONGLONG io[3]{}, wait[3]{};
};
inline constinit thread_local DetailClock detail{};
struct Row {
    DWORD frame, cpuUs, offEstimateUs, kcycles, readOps, readBytes, writeBytes, valid;
    DWORD time[Count], counts[Counters], extra[20];
    DWORD detailUs[DetailCount], detailCalls[DetailCount], values[Metrics];
};
static_assert(sizeof(Row) == (8 + Count + Counters + 20 + 2 * DetailCount + Metrics) * 4);
struct Extension {
    DWORD magic, words;
    Row sum, slow[256];
};
static_assert(sizeof(Extension) == (2 + 257 * (8 + Count + Counters + 20 + 2 * DetailCount + Metrics)) * 4);
inline constexpr DWORD Magic = 0x31485046u; // FPH1
inline LONGLONG clock() noexcept {
    LARGE_INTEGER q{};
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}
struct Clock {
    LONGLONG mark = 0, elapsed[Count]{};
    DWORD count[Counters]{};
    Stage active = Outside;
    LONGLONG beforeSort = -1;
    void change(Stage next, LONGLONG t) noexcept {
        if (mark && t >= mark)
            elapsed[active] += t - mark;
        active = next;
        mark = t;
    }
};
inline constinit thread_local Clock timer{};
#ifdef FENB_ENGINE_OPTIMIZATIONS
struct Scope {
    Stage prior;
    explicit Scope(Stage stage) noexcept : prior(timer.active) {
        timer.change(stage, clock());
        if (stage == Sort && prior == Gather && timer.beforeSort < 0)
            timer.beforeSort = timer.elapsed[Gather];
    }
    Scope(const Scope &) = delete;
    ~Scope() {
        timer.change(prior, clock());
    }
};
inline void add(Counter k, DWORD n = 1) noexcept {
    timer.count[k] += n;
}

#else
// Builds without the engine module have no reader for per-object timings.
struct Scope {
    explicit Scope(Stage) noexcept {}
};
inline void add(Counter, DWORD = 1) noexcept {}
#endif

struct Part {
    static inline constinit thread_local Part *top = nullptr;
    Part *parent;
    LONGLONG start, children = 0;
    Detail kind;
    Stage stage;
    explicit Part(Detail k) noexcept : parent(top), start(clock()), kind(k), stage(timer.active) {
        top = this;
    }
    Part(const Part &) = delete;
    ~Part() {
        const auto dt = clock() - start;
        top = parent;
        if (parent)
            parent->children += dt;
        const auto self = dt > children ? dt - children : 0;
        ++detail.calls[kind];
        detail.ticks[kind] += self;
        auto split = [&](LONGLONG *target) {
            if (stage == Receive)
                target[0] += self;
            else if (stage == Gather)
                target[1] += self;
            else if (stage == Mover)
                target[2] += self;
        };
        if (kind == OpenFileCall || kind == ReadFileCall || kind == FileTexture || kind == MemoryTexture)
            split(detail.io);
        if (kind == BlockingWait || kind == LockEnter || kind == EventWait)
            split(detail.wait);
    }
};
struct Sample {
    ULONGLONG cpu{}, cycles{};
    IO_COUNTERS io{};
    DWORD valid{};
    void take() noexcept {
        FILETIME birth{}, ended{}, kernel{}, user{};
        valid = 0;
        if (GetThreadTimes(GetCurrentThread(), &birth, &ended, &kernel, &user)) {
            auto val = [](FILETIME t) {
                return ULONGLONG(t.dwLowDateTime) + (ULONGLONG(t.dwHighDateTime) << 32);
            };
            cpu = val(kernel) + val(user);
            valid |= 1;
        }
        if (QueryThreadCycleTime(GetCurrentThread(), &cycles))
            valid |= 2;
        if (GetProcessIoCounters(GetCurrentProcess(), &io))
            valid |= 4;
    }
};
// Process I/O is measured over a single present interval, including unrelated
// worker threads. CPU uses the presenting thread only. Windows can account CPU
// in coarse ticks, so the residual is an estimate, never a measured lock wait.
struct History {
#ifdef FENB_FRAME_LAB
    Row last{};
#endif
    Sample prev{};
    Stage prior = Outside;
    void openScene(LONGLONG now) {
        prior = timer.active;
        timer.change(Scene, now);
    }
    void closeScene(LONGLONG now) {
        timer.change(prior, now);
    }
    void reset() {
        prev = {};
        timer = {};
        detail = {};
        for (auto &x : aux)
            x = 0;
        prior = Outside;
    }
    void finish(Extension &ext, LONGLONG end, LONGLONG dt, LONGLONG frequency, DWORD frame,
                int slot) noexcept {
        timer.change(timer.active, end);
        Sample current;
        current.take();
        if (dt > 0 && frequency > 0) {
            auto sat = [](ULONGLONG v) { return DWORD(v > 0xffffffffull ? 0xffffffffull : v); };
            auto us = [frequency](LONGLONG t) {
                const double converted = double(t) * (1000000.0 / double(frequency));
                return converted > 4294967295.0 ? 0xffffffffu : DWORD(converted + .5);
            };
            Row r{};
            r.frame = frame;
            r.valid = prev.valid & current.valid;
            if (r.valid & 1) {
                r.cpuUs = sat((current.cpu - prev.cpu) / 10);
                const DWORD total = us(dt);
                r.offEstimateUs = r.cpuUs < total ? total - r.cpuUs : 0;
            }
            if (r.valid & 2)
                r.kcycles = sat((current.cycles - prev.cycles) / 1000);
            if (r.valid & 4) {
                r.readOps = sat(current.io.ReadOperationCount - prev.io.ReadOperationCount);
                r.readBytes = sat(current.io.ReadTransferCount - prev.io.ReadTransferCount);
                r.writeBytes = sat(current.io.WriteTransferCount - prev.io.WriteTransferCount);
            }
            Row &sum = ext.sum;
            if (!sum.frame)
                sum.valid = 7;
            ++sum.frame;
            sum.valid &= r.valid;
            sum.cpuUs += r.cpuUs;
            sum.kcycles += r.kcycles;
            sum.readOps += r.readOps;
            sum.readBytes += r.readBytes;
            sum.writeBytes += r.writeBytes;
            // Do not aggregate clipped per-frame CPU residuals.
            sum.offEstimateUs += us(dt); // sum field stores wall time for interval subtraction
            for (unsigned i = 0; i < Count; i++)
                sum.time[i] += (r.time[i] = us(timer.elapsed[i]));
            for (unsigned i = 0; i < Counters; i++)
                sum.counts[i] += (r.counts[i] = timer.count[i]);
            for (unsigned i = 0; i < 20; i++) {
                r.extra[i] = aux[i];
                if (i < 8)
                    sum.extra[i] += aux[i];
                else
                    sum.extra[i] = aux[i];
            }
            for (unsigned i = 0; i < DetailCount; i++) {
                sum.detailUs[i] += (r.detailUs[i] = us(detail.ticks[i]));
                sum.detailCalls[i] += (r.detailCalls[i] = detail.calls[i]);
            }
            for (unsigned i = 0; i < 3; i++) {
                detail.values[IoReceive + i] = us(detail.io[i]);
                detail.values[WaitReceive + i] = us(detail.wait[i]);
            }
            for (unsigned i = 0; i < Metrics; i++)
                sum.values[i] += (r.values[i] = detail.values[i]);
#ifdef FENB_FRAME_LAB
            last=r;
#endif
            if (slot >= 0)
                ext.slow[unsigned(slot) % 256] = r;
        }
        detail = {};
        timer.beforeSort = -1;
        for (auto &x : timer.elapsed)
            x = 0;
        for (auto &x : timer.count)
            x = 0;
        for (unsigned i = 0; i < 8; i++)
            aux[i] = 0;
        prev = current;
        ext.words = sizeof(Row) / sizeof(DWORD);
        ext.magic = Magic;
    }
};
}
