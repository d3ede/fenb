// Real HAL, offscreen windows. Compare the same commands with and without
// readback barriers. A reference DLL can also be used for external comparisons.
#define NOMINMAX
#include <windows.h>
#include <d3d9.h>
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
