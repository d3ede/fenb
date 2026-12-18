#include "submission.hpp"
#include <limits>

namespace performance {
void Submission::begin(bool permitted) {
    barrier();
    forget();
    if (!permitted || owner != GetCurrentThreadId()) {
        enabled = false;
        return;
    }
    if (!checked) {
        D3DCAPS9 caps{};
        checked = true;
        cap = 0;
        hardware = false;
        if (SUCCEEDED(d->GetDeviceCaps(&caps))) {
            cap = std::min<UINT>(caps.MaxPrimitiveCount, 0xffff);
            hardware = caps.VertexShaderVersion >= D3DVS_VERSION(3, 0) && caps.MaxVertexShaderConst >= 256 &&
                       caps.MaxStreams >= 2 && (caps.DevCaps2 & D3DDEVCAPS2_STREAMOFFSET);
        }
    }
    UINT frequency = 0;
    enabled = cap > 0 && SUCCEEDED(d->GetStreamSourceFreq(0, &frequency)) && frequency == 1;
    frequencyStamp = streamEpoch;
    validStreams = enabled;
    if (enabled) {
        scene = this;
        indexedBudget = 64;
        equipment.begin();
    }
}

HRESULT Submission::constants(UINT start, const float *data, UINT n) {
    if (kind == Kind::palette) {
        auto &pending = delta[1];
        if (n == 3 && data && start && start == pending.triplets * 3 && start <= 81 && portablePalette() &&
            pending.record(start, data, n, true))
            return D3D_OK;
        flush();
    }
    if (kind == Kind::outfit && equipment.write(start, data, n))
        return D3D_OK;
    // Leave the first draw's real registers in place until the next command
    // proves that this is a run. One-off draws never need a state readback.
    if (kind == Kind::indexed && hardware && items == 1 && (known & 57) == 57 && vs &&
        delta[size].record(start, data, n, n == 3 && portablePalette()))
        return D3D_OK;
    flush();
    // Independently of machine code, accept only verified skinned meshes.
    // Never queue an arbitrary register range, state-block or off-thread call.
    if (!start && data && n == 3 && portablePalette()) {
        this->start(Kind::palette);
        delta[1].record(0, data, 3, true);
        return D3D_OK;
    }
    return d->SetVertexShaderConstantF(start, data, n);
}

InstanceShader *Submission::program() {
    InstanceShader *entry = nullptr;
    for (auto &variant : variants)
        if (variant.source == vs && variant.layout == decl) {
            entry = &variant;
            break;
        }
    if (!entry) {
        entry = &variants[nextVariant++ % std::size(variants)];
        for (auto &row : trials[entry - variants])
            for (auto &trial : row)
                trial = {};
        entry->clear();
        entry->source = vs;
        vs->AddRef();
        entry->layout = decl;
        decl->AddRef();
        entry->build(d);
    }
    return entry;
}

bool Submission::prepare() {
    auto entry = run.variant;
    unsigned rows = 0;
    if (entry->bones) {
        if (writeStamp != writes || stride != 44 || !mesh.rows || cmd.base != 0 || cmd.lo >= mesh.vertices ||
            cmd.count > mesh.vertices - cmd.lo || mesh.rows > entry->first) {
            ++draws.rejectedStream;
            return false;
        }
        rows = mesh.rows;
    }
    const auto width = rows + entry->limit - entry->first;
    if (!width || width > maxRows || rows % 3) {
        ++draws.rejectedCapacity;
        return false;
    }
    unsigned f0 = 0, f1 = 0, off = 0, step = 0;
    Com<VB> stream, other;
    Com<IDirect3DVertexShader9> shader;
    Com<IDirect3DVertexDeclaration9> declaration;
    Com<IDirect3DIndexBuffer9> index;
    if (FAILED(d->GetStreamSourceFreq(0, &f0)) || f0 != 1 || FAILED(d->GetStreamSourceFreq(1, &f1)) ||
        f1 != 1 || FAILED(d->GetStreamSource(1, other.out(), &off, &step)) || other.p || off || step ||
        FAILED(d->GetStreamSource(0, stream.out(), &off, &step)) || stream.p != vb || offset != off ||
        step != stride || FAILED(d->GetVertexShader(shader.out())) || shader.p != vs ||
        FAILED(d->GetVertexDeclaration(declaration.out())) || declaration.p != decl ||
        FAILED(d->GetIndices(index.out())) || index.p != ib ||
        FAILED(d->GetVertexShaderConstantF(0, run.backup[0].data(), 256))) {
        ++draws.rejectedStream;
        return false;
    }
    run.variant = entry;
    run.width = width;
    run.rows = rows;
    std::memcpy(run.current.data(), run.backup, sizeof(Registers));
    return true;
}

bool Submission::append() {
    if (!hardware || size == maxGroup || (known & 57) != 57 || !vs || !vb || !decl || !ib || !stride)
        return false;
    if (size == 1 && stride == 44 && writeStamp == writes)
        equipment.repeated(mesh, indicesData, cmd.start, cmd.primitives);
    delta[++size].count = 0;
    return true;
}

HRESULT Submission::originalRun() {
    draws.plainInstances += size;
    for (unsigned i = 0; i < size; i++) {
        if (i) {
            const auto update = delta[i].submit(d, paletteRejected);
            if (FAILED(update))
                return update;
        }
        const auto hr = draw(cmd);
        if (FAILED(hr))
            return hr;
    }
    return D3D_OK;
}

HRESULT Submission::executeRun() {
    ++draws.candidatePairs;
    if (size < 8)
        return originalRun();
    auto entry = program();
    if (!entry->program) {
        ++draws.rejectedShader;
        return originalRun();
    }
    // Short pose runs lose to the cost of changing stream frequencies,
    // even when a CPU-only timer around the final draw reports a win.
    if (entry->bones && size < 32)
        return originalRun();
    unsigned width = (entry->bones ? mesh.rows : 0) + entry->limit - entry->first;
    if (!width || width > maxRows || (entry->bones && !mesh.rows)) {
        ++draws.rejectedStream;
        return originalRun();
    }
    auto &cost = trials[entry - variants][width > 48   ? 2
                                          : width > 20 ? 1
                                                       : 0][size < 16   ? 0
                                                            : size < 32 ? 1
                                                                        : 2];
    // Compare real submissions for each shader/layout and group size. Each
    // command is drawn exactly once. No timing calls after calibration.
    LARGE_INTEGER a{}, b{};
    if (cost.measure())
        QueryPerformanceCounter(&a);
    HRESULT result;
    if (cost.choose()) {
        run.variant = entry;
        if (!prepare()) {
            // A busy second stream must not turn every draw into a probe.
            cost.taken = 2 * Trial::samples;
            cost.faster = false;
            return originalRun();
        }
        result = instances();
    } else
        result = originalRun();
    if (cost.measure()) {
        QueryPerformanceCounter(&b);
        cost.accept(b.QuadPart - a.QuadPart, size);
    }
    return result;
}

bool Submission::offsetStream(UINT width, UINT rows, UINT &laneOffset) {
    auto &existing = offsets[width][rows / 3];
    if (existing) {
        laneOffset = existing - 1;
        return true;
    }
    if (!lanes && (FAILED(d->CreateVertexBuffer(streamBytes, D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC, 0,
                                                D3DPOOL_DEFAULT, &lanes, nullptr)) ||
                   !lanes))
        return false;
    const UINT capacity = std::min(maxGroup, 256u / width);
    const UINT laneBytes = capacity * 2 * sizeof(float);
    if (streamPos + laneBytes > streamBytes) {
        streamPos = 0;
        std::memset(offsets, 0, sizeof(offsets));
    }
    void *memory = nullptr;
    if (FAILED(lanes->Lock(streamPos, laneBytes, &memory, streamPos ? D3DLOCK_NOOVERWRITE : D3DLOCK_DISCARD)) ||
        !memory)
        return false;
    auto *out = static_cast<float *>(memory);
    for (unsigned i = 0; i < capacity; ++i) {
        out[2 * i] = float(i * width);
        out[2 * i + 1] = float(i * width + rows);
    }
    if (FAILED(lanes->Unlock()))
        return false;
    laneOffset = streamPos;
    existing = laneOffset + 1;
    streamPos += laneBytes;
    return true;
}

HRESULT Submission::instances() {
    auto &shader = *run.variant;
    const unsigned n = size, rows = run.rows, width = run.width;
    const unsigned capacity = std::min(n, 256u / width);
    constexpr UINT step = sizeof(float) * 2;
    unsigned laneOffset = 0, submitted = 0;
    bool ok = offsetStream(width, rows, laneOffset), restored = true;
    if (ok) {
        ok = SUCCEEDED(d->SetVertexShader(shader.program)) &&
             SUCCEEDED(d->SetVertexDeclaration(shader.expanded)) &&
             SUCCEEDED(d->SetStreamSource(1, lanes, laneOffset, step)) &&
             SUCCEEDED(d->SetStreamSourceFreq(1, UINT(D3DSTREAMSOURCE_INSTANCEDATA) | 1));
        unsigned previous = 0;
        while (ok && submitted < n) {
            const auto part = std::min(n - submitted, capacity);
            for (unsigned i = 0; i < part; ++i) {
                auto &data = run.current;
                if (submitted + i)
                    delta[submitted + i].apply(data);
                auto at = run.packed + i * width;
                std::memcpy(at, data.data(), rows * sizeof(Vec));
                std::memcpy(at + rows, data.data() + shader.first, (width - rows) * sizeof(Vec));
            }
            ok = (part == previous ||
                  SUCCEEDED(d->SetStreamSourceFreq(0, UINT(D3DSTREAMSOURCE_INDEXEDDATA) | part))) &&
                 SUCCEEDED(d->SetVertexShaderConstantF(0, run.packed[0].data(), width * part)) &&
                 SUCCEEDED(draw(cmd));
            if (ok) {
                previous = part;
                submitted += part;
                ++draws.instanceCalls;
                draws.instances += part;
                draws.instanceSaved += part - 1;
            }
        }
        restored &= SUCCEEDED(d->SetStreamSourceFreq(0, 1));
        restored &= SUCCEEDED(d->SetStreamSourceFreq(1, 1));
        // D3D9 retains the previous stride on a null bind.
        restored &= SUCCEEDED(d->SetStreamSource(1, lanes, 0, 0));
        restored &= SUCCEEDED(d->SetStreamSource(1, nullptr, 0, 0));
        restored &= SUCCEEDED(d->SetVertexDeclaration(shader.layout));
        restored &= SUCCEEDED(d->SetVertexShader(shader.source));
        if (submitted == n)
            std::memcpy(run.backup, run.current.data(), sizeof(Registers));
        restored &= SUCCEEDED(
            d->SetVertexShaderConstantF(0, run.backup[0].data(), std::max(maxRows, width * capacity)));
    }
    if (!restored) {
        broken = true;
        ++draws.failures;
        return D3DERR_DRIVERINTERNALERROR;
    }
    if (submitted == n)
        return D3D_OK;
    // A partial success must never replay a previously rendered instance.
    ++draws.failures;
    hardware = false;
    HRESULT result = D3D_OK;
    std::memcpy(run.current.data(), run.backup, sizeof(Registers));
    for (unsigned i = 0; i < n; i++) {
        if (i)
            delta[i].apply(run.current);
        if (i < submitted)
            continue;
        result = d->SetVertexShaderConstantF(0, run.current[0].data(), maxRows);
        if (FAILED(result))
            return result;
        result = draw(cmd);
        if (FAILED(result))
            return result;
    }
    return result;
}

HRESULT Submission::indexed(D3DPRIMITIVETYPE type, INT base, UINT lo, UINT count, UINT first, UINT n) {
    ++draws.indexed;
    if (kind == Kind::palette)
        flush();
    if (!canDraw() || type != D3DPT_TRIANGLELIST || !count || !n || n > cap || count > UINT_MAX - lo ||
        first > UINT_MAX - 3 * n) {
        flush();
        return d->DrawIndexedPrimitive(type, base, lo, count, first, n);
    }
    // A coherent stream of independently textured skinned parts. Observe
    // eligibility only from successfully bound D3D9 data and immutable uploads.
    if ((!pending() || kind == Kind::outfit) && hardware && seen == dirty && (known & 121) == 121 && vs &&
        decl && vb && ib && textures[0] && stride == 44 && !base && !lo && count == mesh.vertices &&
        writeStamp == writes && equipment.accepts(mesh, indicesData, first, n)) {
        // A fixed-function material need not explicitly bind a null PS.
        // Never assume a null PS after opaque work or cache invalidation.
        if (!(known & 2)) {
            IDirect3DPixelShader9 *active = nullptr;
            if (SUCCEEDED(d->GetPixelShader(&active))) {
                if (active)
                    active->Release();
                else {
                    ps = nullptr;
                    known |= 2;
                }
            }
        }
        if ((known & 2) && kind == Kind::empty && equipment.available(mesh, indicesData, first, n) &&
            equipment.start(d, vs, decl, ps))
            start(Kind::outfit);
        if (kind == Kind::outfit && equipment.queue(mesh, indicesData, first, n, vb, ib, textures[0], offset))
            return D3D_OK;
    }
    if (kind == Kind::outfit)
        flush();
    // Heterogeneous equipment changes both buffers on every draw. Stop
    // staging such singletons until the same geometry stream recurs.
    if (!pending()) {
        bool same = (known & 48) == 48 && ib && vb && previousIndex == ib && previousStream == vb &&
                    previousOffset == offset;
        previousIndex = ib;
        previousStream = vb;
        previousOffset = offset;
        if (!indexedBudget && !same) {
            ++draws.immediate;
            return d->DrawIndexedPrimitive(type, base, lo, count, first, n);
        }
        if (same)
            indexedBudget = 64;
        if (indexedBudget)
            --indexedBudget;
    }
    const Draw next{base, lo, count, first, n};
    if (kind == Kind::indexed) {
        if (items == 1 && next == cmd && append())
            return D3D_OK;
        if (size == 1 && !delta[size].count && items < maxCalls && base == cmd.base &&
            cmd.start + 3 * cmd.primitives == first && n <= cap - cmd.primitives) {
            auto last = std::max(cmd.lo + cmd.count, lo + count);
            cmd.lo = std::min(cmd.lo, lo);
            cmd.count = last - cmd.lo;
            cmd.primitives += n;
            pieces[items++] = next;
            return D3D_OK;
        }
    }
    if (pending()) {
        ++draws.splits;
        flush();
    }
    start(Kind::indexed);
    cmd = pieces[0] = next;
    items = 1;
    return D3D_OK;
}

HRESULT Submission::nativeFan() {
    if (kind==Kind::fans && particles.append()) {
        ++draws.ordinary;
        return particles.full()?flush():D3D_OK;
    }
    if (auto hr = flush(); FAILED(hr))
        return hr;
    forget();
    if (canDraw() && hardware && cap >= 128 && particles.open(d) && particles.append()) {
        ++draws.ordinary;
        start(Kind::fans);
        return D3D_OK;
    }
    return particle_buffer::drawSystemFan(d);
}

HRESULT Submission::linear(D3DPRIMITIVETYPE type, UINT first, UINT n) {
    ++draws.ordinary;
    if (!canDraw() || type != D3DPT_TRIANGLELIST || !n || n > cap || first > UINT_MAX - n * 3) {
        flush();
        return d->DrawPrimitive(type, first, n);
    }
    if (!first && recent && screenStream(recent) && n <= mirrorBytes / (3 * stride)) {
        recent = nullptr;
        return upload(type, n, mirror, stride, true);
    }
    if (kind == Kind::linear && items < maxCalls && cmd.start + 3 * cmd.primitives == first &&
        n <= cap - cmd.primitives) {
        pieces[items++] = {0, 0, 0, first, n};
        cmd.primitives += n;
        return D3D_OK;
    }
    flush();
    start(Kind::linear);
    cmd = pieces[0] = {0, 0, 0, first, n};
    items = 1;
    return D3D_OK;
}

HRESULT Submission::upload(D3DPRIMITIVETYPE type, UINT n, const void *ptr, UINT step, bool buffered) {
    if (!buffered)
        ++draws.up;
    Kind target = buffered ? Kind::buffered : Kind::upload;
    const bool list = type == D3DPT_TRIANGLELIST;
    if (!canDraw() || (!list && type != D3DPT_TRIANGLESTRIP && type != D3DPT_TRIANGLEFAN) || !ptr || !n ||
        n > cap || !step || step > 128 || (step & 3) || (list ? 3 * n : n + 2) > uploadBytes / step) {
        flush();
        known &= ~32u;
        return d->DrawPrimitiveUP(type, n, ptr, step);
    }
    const UINT bytesNeeded = (list ? n * 3 : n + 2) * step;
    if (kind != target || sourceType != type || step != upStride || bytesNeeded > uploadBytes - used ||
        items == maxCalls || n > cap - cmd.primitives) {
        flush();
        start(target);
        sourceType = type;
        upStride = step;
        used = items = 0;
        cmd.primitives = 0;
    }
    // UP pointers are only valid for the duration of this call.
    std::memcpy(bytes + used, ptr, bytesNeeded);
    slices[items++] = {used, n};
    used += bytesNeeded;
    cmd.primitives += n;
    return D3D_OK;
}

HRESULT Submission::uploadBatch() {
    known &= ~32u;
    mesh = {};
    const bool list = sourceType == D3DPT_TRIANGLELIST;
    DWORD shading = 0;
    if (items > 1 &&
        (list || (SUCCEEDED(d->GetRenderState(D3DRS_SHADEMODE, &shading)) && shading == D3DSHADE_GOURAUD))) {
        auto *out = triangles;
        if (!list)
            for (unsigned j = 0; j < items; j++) {
                auto [at, n] = slices[j];
                const auto *begin = bytes + at;
                for (unsigned k = 0; k < n; k++) {
                    const bool fan = sourceType == D3DPT_TRIANGLEFAN;
                    unsigned a = fan ? 0 : k + (k & 1), b = fan ? k + 1 : k + 1 - (k & 1);
                    for (auto i : {a, b, k + 2}) {
                        std::memcpy(out, begin + i * upStride, upStride);
                        out += upStride;
                    }
                }
            }
        if (SUCCEEDED(
                d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, cmd.primitives, list ? bytes : triangles, upStride))) {
            draws.upSaved += items - 1;
            return D3D_OK;
        }
        ++draws.failures;
        broken = true;
    }
    HRESULT result = D3D_OK;
    for (unsigned j = 0; j < items; ++j) {
        auto [at, n] = slices[j];
        result = d->DrawPrimitiveUP(sourceType, n, bytes + at, upStride);
        if (FAILED(result))
            return result;
    }
    return result;
}

HRESULT Submission::flush() {
    auto k = kind;
    if (k == Kind::empty)
        return D3D_OK;
    kind = Kind::empty;
    if (outstanding == this)
        outstanding = nullptr;
    HRESULT result = D3D_OK;
    if (k == Kind::fans) {
        result=particles.finish(d,draws.ordinarySaved);
        if (FAILED(result)) {
            ++draws.failures;
            broken=true;
        }
        return result;
    }
    if (k == Kind::palette)
        return delta[1].submit(d, paletteRejected);
    if (k == Kind::outfit) {
        bool ok = equipment.finish(vb, ib, textures[0], offset);
        if (equipment.noVS)
            vs = nullptr;
        if (equipment.noDecl)
            decl = nullptr;
        if (!ok) {
            ++draws.failures;
            broken = true;
            return D3DERR_DRIVERINTERNALERROR;
        }
    } else if (k == Kind::buffered) {
        HRESULT write = D3D_OK;
        if (discarded) {
            discarded = false;
            write = update(vb, mirror, mirrorBytes);
            --draws.discardSaved;
            if (FAILED(write)) {
                broken = true;
                ++draws.failures;
            }
        }
        result = d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, cmd.primitives, bytes, upStride);
        if (SUCCEEDED(result))
            draws.bufferedSaved += items - 1;
        else {
            broken = true;
            ++draws.failures;
            for (unsigned i = 0; i < items; ++i) {
                auto [at, n] = slices[i];
                result = d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, n, bytes + at, upStride);
                if (FAILED(result))
                    break;
            }
        }
        auto restored = d->SetStreamSource(0, vb, offset, stride);
        if (FAILED(restored))
            result = restored;
        if (FAILED(write))
            result = write;
    } else if (k == Kind::upload)
        result = uploadBatch();
    else if (k == Kind::indexed && size > 1)
        result = executeRun();
    else {
        const bool indexed = k == Kind::indexed;
        auto execute = [&](const Draw &item) {
            return indexed ? draw(item) : d->DrawPrimitive(D3DPT_TRIANGLELIST, item.start, item.primitives);
        };
        result = execute(cmd);
        if (items > 1) {
            if (SUCCEEDED(result))
                (indexed ? draws.indexedSaved : draws.ordinarySaved) += items - 1;
            else {
                ++draws.failures;
                broken = true;
                for (unsigned i = 0; i < items; ++i)
                    if (FAILED(result = execute(pieces[i])))
                        break;
            }
        }
    }
    auto updated = delta[size].submit(d, paletteRejected);
    if (FAILED(updated))
        result = updated;
    if (FAILED(result))
        broken = true;
    return result;
}
}
