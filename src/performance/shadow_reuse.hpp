#pragma once
#include "../draw_call.hpp"
#include "engine_switch.hpp"
#include <cstring>
#include <new>

namespace performance {
// Reuse the existing rigid-caster color target only at the end of a
// complete pass. Record values and resource revisions, not COM references.
// A changed caster, draw order or light transform forces a full redraw.
class StaticShadows {
    struct Entry {
        uint64_t vb, ib, art;
        D3DMATRIX world;
        UINT offset, stride, lod;
        float cut;
        SurfaceDraw draw;
        bool terrain;
        bool same(const Entry &b) const noexcept {
            return vb == b.vb && ib == b.ib && art == b.art && offset == b.offset && stride == b.stride &&
                   lod == b.lod && terrain == b.terrain && !memcmp(&cut, &b.cut, sizeof(cut)) &&
                   !memcmp(&world, &b.world, sizeof(world)) && draw.type == b.draw.type &&
                   draw.indexed == b.draw.indexed && draw.first == b.draw.first &&
                   draw.primitives == b.draw.primitives && draw.baseVertex == b.draw.baseVertex &&
                   draw.minVertex == b.draw.minVertex && draw.vertices == b.draw.vertices;
        }
    };
    static constexpr size_t limit = 8192;
    std::vector<Entry> inputs;
    double light[3][4]{};
    UINT size = 0;
    bool valid = false;

  public:
    enum class Match { Bypass, Rebuild, Reuse };
    bool enabled = false;
    void start(IDirect3DDevice9 *d) noexcept {
#ifdef FENB_ENGINE_OPTIMIZATIONS
        D3DDEVICE_CREATION_PARAMETERS p{};
        enabled = engineEnabled() && SUCCEEDED(d->GetCreationParameters(&p)) &&
                  (p.BehaviorFlags & (D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED |
                                      D3DCREATE_PUREDEVICE)) == D3DCREATE_HARDWARE_VERTEXPROCESSING;
#else
        (void)d;
#endif
    }
    void reset() noexcept {
        enabled = valid = false;
        std::vector<Entry>().swap(inputs);
    }
    template <class Map, class Stamp> Match check(const Map &map, bool complete, Stamp stamp) {
        const auto count = map.commands.size();
        bool hit = valid;
        valid = false; // Never keep a previous result across partial or failed rendering.
        if (!enabled || !complete || map.ready || !count || count > limit)
            return Match::Bypass;
        hit = hit && size == map.size && inputs.size() == count && map.target.surface.p &&
              map.target.texture.p && map.depth.p && !memcmp(light, map.worldRows, sizeof(light));
        if (inputs.size() != count) {
            try {
                inputs.resize(count);
            } catch (const std::bad_alloc &) {
                return Match::Bypass;
            }
        }
        size = map.size;
        memcpy(light, map.worldRows, sizeof(light));
        for (size_t i = 0; i < count; ++i) {
            const auto &c = *map.commands[i];
            if (c.pose || (!c.terrain && !c.art.p))
                return Match::Bypass;
            // Only already-tagged immutable resources are eligible. Native
            // writes through the proxy remove their existing scenery stamps.
            Entry next{stamp(c.vertices.p, false),
                       stamp(c.indices.p, false),
                       stamp(c.art.p, false),
                       c.world,
                       c.offset,
                       c.stride,
                       c.art.p ? c.art->GetLOD() : 0u,
                       c.cut,
                       c.draw,
                       c.terrain};
            if (!next.vb || (c.draw.indexed && !next.ib) || (c.art.p && !next.art))
                return Match::Bypass;
            if (hit && inputs[i].same(next))
                continue;
            hit = false;
            inputs[i] = next;
        }
        valid = hit;
        return hit ? Match::Reuse : Match::Rebuild;
    }
    void rendered() noexcept {
        valid = true;
    }
};
}
