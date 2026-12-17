// Input ownership remains on the game thread. Jobs contain only copied keyframes,
// scalar interpolation parameters and parent indices. The device never leaves its thread.
namespace parallel {
using motion::M;
using motion::Q;
struct Frame {
    Q q;
    float xyz[3];
};
struct Channel {
    const Frame *frames;
    M rest;
};
struct Parent {
    void *present;
    int index;
    BYTE tail[224];
};
static_assert(sizeof(Frame) == 28 && sizeof(Channel) == 68 && sizeof(Parent) == 232);
struct Input {
    int parent;
    bool animated;
    union {
        Frame key[2];
        M rest;
    };
};
struct Task {
    unsigned fp;
    int count;
    float t;
    Input src[48];
    M result[48];
    void run() {
        auto csr = _mm_getcsr();
        unsigned short originalCW, targetCW = static_cast<unsigned short>(fp >> 16);
        __asm fnstcw originalCW
        __asm fldcw targetCW
        _mm_setcsr(fp & 0xffc0);
        for (int j = 0; j < count; ++j) {
            auto &b = src[j];
            auto &r = result[j];
            if (!b.animated)
                r = b.rest;
            else {
                Q q;
                motion::blend(&q, &b.key[0].q, &b.key[1].q, t);
                M a;
                motion::nativeRot(&r, &q);
                float v[3];
                for (int k = 0; k < 3; ++k) {
                    const float x = b.key[0].xyz[k];
                    v[k] = x + t * (b.key[1].xyz[k] - x);
                }
                motion::translation(&a, v[0], v[1], v[2]);
                motion::multiply(&r, &r, &a);
            }
            if (b.parent >= 0)
                motion::multiply(&r, &r, &result[b.parent]);
        }
        _mm_setcsr(csr);
        __asm fldcw originalCW
    }
};
// Re-read input bytes only on the owner thread. A change to channels, topology,
// frame data or sampled time makes the result ineligible for use.
inline bool input(Task &job, const Key &key, int at, bool verify) {
    __try {
        const auto channels = static_cast<const Channel *>(key.channels);
        const auto bones = static_cast<const Parent *>(key.parents);
        for (int i = 0; i < key.count; i++) {
            auto &b = job.src[i];
            int parent = bones[i].present ? bones[i].index : -1;
            if (parent < -1 || parent >= i)
                return false;
            auto f = channels[i].frames;
            auto src = f ? static_cast<const void *>(f + at) : static_cast<const void *>(&channels[i].rest);
            size_t n = f ? 2 * sizeof(Frame) : sizeof(M);
            if (verify) {
                if (b.parent != parent || b.animated != bool(f) || memcmp(&b.rest, src, n))
                    return false;
            } else {
                b.parent = parent;
                b.animated = bool(f);
                memcpy(&b.rest, src, n);
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
constexpr unsigned slots = 256;
struct Batch {
    struct Entry {
        Key key;
        Task task;
    };
    Entry list[slots];
    unsigned used = 0, stamp = 0;
    std::atomic<unsigned> busy{0}, cursor{0};
    static void CALLBACK work(PTP_CALLBACK_INSTANCE, void *context) {
        auto &batch = *static_cast<Batch *>(context);
        for (;;) {
            auto j = batch.cursor.fetch_add(4);
            if (j >= batch.used)
                break;
            for (unsigned i = j; i < j + 4 && i < batch.used; ++i)
                batch.list[i].task.run();
        }
        batch.busy.fetch_sub(1);
    }
    void launch() {
        if (used < 16)
            return;
        cursor.store(0);
        busy.store(3);
        for (unsigned j = 0; j < 3; ++j)
            if (!TrySubmitThreadpoolCallback(work, this, nullptr))
                busy.fetch_sub(1);
    }
};
struct Track {
    void *dst = nullptr;
    Clip *clip = nullptr;
    unsigned seen = 0, index = 0;
    float last = 0, step = 0;
};
#include "current_jobs.inc"
struct Pipeline {
    CurrentQueue live;
    Batch banks[2];
    Track track[1024]{};
    unsigned completed = 0, submitted = 0, accepted = 0, wrong = 0, verified = 0, skips = 0, batches = 0;
    unsigned sampleCount = 0, quality = 0, until = 0;
    unsigned activeStamp = 0;
    bool cancelled = false;
    bool begin(unsigned serial) {
        if (cancelled || serial < until)
            return false;
        auto &b = banks[serial & 1];
        if (b.stamp != serial) {
            if (b.busy.load())
                return false;
            b.used = 0;
            b.stamp = serial;
        }
        activeStamp = serial;
        return true;
    }
    void submit(unsigned serial) {
        if (serial != activeStamp)
            return;
        auto &b = banks[serial & 1];
        if (b.stamp != serial || b.busy.load() || cancelled || b.used < 16)
            return;
        if (sampleCount >= 768) {
            if (quality * 4 < sampleCount) {
                until = serial + 180;
                sampleCount = quality = 0;
                b.used = 0;
                return;
            }
            sampleCount = quality = 0;
        }
        b.launch();
        submitted += b.used;
        sampleCount += b.used;
        ++batches;
    }
    Task *visit(const Key &key, unsigned serial) {
        if (!begin(serial))
            return nullptr;
        unsigned id = unsigned(uintptr_t(key.destination) >> 4);
        id = (id ^ (id >> 12)) * 2654435761u;
        auto &t = track[id >> 22];
        Task *ready = nullptr;
        bool prev = t.seen && t.seen + 1 == serial && t.dst == key.destination && t.clip == key.current;
        if (t.seen == serial && t.dst == key.destination)
            return nullptr;
        if (prev && t.index < slots) {
            auto &past = banks[(serial - 1) & 1];
            if (past.stamp == t.seen && !past.busy.load() && past.used >= 16 && t.index < past.used &&
                past.cursor.load() >= past.used) {
                auto &e = past.list[t.index];
                if (!memcmp(&key, &e.key, sizeof key) && input(e.task, key, int(key.phase), true)) {
                    ready = &e.task;
                    ++quality;
                    ++completed;
                }
            } else
                ++skips;
        }
        auto delta = prev ? key.phase - t.last : 0.f;
        bool stable = delta > 0 && delta <= 3.f && t.step > 0 && std::abs(t.step - delta) < .00001f;
        float expected = key.phase + delta;
        t = {key.destination, key.current, serial, slots, key.phase, delta};
        auto &next = banks[serial & 1];
        if (stable && next.used < slots && expected >= 0 && expected < float(key.current->frames - 1)) {
            auto &row = next.list[next.used];
            row.key = key;
            row.key.phase = expected;
            row.key.next = int(expected) + 1;
            auto &job = row.task;
            job.fp = key.fp;
            job.t = expected - float(int(expected));
            job.count = key.count;
            if (input(job, key, int(expected), false))
                t.index = next.used++;
        }
        return ready;
    }
};
// One renderer owner per non-multithreaded device. The plugin and task storage
// are process-lifetime. Never wait for a worker on Present or during DLL shutdown.
inline thread_local Pipeline *jobs = nullptr;
inline bool permit = false;
inline unsigned framesWithLoad = 0;
inline void advance(unsigned serial, unsigned calls) {
    if (!permit)
        return;
    if (jobs)
        jobs->submit(serial);
    else if (calls >= 64 && ++framesWithLoad >= 2 && motion::original && motion::nativeMul &&
             motion::nativeRot && motion::nativeTranslation) {
        jobs = new (std::nothrow) Pipeline;
        if (!jobs)
            permit = false;
    }
}
template <class Eval> inline void evaluate(const Key &key, unsigned serial, void *out, Eval &native) {
    auto p = jobs;
    if (!p || key.mix || key.count < 8 || key.count > 48 || key.next != int(key.phase) + 1 ||
        key.current->frames < 3) {
        native();
        return;
    }
    if (p->cancelled) {
        native();
        return;
    }
    auto job = p->live.visit(key, serial);
    const bool sameFrame = job != nullptr;
    if (sameFrame)
        ++p->completed;
    // Keep the predictive path for clients without the native phase observer.
    else if (p->live.stamp != serial)
        job = p->visit(key, serial);
    if (!job) {
        native();
        return;
    }
    // Validate every speculative hit during warm-up, then sample equivalence.
    if (p->verified < 128 || !(p->completed % 128)) {
        native();
        if (memcmp(out, job->result, key.count * 64)) {
            ++p->wrong;
            p->cancelled = true;
        } else
            ++p->verified;
        return;
    }
    memcpy(out, job->result, key.count * 64);
    ++p->accepted;
    if (sameFrame)
        ++p->live.accepted;
}
} // parallel
