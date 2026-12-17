#define FENB_ENGINE_OPTIMIZATIONS
#include "../src/common.hpp"
#include "../src/performance/upload_cache.hpp"
#include "../src/performance/pack_queue.hpp"
#include "../src/performance/phase_metrics.hpp"
#include <cstdio>

#define VERIFY(x)                                                                                            \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "FAIL line %d\n", __LINE__);                                                \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
int main() {
    using namespace performance;
    BYTE data[512]{};
    auto a = uploads.identify(data, sizeof data, true);
    auto b = uploads.identify(data, sizeof data, false);
    VERIFY(a != b && a == uploads.identify(data, sizeof data, true));
    data[8] = 1; // deliberately unchanged hash
    VERIFY(a != uploads.identify(data, sizeof data, true));
    data[8] = 0;
    VERIFY(a == uploads.identify(data, sizeof data, true));
    engineActive = false;
    VERIFY(a != uploads.identify(data, sizeof data, true));
    engineActive = true;
    std::vector<BYTE> blob(65536);
    for (unsigned n = 0; n < 2000; n++) {
        std::memcpy(blob.data(), &n, 4);
        uploads.identify(blob.data(), unsigned(blob.size()), true);
    }
    PackQueue q;
    for (int test = 0; test < 150; test++) {
        auto *j = q.acquire(6, 18);
        VERIFY(j);
        j->count = 6;
        j->compact = test % 2;
        auto *p = j->data.get();
        std::memset(p, 0, 6 * 44 + 18 * 2);
        for (unsigned k = 0; k < 6; k++) {
            p[k * 50] = BYTE(k);
            j->slice[k] = {1, 3, k * 3};
            j->remap[k] = BYTE(15 - 3 * k);
        }
        if (test == 1)
            p[44] = 1;
        if (test == 2)
            p[20] = 94;
        q.submit(*j);
        const auto limit = GetTickCount64() + 2000;
        while (j->state.load(std::memory_order_acquire) != PackQueue::ready) {
            VERIFY(GetTickCount64() < limit);
            SwitchToThread();
        }
        VERIFY(j->valid == (test != 1 && test != 2));
        if (j->valid)
            for (unsigned k = 0; k < 6; k++) {
                auto ptr = j->output() + k * 48;
                float lane;
                std::memcpy(&lane, ptr + 44, 4);
                VERIFY(ptr[0] == k && ptr[20] == (test % 2 ? 15 - 3 * k : 3 * k) && lane == float(k));
                for (unsigned n = 0; n < 3; n++)
                    VERIFY(j->output()[6 * 48 + k * 6 + n * 2] == k);
            }
        j->state.store(PackQueue::freeSlot, std::memory_order_release);
    }
    fphase::History h;
    fphase::Extension x{};
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    auto start = fphase::clock();
    h.finish(x, start, 0, freq.QuadPart, 0, -1);
    {
        fphase::Scope outer(fphase::World);
        fphase::add(fphase::WorldSteps);
        {
            fphase::Scope wait(fphase::Wait);
            Sleep(20);
        }
    }
    fphase::aux[4] = 11;
    fphase::aux[19] = 1234;
    auto end = fphase::clock();
    h.finish(x, end, end - start, freq.QuadPart, 1, 1);
    const auto &row = x.slow[1];
    VERIFY(x.words == 108 && row.extra[4] == 11 && row.extra[19] == 1234 && row.frame == 1);
    VERIFY(row.time[fphase::Wait] > 12000 && row.counts[fphase::WorldSteps] == 1 && row.valid == 7);
    VERIFY(fphase::aux[4] == 0 && fphase::aux[19] == 1234);
    printf(
        "PASS identity, collision, pressure, switch, 150 worker cycles, 6 lanes, invalid index/bone, 108-word history wait %lu us valid %lu\n",
        row.time[fphase::Wait], row.valid);
}
