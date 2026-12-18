#pragma once
#include "../draw_call.hpp"
#include "../grass_bounds.hpp"

namespace performance {
// Use the exact float rows supplied to ShadowRigidVS. Its clip W is one.
// A point on the edge or unknown vertex coverage always keeps the draw.
// The native camera frustum is irrelevant here: off-screen props cast shadows.
class ShadowBounds {
    IDirect3DVertexBuffer9 *source = nullptr;
    Com<grass_bounds::Bounds> bounds;
  public:
    static bool outside(const grass_bounds::Bounds &b, UINT offset, UINT stride,
                        const SurfaceDraw &draw, const float (&rows)[4][4]) noexcept {
        if (!draw.indexed || !draw.vertices || (stride != 32 && stride != grass_bounds::Stride) ||
            stride != b.stride || offset % stride) return false;
        const int64_t first = int64_t(draw.baseVertex) + draw.minVertex + offset / stride;
        const int64_t end = first + draw.vertices;
        if (first < 0 || end > b.vertices) return false;
        const auto start = size_t(first / grass_bounds::Block);
        const auto finish = size_t((end - 1) / grass_bounds::Block);
        if (finish >= b.boxes.size() || finish - start >= 32) return false;
        auto box = b.boxes[start];
        if (!box.valid) return false;
        for (auto block = start + 1; block <= finish; ++block) {
            const auto &next = b.boxes[block];
            if (!next.valid) return false;
            for (int j = 0; j < 3; ++j) {
                box.lo[j] = std::min(box.lo[j], next.lo[j]);
                box.hi[j] = std::max(box.hi[j], next.hi[j]);
            }
        }
        // Only one common separating plane can reject a complete draw.
        // Leave an extra guard band for rounding after large translations.
        for (int axis = 0; axis < 2; ++axis) {
            const auto &r = rows[axis];
            float low = r[3], high = r[3], magnitude = std::abs(r[3]);
            for (int j = 0; j < 3; ++j) {
                const float a = r[j] * box.lo[j], b = r[j] * box.hi[j];
                low += std::min(a,b);
                high += std::max(a,b);
                magnitude += std::max(std::abs(a),std::abs(b));
            }
            const float edge = 1.01f + magnitude * .00001f;
            if (std::isfinite(edge) && (low > edge || high < -edge)) return true;
        }
        return false;
    }
    template<class Command> bool reject(const Command &cmd) {
        if (!cmd.draw.indexed || !cmd.vertices.p) return false;
        // The replay queue owns the buffer until this entire pass is over.
        if (source != cmd.vertices.p) {
            source = cmd.vertices.p;
            bounds.out();
            bounds.p = grass_bounds::get(source);
        }
        return bounds.p && outside(*bounds.p, cmd.offset, cmd.stride, cmd.draw, cmd.placement);
    }
};
}
