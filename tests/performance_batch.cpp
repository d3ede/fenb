// Real HAL, offscreen windows. Compare the same commands with and without
// readback barriers. A reference DLL can also be used for external comparisons.
#define NOMINMAX
#include <windows.h>
#include <d3d9.h>
#include "../src/performance/pass_sampler.hpp"
#include "../src/performance/outfit_history.hpp"
#include <cstdio>
#include <cstdlib>
#include <cassert>
#include <algorithm>
#include <vector>
#include <cstring>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "d3d9.lib")
#define OK(x)                                                                                                \
    do {                                                                                                     \
        auto r_ = (x);                                                                                       \
        if (FAILED(r_)) {                                                                                    \
            printf("line %u hr %08lX\n", __LINE__, r_);                                                      \
            exit(7);                                                                                         \
        }                                                                                                    \
    } while (0)
struct V {
    float x, y, z, rhw;
    DWORD c;
    float u, v;
};
constexpr DWORD format = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;
constexpr int width = 640, height = 360, labels = 276;
static V verts[labels * 6];
using Device = IDirect3DDevice9;
using Block = IDirect3DStateBlock9;
using VB = IDirect3DVertexBuffer9;
using IB = IDirect3DIndexBuffer9;
Device *d = nullptr;
VB *vb = nullptr, *dynamicVB = nullptr;
IB *ib = nullptr;
Block *saved = nullptr, *paint = nullptr;
LONGLONG stamp() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
void makeBlock(Block **b) {
    OK(d->BeginStateBlock());
    OK(d->SetRenderState(D3DRS_ZENABLE, FALSE));
    OK(d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE));
    OK(d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA));
    OK(d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA));
    OK(d->SetRenderState(D3DRS_ALPHAREF, 8));
    OK(d->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL));
    OK(d->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID));
    OK(d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE));
    OK(d->SetRenderState(D3DRS_STENCILENABLE, FALSE));
    OK(d->SetRenderState(D3DRS_CLIPPING, TRUE));
    OK(d->SetRenderState(D3DRS_CLIPPLANEENABLE, 0));
    OK(d->SetRenderState(D3DRS_VERTEXBLEND, D3DVBF_DISABLE));
    OK(d->SetRenderState(D3DRS_INDEXEDVERTEXBLENDENABLE, FALSE));
    OK(d->SetRenderState(D3DRS_FOGENABLE, FALSE));
    OK(d->SetRenderState(D3DRS_COLORWRITEENABLE, 15));
    OK(d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
    OK(d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE));
    OK(d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1));
    OK(d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE));
    OK(d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0));
    OK(d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE));
    OK(d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE));
    OK(d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE));
    OK(d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT));
    OK(d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT));
    OK(d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE));
    OK(d->EndStateBlock(b));
}
void checkState() {
    DWORD value = 0;
    OK(d->GetRenderState(D3DRS_ALPHAREF, &value));
    assert(value == 77);
    OK(d->GetRenderState(D3DRS_ALPHABLENDENABLE, &value));
    assert(!value);
    OK(d->GetRenderState(D3DRS_SPECULARENABLE, &value));
    assert(value == 1);
}
IDirect3DVertexDeclaration9 *decl;
IDirect3DVertexShader9 *vs;
VB *mesh;
void createInstances() {
    // vs_2_0, dcl_position v0, dcl_color v1, add oPos,v0,c0, mov oD0,v1
    const DWORD code[] = {0xfffe0200, 0x0200001f, 0x80000000, 0x900f0000, 0x0200001f,
                          0x8000000a, 0x900f0001, 0x03000002, 0xc00f0000, 0x90e40000,
                          0xa0e40000, 0x02000001, 0xd00f0000, 0x90e40001, 0xffff};
    D3DVERTEXELEMENT9 layout[] = {{0, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITION, 0},
                                  {0, 16, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0},
                                  D3DDECL_END()};
    OK(d->CreateVertexDeclaration(layout, &decl));
    OK(d->CreateVertexShader(code, &vs));
    V data[] = {{0, 0, .4f, 1, 0xfffc8c17, 0, 0},
                {.046f, 0, .4f, 1, 0xff01bbb7, 0, 0},
                {0, .09f, .4f, 1, 0xff2e11c9, 0, 0}};
    OK(d->CreateVertexBuffer(sizeof(data), D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &mesh, 0));
    void *p;
    OK(mesh->Lock(0, 0, &p, 0));
    memcpy(p, data, sizeof(data));
    OK(mesh->Unlock());
}
void instances(bool force) {
    OK(d->SetVertexShader(vs));
    OK(d->SetVertexDeclaration(decl));
    OK(d->SetIndices(ib));
    OK(d->SetStreamSource(0, mesh, 0, sizeof(V)));
    float guard[] = {18, 19, 20, 21};
    OK(d->SetVertexShaderConstantF(128, guard, 1));
    float pos[4] = {};
    for (unsigned i = 0; i < 1024; i++) {
        pos[0] = (float(i % 64) / 32) - 1;
        pos[1] = (float(i / 64) / 8) - 1;
        OK(d->SetVertexShaderConstantF(0, pos, 1));
        OK(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, 3, 0, 1));
        if (force)
            checkState();
    }
    float check[4];
    OK(d->GetVertexShaderConstantF(0, check, 1));
    assert(!memcmp(check, pos, 16));
    OK(d->GetVertexShaderConstantF(128, check, 1));
    assert(!memcmp(check, guard, 16));
    IDirect3DVertexShader9 *restored;
    OK(d->GetVertexShader(&restored));
    assert(restored == vs);
    restored->Release();
    IDirect3DVertexDeclaration9 *decl2;
    OK(d->GetVertexDeclaration(&decl2));
    assert(decl2 == decl);
    decl2->Release();
    UINT off = 0, stride = 0, freq = 0;
    VB *p = nullptr;
    OK(d->GetStreamSource(1, &p, &off, &stride));
    assert(!p && !off && !stride);
    OK(d->GetStreamSourceFreq(1, &freq));
    assert(freq == 1);
    OK(d->GetStreamSourceFreq(0, &freq));
    assert(freq == 1);
    OK(d->SetVertexShader(nullptr));
    OK(d->SetFVF(format));
}
void draw(bool force, int mode) {
    OK(d->SetFVF(format));
    OK(d->SetVertexShader(nullptr));
    OK(d->SetRenderState(D3DRS_LIGHTING, FALSE));
    OK(d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE));
    OK(d->SetRenderState(D3DRS_ZENABLE, FALSE));
    OK(d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE));
    OK(d->SetRenderState(D3DRS_SPECULARENABLE, TRUE));
    OK(d->SetRenderState(D3DRS_ALPHAREF, 77));
    OK(d->SetTexture(0, nullptr));
    if (mode == 3) {
        instances(force);
        return;
    }
    if (mode != 1) {
        for (int j = 0; j < 2; j++) {
            OK(d->SetStreamSource(0, vb, 0, sizeof(V)));
            OK(d->SetIndices(ib));
            for (int i = 0; i < 48; i++) {
                if (j) {
                    OK(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 6 * i, 6, 6 * i, 2));
                } else {
                    OK(d->DrawPrimitive(D3DPT_TRIANGLELIST, 6 * i, 2));
                }
                if (force)
                    checkState();
            }
        }
        for (auto t : {D3DPT_TRIANGLELIST, D3DPT_TRIANGLESTRIP, D3DPT_TRIANGLEFAN}) {
            for (int i = 0; i < 48; i++) {
                V temp[6];
                memcpy(temp, verts + 6 * (i + 48 * (int(t) - 3)), sizeof(temp));
                OK(d->DrawPrimitiveUP(t, 2, temp, sizeof(V)));
                memset(temp, 0, sizeof(temp));
                if (force)
                    checkState();
            }
        }
        VB *stream = nullptr;
        UINT off = 0, stride = 0;
        OK(d->GetStreamSource(0, &stream, &off, &stride));
        assert(!stream);
    }
    if (mode != 2) {
        for (int i = 0; i < labels; i++) {
            OK(saved->Capture());
            OK(paint->Apply());
            OK(d->SetFVF(format));
            OK(d->SetVertexShader(nullptr));
            OK(d->SetStreamSource(0, dynamicVB, 0, sizeof(V)));
            if ((i % 31) == 0)
                OK(d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR));
            OK(d->SetTexture(0, nullptr));
            void *p = nullptr;
            OK(dynamicVB->Lock(0, 0, &p, D3DLOCK_DISCARD));
            memcpy(p, verts + i * 6, 6 * sizeof(V));
            OK(dynamicVB->Unlock());
            OK(d->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 2));
            OK(saved->Apply());
            if (force)
                checkState();
        }
        checkState();
        VB *last = nullptr;
        UINT off = 0, stride = 0;
        OK(d->GetStreamSource(0, &last, &off, &stride));
        assert(last == dynamicVB && !off && stride == sizeof(V));
        last->Release();
        // Reuse the last immutable contents without another lock, after the
        // saved block has been consumed and after the UP draw restored stream 0.
        if (!mode)
            OK(d->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 2));
    }
}
static void checkFans(IDirect3DSurface9 *rt, IDirect3DSurface9 *sys, DWORD *stats) {
    // The FVF and state combiner used by native unlit particle quads.
    const float quad[4][5] = {{-.06f, .15f, .5f, 0, 0}, {.06f, .15f, .5f, 1, 0},
                              {.06f,-.15f, .5f, 1, 1}, {-.06f,-.15f, .5f, 0, 1}};
    VB *stream = nullptr;
    OK(d->CreateVertexBuffer(sizeof(quad), D3DUSAGE_WRITEONLY, 0x102, D3DPOOL_SYSTEMMEM, &stream, nullptr));
    void *p = nullptr;
    OK(stream->Lock(0, 0, &p, 0));
    memcpy(p, quad, sizeof(quad));
    OK(stream->Unlock());
    IDirect3DTexture9 *art = nullptr;
    OK(d->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &art, nullptr));
    D3DLOCKED_RECT lr;
    OK(art->LockRect(0, &lr, nullptr, 0));
    *static_cast<DWORD *>(lr.pBits) = 0xff70a0c0;
    OK(art->UnlockRect(0));
    Block *original;
    OK(d->CreateStateBlock(D3DSBT_ALL, &original));
    OK(d->SetFVF(0x102));
    OK(d->SetVertexShader(nullptr));
    OK(d->SetPixelShader(nullptr));
    OK(d->SetStreamSource(0, stream, 0, 20));
    OK(d->SetTexture(0, art));
    for (auto k : {D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_LIGHTING, D3DRS_FOGENABLE, D3DRS_SPECULARENABLE,
                   D3DRS_ALPHATESTENABLE, D3DRS_SCISSORTESTENABLE})
        OK(d->SetRenderState(k, FALSE));
    OK(d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE));
    OK(d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA));
    OK(d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA));
    OK(d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE));
    OK(d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
    OK(d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE));
    OK(d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE));
    OK(d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE));
    OK(d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR));
    OK(d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE));
    D3DMATRIX id{};
    id._11 = id._22 = id._33 = id._44 = 1;
    OK(d->SetTransform(D3DTS_VIEW, &id));
    OK(d->SetTransform(D3DTS_PROJECTION, &id));
    std::vector<DWORD> expected, actual(width * height);
    for (int pass = 0; pass < 3; ++pass) {
        if (pass == 2) {
            // A partial upload invalidates the immutable mirror.
            OK(stream->Lock(0, sizeof(float), &p, 0));
            memcpy(p, quad, sizeof(float));
            OK(stream->Unlock());
        }
        const DWORD before = stats[35];
        OK(d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff0a1020, 1, 0));
        OK(d->BeginScene());
        for (int i = 0; i < 80; ++i) {
            if (pass==1 && i) {
                // A rebind of the original stream and combiner must keep
                // the same two queued runs and identical pixels.
                OK(d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE));
                OK(d->SetRenderState(D3DRS_LIGHTING,TRUE));
                OK(d->SetRenderState(D3DRS_LIGHTING,FALSE));
                OK(d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE));
                OK(d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE));
                OK(d->SetTexture(0,art));
                OK(d->SetVertexShader(nullptr));
                OK(d->SetPixelShader(nullptr));
                OK(d->SetVertexDeclaration(nullptr));
                OK(d->SetFVF(0x102));
                OK(d->SetStreamSource(0,stream,0,20));
            }
            auto m = id;
            m._41 = ((i % 16) - 7.5f) * .11f;
            m._42 = (i / 16 - 2) * .33f;
            OK(d->SetTransform(D3DTS_WORLD, &m));
            OK(d->SetRenderState(D3DRS_TEXTUREFACTOR, (48u + i * 2) << 24));
            OK(d->DrawPrimitive(D3DPT_TRIANGLEFAN, 0, 2));
            if (!pass || i == 11) {
                D3DMATRIX got;
                OK(d->GetTransform(D3DTS_WORLD, &got));
                assert(!memcmp(&got, &m, sizeof(m)));
            }
        }
        if (pass==1) {
            OK(d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE));
            OK(d->SetRenderState(D3DRS_LIGHTING,TRUE));
            OK(d->SetVertexDeclaration(nullptr));
            DWORD observed=0;
            OK(d->GetRenderState(D3DRS_LIGHTING,&observed));
            assert(observed==TRUE);
            OK(d->GetRenderState(D3DRS_ZWRITEENABLE,&observed));
            assert(observed==TRUE);
            OK(d->GetFVF(&observed));
            assert(!observed);
            OK(d->SetRenderState(D3DRS_LIGHTING,FALSE));
            OK(d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE));
            OK(d->SetFVF(0x102));
        }
        // State written after the last fan also belongs to the caller.
        OK(d->SetTransform(D3DTS_WORLD, &id));
        OK(d->SetRenderState(D3DRS_TEXTUREFACTOR, 0x12345678));
        DWORD value;
        OK(d->GetRenderState(D3DRS_TEXTUREFACTOR, &value));
        assert(value == 0x12345678);
        D3DMATRIX got;
        for (auto k : {D3DTS_VIEW, D3DTS_WORLD}) {
            OK(d->GetTransform(k, &got));
            assert(!memcmp(&got, &id, sizeof(id)));
        }
        OK(d->GetFVF(&value));
        assert(value == 0x102);
        OK(d->GetTextureStageState(0, D3DTSS_ALPHAARG2, &value));
        assert(value == D3DTA_TFACTOR);
        VB *bound;
        UINT start, step;
        OK(d->GetStreamSource(0, &bound, &start, &step));
        assert(bound == stream && !start && step == 20);
        bound->Release();
        OK(d->EndScene());
        OK(d->GetRenderTargetData(rt, sys));
        OK(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY));
        for (int y = 0; y < height; ++y)
            memcpy(&actual[y * width], (BYTE *)lr.pBits + y * lr.Pitch, width * 4);
        OK(sys->UnlockRect());
        if (!pass) expected = actual;
        assert(expected == actual && std::count(actual.begin(), actual.end(), actual[0]) < width * height - 1000);
        OK(d->Present(nullptr, nullptr, nullptr, nullptr));
        assert(stats[35] - before == (pass == 1 ? 77 : 0));
        assert(!stats[41]);
    }
    OK(original->Apply());
    original->Release();
    art->Release();
    stream->Release();
}
static void checkOutfitHistory() {
    struct Key {
        unsigned vertex,index,start,count,base;
        bool operator==(const Key &) const = default;
    };
    performance::OutfitHistory<Key> history;
    Key a{12,18,0,9,0}, other{12,18,0,18,0};
    history.record(a,20,false);
    history.record(a,20,false);
    assert(!history.isolated(a,21));
    history.record(a,21,false);
    assert(!history.isolated(a,21) && history.isolated(a,22) && !history.isolated(other,22));
    assert(!history.isolated(a,29));
    history.record(a,29,false);
    history.record(a,29,true);
    history.record(a,29,false);
    assert(!history.isolated(a,30));
    history.record(a,~1u,false);
    history.record(a,~0u,false);
    assert(history.isolated(a,0));
    history.clear();
    assert(!history.isolated(a,0));
}
static void checkSampler() {
    using namespace performance;
    using O=ObjectTotals;
    PassSampler sampler;
    PassTotals passes;
    ObjectTotals objects;
    LARGE_INTEGER hz{};
    QueryPerformanceFrequency(&hz);
    auto &clock=fphase::timer;
    clock={};
    sampler.begin(d,7);
    sampler.format(0x102);
    auto call=[&] { return sampler.draw(D3DPT_TRIANGLEFAN,2,false,[]{return D3D_OK;}); };
    OK(call()); // Outside RenderObject.
    clock.change(fphase::Gather,fphase::clock());
    OK(call());
    OK(sampler.command(O::Transform,[&] {
        return sampler.command(O::State,[&] { // charged once
            clock.change(fphase::Resource,fphase::clock());
            clock.change(fphase::Gather,fphase::clock());
            return D3D_OK;
        });
    }));
    clock.change(fphase::Outside,fphase::clock());
    sampler.end();
    sampler.publish(passes,true,hz.QuadPart,&objects);
    assert(passes.calls[PassTotals::Fan]==2 && objects.samples==1 && objects.calls[O::Fan]==1);
    assert(objects.calls[O::Transform]==1 && !objects.calls[O::State]);
    assert(objects.times[O::Transform]+objects.times[O::Fan]+objects.times[O::Other]<=objects.us+2);
    sampler.begin(d,38);
    OK(call());
    sampler.publish(passes,false,hz.QuadPart,&objects);
    assert(passes.samples==1 && objects.samples==1);
    sampler.begin(d,69);
    clock.change(fphase::Gather,fphase::clock());
    unsigned forwarded=0;
    for (unsigned i=0;i<257;++i)
        OK(sampler.command(O::State,[&]{++forwarded;return D3D_OK;}));
    clock.change(fphase::Outside,fphase::clock());
    sampler.end();
    sampler.publish(passes,true,hz.QuadPart,&objects);
    assert(objects.samples==2 && objects.calls[O::State]==257 && forwarded==257);
    clock={};
}
static void checkRigid(DWORD *stats) {
    Block *original;
    OK(d->CreateStateBlock(D3DSBT_ALL,&original));
    VB *vb=nullptr;
    IDirect3DIndexBuffer9 *ib=nullptr;
    const float points[3][8]={{-.1f,-.1f,0,0,0,1},{0,.1f,0,0,0,1},{.1f,-.1f,0,0,0,1}};
    WORD order[64*3];
    for (unsigned j=0;j<64*3;++j) order[j]=WORD(j%3);
    OK(d->CreateVertexBuffer(sizeof(points),D3DUSAGE_WRITEONLY,0x112,D3DPOOL_MANAGED,&vb,nullptr));
    OK(d->CreateIndexBuffer(sizeof(order),D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_MANAGED,&ib,nullptr));
    void *p=nullptr;
    OK(vb->Lock(0,0,&p,0));
    memcpy(p,points,sizeof(points));
    OK(vb->Unlock());
    OK(ib->Lock(0,0,&p,0));
    memcpy(p,order,sizeof(order));
    OK(ib->Unlock());
    D3DMATRIX m{},proj{};
    m._11=m._22=m._33=m._44=1;
    proj._11=proj._22=proj._33=proj._34=1;
    proj._43=-.1f;
    OK(d->SetTransform(D3DTS_VIEW,&m));
    OK(d->SetTransform(D3DTS_PROJECTION,&proj));
    OK(d->SetRenderState(D3DRS_VERTEXBLEND,D3DVBF_DISABLE));
    OK(d->SetRenderState(D3DRS_INDEXEDVERTEXBLENDENABLE,FALSE));
    OK(d->SetRenderState(D3DRS_FILLMODE,D3DFILL_SOLID));
    OK(d->SetVertexShader(nullptr));
    OK(d->SetPixelShader(nullptr));
    OK(d->SetFVF(0x112));
    OK(d->SetStreamSource(0,vb,0,32));
    OK(d->SetIndices(ib));
    m._43=3;
    constexpr unsigned vis=2641+2+257*108+12+14+7+3;
    assert(stats[vis]==0x31534956);
    const DWORD before=stats[vis+3];
    for (unsigned i=0;i<4;++i) {
        if (i==3) {
            OK(vb->Lock(0,4,&p,0));
            memcpy(p,points,4);
            OK(vb->Unlock());
        }
        OK(d->BeginScene());
        m._41=i==1 ? 3.02f : 20.f;
        OK(d->SetTransform(D3DTS_WORLD,&m));
        OK(d->SetRenderState(D3DRS_CLIPPING,i==2 ? FALSE : TRUE));
        OK(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,3,0,64));
        OK(d->EndScene());
        OK(d->Present(nullptr,nullptr,nullptr,nullptr));
        assert(stats[vis+3]==before+1);
    }
    OK(original->Apply());
    original->Release();
    ib->Release();
    vb->Release();
}
int main(int argc, char **argv) {
    setbuf(stdout, nullptr);
    const int frames = argc > 1 ? atoi(argv[1]) : 3, mode = argc > 2 ? atoi(argv[2]) : 0;
    if (frames < 1 || mode < 0 || mode > 3)
        return 2;
    bool reference = getenv("REFERENCE") != nullptr;
    puts("vs.1.1 dcl_blendweight dcl_blendindices dcl_normal dcl_texcoord m4x3 c[a0.x]");
    HWND w = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, width,
                             height, 0, 0, GetModuleHandleW(nullptr), 0);
    assert(w);
    auto api = Direct3DCreate9(D3D_SDK_VERSION);
    assert(api);
    auto lib = LoadLibraryW(L".\\mods\\FENB.dll");
    assert(lib);
    auto wrap = (void(WINAPI *)(IDirect3D9 **))GetProcAddress(lib, "FlyffMod_WrapDirect3D9");
    assert(wrap);
    wrap(&api);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = w;
    pp.BackBufferWidth = width;
    pp.BackBufferHeight = height;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    OK(api->CreateDevice(0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d));
    OK(d->CreateVertexBuffer(sizeof(verts), D3DUSAGE_WRITEONLY, format, D3DPOOL_MANAGED, &vb, 0));
    OK(d->CreateVertexBuffer(600 * sizeof(V), D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC, 0, D3DPOOL_DEFAULT,
                             &dynamicVB, 0));
    OK(d->CreateIndexBuffer(labels * 12, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, 0));
    for (int i = 0; i < labels; i++) {
        for (int j = 0; j < 6; j++) {
            int corner = (0x231210 >> (4 * j)) & 15;
            verts[i * 6 + j] = {float(i * 97 % 604 + (corner % 2) * 30),
                                float(i * 37 % 336 + (corner / 2) * 17),
                                .3f,
                                1,
                                DWORD(0x70000000 | (i * 0x10213u & 0xffffff) | (j << 9)),
                                0,
                                0};
        }
    }
    void *data;
    OK(vb->Lock(0, 0, &data, 0));
    memcpy(data, verts, sizeof verts);
    OK(vb->Unlock());
    OK(ib->Lock(0, 0, &data, 0));
    for (int i = 0; i < labels * 6; i++)
        ((WORD *)data)[i] = WORD(i);
    OK(ib->Unlock());
    createInstances();
    makeBlock(&saved);
    makeBlock(&paint);
    IDirect3DSurface9 *rt, *sys;
    OK(d->GetRenderTarget(0, &rt));
    D3DSURFACE_DESC info;
    OK(rt->GetDesc(&info));
    OK(d->CreateOffscreenPlainSurface(width, height, info.Format, D3DPOOL_SYSTEMMEM, &sys, 0));
    IDirect3DQuery9 *fence;
    OK(d->CreateQuery(D3DQUERYTYPE_EVENT, &fence));
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    std::vector<double> elapsed, complete;
    std::vector<DWORD> expected(width * height), pixels(width * height);
    for (int k = -13; k < frames; k++) {
        OK(d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff293012, 1, 0));
        OK(d->BeginScene());
        auto a = stamp();
        draw(k == -13, mode);
        OK(d->EndScene());
        auto b = stamp();
        OK(fence->Issue(D3DISSUE_END));
        HRESULT result;
        while ((result = fence->GetData(nullptr, 0, D3DGETDATA_FLUSH)) == S_FALSE) {
            assert(stamp() - b < 3 * f.QuadPart);
            Sleep(0);
        }
        OK(result);
        if (k >= 0) {
            complete.push_back((stamp() - a) * 1000. / f.QuadPart);
            elapsed.push_back((b - a) * 1000. / f.QuadPart);
        }
        if (k <= -11 || k == frames - 1) {
            OK(d->GetRenderTargetData(rt, sys));
            D3DLOCKED_RECT lr;
            OK(sys->LockRect(&lr, 0, D3DLOCK_READONLY));
            for (int y = 0; y < height; y++)
                memcpy(&pixels[y * width], (BYTE *)lr.pBits + y * lr.Pitch, width * 4);
            OK(sys->UnlockRect());
            if (k == -13) {
                expected = pixels;
                assert(std::count(pixels.begin(), pixels.end(), pixels[0]) < width * height - 1000);
            } else if (pixels != expected) {
                printf("pixel mismatch frame %d\n", k);
                return 13;
            }
        }
        OK(d->Present(nullptr, nullptr, nullptr, nullptr));
    }
    if (argc > 3 && !strcmp(argv[3], "--dump")) {
        FILE *out = fopen("pixels.raw", "wb");
        assert(out);
        fwrite(pixels.data(), 4, pixels.size(), out);
        fclose(out);
        out = fopen("timing.csv", "w");
        assert(out);
        for (int i = 0; i < frames; i++)
            fprintf(out, "%d,%.6f,%.6f\n", i, elapsed[i], complete[i]);
        fclose(out);
    }
    for (auto &times : {&elapsed, &complete})
        std::sort(times->begin(), times->end());
    printf("mode=%d median %.4f/%.4f p95 %.4f/%.4f\n", mode, elapsed[frames / 2], complete[frames / 2],
           elapsed[frames * 95 / 100], complete[frames * 95 / 100]);
    if (!reference) {
        wchar_t name[100];
        wsprintfW(name, L"Local\\FENBPerformance1_%lu", GetCurrentProcessId());
        auto mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
        assert(mapping);
        auto s = (DWORD *)MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
        assert(s);
        for (unsigned j = 31; j <= 62; j++)
            printf("%d=%lu ", j, s[j]);
        puts("");
        assert(!s[41]);
        if (mode == 3)
            assert(s[37] && s[39] && s[60]);
        else if (mode != 1)
            assert(s[34] && s[35] && s[36]);
        if (mode == 0 || mode == 1) {
            assert(s[57] && s[58] && s[59] && s[61] && s[49] && !s[51]);
            assert(s[48] + s[57] == (frames + 13) * 2 * labels);
            assert(s[47] + s[58] == (frames + 13) * labels);
        }
        if (!mode) { checkFans(rt, sys, s); checkRigid(s); checkSampler(); checkOutfitHistory(); }
        UnmapViewOfFile(s);
        CloseHandle(mapping);
    }
    OK(d->BeginScene());
    Block *opaque;
    OK(d->CreateStateBlock(D3DSBT_PIXELSTATE, &opaque));
    OK(d->SetRenderState(D3DRS_ALPHAREF, 9));
    OK(opaque->Apply());
    checkState();
    opaque->Release();
    OK(d->BeginStateBlock());
    OK(d->SetRenderState(D3DRS_ALPHAREF, 42));
    OK(d->SetTexture(0, nullptr));
    OK(d->EndStateBlock(&opaque));
    OK(opaque->Apply());
    DWORD ref = 0;
    OK(d->GetRenderState(D3DRS_ALPHAREF, &ref));
    assert(ref == 42);
    opaque->Release();
    OK(d->EndScene());
    mesh->Release();
    decl->Release();
    vs->Release();
    saved->Release();
    paint->Release();
    vb->Release();
    dynamicVB->Release();
    ib->Release();
    rt->Release();
    sys->Release();
    fence->Release();
    OK(d->Reset(&pp));
    d->Release();
    api->Release();
    DestroyWindow(w);
    puts("PASS ordered triangles, UP ownership, block masks, recapture, pixel equality and reset");
}
