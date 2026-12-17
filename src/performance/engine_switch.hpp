#pragma once
#include <atomic>
namespace performance {
// Wrappers remain in place. Only change behavior at device creation
// and after the current frame's commands and animation jobs are complete.
inline constinit std::atomic<bool> engineActive{true};
inline bool engineEnabled() noexcept {
    return engineActive.load(std::memory_order_relaxed);
}
}
