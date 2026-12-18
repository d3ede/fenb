#pragma once
#include "../draw_call.hpp"
#include "../grass_bounds.hpp"

namespace performance {
// Enclose every vertex accessible to this indexed call, including any extra
// vertices in the first and last upload blocks. Unknown data keeps the draw.
inline bool meshBounds(const grass_bounds::Bounds &b, UINT offset, UINT stride,
                       const SurfaceDraw &draw, grass_bounds::Box &box) noexcept {
    if (!draw.indexed || !draw.vertices || (stride != 32 && stride != grass_bounds::Stride) ||
        stride != b.stride || offset % stride) return false;
    const int64_t first = int64_t(draw.baseVertex) + draw.minVertex + offset / stride;
    const int64_t end = first + draw.vertices;
    if (first < 0 || end > b.vertices) return false;
    const auto start = size_t(first / grass_bounds::Block);
    const auto finish = size_t((end - 1) / grass_bounds::Block);
    if (finish >= b.boxes.size() || finish - start >= 32) return false;
    box = b.boxes[start];
    if (!box.valid) return false;
    for (auto block = start + 1; block <= finish; ++block) {
        const auto &next = b.boxes[block];
        if (!next.valid) return false;
        for (int j = 0; j < 3; ++j) {
            box.lo[j] = std::min(box.lo[j], next.lo[j]);
            box.hi[j] = std::max(box.hi[j], next.hi[j]);
        }
    }
    return true;
}
}
