#pragma once
#include <windows.h>
#include <atomic>
#include <memory>
#include <cstring>

namespace performance {
// The producer owns packet metadata and all D3D objects. A worker only sees a
// private byte snapshot. There is no device access or waiting on the draw path.
class PackQueue {
  public:
    static constexpr unsigned lanes = 6;
    static constexpr unsigned maxRows = 96 * lanes;
    struct Slice {
        UINT vertices, indices, base;
    };
    enum State : unsigned { freeSlot, queued, ready };
    struct Job {
        std::atomic<unsigned> state{freeSlot};
        UINT bucket, way, count, vertices, indices, capacity;
        Slice slice[lanes];
        BYTE remap[maxRows / 3];
        bool compact, valid;
        std::unique_ptr<BYTE[]> data;
        BYTE *output() const {
            return data.get() + vertices * 44 + indices * 2;
        }
        bool run() {
            BYTE *source = data.get();
            BYTE *dest = output();
            BYTE *indexDest = dest + vertices * 48;
            UINT first = 0;
            for (UINT slot = 0; slot < count; slot++) {
                auto s = slice[slot];
                const float lane = float(slot);
                for (UINT n = 0; n < s.vertices; n++) {
                    std::memcpy(dest, source, 44);
                    short bone[2];
                    std::memcpy(bone, source + 20, 4);
                    for (auto &q : bone) {
                        if (q < 0 || q > 93 || q % 3 || unsigned(q) + s.base >= maxRows)
                            return false;
                        q = short(q + s.base);
                        if (compact)
                            q = remap[q / 3];
                    }
                    std::memcpy(dest + 20, bone, 4);
                    std::memcpy(dest + 44, &lane, 4);
                    source += 44;
                    dest += 48;
                }
                for (UINT j = 0; j < s.indices; j++) {
                    WORD index;
                    std::memcpy(&index, source, 2);
                    if (index >= s.vertices)
                        return false;
                    index = WORD(index + first);
                    std::memcpy(indexDest, &index, 2);
                    source += 2;
                    indexDest += 2;
                }
                first += s.vertices;
            }
            return true;
        }
    };
    Job jobs[16]{};

  private:
    HANDLE wake = nullptr, thread = nullptr;
    std::atomic<bool> stop{false};
    bool attempted = false;
    UINT allocated = 0;
    static DWORD WINAPI runThread(void *p) {
        auto &self = *static_cast<PackQueue *>(p);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        while (WaitForSingleObject(self.wake, INFINITE) == WAIT_OBJECT_0) {
            for (auto &job : self.jobs) {
                if (self.stop.load(std::memory_order_acquire))
                    return 0;
                if (job.state.load(std::memory_order_acquire) != queued)
                    continue;
                job.valid = job.run();
                job.state.store(ready, std::memory_order_release);
            }
        }
        return 0;
    }

  public:
    ~PackQueue() {
        if (thread) {
            stop.store(true, std::memory_order_release);
            SetEvent(wake);
            WaitForSingleObject(thread, INFINITE);
            CloseHandle(thread);
        }
        if (wake)
            CloseHandle(wake);
    }
    Job *acquire(UINT vertices, UINT indices) {
        if (!attempted) {
            attempted = true;
            wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (wake)
                thread = CreateThread(nullptr, 0, runThread, this, 0, nullptr);
        }
        if (!thread)
            return nullptr;
        const UINT bytes = vertices * 92 + indices * 4;
        Job *pick = nullptr;
        for (auto &j : jobs)
            if (j.state.load(std::memory_order_acquire) == freeSlot) {
                if (j.capacity >= bytes) {
                    pick = &j;
                    break;
                }
                if (!pick || j.capacity > pick->capacity)
                    pick = &j;
            }
        if (!pick)
            return nullptr;
        if (pick->capacity < bytes) {
            if (allocated - pick->capacity + bytes > 4 * 1024 * 1024)
                return nullptr;
            auto next = std::unique_ptr<BYTE[]>(new (std::nothrow) BYTE[bytes]);
            if (!next)
                return nullptr;
            allocated = allocated - pick->capacity + bytes;
            pick->capacity = bytes;
            pick->data = std::move(next);
        }
        pick->vertices = vertices;
        pick->indices = indices;
        return pick;
    }
    void submit(Job &j) {
        j.state.store(queued, std::memory_order_release);
        SetEvent(wake);
    }
};
}
