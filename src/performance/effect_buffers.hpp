#pragma once
#include "../common.hpp"
#include "effect_stats.hpp"

namespace performance {
// Each queued draw retains the real D3D9 resources (never a proxy). The
// non-MT proxy passes that same interface to Lock. Unknown writes, texture
// aliases and operations with implicit destinations remain full barriers.
struct EffectBufferWrite {
    IDirect3DVertexBuffer9 *vertex = nullptr;
    IDirect3DIndexBuffer9 *index = nullptr;

    template <class Range> bool touches(const Range &queue) const {
        for (const auto &entry : queue) {
            if (!entry || (vertex && entry->vertices.p == vertex) || (index && entry->indices.p == index))
                return true;
        }
        return false;
    }
};
}
