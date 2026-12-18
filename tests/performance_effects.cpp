// No device/window required. Validate the decision to reuse a completed
// shadow pass independently of D3D9 image comparisons.
#include "../src/performance/shadow_reuse.hpp"
#include "../src/performance/effect_buffers.hpp"
#include <cassert>
#include <cstdio>

namespace {
struct Revision {
    uint64_t stamp;
    DWORD lod = 0;
    DWORD GetLOD() const {
        return lod;
    }
};
struct Ref {
    Revision *p = nullptr;
    Revision *operator->() const {
        return p;
    }
};
struct Mesh {
    Ref vertices, indices, art;
    D3DMATRIX world{};
    UINT offset = 0, stride = 32;
    float cut = .2f;
    SurfaceDraw draw{D3DPT_TRIANGLELIST, 0, 2, 0, 4, 0, true};
    bool terrain = false, pose = false;
};
struct Map {
    struct {
        Ref texture, surface;
    } target;
    Ref depth;
    std::vector<Mesh *> commands;
    double worldRows[3][4]{};
    UINT size = 1536;
    bool ready = false;
};
}
int main() {
    using History = performance::StaticShadows;
    using M = History::Match;
    Revision vertex{1}, index{2}, art{3}, target{4};
    Mesh a{{&vertex}, {&index}, {&art}}, b = a;
    b.offset = 128;
    Map map{{{&target}, {&target}}, {&target}, {&a, &b}};
    History record;
    auto check = [&](bool complete = true) {
        return record.check(map, complete, [](Revision *rev, bool create) {
            assert(!create);
            return rev ? rev->stamp : uint64_t(0);
        });
    };
    assert(check() == M::Bypass);
    record.enabled = true;
    auto rebuild = [&] {
        assert(check() == M::Rebuild);
        // An unsuccessful submission cannot authorize a hit.
        assert(check() == M::Rebuild);
        record.rendered();
        assert(check() == M::Reuse);
    };
    rebuild();
    ++vertex.stamp;
    rebuild();
    ++index.stamp;
    rebuild();
    ++art.stamp;
    rebuild();
    ++art.lod;
    rebuild();
    a.world._41 = .00001f;
    rebuild();
    map.worldRows[1][2] = .000000001;
    rebuild();
    a.cut = .4f;
    rebuild();
    map.size = 2048;
    rebuild();
    ++b.draw.first;
    rebuild();
    ++b.draw.baseVertex;
    rebuild();
    std::swap(map.commands[0], map.commands[1]);
    rebuild();
    map.commands.pop_back();
    rebuild();
    assert(check(false) == M::Bypass);
    rebuild();
    map.ready = true;
    assert(check() == M::Bypass);
    map.ready = false;
    rebuild();
    b.pose = true;
    assert(check() == M::Bypass);
    b.pose = false;
    rebuild();
    index.stamp = 0;
    assert(check() == M::Bypass);
    b.draw.indexed = false;
    b.indices.p = nullptr;
    rebuild();
    b.art.p = nullptr;
    assert(check() == M::Bypass);
    b.terrain = true;
    rebuild();
    map.commands.resize(8193, &b);
    assert(check() == M::Bypass);
    record.reset();
    assert(!record.enabled);
    struct Binding {
        struct {
            IDirect3DVertexBuffer9 *p;
        } vertices;
        struct {
            IDirect3DIndexBuffer9 *p;
        } indices;
    };
    auto *vb = reinterpret_cast<IDirect3DVertexBuffer9 *>(&vertex);
    auto *ib = reinterpret_cast<IDirect3DIndexBuffer9 *>(&index);
    Binding bound{{vb}, {ib}};
    std::vector<Binding *> queue{&bound};
    performance::EffectBufferWrite write{vb, nullptr};
    assert(write.touches(queue));
    write = {nullptr, ib};
    assert(write.touches(queue));
    write = {reinterpret_cast<IDirect3DVertexBuffer9 *>(&art), nullptr};
    assert(!write.touches(queue));
    queue.push_back(nullptr);
    assert(write.touches(queue));
    puts("PASS effects: shadow order, movement, revision, LOD, partial passes, failure, bounds and aliases");
}
