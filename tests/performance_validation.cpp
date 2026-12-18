#include "../src/performance/performance.cpp"
#include "../src/performance/material_states.hpp"
#include "../src/performance/effect_reads.hpp"
namespace performance {
bool nativePoses() {
    return false;
}
}
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "user32.lib")
#include <cstdio>
#include <cassert>
#include <vector>
#pragma comment(lib, "d3d9.lib")
#define OK(expr)                                                                                             \
    do {                                                                                                     \
        auto hr1 = (expr);                                                                                   \
        if (FAILED(hr1)) {                                                                                   \
            printf("line %u hr %08lX\n", __LINE__, hr1);                                                     \
            exit(7);                                                                                         \
        }                                                                                                    \
    } while (0)
using VB = IDirect3DVertexBuffer9;
using Dev = IDirect3DDevice9;
using FactoryHook = void(WINAPI *)(IDirect3D9 **);
static void verifyEffectReads(Dev *device) {
    using Reads = performance::EffectReads;
    Reads::Input input(device);
    DWORD initial, value, arg, address;
    D3DMATRIX original, changed, observed;
    OK(device->GetRenderState(D3DRS_TEXTUREFACTOR, &initial));
    OK(device->GetTextureStageState(0, D3DTSS_COLORARG1, &arg));
    OK(device->GetSamplerState(0, D3DSAMP_ADDRESSU, &address));
    OK(device->GetTransform(D3DTS_WORLD, &original));
    const auto sample = [&]() {
        OK(input.GetRenderState(D3DRS_TEXTUREFACTOR, &value));
        return value;
    };
    {
        Reads guard(device, true);
        assert(sample() == initial);
        OK(input.GetTextureStageState(0, D3DTSS_COLORARG1, &value));
        assert(value == arg);
        OK(input.GetSamplerState(0, D3DSAMP_ADDRESSU, &value));
        assert(value == address);
        OK(input.GetTransform(D3DTS_WORLD, &observed));
        Reads::invalidate();
        OK(device->SetRenderState(D3DRS_TEXTUREFACTOR, ~initial));
        assert(sample() == ~initial); // an internal override is immediately visible
        OK(device->SetRenderState(D3DRS_TEXTUREFACTOR, initial));
    }
    changed = original;
    changed._41 += 3;
    OK(device->SetTransform(D3DTS_WORLD, &changed));
    {
        Reads guard(device, true);
        OK(input.GetTransform(D3DTS_WORLD, &observed));
        assert(observed._41 == changed._41 && sample() == initial);
    }
    Reads::renderWrite(D3DRS_TEXTUREFACTOR);
    Reads::stageWrite(0,D3DTSS_COLORARG1);
    Reads::samplerWrite(0,D3DSAMP_ADDRESSU);
    OK(device->SetRenderState(D3DRS_TEXTUREFACTOR, ~initial));
    OK(device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR));
    OK(device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP));
    {
        Reads guard(device, true);
        assert(sample() == ~initial);
        OK(input.GetTextureStageState(0, D3DTSS_COLORARG1, &value));
        assert(value == D3DTA_TFACTOR);
        OK(input.GetSamplerState(0, D3DSAMP_ADDRESSU, &value));
        assert(value == D3DTADDRESS_CLAMP);
        Reads nested(device, true);
        assert(!Reads::enabled(device));
    }
    Reads::barrier();
    OK(device->SetTransform(D3DTS_WORLD, &original));
    OK(device->SetTextureStageState(0, D3DTSS_COLORARG1, arg));
    OK(device->SetSamplerState(0, D3DSAMP_ADDRESSU, address));
    OK(device->SetRenderState(D3DRS_TEXTUREFACTOR, initial));
    {
        Reads guard(device, false);
        assert(!Reads::enabled(device) && sample() == initial);
    }
    puts("PASS effect state, temporary overrides, world changes, nested and disabled draws");
}
static void verifyQueue() {
    using namespace skeleton;
    auto q = std::make_unique<parallel::CurrentQueue>();
    parallel::Parent links[8]{};
    parallel::Channel channels[8]{};
    channels[0].rest.f[0] = 1;
    Clip clip{};
    clip.bones = 8;
    clip.channels = channels;
    clip.hierarchy = links;
    clip.frames = 5;
    constexpr unsigned n = parallel::CurrentQueue::width;
    Key keys[n]{};
    alignas(64) BYTE dst[n][64]{};
    unsigned short cw;
    __asm fnstcw cw
    for (unsigned i = 0; i < n; ++i) {
        auto &k = keys[i];
        k = Key{&clip,
                &clip,
                channels,
                links,
                channels,
                dst[i],
                8,
                1,
                0,
                0,
                .4f,
                .3f,
                (unsigned(cw) << 16) | (_mm_getcsr() & 0xffc0u)};
        q->visit(k, 1);
    }
    for (auto &k : keys) {
        q->add(k, 2);
        q->add(k, 2);
    }
    assert(q->queued == n);
    auto start = GetTickCount();
    while (q->chunks[0].pending.load()) {
        assert(GetTickCount() - start < 3000);
        Sleep(1);
    }
    auto *t = q->visit(keys[0], 2);
    assert(t && t->result[0].f[0] == 1);
    channels[0].rest.f[0] = 2;
    assert(!q->visit(keys[1], 2));
    channels[0].rest.f[0] = 1;
    keys[2].phase = .5f;
    assert(!q->visit(keys[2], 2));
    // A queued model that disappeared before drawing must not keep scheduling.
    q->add(keys[3], 3);
    assert(q->used == 0);
    // Two identities in a single bucket must both remain visible, and the
    // older record must be replaced first when a third identity arrives.
    auto collisions=std::make_unique<parallel::CurrentQueue>();
    auto &one=collisions->ref(dst[0],4);
    one={dst[0],4,0,0};
    auto &two=collisions->ref(dst[0],5);
    assert(&one==&two);
    auto &bucket=collisions->recent[0];
    bucket[0]={dst[1],3,0,0};
    bucket[1]={dst[2],4,0,0};
    assert(&collisions->ref(nullptr,5)==&bucket[0]);
    bucket[0].seen=5;
    assert(&collisions->ref(nullptr,5)==&bucket[1]);
    puts("PASS exact jobs, duplicate submissions, changed phase, changed input, invisible models");
}
int main(int argc, char **argv) {
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    verifyQueue();
    setbuf(stdout, nullptr);
    HWND w = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 320, 240, 0,
                             0, GetModuleHandleW(nullptr), 0);
    assert(w);
    auto api = Direct3DCreate9(D3D_SDK_VERSION);
    assert(api);
    // No embedded ASCII shader or native engine loop. Exercise the public mod-loader ABI alone.
    auto lib = LoadLibraryW(L".\\mods\\FENB.dll");
    assert(lib);
    auto wrap = (FactoryHook)GetProcAddress(lib, "FlyffMod_WrapDirect3D9");
    assert(wrap);
    assert(GetProcAddress(lib, "FlyffMod_WrapDirect3D9Ex") && !GetProcAddress(lib, "NSMerged") &&
           !GetProcAddress(lib, "NSRender"));
    wrap(&api);
    puts("PASS x86 FENB load and mod loader factory");
    Dev *d = nullptr;
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = w;
    pp.BackBufferWidth = 320;
    pp.BackBufferHeight = 240;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    OK(api->CreateDevice(0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d));
    verifyEffectReads(d);
    auto dev = static_cast<ns9::Device *>(d);
    auto &pool = dev->pool;
    assert(pool.supported);
    auto create = [&](UINT fvf, UINT n) {
        VB *p = nullptr;
        OK(d->CreateVertexBuffer(n, D3DUSAGE_WRITEONLY, fvf, D3DPOOL_MANAGED, &p, nullptr));
        return p;
    };
    auto upload = [&](VB *p, UINT off, UINT n) {
        void *ptr = nullptr;
        OK(p->Lock(off, n, &ptr, 0));
        assert(ptr);
        memset(ptr, 23, n);
        OK(p->Unlock());
    };
    auto checkLogical = [&](VB *expected) {
        UINT off = 911, st = 0;
        VB *got = nullptr;
        OK(d->GetStreamSource(0, &got, &off, &st));
        assert(got == expected && off == 0 && st == 44);
        got->Release();
    };
    auto checkPhysical = [&](VB *expected, UINT offset) {
        UINT off = 911, st = 0;
        VB *got = nullptr;
        OK(dev->inner->GetStreamSource(0, &got, &off, &st));
        assert(got == expected && off == offset && st == 44);
        got->Release();
    };
    auto frame = [&]() {
        OK(d->BeginScene());
        OK(d->EndScene());
        OK(d->Present(nullptr, nullptr, nullptr, nullptr));
    };
    frame();
    VB *blank = create(0, 44 * 12);
    assert(!pool.lookup(blank));
    blank->Release();
    VB *partialMesh = create(pages::skin, 44 * 12);
    upload(partialMesh, 44, 44);
    assert(pool.lookup(partialMesh)->retired);
    partialMesh->Release();
    VB *temp = create(pages::skin, 44 * 12);
    upload(temp, 0, 44 * 12);
    assert(pool.pending);
    temp->Release();
    assert(!pool.pending);
    constexpr UINT len = 44 * 3100;
    auto p = create(pages::skin, len), q = create(pages::skin, len);
    upload(p, 0, len);
    upload(q, 0, len);
    assert(pool.pending == 2 * len);
    frame();
    auto a = pool.lookup(p), b = pool.lookup(q);
    assert(a && b && b->offset == len && a->page == b->page);
    Dev *origin = nullptr;
    OK(q->GetDevice(&origin));
    assert(origin == d);
    origin->Release();
    D3DVERTEXBUFFER_DESC desc{};
    OK(q->GetDesc(&desc));
    assert(desc.Size == len && desc.FVF == pages::skin);
    VB *identity = nullptr;
    OK(q->QueryInterface(__uuidof(VB), (void **)&identity));
    assert(identity == q);
    identity->Release();
    OK(d->BeginScene());
    OK(d->SetStreamSource(0, q, 0, 44));
    checkLogical(q);
    checkPhysical(b->page->gpu, len);
    upload(q, 44, 44);
    checkLogical(q);
    checkPhysical(b->page->gpu, len);
    IDirect3DStateBlock9 *sb = nullptr;
    OK(d->CreateStateBlock(D3DSBT_ALL, &sb));
    OK(d->SetStreamSource(0, p, 0, 44));
    checkLogical(p);
    OK(sb->Apply());
    checkLogical(q);
    sb->Release();
    OK(d->BeginStateBlock());
    OK(d->SetStreamSource(0, p, 0, 44));
    OK(d->EndStateBlock(&sb));
    OK(sb->Apply());
    checkLogical(p);
    sb->Release();
    OK(dev->inner->SetStreamSource(0, b->actual, 0, 44));
    checkLogical(q);
    OK(d->EndScene());
    OK(d->Present(nullptr, nullptr, nullptr, nullptr));
    assert(pool.status && pool.status->version == 1 && pool.status->shared >= 1);
    {
        // No compatible code signatures or shader string in this executable.
        // Change the scratch buffer after every write. Check gaps, restarts,
        // observations through an alias, state blocks, and c84 outside the palette.
        auto good = create(pages::skin, len);
        auto companion = create(pages::skin, len);
        upload(companion, 0, len);
        void *data = nullptr;
        OK(good->Lock(0, 0, &data, 0));
        memset(data, 0, len);
        OK(good->Unlock());
        frame();
        assert(pool.lookup(good)->paletteRows == 3 && pool.lookup(good)->page);
        IDirect3DVertexDeclaration9 *decl = nullptr;
        IDirect3DVertexShader9 *vs = nullptr;
        const DWORD code[] = {0xfffe0200, 0x0200001f, 0x80000000, 0x900f0000, 0x0200001f,
                              0x8000000a, 0x900f0001, 0x03000002, 0xc00f0000, 0x90e40000,
                              0xa0e40000, 0x02000001, 0xd00f0000, 0x90e40001, 0xffff};
        D3DVERTEXELEMENT9 layout[] = {{0, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITION, 0},
                                      {0, 16, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0},
                                      D3DDECL_END()};
        OK(d->CreateVertexDeclaration(layout, &decl));
        OK(d->CreateVertexShader(code, &vs));

        OK(d->BeginScene());
        OK(d->SetVertexShader(vs));
        OK(d->SetVertexDeclaration(decl));
        OK(d->SetStreamSource(0, good, 0, 44));
        float expected[87][4]{};
        OK(d->SetVertexShaderConstantF(0, *expected, 87));
        auto uploadBone = [&](UINT first, float marker) {
            float scratch[12];
            for (int i = 0; i < 12; i++)
                scratch[i] = marker + .125f * i;
            memcpy(expected[first], scratch, sizeof scratch);
            OK(d->SetVertexShaderConstantF(first, scratch, 3));
            memset(scratch, 0xcc, sizeof scratch);
        };
        auto verify = [&](Dev *via) {
            float actual[87][4]{};
            OK(via->GetVertexShaderConstantF(0, *actual, 87));
            assert(!memcmp(expected, actual, sizeof actual));
        };
        for (int i = 0; i <= 84; i += 3)
            uploadBone(i, float(100 + i));
        verify(d);
        uploadBone(0, 11);
        uploadBone(3, 12);
        uploadBone(9, 99);
        verify(dev->inner);
        uploadBone(0, 33);
        uploadBone(0, 55);
        uploadBone(3, 66);
        verify(d);
        OK(d->BeginStateBlock());
        uploadBone(0, 77);
        uploadBone(3, 88);
        OK(d->EndStateBlock(&sb));
        OK(sb->Apply());
        sb->Release();
        verify(d);
        OK(d->SetVertexShader(nullptr));
        OK(d->SetVertexDeclaration(nullptr));
        OK(d->SetStreamSource(0, nullptr, 0, 0));
        OK(d->EndScene());
        OK(d->Present(nullptr, nullptr, nullptr, nullptr));
        const auto merges = pool.status->merges;
        if (argc == 2 && argv[1][0] == '0' && merges != 29) {
            printf("FAIL expected 29, actual %lu, active %lu shared %lu\n", merges, pool.status->enabled,
                   pool.status->shared);
            return 24;
        }
        printf("PASS dynamic palette, overwritten scratch, alias, gap, restart, block, c84. merges=%lu\n",
               merges);
        decl->Release();
        vs->Release();
        good->Release();
        companion->Release();
    }
    OK(d->BeginScene());
    auto verifyState = [&](DWORD desired) {
        DWORD a = 0, b = 0, c = 0;
        OK(d->GetRenderState(D3DRS_ALPHAREF, &a));
        OK(d->GetTextureStageState(0, D3DTSS_COLORARG1, &b));
        OK(d->GetSamplerState(0, D3DSAMP_ADDRESSU, &c));
        assert(a == desired && b == desired && c == desired);
    };
    auto writeState = [&](DWORD desired) {
        OK(d->SetRenderState(D3DRS_ALPHAREF, desired));
        OK(d->SetTextureStageState(0, D3DTSS_COLORARG1, desired));
        OK(d->SetSamplerState(0, D3DSAMP_ADDRESSU, desired));
    };
    writeState(1);
    writeState(1);
    verifyState(1);
    OK(d->BeginStateBlock());
    writeState(1);
    OK(d->EndStateBlock(&sb));
    writeState(2);
    verifyState(2);
    OK(sb->Apply());
    verifyState(1);
    writeState(2);
    verifyState(2);
    sb->Release();
    OK(d->EndScene());
    OK(d->Present(nullptr, nullptr, nullptr, nullptr));
    performance::MaterialStates material;
    int writes = 0;
    auto state = [&](DWORD v, HRESULT result = S_OK) {
        return material.set(
            [&]() {
                ++writes;
                return result;
            },
            D3DRS_ALPHAREF, v);
    };
    assert(state(3) == S_OK && state(3) == S_OK && writes == 1);
    assert(state(5, E_FAIL) == E_FAIL && state(3) == S_OK && writes == 3);
    material.invalidate();
    assert(state(3) == S_OK && writes == 4);
    puts(
        "PASS managed buffers, partial updates, identity, state blocks, external changes, failure invalidation");
    OK(d->SetStreamSource(0, nullptr, 0, 0));
    OK(d->Reset(&pp));
    assert(!pool.lost && pool.resets == 1);
    OK(d->BeginScene());
    OK(d->SetStreamSource(0, q, 0, 44));
    checkLogical(q);
    checkPhysical(b->page->gpu, len);
    OK(d->EndScene());
    OK(d->SetStreamSource(0, nullptr, 0, 0));
    p->Release();
    q->Release();
    assert(!pool.resources && !pool.resident && !pool.pending && !pool.allocated);
    puts("PASS device reset, reused managed geometry, cleanup");
    for (int k = 0; k < 8; ++k) {
        std::vector<VB *> live;
        for (int j = 0; j < 20; ++j) {
            auto ptr = create(pages::skin, len);
            upload(ptr, 0, len);
            live.push_back(ptr);
        }
        for (int j = 0; j < 4; ++j)
            frame();
        for (auto ptr : live)
            ptr->Release();
        assert(!pool.resources && !pool.resident && !pool.pending && !pool.allocated);
    }
    auto x = create(pages::skin, len);
    auto y = create(pages::skin, len);
    upload(x, 0, len);
    upload(y, 0, len);
    frame();
    OK(d->BeginScene());
    OK(d->SetStreamSource(0, y, 0, 44));
    checkLogical(y);
    x->Release();
    y->Release();
    OK(d->EndScene());
    OK(d->SetStreamSource(0, nullptr, 0, 0));
    assert(!pool.resources && !pool.resident && !pool.pending && !pool.allocated);
    puts("PASS 8 reload cycles, releasing bound stream, zero pages remaining");
    // Drop both original references. Children must keep the registered views
    // alive and return the same COM identity, including through IUnknown.
    IDirect3DTexture9 *texture = nullptr;
    IDirect3DSwapChain9 *swap = nullptr;
    OK(d->CreateTexture(16, 16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr));
    OK(d->GetSwapChain(0, &swap));
    d->Release();
    api->Release();
    Dev *fromTexture = nullptr, *fromSwap = nullptr;
    OK(texture->GetDevice(&fromTexture));
    OK(swap->GetDevice(&fromSwap));
    assert(fromTexture == d && fromSwap == d);
    texture->Release();
    swap->Release();
    IDirect3D9 *parent = nullptr;
    OK(fromSwap->GetDirect3D(&parent));
    assert(parent == api);
    IUnknown *deviceIdentity = nullptr;
    OK(fromTexture->QueryInterface(__uuidof(IUnknown), reinterpret_cast<void **>(&deviceIdentity)));
    assert(deviceIdentity == static_cast<IUnknown *>(d));
    deviceIdentity->Release();
    fromTexture->Release();
    fromSwap->Release();
    parent->Release();
    puts("PASS resource, swap chain and factory identity after releasing original references");
    DestroyWindow(w);
}
