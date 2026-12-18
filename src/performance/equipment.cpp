#include "equipment.hpp"
#include "instance_shader.hpp"
#include "generated/gear_programs.hpp"
#include "phase_metrics.hpp"

namespace performance {
namespace {
constexpr unsigned number(DWORD token) {
    return token & D3DSP_REGNUM_MASK;
}
constexpr unsigned type(DWORD token) {
    return ((token >> 28) & 7) | ((token >> 8) & 24);
}
bool reg(DWORD token, unsigned kind, int index) {
    return type(token) == kind && int(number(token)) == index;
}
template <class Shader> UINT instructions(Shader *shader, DWORD (&code)[1024]) {
    UINT bytes = 0;
    if (FAILED(shader->GetFunction(nullptr, &bytes)) || bytes > sizeof code || bytes < 12 || bytes % 4 ||
        FAILED(shader->GetFunction(code, &bytes)))
        return 0;
    return bytes / 4;
}
// An opaque part with disabled alpha has no observable alpha output only
// when the target has no alpha channel or the write mask excludes it.
bool colorOnly(IDirect3DDevice9 *d) {
    DWORD writes = 0;
    if (FAILED(d->GetRenderState(D3DRS_COLORWRITEENABLE, &writes)))
        return false;
    if (!(writes & D3DCOLORWRITEENABLE_ALPHA))
        return true;
    IDirect3DSurface9 *target = nullptr;
    if (FAILED(d->GetRenderTarget(0, &target)) || !target)
        return false;
    D3DSURFACE_DESC info{};
    auto hr = target->GetDesc(&info);
    target->Release();
    return SUCCEEDED(hr) &&
           (info.Format == D3DFMT_X8R8G8B8 || info.Format == D3DFMT_X8B8G8R8 || info.Format == D3DFMT_R5G6B5);
}
bool fixedMaterial(IDirect3DDevice9 *d, unsigned &style, bool &flexible, bool &untextured, bool specOutput,
                   bool &reject) {
    auto is = [&](DWORD i, D3DTEXTURESTAGESTATETYPE key, DWORD wanted) {
        DWORD value = 0;
        return SUCCEEDED(d->GetTextureStageState(i, key, &value)) && value == wanted;
    };
    auto textureDiffuse = [&](D3DTEXTURESTAGESTATETYPE first, D3DTEXTURESTAGESTATETYPE second) {
        return (is(0, first, D3DTA_TEXTURE) &&
                (is(0, second, D3DTA_DIFFUSE) || is(0, second, D3DTA_CURRENT))) ||
               (is(0, second, D3DTA_TEXTURE) && (is(0, first, D3DTA_DIFFUSE) || is(0, first, D3DTA_CURRENT)));
    };
    DWORD spec = 0, op = 0, stage = 0;
    if (FAILED(d->GetRenderState(D3DRS_SPECULARENABLE, &spec)) ||
        FAILED(d->GetTextureStageState(0, D3DTSS_COLOROP, &op)) ||
        FAILED(d->GetTextureStageState(1, D3DTSS_COLOROP, &stage)))
        return false;
    auto mismatch = [&](unsigned reason) {
        ++draws.materialMismatch;
        ++fphase::aux[reason];
        reject = true;
        return false;
    };
    if (spec && specOutput)
        return mismatch(1);
    if (stage != D3DTOP_DISABLE)
        return mismatch(2);
    auto independent = [&](D3DTEXTURESTAGESTATETYPE key) {
        DWORD value = 0;
        return SUCCEEDED(d->GetTextureStageState(0, key, &value)) &&
               (value == D3DTA_TFACTOR || value == D3DTA_DIFFUSE || value == D3DTA_CURRENT);
    };
    switch (op) {
    case D3DTOP_SELECTARG1:
    case D3DTOP_SELECTARG2: {
        auto arg = op == D3DTOP_SELECTARG1 ? D3DTSS_COLORARG1 : D3DTSS_COLORARG2;
        if (is(0, arg, D3DTA_TEXTURE))
            style = 4;
        else if (independent(arg)) {
            untextured = true;
            style = is(0, arg, D3DTA_TFACTOR) ? 10 : 12;
        } else
            return mismatch(0);
        break;
    }
    case D3DTOP_ADD:
    case D3DTOP_MODULATE:
    case D3DTOP_MODULATE2X:
    case D3DTOP_MODULATE4X:
        if (!textureDiffuse(D3DTSS_COLORARG1, D3DTSS_COLORARG2))
            return mismatch(0);
        style = op == D3DTOP_ADD ? 8 : op == D3DTOP_MODULATE ? 0 : op == D3DTOP_MODULATE2X ? 2 : 6;
        break;
    default:
        return mismatch(0);
    }
    if (!is(0, D3DTSS_TEXCOORDINDEX, 0) || !is(0, D3DTSS_RESULTARG, D3DTA_CURRENT) ||
        !is(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE))
        return mismatch(3);
    if (untextured) {
        // Preserve the fixed-function path only if neither output reads a DDS.
        // Cut-outs still require a distinct texture and alpha equation per part.
        if (is(0, D3DTSS_ALPHAOP, D3DTOP_DISABLE) ||
            (is(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1) && independent(D3DTSS_ALPHAARG1)) ||
            (is(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2) && independent(D3DTSS_ALPHAARG2)))
            return true;
        untextured = false;
    }
    if (is(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE) && textureDiffuse(D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2))
        return true;
    style |= 1;
    if (!is(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE)) {
        ++draws.alphaMismatch;
        return false;
    }
    DWORD blend = 0, test = 0;
    flexible = SUCCEEDED(d->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend)) && !blend && colorOnly(d);
    bool accepted = is(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1) ||
                    (flexible && is(0, D3DTSS_ALPHAOP, D3DTOP_DISABLE) &&
                     SUCCEEDED(d->GetRenderState(D3DRS_ALPHATESTENABLE, &test)) && !test);
    if (!accepted)
        ++draws.alphaMismatch;
    return accepted;
}
}

// The texture lane is a new scalar after the original UV pair. Keep every
// instruction of the input program except the write mask of the UV move.
// Bone indices in the packed vertices already point to the correct rows.
bool Equipment::Pair::build(Dev *d) {
    D3DVERTEXELEMENT9 elements[MAXD3DDECLLENGTH + 1]{};
    UINT ne = MAXD3DDECLLENGTH + 1;
    if (FAILED(layout->GetDeclaration(elements, &ne)) || ne < 3 || ne > MAXD3DDECLLENGTH + 1)
        return false;
    bool uv = false, bones = false;
    for (UINT j = 0; j + 1 < ne; j++) {
        auto &e = elements[j];
        if (e.Stream || e.Method || e.Offset >= 44 || e.UsageIndex)
            return false;
        if (e.Usage == D3DDECLUSAGE_TEXCOORD) {
            if (uv || e.Type != D3DDECLTYPE_FLOAT2 || e.Offset != 36)
                return false;
            e.Type = D3DDECLTYPE_FLOAT3;
            uv = true;
        } else if (e.Usage == D3DDECLUSAGE_BLENDINDICES) {
            if (bones || e.Type != D3DDECLTYPE_SHORT2 || e.Offset != 20)
                return false;
            bones = true;
        } else if (!((e.Usage == D3DDECLUSAGE_POSITION && e.Offset == 0 && e.Type == D3DDECLTYPE_FLOAT3) ||
                     (e.Usage == D3DDECLUSAGE_BLENDWEIGHT && e.Offset == 12 &&
                      e.Type == D3DDECLTYPE_FLOAT2) ||
                     (e.Usage == D3DDECLUSAGE_NORMAL && e.Offset == 24 && e.Type == D3DDECLTYPE_FLOAT3)))
            return false;
    }
    if (!uv || !bones)
        return false;
    DWORD code[1024];
    UINT end = instructions(input, code);
    if (!end || code[0] != D3DVS_VERSION(1, 1))
        return false;
    int tex = -1, blend = -1;
    bool address = false, relative = false, wrote = false;
    first = 96;
    fogOutput = specOutput = false;
    for (UINT pos = 1; pos < end;) {
        DWORD inst = code[pos++], op = inst & 0xffff;
        if (op == D3DSIO_END) {
            if (pos != end || !relative || !wrote || first < 3 || first >= 96)
                return false;
            if (FAILED(d->CreateVertexDeclaration(elements, &extended)))
                return false;
            if (FAILED(d->CreateVertexShader(code, &output))) {
                Drop(extended);
                return false;
            }
            return true;
        }
        if (op == D3DSIO_COMMENT) {
            pos += (inst >> 16) & 0x7fff;
            continue;
        }
        UINT len = InstanceShader::arity(op);
        if (!len || len >= end - pos || inst != op)
            return false;
        DWORD *args = code + pos;
        pos += len;
        if (op == D3DSIO_DCL) {
            if (type(args[1]) != D3DSPR_INPUT)
                return false;
            auto usage = args[0] & 0xf000f;
            if (usage == D3DDECLUSAGE_TEXCOORD)
                tex = number(args[1]);
            if (usage == D3DDECLUSAGE_BLENDINDICES)
                blend = number(args[1]);
            continue;
        }
        if (reg(args[0], D3DSPR_RASTOUT, D3DSRO_FOG))
            fogOutput = true;
        if (reg(args[0], D3DSPR_ATTROUT, 1))
            specOutput = true;
        bool coord = type(args[0]) == D3DSPR_TEXCRDOUT;
        if (coord) {
            if (wrote || op != D3DSIO_MOV || number(args[0]) || tex < 0 || !reg(args[1], D3DSPR_INPUT, tex) ||
                (args[0] & D3DSP_WRITEMASK_ALL) != (D3DSP_WRITEMASK_0 | D3DSP_WRITEMASK_1) ||
                (args[1] & D3DSP_SRCMOD_MASK) || (args[1] & 0x000f0000) != 0x40000)
                return false;
            args[0] |= D3DSP_WRITEMASK_2;
            args[1] = (args[1] & ~D3DSP_SWIZZLE_MASK) | D3DSP_NOSWIZZLE;
            wrote = true;
        }
        if (type(args[0]) == D3DSPR_ADDR) {
            if (op != D3DSIO_MOV || blend < 0 || !reg(args[1], D3DSPR_INPUT, blend) ||
                (args[1] & D3DSP_SRCMOD_MASK) || (args[1] & 0x30000) > 0x10000)
                return false;
            address = true;
        }
        for (UINT j = 1; j < len; j++) {
            auto src = args[j];
            if (!coord && reg(src, D3DSPR_INPUT, tex))
                return false;
            if (type(args[0]) != D3DSPR_ADDR && reg(src, D3DSPR_INPUT, blend))
                return false;
            if (src & D3DSHADER_ADDRMODE_RELATIVE) {
                if (!address || !reg(src, D3DSPR_CONST, 0) || j != len - 1 || InstanceShader::rows(op) != 3)
                    return false;
                relative = true;
            } else if (type(src) == D3DSPR_CONST) {
                first = std::min(first, number(src));
                if (number(src) + (j == len - 1 ? InstanceShader::rows(op) : 1) > 96)
                    return false;
            }
        }
    }
    return false;
}

// Only accept a single 2D sample multiplied by interpolated diffuse. Decode
// the declarations and operand dataflow, independently of register allocation.
bool Equipment::Pixel::inspect() const {
    DWORD code[1024];
    UINT end = instructions(input, code);
    if (!end || code[0] != D3DPS_VERSION(3, 0))
        return false;
    int color = -1, uv = -1, value = -1;
    bool texture2d = false, done = false;
    for (UINT pos = 1; pos < end;) {
        DWORD token = code[pos++], op = token & 0xffff;
        if (op == D3DSIO_END)
            return done && pos == end;
        if (op == D3DSIO_COMMENT) {
            pos += (token >> 16) & 0x7fff;
            continue;
        }
        const unsigned n = (token >> 24) & 15;
        if ((token & 0xf0ff0000) || n >= end - pos || done)
            return false;
        const DWORD *a = code + pos;
        pos += n;
        if (op == D3DSIO_DCL && n == 2 && value < 0) {
            if (reg(a[1], D3DSPR_SAMPLER, 0) && (a[0] & D3DSP_TEXTURETYPE_MASK) == D3DSTT_2D)
                texture2d = true;
            else if (type(a[1]) == D3DSPR_INPUT) {
                if ((a[0] & 0xf000f) == D3DDECLUSAGE_COLOR)
                    color = number(a[1]);
                else if ((a[0] & 0xf000f) == D3DDECLUSAGE_TEXCOORD)
                    uv = number(a[1]);
                else
                    return false;
            } else
                return false;
            continue;
        }
        if (n != 3 || (a[0] & 0x0fff0000) != D3DSP_WRITEMASK_ALL)
            return false;
        for (int j : {1, 2})
            if ((a[j] & (D3DSP_SWIZZLE_MASK | D3DSP_SRCMOD_MASK | D3DSHADER_ADDRMODE_RELATIVE)) !=
                D3DSP_NOSWIZZLE)
                return false;
        if (op == D3DSIO_TEX && value < 0 && texture2d && type(a[0]) == D3DSPR_TEMP &&
            reg(a[1], D3DSPR_INPUT, uv) && reg(a[2], D3DSPR_SAMPLER, 0))
            value = number(a[0]);
        else if (op == D3DSIO_MUL && value >= 0 && reg(a[0], D3DSPR_COLOROUT, 0) &&
                 ((reg(a[1], D3DSPR_TEMP, value) && reg(a[2], D3DSPR_INPUT, color)) ||
                  (reg(a[2], D3DSPR_TEMP, value) && reg(a[1], D3DSPR_INPUT, color))))
            done = true;
        else
            return false;
    }
    return false;
}
void Equipment::reset() {
    for (auto &t : previous)
        Drop(t.p);
    invalidateMaterial();
    lanes = 0;
    presentStamp = ~0u;
    history.clear();
    cache.reset();
    for (auto &p : pairs)
        p.release();
    for (auto &p : pixels)
        Drop(p.input);
    for (auto &s : shaders)
        Drop(s);
    count = rows = 0;
    alternate = unusable = false;
    d = nullptr;
}
bool Equipment::start(Dev *device, VS *v, Decl *layout, PS *p) {
    if (!p && v == rejectedVS && layout == rejectedDecl) {
        ++draws.setupCooldown;
        return false;
    }
    d = device;
    program = nullptr;
    original = p;
    for (auto &x : pairs)
        if (x.input == v && x.layout == layout) {
            program = &x;
            break;
        }
    if (!program) {
        auto &x = pairs[cursor++ % std::size(pairs)];
        x.release();
        x.input = v;
        v->AddRef();
        x.layout = layout;
        layout->AddRef();
        x.build(d);
        program = &x;
    }
    if (!program->output) {
        ++draws.outfitShaderSkip;
        return false;
    }
    if (p) {
        Pixel *descriptor = nullptr;
        for (auto &x : pixels)
            if (x.input == p) {
                descriptor = &x;
                break;
            }
        if (!descriptor) {
            auto &x = pixels[pixelCursor++ % std::size(pixels)];
            Drop(x.input);
            x.input = p;
            p->AddRef();
            x.valid = x.inspect();
            descriptor = &x;
        }
        if (!descriptor->valid) {
            ++draws.outfitShaderSkip;
            return false;
        }
    }
    if (!lanes) {
        D3DCAPS9 caps{};
        if (FAILED(d->GetDeviceCaps(&caps)) || caps.PixelShaderVersion < D3DPS_VERSION(2, 0))
            return false;
        lanes = caps.MaxSimultaneousTextures >= slots ? slots : 3;
        maxPrims = std::min(65535u, unsigned(caps.MaxPrimitiveCount));
        maxVertices = caps.MaxVertexIndex >= 65534 ? 65535u : caps.MaxVertexIndex + 1;
    }
    if (!cache)
        cache.reset(new (std::nothrow) Cache{});
    if (!cache || !setup()) {
        ++draws.outfitStateSkip;
        return false;
    }
    firstPacket=true;
    ++draws.outfitSpan;
    count = rows = 0;
    alternate = false;
    split = false;
    return true;
}
bool Equipment::setup() {
    flexible = untextured = false;
    DWORD fog = 0, shading = 0, wrap = 0;
    style = 0;
    shaderLanes = 0;
    savedLanes = 1;
    selected = nullptr;
    bool reject = false;
    if (!original && !fixedMaterial(d, style, flexible, untextured, program->specOutput, reject)) {
        // Only color/specular constraints are retained until the next write
        // affecting that equation. No draw-count timeout or alpha assumptions.
        if (reject) {
            rejectedVS = program->input;
            rejectedDecl = program->layout;
        }
        return false;
    }
    applyFactor = !untextured && (style == 10 || style == 11);
    if (applyFactor) {
        DWORD argb = 0;
        if (FAILED(d->GetRenderState(D3DRS_TEXTUREFACTOR, &argb)) ||
            FAILED(d->GetPixelShaderConstantF(0, savedConstant.data(), 1)))
            return false;
        factor = {float((argb >> 16) & 255) / 255.f, float((argb >> 8) & 255) / 255.f,
                  float(argb & 255) / 255.f, 1.f};
    }
    if (FAILED(d->GetRenderState(D3DRS_ALPHAREF, &reference)) ||
        FAILED(d->GetRenderState(D3DRS_FOGENABLE, &fog)) ||
        FAILED(d->GetRenderState(D3DRS_SHADEMODE, &shading)) || shading != D3DSHADE_GOURAUD ||
        FAILED(d->GetRenderState(D3DRS_WRAP0, &wrap)) || wrap ||
        FAILED(d->GetVertexShaderConstantF(0, logical[0].data(), 96)))
        return false;
    DWORD planes = 0;
    if (FAILED(d->GetRenderState(D3DRS_CLIPPLANEENABLE, &planes)) || planes)
        return false;
    for (unsigned j = 0; j < std::size(tracked); j++)
        if (FAILED(d->GetRenderState(tracked[j], &initial.rs[j])))
            return false;
    if (FAILED(d->GetTextureStageState(0, D3DTSS_ALPHAOP, &initial.alphaOp)))
        return false;
    current = initial;
    noVS = noDecl = false;
    applied = {reference, initial.rs[0], initial.rs[2]};
    appliedOp = initial.alphaOp;
    if (fog) {
        DWORD table = 0;
        if (original || !program->fogOutput || FAILED(d->GetRenderState(D3DRS_FOGTABLEMODE, &table)) ||
            table != D3DFOG_NONE) {
            ++draws.fogMismatch;
            return false;
        }
        style += materialModes;
    }
    return true;
}
bool Equipment::prepareLanes(unsigned width) {
    if (width == shaderLanes)
        return true;
    if (!pipeline(false))
        return false;
    static_assert(std::size(gearPrograms) == materialModes * 4);
    unsigned variant = style + (width > 3 ? 2 * materialModes : 0);
    if (!shaders[variant] && FAILED(d->CreatePixelShader(gearPrograms[variant], &shaders[variant])))
        return false;
    for (unsigned stage = savedLanes; stage < width; stage++) {
        if (FAILED(d->GetTexture(stage, previous[stage - 1].out()))) {
            ++draws.extraSampler;
            return false;
        }
        altered[stage - 1] = 0;
        for (unsigned j = D3DSAMP_ADDRESSU; j < D3DSAMP_DMAPOFFSET; j++) {
            auto state = D3DSAMPLERSTATETYPE(j);
            if ((stage == 1 && FAILED(d->GetSamplerState(0, state, &sampler[j]))) ||
                FAILED(d->GetSamplerState(stage, state, &saved[stage - 1][j])))
                return false;
            if (saved[stage - 1][j] != sampler[j])
                altered[stage - 1] |= 1u << j;
        }
        savedLanes = stage + 1;
    }
    selected = shaders[variant];
    shaderLanes = width;
    return true;
}
// The key never includes mutable textures, pose or shader constants. They are
// consumed again for every packet. Only immutable geometry is reused.
bool Equipment::upload(Packet &dst, const PackQueue::Job &job) {
    if (!job.valid)
        return false;
    const UINT vertices = job.vertices, indices = job.indices;
    Com<VB> v;
    Com<IB> i;
    if (FAILED(
            d->CreateVertexBuffer(vertices * 48, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, v.out(), nullptr)) ||
        FAILED(d->CreateIndexBuffer(indices * 2, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, i.out(),
                                    nullptr)))
        return false;
    void *a = nullptr;
    void *b = nullptr;
    if (FAILED(v->Lock(0, 0, &a, 0)))
        return false;
    if (FAILED(i->Lock(0, 0, &b, 0))) {
        v->Unlock();
        return false;
    }
    std::memcpy(a, job.output(), vertices * 48);
    std::memcpy(b, job.output() + vertices * 48, indices * 2);
    HRESULT hr = i->Unlock();
    HRESULT hr2 = v->Unlock();
    if (FAILED(hr) || FAILED(hr2))
        return false;
    dst.vb = v.p;
    v.p = nullptr;
    dst.ib = i.p;
    i.p = nullptr;
    ++draws.outfitBuilt;
    ++fphase::aux[5];
    return true;
}
void Equipment::begin() {
    singleton = {};
    invalidateMaterial();
    if (presentStamp == draws.frames)
        return;
    presentStamp = draws.frames;
    ++frame;
    builds = snapshotBytes = 0;
    if (!cache || !d)
        return;
    // Do not wait for the worker. Cold items take the ordered replay path.
    unsigned uploaded = 0;
    LONGLONG until = 0;
    for (auto &job : cache->work.jobs) {
        if (job.state.load(std::memory_order_acquire) != PackQueue::ready)
            continue;
        auto &dst = cache->packets[job.bucket][job.way];
        if (uploaded + dst.bytes > 768 * 1024)
            break;
        if (!uploaded) {
            LARGE_INTEGER frequency{};
            QueryPerformanceFrequency(&frequency);
            until = fphase::clock() + frequency.QuadPart / 3000;
        } else if (fphase::clock() >= until)
            break;
        uploaded += dst.bytes;
        fphase::Scope geometry(fphase::Geometry);
        if (upload(dst, job)) {
            dst.pending = false;
            dst.last = frame;
        } else {
            cache->resident -= dst.bytes;
            dst.release();
        }
        job.state.store(PackQueue::freeSlot, std::memory_order_release);
    }
}
Equipment::Packet *Equipment::lookup() {
    UINT hash = 0, total = 0, nv = 0;
    for (UINT k = 0; k < count; k++) {
        auto &p = parts[k];
        total += p.key.count * 3;
        nv += p.mesh.vertices;
        hash = (hash ^ UINT(p.key.vertex) ^ UINT(p.key.index * 31u) ^ p.key.start) * 2654435761u;
    }
    auto &set = cache->packets[hash >> 24];
    Packet *victim = nullptr;
    for (auto &packet : set) {
        if (packet.count == count && packet.compacted == (activeRows != rows)) {
            unsigned j = 0;
            while (j < count && packet.key[j] == parts[j].key)
                ++j;
            if (j == count && (rows == activeRows || !std::memcmp(packet.remap, remap, rows / 3))) {
                if (packet.pending)
                    return nullptr;
                ++draws.outfitReuse;
                packet.last = frame;
                return &packet;
            }
        }
        if (!packet.pending && (!victim || !packet.count || (victim->count && packet.last < victim->last)))
            victim = &packet;
    }
    const unsigned bytes = nv * 48 + total * 2;
    if (!victim || nv > maxVertices || total > 3 * maxPrims || bytes > 512 * 1024 ||
        snapshotBytes + bytes > 768 * 1024 || (victim->count && frame - victim->last < 8) || builds >= 16)
        return nullptr;
    // A cold bucket must not be locked out forever by stale unrelated data.
    for (unsigned n = 0; n < 16 && cache->resident - victim->bytes + bytes > budget; n++) {
        const UINT index = cache->evict++ % (buckets * ways);
        auto &old = cache->packets[index / ways][index % ways];
        if (&old != victim && !old.pending && old.count && frame - old.last > 120) {
            cache->resident -= old.bytes;
            old.release();
        }
    }
    if (cache->resident - victim->bytes + bytes > budget)
        return nullptr;
    auto *job = cache->work.acquire(nv, total);
    if (!job)
        return nullptr;
    ++builds;
    snapshotBytes += bytes;
    cache->resident -= victim->bytes;
    victim->release();
    job->bucket = hash >> 24;
    job->way = UINT(victim - set);
    job->compact = victim->compacted = activeRows != rows;
    if (job->compact) {
        std::memcpy(victim->remap, remap, rows / 3);
        std::memcpy(job->remap, remap, rows / 3);
    }
    job->count = victim->count = count;
    victim->vertices = nv;
    victim->bytes = bytes;
    victim->last = frame;
    victim->pending = true;
    BYTE *data = job->data.get();
    for (UINT k = 0; k < count; k++) {
        auto &p = parts[k];
        victim->key[k] = p.key;
        job->slice[k] = {UINT(p.mesh.vertices), p.key.count * 3, p.base};
        std::memcpy(data, p.mesh.bytes, p.mesh.vertices * 44);
        data += p.mesh.vertices * 44;
        std::memcpy(data, p.triangles, p.key.count * 6);
        data += p.key.count * 6;
    }
    cache->resident += bytes;
    ++fphase::aux[4];
    cache->work.submit(*job);
    return nullptr;
}
bool Equipment::pipeline(bool merged) {
    if (merged == alternate)
        return true;
    bool ok = true;
    for (unsigned stage = 1; stage < shaderLanes; stage++) {
        for (unsigned j = 1; j <= 12; j++)
            if (altered[stage - 1] & (1u << j))
                ok &= SUCCEEDED(d->SetSamplerState(stage, D3DSAMPLERSTATETYPE(j),
                                                   merged ? sampler[j] : saved[stage - 1][j]));
        if (!merged)
            ok &= SUCCEEDED(d->SetTexture(stage, previous[stage - 1].p));
    }
    ok &= SUCCEEDED(d->SetVertexShader(merged ? program->output : program->input));
    ok &= SUCCEEDED(d->SetVertexDeclaration(merged ? program->extended : program->layout));
    if (applyFactor)
        ok &= SUCCEEDED(d->SetPixelShaderConstantF(0, (merged ? factor : savedConstant).data(), 1));
    ok &= SUCCEEDED(d->SetPixelShader(merged ? selected : original));
    alternate = merged;
    return ok;
}
bool Equipment::replay(unsigned from) {
    if (!pipeline(false))
        return false;
    draws.outfitFallback += count - from;
    for (unsigned k = from; k < count; k++) {
        auto &p = parts[k];
        if (!raster(p.raster) || !operation(p.alphaOp) || FAILED(d->SetStreamSource(0, p.vb, p.offset, 44)) ||
            FAILED(d->SetIndices(p.ib)) || FAILED(d->SetTexture(0, p.texture)) ||
            FAILED(d->SetVertexShaderConstantF(0, packed[p.base].data(), p.mesh.rows)) ||
            FAILED(
                d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, p.mesh.vertices, p.key.start, p.key.count)))
            return false;
    }
    return true;
}
// Oversized palettes can still fit if adjacent clothing parts use the same
// bones. Only bit-identical triples may alias, and the complete mapping is
// compared on every reuse, even for an otherwise identical packet.
bool Equipment::compactPalette() {
    activeRows = rows;
    if (rows <= program->first)
        return true;
    activeRows = 0;
    for (unsigned row = 0; row < rows; row += 3) {
        unsigned index = 0;
        while (index < activeRows && std::memcmp(compact + index, packed + row, 3 * sizeof(Vec)))
            index += 3;
        if (index == activeRows) {
            if (index + 3 > program->first)
                return false;
            std::memcpy(compact + index, packed + row, 3 * sizeof(Vec));
            activeRows += 3;
        }
        remap[row / 3] = BYTE(index);
    }
    return true;
}
bool Equipment::emit() {
    if (!count)
        return true;
    if (firstPacket) {
        history.record(parts[0].key,frame,count>1);
        firstPacket=false;
    }
    unsigned submitted = 0;
    if (count > 1 && compactPalette()) {
        auto *packet = lookup();
        if (!packet)
            ++fphase::aux[6];
        if (packet && (untextured || prepareLanes(count > 3 ? slots : 3))) {
            bool ok = pipeline(true) && SUCCEEDED(d->SetStreamSource(0, packet->vb, 0, 48)) &&
                      SUCCEEDED(d->SetIndices(packet->ib)) &&
                      SUCCEEDED(d->SetVertexShaderConstantF(
                          0, (activeRows == rows ? packed : compact)[0].data(), activeRows));
            const unsigned bindings = untextured ? 1 : count;
            for (unsigned k = 0; k < bindings && ok; k++)
                ok = SUCCEEDED(d->SetTexture(k, parts[k].texture));
            for (unsigned k = count; k < shaderLanes && ok; k++)
                ok = SUCCEEDED(d->SetTexture(k, parts[0].texture));
            UINT first = 0;
            while (ok && submitted < count) {
                UINT end = submitted, n = 0;
                auto state = parts[submitted].raster;
                do {
                    n += parts[end++].key.count;
                } while (end < count && parts[end].raster == state);
                ok = raster(state) &&
                     SUCCEEDED(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, packet->vertices, first, n));
                if (ok) {
                    ++draws.outfitDraws;
                    draws.outfitSaved += end - submitted - 1;
                    first += 3 * n;
                    submitted = end;
                }
            }
            if (!ok) {
                unusable = true;
                ++draws.failures;
            } else {
                ++draws.outfitPackets;
                if (count > 3)
                    ++fphase::aux[7];
            }
        }
    }
    // A partial success must never replay an already rendered triangle.
    bool result = submitted == count || replay(submitted);
    count = rows = 0;
    return result;
}
bool Equipment::queue(MeshRange mesh, IndexMirror *indices, unsigned start, unsigned n, VB *v, IB *i,
                      Texture *texture, UINT off) {
    if (current.rs[1] != initial.rs[1])
        return false;
    if (flexible) {
        if (current.alphaOp != D3DTOP_SELECTARG1 && (current.alphaOp != D3DTOP_DISABLE || current.rs[0]))
            return false;
    } else if (current.alphaOp != initial.alphaOp)
        return false;
    if (noVS || noDecl || !texture || texture->GetType() != D3DRTYPE_TEXTURE || mesh.rows > program->first)
        return false;
    if (count == lanes) {
        split = true;
        if (!emit() || unusable)
            return false;
    }
    // Separate material ranges on the same mesh often share its entire
    // palette. Reuse those rows only after an exact comparison. The offset
    // is part of the packet key even when no further compaction is needed.
    unsigned base = rows;
    if (count && parts[count - 1].mesh.rows == mesh.rows &&
        !std::memcmp(packed + parts[count - 1].base, logical, mesh.rows * sizeof(Vec)))
        base = parts[count - 1].base;
    parts[count++] = {{mesh.id, indices->id, start, n, base},
                      mesh,
                      indices->data.get() + start,
                      v,
                      i,
                      texture,
                      off,
                      base,
                      {reference, current.rs[0], current.rs[2]},
                      current.alphaOp};
    const bool appended = base == rows;
    if (appended) {
        std::memcpy(packed + rows, logical, mesh.rows * sizeof(Vec));
        rows += mesh.rows;
    }
    if (count > 1 && appended && rows > program->first && !compactPalette()) {
        --count;
        rows = base;
        split = true;
        if (!emit() || unusable)
            return false;
        return queue(mesh, indices, start, n, v, i, texture, off);
    }
    ++draws.outfitParts;
    return true;
}
bool Equipment::write(UINT start, const float *data, UINT n) {
    if (!data || !n || start >= 96 || n > 96 - start)
        return false;
    if (start + n > program->first) {
        // A per-object transform, a lighting change or an unknown boundary.
        // Leave direct addressing unchanged. Replay one-offs without ever
        // entering the alternate pipeline.
        if (start < program->first)
            return false;
        if (!std::memcmp(logical + start, data, n * sizeof(Vec)))
            return true;
        if (count == 1 && !split) {
            ++draws.objectBarrier;
            singleton = parts[0].key;
            return false;
        }
        split = false;
        if (!emit() || unusable || FAILED(d->SetVertexShaderConstantF(start, data, n)))
            return false;
    }
    std::memcpy(logical + start, data, n * sizeof(Vec));
    return true;
}
bool Equipment::finish(VB *v, IB *i, Texture *texture, UINT off) {
    bool ok = emit();
    ok &= pipeline(false);
    for (auto &t : previous)
        Drop(t.p);
    ok &= raster({reference, current.rs[0], current.rs[2]});
    if (initial.rs[1] != current.rs[1])
        ok &= SUCCEEDED(d->SetRenderState(D3DRS_ALPHABLENDENABLE, current.rs[1]));
    ok &= operation(current.alphaOp);
    if (noVS)
        ok &= SUCCEEDED(d->SetVertexShader(nullptr));
    if (noDecl)
        ok &= SUCCEEDED(d->SetVertexDeclaration(nullptr));
    ok &= SUCCEEDED(d->SetVertexShaderConstantF(0, logical[0].data(), program->first));
    ok &= SUCCEEDED(d->SetStreamSource(0, v, off, 44));
    ok &= SUCCEEDED(d->SetIndices(i));
    ok &= SUCCEEDED(d->SetTexture(0, texture));
    return ok;
}
}
