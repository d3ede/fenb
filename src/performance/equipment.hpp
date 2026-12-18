#pragma once
#include "submission_stats.hpp"
#include "performance.hpp"
#include "pack_queue.hpp"
#include "outfit_history.hpp"
#include "upload_cache.hpp"
#include <array>
#include <cstring>

namespace performance {
// A managed WRITEONLY index buffer is mirrored at upload, never read back.
// A partial write or failed Unlock revokes the generation.
struct IndexMirror {
    static inline std::atomic<unsigned> allocated{0};
    static constexpr unsigned budget = 12 * 1024 * 1024;
    std::unique_ptr<WORD[]> data;
    UINT bytes = 0;
    void *target = nullptr;
    unsigned long long id = 0;
    bool firstUpload = true;
    ~IndexMirror() {
        if (bytes)
            allocated.fetch_sub(bytes, std::memory_order_relaxed);
    }
    void begin(IDirect3DIndexBuffer9 *ib, UINT offset, UINT length, void **out, DWORD flags) {
        id = 0;
        if (flags || offset || !out || !*out || target)
            return;
        if (!bytes) {
            D3DINDEXBUFFER_DESC desc{};
            if (FAILED(ib->GetDesc(&desc)) || desc.Format != D3DFMT_INDEX16 || desc.Pool != D3DPOOL_MANAGED ||
                desc.Usage != D3DUSAGE_WRITEONLY || !desc.Size || desc.Size % 2 || desc.Size > 256 * 1024)
                return;
            if (allocated.fetch_add(desc.Size, std::memory_order_relaxed) <= budget - desc.Size)
                data.reset(new (std::nothrow) WORD[desc.Size / 2]);
            if (!data) {
                allocated.fetch_sub(desc.Size, std::memory_order_relaxed);
                return;
            }
            bytes = desc.Size;
        }
        if (length && length != bytes)
            return;
        target = *out;
        *out = data.get();
    }
    void copy() {
        if (target)
            std::memcpy(target, data.get(), bytes);
    }
    void finish(HRESULT hr) {
        if (target && SUCCEEDED(hr)) {
            id = firstUpload ? uploads.identify(data.get(), bytes, false) : uploadId();
            firstUpload = false;
        }
        target = nullptr;
    }
};

class Equipment {
    using Dev = IDirect3DDevice9;
    using VS = IDirect3DVertexShader9;
    using PS = IDirect3DPixelShader9;
    using Decl = IDirect3DVertexDeclaration9;
    using Texture = IDirect3DBaseTexture9;
    using VB = IDirect3DVertexBuffer9;
    using IB = IDirect3DIndexBuffer9;
    using Vec = std::array<float, 4>;
    struct Pair {
        VS *input = nullptr;
        Decl *layout = nullptr;
        VS *output = nullptr;
        Decl *extended = nullptr;
        UINT first = 0;
        bool fogOutput = false, specOutput = false;
        bool build(Dev *);
        void release() {
            Drop(input);
            Drop(layout);
            Drop(output);
            Drop(extended);
        }
    } pairs[4]{};
    struct Pixel {
        PS *input = nullptr;
        bool valid = false;
        bool inspect() const;
    } pixels[4]{};
    static constexpr unsigned materialModes = 14;
    Vec factor{}, savedConstant{};
    bool applyFactor = false;
    PS *shaders[materialModes * 4]{};
    unsigned cursor = 0, pixelCursor = 0;
    struct Key {
        unsigned long long vertex, index;
        unsigned start, count, base;
        bool operator==(const Key &) const = default;
    };
    Key singleton{};
    OutfitHistory<Key> history;
    bool firstPacket=false;
    struct Repetition {
        Key key{};
        unsigned last = 0;
    } runs[256]{};
    unsigned presentStamp = ~0u;
    static unsigned bin(const Key &k) {
        return ((unsigned(k.vertex) ^ unsigned(k.index * 31u) ^ k.start) * 2654435761u) >> 24;
    }
    struct Raster {
        DWORD ref, test, cull;
        bool operator==(const Raster &) const = default;
    };
    struct Part {
        Key key;
        MeshRange mesh;
        const WORD *triangles;
        VB *vb;
        IB *ib;
        Texture *texture;
        UINT offset, base;
        Raster raster;
        DWORD alphaOp;
    };
    static constexpr unsigned slots = PackQueue::lanes, buckets = 256, ways = 8;
    static constexpr unsigned budget = 32 * 1024 * 1024;
    struct Packet {
        Key key[slots];
        unsigned count = 0, last = 0, bytes = 0, vertices = 0;
        bool compacted = false, pending = false;
        BYTE remap[PackQueue::maxRows / 3]{};
        VB *vb = nullptr;
        IB *ib = nullptr;
        void release() {
            Drop(vb);
            Drop(ib);
            count = bytes = 0;
            pending = false;
        }
    };
    struct Cache {
        Packet packets[buckets][ways];
        UINT resident = 0, evict = 0;
        PackQueue work;
        ~Cache() {
            for (auto &bucket : packets)
                for (auto &p : bucket)
                    p.release();
        }
    };
    std::unique_ptr<Cache> cache;
    unsigned frame = 0, builds = 0, snapshotBytes = 0;
    unsigned style = 0, lanes = 0, shaderLanes = 0, savedLanes = 1, maxPrims = 0, maxVertices = 0;
    VS *rejectedVS = nullptr;
    Decl *rejectedDecl = nullptr;
    Dev *d = nullptr;
    Pair *program = nullptr;
    PS *original = nullptr, *selected = nullptr;
    Raster applied{};
    bool flexible = false, untextured = false;
    DWORD appliedOp = 0;
    static constexpr D3DRENDERSTATETYPE tracked[] = {D3DRS_ALPHATESTENABLE, D3DRS_ALPHABLENDENABLE,
                                                     D3DRS_CULLMODE};
    struct PendingState {
        DWORD rs[3], alphaOp;
        bool operator==(const PendingState &) const = default;
    } initial{}, current{};
    unsigned count = 0, rows = 0;
    bool alternate = false, unusable = false, split = false;
    Part parts[slots]{};
    Vec packed[96 * slots]{}, compact[96]{};
    BYTE remap[PackQueue::maxRows / 3]{};
    unsigned activeRows = 0;
    bool compactPalette();
    DWORD saved[slots - 1][13]{}, sampler[13]{};
    unsigned altered[slots - 1]{};
    Com<Texture> previous[slots - 1];
    bool prepareLanes(unsigned width);
    bool upload(Packet &out, const PackQueue::Job &job);
    Packet *lookup();
    bool setup();
    bool pipeline(bool merged);
    bool raster(Raster value) {
        if (applied.ref != value.ref && FAILED(d->SetRenderState(D3DRS_ALPHAREF, value.ref)))
            return false;
        if (applied.test != value.test && FAILED(d->SetRenderState(D3DRS_ALPHATESTENABLE, value.test)))
            return false;
        if (applied.cull != value.cull && FAILED(d->SetRenderState(D3DRS_CULLMODE, value.cull)))
            return false;
        applied = value;
        return true;
    }
    bool operation(DWORD op) {
        if (appliedOp != op && FAILED(d->SetTextureStageState(0, D3DTSS_ALPHAOP, op)))
            return false;
        appliedOp = op;
        return true;
    }
    bool replay(unsigned from);
    bool emit();

  public:
    Vec logical[96]{};
    // A caller may clear then rebind its inputs between parts. These
    // transitions can be cancelled only if nothing observes the empty slot.
    bool noVS = false, noDecl = false;
    DWORD reference = 0;
    bool render(D3DRENDERSTATETYPE state, DWORD v) {
        if (state == D3DRS_ALPHAREF && v <= 255) {
            reference = v;
            return true;
        }
        for (unsigned j = 0; j < std::size(tracked); j++) {
            if (state != tracked[j])
                continue;
            if ((j < 2 && v > 1) || (j == 2 && (v < D3DCULL_NONE || v > D3DCULL_CCW)))
                return false;
            current.rs[j] = v;
            return true;
        }
        return false;
    }
    bool stage(UINT i, D3DTEXTURESTAGESTATETYPE state, DWORD value) {
        if (!i && flexible && state == D3DTSS_ALPHAARG1 && value == D3DTA_TEXTURE)
            return true;
        if (i || state != D3DTSS_ALPHAOP ||
            (value != initial.alphaOp && value != D3DTOP_DISABLE &&
             !(flexible && value == D3DTOP_SELECTARG1)))
            return false;
        current.alphaOp = value;
        return true;
    }
    void invalidateMaterial() {
        rejectedVS = nullptr;
    }
    void begin();
    void reset();
    ~Equipment() {
        reset();
    }
    bool available(const MeshRange &mesh, const IndexMirror *ib, UINT start, UINT n) {
        if (unusable)
            return false;
        // A transform change on one mesh can introduce an instanced run.
        // Leave this exact range to the regular instancer, never the next outfit.
        Key k{mesh.id, ib->id, start, n, 0};
        auto &run = runs[bin(k)];
        if (singleton.vertex) {
            if (singleton == k) {
                run = {k, frame};
                return false;
            }
            singleton = {};
        }
        if (frame - run.last <= 1 && run.key == k)
            return false;
        return !history.isolated(k,frame);
    }
    void repeated(const MeshRange &mesh, const IndexMirror *ib, UINT start, UINT n) {
        if (mesh.id && ib && ib->id) {
            Key k{mesh.id, ib->id, start, n, 0};
            runs[bin(k)] = {k, frame};
        }
    }
    bool start(Dev *device, VS *v, Decl *layout, PS *p);
    bool accepts(MeshRange mesh, IndexMirror *indices, unsigned start, unsigned n) const {
        return mesh.rows && mesh.bytes && mesh.id && indices && indices->id && start < indices->bytes / 2 &&
               n <= (indices->bytes / 2 - start) / 3;
    }
    bool queue(MeshRange mesh, IndexMirror *indices, unsigned start, unsigned n, VB *v, IB *i,
               Texture *texture, UINT off);
    bool write(UINT start, const float *data, UINT n);
    bool finish(VB *, IB *, Texture *, UINT);
};
}
