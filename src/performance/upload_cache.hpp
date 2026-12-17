#pragma once
#include "submission_stats.hpp"
#include "engine_switch.hpp"
#include <cstring>

namespace performance {
// Share the *identity* of complete immutable uploads across resource reloads,
// never their COM lifetime or mutable device state. Different data always gets
// a fresh serial, even if a driver recycles an address or a lookup collides.
class UploadCache {
    struct Entry {
        std::unique_ptr<BYTE[]> data;
        unsigned bytes = 0;
        bool vertex = false;
        unsigned long long id = 0, stamp = 0;
    };
    static constexpr unsigned budget = 4 * 1024 * 1024;
    Entry entries[128][4]{};
    unsigned bytes = 0;
    ULONGLONG serial = 0, nextCheck = 0;
    bool available = false;
    SRWLOCK lock = SRWLOCK_INIT;
    struct Release {
        SRWLOCK *p;
        ~Release() {
            ReleaseSRWLockExclusive(p);
        }
    };

  public:
    std::atomic<unsigned> hits{}, misses{};
    unsigned long long identify(const void *ptr, unsigned size, bool vertex) noexcept {
        if (!engineEnabled() || !ptr || size < 6 || size > 256 * 1024 || !TryAcquireSRWLockExclusive(&lock))
            return uploadId();
        Release release{&lock};
        const auto now = GetTickCount64();
        if (now >= nextCheck) {
            MEMORYSTATUSEX m{};
            m.dwLength = sizeof m;
            nextCheck = now + 2000;
            available = GlobalMemoryStatusEx(&m) && m.ullAvailVirtual > 128ull * 1024 * 1024 &&
                        m.ullAvailPhys > 512ull * 1024 * 1024;
            if (!available) {
                for (auto &set : entries)
                    for (auto &e : set)
                        e = {};
                bytes = 0;
            }
        }
        if (!available)
            return uploadId();
        auto data = static_cast<const BYTE *>(ptr);
        unsigned hash = size + unsigned(vertex);
        for (unsigned offset : {0u, size / 2 - 2, size - 4}) {
            DWORD v;
            std::memcpy(&v, data + offset, 4);
            hash = (hash ^ v) * 2654435761u;
        }
        auto &set = entries[hash >> 25];
        Entry *dst = set;
        for (auto &e : set) {
            if (e.bytes == size && e.vertex == vertex && !std::memcmp(data, e.data.get(), size)) {
                e.stamp = ++serial;
                ++hits;
                return e.id;
            }
            if (e.stamp < dst->stamp)
                dst = &e;
        }
        ++misses;
        while (bytes - dst->bytes + size > budget) {
            Entry *oldest = nullptr;
            for (auto &bucket : entries)
                for (auto &e : bucket)
                    if (e.bytes && &e != dst && (!oldest || e.stamp < oldest->stamp))
                        oldest = &e;
            if (!oldest)
                return uploadId();
            bytes -= oldest->bytes;
            *oldest = {};
        }
        bytes -= dst->bytes;
        *dst = {};
        dst->data.reset(new (std::nothrow) BYTE[size]);
        if (!dst->data)
            return uploadId();
        std::memcpy(dst->data.get(), data, size);
        bytes += size;
        dst->bytes = size;
        dst->vertex = vertex;
        dst->stamp = ++serial;
        return dst->id = uploadId();
    }
};
inline UploadCache uploads;
}
