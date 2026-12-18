#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <cstddef>

inline size_t resourceBucket(const void *key) noexcept {
    auto x = reinterpret_cast<uintptr_t>(key) >> 3;
    return uint32_t((x ^ (x >> 12)) * 2654435761u) >> 20;
}

// The registry owns lifetime changes. One wrapper's retirement need only
// invalidate its own bucket. Aliases in a bucket merely cause extra misses.
class ResourceEpochs {
    std::array<std::atomic<uint64_t>,4096> epochs{};
  public:
    void changed(const void *key) noexcept {
        epochs[resourceBucket(key)].fetch_add(1,std::memory_order_release);
    }
    uint64_t read(const void *key) const noexcept {
        return epochs[resourceBucket(key)].load(std::memory_order_acquire);
    }
};

// A bounded, non-owning per-thread cache. The registry changes its generation
// whenever an address is registered or retired, including address reuse.
template<class Value,size_t slots=256> class ResourceLookupCache {
    static_assert(slots && slots<=4096 && !(slots&(slots-1)));
    struct Entry { const void *key=nullptr;Value value{};uint64_t generation=0; };
    std::array<Entry,slots> entries_{};
    static size_t index(const void *key) {
        return resourceBucket(key)&(slots-1);
    }
  public:
    bool find(const void *key,uint64_t generation,Value &value) const {
        const auto &entry=entries_[index(key)];
        if(entry.key!=key || entry.generation!=generation)return false;
        value=entry.value;return true;
    }
    void remember(const void *key,uint64_t generation,Value value) {
        entries_[index(key)]={key,value,generation};
    }
};
