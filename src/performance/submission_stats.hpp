#pragma once
#include "../common.hpp"
namespace performance {
// Appended to the existing per-process snapshot. No file IO on the draw path.
struct DrawStats {
    DWORD indexed, ordinary, up, indexedSaved, ordinarySaved, upSaved;
    DWORD instanceCalls, instances, instanceSaved, splits, failures;
    DWORD sceneBoundaries, frames, effects, deviceReset, recording, captures;
    DWORD blockApplies, partialRestores, fullRestores, unknownBlocks, stateHits;
    DWORD candidatePairs, rejectedShader, rejectedStream, rejectedCapacity;
    DWORD skippedApplies, skippedCaptures, bufferedSaved, plainInstances, discardSaved, immediate;
    DWORD outfitParts, outfitPackets, outfitDraws, outfitSaved, outfitFallback;
    DWORD outfitReuse, outfitBuilt, outfitShaderSkip, outfitStateSkip, outfitSpan;
    DWORD materialMismatch, alphaMismatch, fogMismatch, extraSampler, objectBarrier, setupCooldown;
};
inline constinit thread_local DrawStats draws{};
inline constinit thread_local DWORD portableMerges = 0;
// Upload generations are never reused when a COM address is recycled.
inline unsigned long long uploadId() {
    static std::atomic<unsigned long long> serial{1};
    return serial.fetch_add(1, std::memory_order_relaxed);
}
struct MeshRange {
    unsigned rows, vertices;
    const BYTE *bytes;
    unsigned long long id;
};
struct IndexMirror;
inline constinit thread_local MeshRange bindingRange{};
}
