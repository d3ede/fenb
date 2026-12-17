#pragma once
#include "../common.hpp"
namespace performance {
// Appended to the shared status page. Existing reader offsets stay intact.
struct EffectStats {
    DWORD magic = 0x31584645; // EFX1
    DWORD barriers = 0, deferred = 0, worldPass = 0, reused = 0, partial = 0, ineligible = 0;
    DWORD rigid = 0, animated = 0, grass = 0, mirror = 0, surface = 0;
};
inline constinit thread_local EffectStats effectStats{};
}
