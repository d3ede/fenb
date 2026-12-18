#pragma once
#include "instance_shader.hpp"
#include "equipment.hpp"
#include "particle_batch.hpp"

namespace performance {
// Only adjacent commands may be folded. Every operation observing or changing
// their inputs is an ordering boundary, including non-device COM calls.
class Submission {
    using Dev = IDirect3DDevice9;
    using VB = IDirect3DVertexBuffer9;
    enum class Kind { empty, indexed, linear, upload, buffered, outfit, palette, fans };
    Equipment equipment;
    ParticleBatch particles;
    IndexMirror *indicesData = nullptr;
    struct Draw {
        INT base;
        UINT lo, count, start, primitives;
        bool operator==(const Draw &) const = default;
    };
    static constexpr unsigned maxGroup = 64, maxCalls = 64, maxRows = 96;
    static constexpr unsigned uploadBytes = 32768, streamBytes = 64 * 1024;
    struct Range {
        unsigned start, size;
    };
    using Vec = std::array<float, 4>;
    using Registers = std::array<Vec, maxRows>;
    struct Run {
        Registers current;
        Vec backup[256], packed[256];
        unsigned width = 0, rows = 0;
        InstanceShader *variant = nullptr;
    };
    struct Pending {
        Range parts[12];
        unsigned count = 0, triplets = 0;
        Registers data;
        // A palette is a contiguous prefix of three-register writes. Copy
        // synchronously: the engine commonly reuses one scratch matrix.
        bool record(UINT first, const float *src, UINT n, bool allowPalette) {
            if (!src || !n || first >= maxRows || n > maxRows - first)
                return false;
            const bool extend = allowPalette && n == 3 && count == 1 && triplets > 0 &&
                                first == triplets * 3 && first + 3 <= 84;
            if (!extend && count == std::size(parts))
                return false;
            std::memcpy(&data[first], src, n * sizeof(Vec));
            if (extend) {
                ++triplets;
                parts[0].size += 3;
            } else {
                if (!count)
                    triplets = unsigned(allowPalette && !first && n == 3);
                parts[count++] = {first, n};
            }
            return true;
        }
        void apply(Registers &out) const {
            for (unsigned i = 0; i < count; i++) {
                auto [start, n] = parts[i];
                std::memcpy(&out[start], &data[start], n * sizeof(Vec));
            }
        }
        HRESULT submit(Dev *d, bool &rejected) {
            HRESULT result = D3D_OK;
            for (unsigned i = 0; i < count; i++) {
                auto [start, n] = parts[i];
                const bool combined = i == 0 && triplets > 1;
                HRESULT hr = combined && rejected ? D3DERR_INVALIDCALL
                                                  : d->SetVertexShaderConstantF(start, data[start].data(), n);
                if (combined && hr == D3DERR_INVALIDCALL) {
                    // Some device layers accept only the original triplets.
                    rejected = true;
                    hr = D3D_OK;
                    for (unsigned j = 0; j < n; j += 3) {
                        auto part = d->SetVertexShaderConstantF(j, data[j].data(), 3);
                        if (FAILED(part))
                            hr = part;
                    }
                } else if (combined && SUCCEEDED(hr))
                    portableMerges += triplets - 1;
                if (FAILED(hr))
                    result = hr;
            }
            count = triplets = 0;
            return result;
        }
    };
    static inline constinit thread_local Submission *outstanding = nullptr, *scene = nullptr;
    static constexpr DWORD screen = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;
    VB *recent = nullptr;
    unsigned mirrorBytes = 0;
    const BYTE *mirror = nullptr;
    bool discarded = false;
    static HRESULT update(VB *p, const void *from, UINT length) {
        void *to = nullptr;
        auto hr = p->Lock(0, 0, &to, D3DLOCK_DISCARD);
        if (FAILED(hr))
            return hr;
        std::memcpy(to, from, length);
        return p->Unlock();
    }
    bool screenStream(VB *ptr) {
        return canDraw() && (known & 37) == 37 && fvf == screen && !vs && stride == 28 && vb == ptr &&
               !offset;
    }
    static inline constinit thread_local unsigned writes = 0, dirty = 0;
    unsigned seen = 0;
    Dev *d;
    DWORD owner = GetCurrentThreadId();
    bool enabled = false, checked = false, hardware = false, broken = false, paletteRejected = false;
    bool portablePalette() const {
        return !paletteRejected && enabled && hardware && !broken && scene == this && seen == dirty &&
               (known & 41) == 41 && vs && decl && vb && stride == 44 && mesh.id && mesh.rows &&
               writeStamp == writes && owner == GetCurrentThreadId();
    }
    Kind kind = Kind::empty;
    Draw cmd{};
    unsigned indexedBudget = 64;
    IDirect3DIndexBuffer9 *previousIndex = nullptr;
    VB *previousStream = nullptr;
    UINT previousOffset = 0;
    unsigned size = 0, used = 0, items = 0, cap = 0, writeStamp = 0;
    Draw pieces[maxCalls]{};
    unsigned stride = 0, offset = 0;
    VB *vb = nullptr;
    IDirect3DIndexBuffer9 *ib = nullptr;
    IDirect3DVertexShader9 *vs = nullptr;
    IDirect3DVertexDeclaration9 *decl = nullptr;
    IDirect3DPixelShader9 *ps = nullptr;
    IDirect3DBaseTexture9 *textures[8]{};
    unsigned known = 0;
    DWORD fvf = 0;
    MeshRange mesh{};
    InstanceShader variants[8]{};
    unsigned nextVariant = 0, streamPos = 0;
    // Byte offsets + 1. The lane values depend only on the register layout.
    unsigned offsets[maxRows + 1][maxRows / 3 + 1]{};
    bool offsetStream(UINT width, UINT rows, UINT &laneOffset);
    VB *lanes = nullptr;
    Run run;
    // Sparse register changes remain replayable until a run is closed.
    Pending delta[maxGroup + 1];
    struct Trial {
        static constexpr unsigned samples = 12;
        LONGLONG direct[samples]{}, instanced[samples]{};
        unsigned taken = 0;
        bool faster = false;
        bool measure() const {
            return taken < 2 * samples;
        }
        bool choose() const {
            return measure() ? bool(taken % 2) : faster;
        }
        void accept(LONGLONG ticks, unsigned items) {
            (choose() ? instanced : direct)[taken / 2] = ticks * 256 / items;
            if (++taken == 2 * samples) {
                std::sort(direct, direct + samples);
                std::sort(instanced, instanced + samples);
                faster = instanced[samples / 2] * 100 < direct[samples / 2] * 75;
            }
        }
    };
    Trial trials[8][3][3]{};
    InstanceShader *program();
    HRESULT executeRun();
    HRESULT originalRun();
    bool validStreams = true;
    static inline constinit thread_local unsigned streamEpoch = 0;
    unsigned frequencyStamp = 0;
    D3DPRIMITIVETYPE sourceType = D3DPT_FORCE_DWORD;
    unsigned upStride = 0;
    Range slices[maxCalls]{};
    alignas(16) BYTE bytes[uploadBytes], triangles[uploadBytes * 3];

    void start(Kind k) {
        if (outstanding && outstanding != this)
            outstanding->flush();
        if (seen != dirty) {
            forget();
            seen = dirty;
        }
        outstanding = this;
        kind = k;
        size = 1;
        delta[1].count = 0;
    }
    void release() {
        equipment.reset();
        Drop(lanes);
        streamPos = 0;
        std::memset(offsets, 0, sizeof(offsets));
        for (auto &row : trials)
            for (auto &shape : row)
                for (auto &t : shape)
                    t = {};
        for (auto &variant : variants)
            variant.clear();
    }
    bool prepare();
    bool append();
    HRESULT instances();
    HRESULT uploadBatch();
    HRESULT draw(const Draw &c) {
        return d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, c.base, c.lo, c.count, c.start, c.primitives);
    }
    bool canDraw() {
        return enabled && !broken && owner == GetCurrentThreadId() && normalStreams();
    }
    template <class T, class F> HRESULT bind(unsigned bit, T *&slot, T *value, F write) {
        if (!enabled || owner != GetCurrentThreadId())
            return write();
        if (seen != dirty && !pending())
            forget();
        // Rebinding the same shader or declaration is a no-op on an
        // unchanged exclusive device. Never apply this to stream offsets.
        if ((bit & 11u) && seen == dirty && (known & bit) && slot == value)
            return D3D_OK;
        if (pending()) {
            if ((known & bit) && slot == value)
                return D3D_OK;
            flush();
        }
        auto hr = write();
        if (hr == D3D_OK) {
            slot = value;
            known |= bit;
        } else {
            flush();
            known &= ~bit;
        }
        return hr;
    }

  public:
    explicit Submission(Dev *device) : d(device) {}
    ~Submission() {
        end();
        release();
    }
    Submission(const Submission &) = delete;
    static void barrier() {
        if (outstanding)
            outstanding->flush();
    }
    static void changed() {
        barrier();
        if (scene)
            scene->recent = nullptr;
        ++dirty;
    }
    static void opaque() {
        changed();
        ++streamEpoch;
    }
    bool normalStreams() {
        if (frequencyStamp != streamEpoch) {
            UINT f = 0;
            frequencyStamp = streamEpoch;
            validStreams = SUCCEEDED(d->GetStreamSourceFreq(0, &f)) && f == 1;
        }
        return validStreams;
    }
    // Only DISCARD writes to a bound, pretransformed, single-stream
    // vertex list. The first upload goes to the driver. Later complete
    // replacements in that same run need only one final physical write.
    // Previously queued bytes no longer depend on this buffer's contents.
    static void bufferWrite() {
        barrier();
        ++writes;
        if (scene)
            scene->recent = nullptr;
    }
    struct Discard {
        // Per-buffer storage. Nested locks of a different resource, a device
        // change or a scene boundary cannot discard this caller's writes.
        std::unique_ptr<BYTE[]> data;
        void *target = nullptr;
        UINT length = 0;
        bool staging = false;
        bool reuse(VB *p, UINT off, UINT n, void **out, DWORD flags) {
            auto q = outstanding;
            if (!q || q->kind != Kind::buffered || q->vb != p || q != scene || !length ||
                q->mirror != data.get() || target || staging || off || (n && n != length) || !out ||
                flags != D3DLOCK_DISCARD || !q->screenStream(p))
                return false;
            q->recent = nullptr;
            q->discarded = false;
            *out = data.get();
            staging = true;
            ++writes;
            ++draws.discardSaved;
            return true;
        }
        HRESULT finish(VB *p) {
            staging = false;
            auto q = outstanding;
            if (q && q == scene && q->kind == Kind::buffered && q->vb == p && q->screenStream(p) &&
                q->mirror == data.get()) {
                q->recent = p;
                q->discarded = true;
                return D3D_OK;
            }
            barrier();
            return update(p, data.get(), length);
        }
        void mapped(VB *p, UINT off, UINT n, void **out, DWORD flags) {
            auto q = scene;
            if (!q || off || flags != D3DLOCK_DISCARD || !out || !*out || target || !q->screenStream(p))
                return;
            if (!length) {
                D3DVERTEXBUFFER_DESC desc{};
                if (FAILED(p->GetDesc(&desc)) || desc.Pool != D3DPOOL_DEFAULT ||
                    desc.Usage != (D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC) || desc.Size > uploadBytes ||
                    !desc.Size || desc.Size % 28)
                    return;
                data.reset(new (std::nothrow) BYTE[desc.Size]);
                if (!data)
                    return;
                length = desc.Size;
            }
            if (n && n != length)
                return;
            target = *out;
            *out = data.get();
        }
        void unmap(VB *p) {
            if (target) {
                std::memcpy(target, data.get(), length);
                target = nullptr;
                if (scene && scene->screenStream(p)) {
                    scene->recent = p;
                    scene->mirror = data.get();
                    scene->mirrorBytes = length;
                }
            }
            if (!outstanding || outstanding->kind != Kind::buffered || outstanding->vb != p)
                barrier();
        }
    };
    static void lostUpload() {
        if (scene)
            scene->recent = nullptr;
        barrier();
    }
    void forget() {
        equipment.invalidateMaterial();
        recent = nullptr;
        known = 0;
        mesh = {};
        seen = dirty;
    }
    bool overlayPending = false;
    void begin(bool permitted);
    void beginScene(bool allowed, bool direct) {
        begin(allowed && direct);
        overlayPending = allowed && !direct;
    }
    void enterOverlay() {
        if (overlayPending) {
            overlayPending = false;
            begin(true);
        }
    }
    void externalFrequency() {
        flush();
        overlayPending = enabled = false;
        forget();
    }
    void end() {
        flush();
        overlayPending = enabled = false;
        forget();
        if (scene == this)
            scene = nullptr;
    }
    void reset() {
        end();
        release();
        checked = false;
        broken = false;
    }
    bool collectingFans() const { return kind==Kind::fans; }
    bool fanStream(VB *p) const { return particles.bound(p); }
    bool nativeBindings() const { return kind==Kind::empty || kind==Kind::indexed; }
    bool pending() const {
        return kind != Kind::empty;
    }
    HRESULT flush();
    HRESULT indexed(D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
    HRESULT linear(D3DPRIMITIVETYPE, UINT, UINT);
    HRESULT nativeFan();
    HRESULT upload(D3DPRIMITIVETYPE, UINT, const void *, UINT, bool buffered = false);
    HRESULT constants(UINT start, const float *data, UINT n);
    HRESULT vertex(IDirect3DVertexShader9 *s) {
        if (kind == Kind::outfit && (!s || s == vs)) {
            equipment.noVS = !s;
            return D3D_OK;
        }
        return bind(1u, vs, s, [&] { return d->SetVertexShader(s); });
    }
    HRESULT pixel(IDirect3DPixelShader9 *s) {
        return bind(2u, ps, s, [&] { return d->SetPixelShader(s); });
    }
    HRESULT format(DWORD f) {
        if (!enabled)
            return d->SetFVF(f);
        if (seen != dirty && !pending())
            forget();
        if (pending()) {
            if ((known & 4) && fvf == f)
                return D3D_OK;
            flush();
        }
        auto hr = d->SetFVF(f);
        known &= ~(4u | 8u);
        if (hr == D3D_OK) {
            known |= 4;
            fvf = f;
        }
        return hr;
    }
    HRESULT declaration(IDirect3DVertexDeclaration9 *p) {
        if (!enabled)
            return d->SetVertexDeclaration(p);
        if (kind == Kind::outfit && (!p || p == decl)) {
            equipment.noDecl = !p;
            return D3D_OK;
        }
        known &= ~4u;
        return bind(8u, decl, p, [&] { return d->SetVertexDeclaration(p); });
    }
    HRESULT render(D3DRENDERSTATETYPE state, DWORD value) {
        if (kind==Kind::fans && state==D3DRS_TEXTUREFACTOR) {
            particles.current.tint=value;
            return D3D_OK;
        }
        if (kind == Kind::outfit && equipment.render(state, value))
            return D3D_OK;
        if (state == D3DRS_SPECULARENABLE)
            equipment.invalidateMaterial();
        barrier();
        return d->SetRenderState(state, value);
    }
    HRESULT stage(UINT i, D3DTEXTURESTAGESTATETYPE state, DWORD value) {
        if (kind == Kind::outfit && equipment.stage(i, state, value))
            return D3D_OK;
        if ((!i && state != D3DTSS_ALPHAOP) || (i == 1 && state == D3DTSS_COLOROP))
            equipment.invalidateMaterial();
        barrier();
        return d->SetTextureStageState(i, state, value);
    }
    HRESULT transform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX *matrix) {
        if (kind==Kind::fans && state==D3DTS_WORLD && matrix) {
            particles.current.world=*matrix;
            return D3D_OK;
        }
        // With a programmable VS and no user clip planes, a fixed-function
        // world matrix cannot influence the queued vertices.
        if (kind != Kind::outfit || state != D3DTS_WORLD)
            barrier();
        return d->SetTransform(state, matrix);
    }
    HRESULT indices(IndexMirror *data, IDirect3DIndexBuffer9 *p) {
        if (kind == Kind::outfit && data && data->id) {
            ib = p;
            indicesData = data;
            return D3D_OK;
        }
        auto hr = bind(16u, ib, p, [&] { return d->SetIndices(p); });
        indicesData = data;
        return hr;
    }
    HRESULT stream(UINT i, VB *p, UINT off, UINT step) {
        if (!enabled || i) {
            flush();
            return d->SetStreamSource(i, p, off, step);
        }
        if (kind == Kind::outfit && step == 44 && bindingRange.id && bindingRange.rows) {
            vb = p;
            offset = off;
            mesh = bindingRange;
            writeStamp = writes;
            return D3D_OK;
        }
        if (pending() && (offset != off || stride != step || kind == Kind::upload))
            flush();
        auto hr = bind(32u, vb, p, [&] { return d->SetStreamSource(i, p, off, step); });
        stride = step;
        offset = off;
        mesh = bindingRange;
        writeStamp = writes;
        return hr;
    }
    HRESULT texture(DWORD i, IDirect3DBaseTexture9 *p) {
        if (kind == Kind::outfit) {
            if (!i) {
                textures[0] = p;
                return D3D_OK;
            }
            flush();
        }
        if (i >= 8) {
            flush();
            return d->SetTexture(i, p);
        }
        return bind(64u << i, textures[i], p, [&] { return d->SetTexture(i, p); });
    }
};
}
