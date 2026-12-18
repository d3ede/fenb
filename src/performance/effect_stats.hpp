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
struct FanStats {
    DWORD magic = 0x314e4146; // FAN1
    DWORD sfxChecks = 0, system = 0, managed = 0, uploads = 0, mirrored = 0, nativeSaved = 0;
};
inline constinit thread_local FanStats fanStats{};
struct TrailStats {
    DWORD magic = 0x314c5254; // TRL1
    DWORD captured = 0, reused = 0;
};
inline constinit thread_local TrailStats trailStats{};
struct VisibilityStats {
    DWORD magic = 0x31534956; // VIS1
    DWORD tested = 0, bounded = 0, rejected = 0, spriteSaved = 0;
};
inline constinit thread_local VisibilityStats visibilityStats{};
}
