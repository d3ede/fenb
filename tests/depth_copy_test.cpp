#include "depth_copy.hpp"
#include <cstdio>
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            printf("FAIL %d: %s\n", __LINE__, #x);                                                           \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)
std::wstring ModuleDirectory() {
    return L"build\\";
}
void Log(const char *) {}
struct DepthCopyFixture {
    static bool usesNvCopy(const DepthCopy &copy) {
        return copy.sourceRegistered_ || copy.destinationRegistered_;
    }
    static void forcePortable(DepthCopy &copy) {
        copy.portableOnly_ = true;
    }
};

static bool checkPixels(IDirect3DDevice9 *d, DepthCopy &copy) {
    StateGuard guard(d);
    if (!guard.valid() || !copy.texture())
        return false;
    guard.isolateTargets();
    Com<IDirect3DSurface9> rt, read;
    Com<IDirect3DPixelShader9> ps;
    const float pass[] = {0, 0, 1, 0};
    if (FAILED(
            d->CreateRenderTarget(64, 64, D3DFMT_R32F, D3DMULTISAMPLE_NONE, 0, FALSE, rt.out(), nullptr)) ||
        FAILED(d->CreateOffscreenPlainSurface(64, 64, D3DFMT_R32F, D3DPOOL_SYSTEMMEM, read.out(), nullptr)) ||
        FAILED(d->CreatePixelShader(ShaderDepthSample, ps.out())) || FAILED(d->SetRenderTarget(0, rt)) ||
        !depth_detail::setup(d) || FAILED(d->SetRenderState(D3DRS_ZENABLE, FALSE)) ||
        FAILED(d->SetRenderState(D3DRS_COLORWRITEENABLE, 15)) || FAILED(d->SetTexture(0, copy.texture())) ||
        FAILED(d->SetPixelShader(ps)) || FAILED(d->SetPixelShaderConstantF(7, pass, 1)) ||
        !depth_detail::draw(d, 64, 64) || FAILED(d->GetRenderTargetData(rt, read)))
        return false;
    D3DLOCKED_RECT lock{};
    if (FAILED(read->LockRect(&lock, nullptr, D3DLOCK_READONLY)))
        return false;
    bool ok = true;
    for (unsigned y = 0; y < 64; y++) {
        const auto *pixels =
            reinterpret_cast<const float *>(static_cast<const BYTE *>(lock.pBits) + lock.Pitch * y);
        for (unsigned x = 0; x < 64; x++) {
            float expected = x < 16 ? 0.f : x < 32 ? .13452f : x < 48 ? .998765f : 1.f;
            if (!(std::abs(pixels[x] - expected) <= copy.quantum() * 1.1f)) {
                printf("Mismatch at %u,%u: %.9f expected %.9f\n", x, y, pixels[x], expected);
                ok = false;
                break;
            }
        }
        if (!ok)
            break;
    }
    read->UnlockRect();
    return ok;
}

// Exercise the packed path on systems which omit R32F MSAA on D3D9On12.
static IDirect3D9 *createOn12() {
    struct Options {
        BOOL enabled;
        IUnknown *device, *queues[2];
        UINT count, nodeMask;
    } options{TRUE, nullptr, {}, 0, 0};
    using Create = IDirect3D9 *(WINAPI *)(UINT, Options *, UINT);
    auto create =
        reinterpret_cast<Create>(GetProcAddress(GetModuleHandleW(L"d3d9.dll"), "Direct3DCreate9On12"));
    return create ? create(D3D_SDK_VERSION, &options, 1) : nullptr;
}

int main() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FENBSharedDepthFixture";
    RegisterClassW(&wc);
    HWND window = CreateWindowW(wc.lpszClassName, L"Shared depth fixture", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
                                nullptr, nullptr, wc.hInstance, nullptr);
    enum class Api { Native, Extended, On12 };
    for (auto api : {Api::Native, Api::Extended, Api::On12}) {
        const bool extended = api == Api::Extended;
        Com<IDirect3D9> root;
        root.p = api == Api::On12 ? createOn12() : Direct3DCreate9(D3D_SDK_VERSION);
        if (api == Api::On12 && (!root.p || !root->GetAdapterCount())) {
            puts("SKIP: optional D3D9On12 unavailable");
            continue;
        }
        CHECK(root.p);
        for (bool portable : {true, false})
            for (auto format : {D3DFMT_D16, D3DFMT_D24X8, D3DFMT_D24S8})
                for (auto msaa : {D3DMULTISAMPLE_NONE, D3DMULTISAMPLE_2_SAMPLES, D3DMULTISAMPLE_4_SAMPLES,
                                  D3DMULTISAMPLE_8_SAMPLES}) {
                    if (api == Api::On12 && !portable)
                        continue;
                    if (msaa != D3DMULTISAMPLE_NONE &&
                        (FAILED(root->CheckDeviceMultiSampleType(0, D3DDEVTYPE_HAL, format, TRUE, msaa,
                                                                 nullptr)) ||
                         (FAILED(root->CheckDeviceMultiSampleType(0, D3DDEVTYPE_HAL, D3DFMT_R32F, TRUE, msaa,
                                                                  nullptr)) &&
                          FAILED(root->CheckDeviceMultiSampleType(0, D3DDEVTYPE_HAL, D3DFMT_G16R16F, TRUE,
                                                                  msaa, nullptr))) ||
                         FAILED(root->CheckDeviceMultiSampleType(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, TRUE,
                                                                 msaa, nullptr)))) {
                        printf("SKIP: unsupported format=%d msaa=%d\n", format, msaa);
                        continue;
                    }
                    D3DPRESENT_PARAMETERS p{};
                    p.Windowed = TRUE;
                    p.hDeviceWindow = window;
                    p.BackBufferWidth = p.BackBufferHeight = 64;
                    p.SwapEffect = D3DSWAPEFFECT_DISCARD;
                    p.EnableAutoDepthStencil = TRUE;
                    p.AutoDepthStencilFormat = format;
                    p.MultiSampleType = msaa;
                    Com<IDirect3DDevice9> d;
                    if (extended) {
                        Com<IDirect3D9Ex> ex;
                        Com<IDirect3DDevice9Ex> device;
                        CHECK(SUCCEEDED(Direct3DCreate9Ex(D3D_SDK_VERSION, ex.out())));
                        CHECK(SUCCEEDED(ex->CreateDeviceEx(0, D3DDEVTYPE_HAL, window,
                                                           D3DCREATE_HARDWARE_VERTEXPROCESSING, &p, nullptr,
                                                           device.out())));
                        d.p = device.p;
                        d->AddRef();
                    } else {
                        CHECK(SUCCEEDED(root->CreateDevice(
                            0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &p, d.out())));
                    }

                    printf("%s portable=%d format=%d msaa=%d\n",
                           api == Api::On12 ? "9On12"
                           : extended       ? "9Ex"
                                            : "9",
                           portable, format, msaa);
                    CHECK(SUCCEEDED(d->BeginScene()));
                    CHECK(SUCCEEDED(d->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 1, 0)));
                    LONG x = 0;
                    for (float value : {0.f, .13452f, .998765f}) {
                        D3DRECT rect{x, 0, x + 16, 64};
                        CHECK(SUCCEEDED(d->Clear(1, &rect, D3DCLEAR_ZBUFFER, 0, value, 0)));
                        x += 16;
                    }
                    auto water = std::make_unique<DepthCopy>(d), scene = std::make_unique<DepthCopy>(d);
                    if (portable) {
                        DepthCopyFixture::forcePortable(*water);
                        DepthCopyFixture::forcePortable(*scene);
                    }
                    CHECK(SUCCEEDED(d->SetRenderState(D3DRS_MULTISAMPLEMASK, 0)));
                    CHECK(SUCCEEDED(d->SetRenderState(D3DRS_ZFUNC, D3DCMP_NEVER)));
                    CHECK(water->capture(64, 64));
                    if (format == D3DFMT_D16)
                        CHECK(!DepthCopyFixture::usesNvCopy(*water));
                    CHECK(checkPixels(d, *water));
                    {
                        Com<IDirect3DSurface9> world, marker, restored;
                        CHECK(SUCCEEDED(d->GetDepthStencilSurface(world.out())));
                        CHECK(SUCCEEDED(d->CreateDepthStencilSurface(64, 64, format, msaa, 0, FALSE,
                                                                     marker.out(), nullptr)));
                        CHECK(SUCCEEDED(d->SetDepthStencilSurface(marker)));
                        CHECK(scene->capture(64, 64, world));
                        CHECK(checkPixels(d, *scene));
                        CHECK(SUCCEEDED(d->GetDepthStencilSurface(restored.out())) && restored.p == marker.p);
                        CHECK(SUCCEEDED(d->SetDepthStencilSurface(world)));
                        DWORD state = 0;
                        CHECK(SUCCEEDED(d->GetRenderState(D3DRS_MULTISAMPLEMASK, &state)) && !state);
                        CHECK(SUCCEEDED(d->GetRenderState(D3DRS_ZFUNC, &state)) && state == D3DCMP_NEVER);
                    }
                    for (int toggle = 0; toggle < 4; ++toggle) {
                        scene->beginFrame(false);
                        water->beginFrame(true);
                        CHECK(water->capture(64, 64));
                        scene->beginFrame(true);
                        CHECK(scene->capture(64, 64));
                        water->beginFrame(false);
                        scene->beginFrame(true);
                        CHECK(scene->capture(64, 64));
                        water->beginFrame(true);
                        CHECK(water->capture(64, 64));
                    }
                    water.reset();
                    scene->beginFrame(true);
                    CHECK(scene->capture(64, 64)); // API must remain initialized.
                    scene->invalidate();
                    CHECK(SUCCEEDED(d->EndScene()));
                    CHECK(SUCCEEDED(d->Reset(&p)));
                    CHECK(SUCCEEDED(d->BeginScene()));
                    CHECK(scene->capture(64, 64));
                    CHECK(SUCCEEDED(d->EndScene()));
                    scene.reset(); // Last backend reference releases the API, allowing a fresh device next
                                   // iteration.
                }
    }
    DestroyWindow(window);
    puts(
        "PASS: DX9/Ex automatic and portable depth sampling, toggles, D16/D24, supported MSAA modes, Reset.");
}
