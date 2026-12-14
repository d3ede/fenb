// Offline comparison through the production modloader ABI or system D3D9.
#include "common.hpp"
#include "native_mover.hpp"
#include <d3dcompiler.h>
#include <array>
#include <atomic>
#include <bit>
#include <cfenv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <xmmintrin.h>

namespace {
UINT Width = 1280, Height = 720;
struct Actor {
    UINT player;
    float x, y, z;
};
struct Fan {
    UINT texture, source, dest, fog;
    D3DMATRIX world;
};
struct Scene {
    D3DMATRIX view{}, projection{};
    std::vector<Actor> actors;
    std::vector<Fan> fans;
    UINT textures = 0;
    std::vector<std::vector<BYTE>> images;
};
template <class T> void read(std::ifstream &input, T &value) {
    input.read(reinterpret_cast<char *>(&value), sizeof(value));
}
Scene loadScene(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    Scene scene;
    UINT magic = 0, actors = 0, fans = 0;
    read(input, magic);
    read(input, actors);
    read(input, fans);
    read(input, scene.textures);
    if (magic != 0x43524433 || !actors || actors > 5000 || !fans || fans > 65536 || !scene.textures ||
        scene.textures > 256)
        throw std::runtime_error("Invalid crowd scene header");
    read(input, scene.view);
    read(input, scene.projection);
    scene.actors.resize(actors);
    scene.fans.resize(fans);
    for (auto &actor : scene.actors)
        read(input, actor);
    for (auto &fan : scene.fans) {
        read(input, fan);
        if (fan.texture >= scene.textures)
            throw std::runtime_error("Invalid particle material");
    }
    scene.images.resize(scene.textures);
    size_t total = 0;
    for (auto &image : scene.images) {
        UINT size = 0;
        read(input, size);
        total += size;
        if (size > 16 * 1024 * 1024 || total > 128 * 1024 * 1024)
            throw std::runtime_error("Invalid atlas size");
        image.resize(size);
        if (size)
            input.read(reinterpret_cast<char *>(image.data()), size);
    }
    if (!input || input.peek() != std::char_traits<char>::eof())
        throw std::runtime_error("Invalid crowd scene length");
    return scene;
}
void check(HRESULT result, const char *op) {
    if (FAILED(result)) {
        std::fprintf(stderr, "%s: %08lx\n", op, result);
        throw std::runtime_error(op);
    }
}
D3DMATRIX identity() {
    D3DMATRIX m{};
    m._11 = m._22 = m._33 = m._44 = 1;
    return m;
}
struct Position {
    float x, y, z;
};
struct Card {
    float x, y, z, u, v;
};
constexpr Card Quad[] = {{-1, 1, 0, 0, 0}, {1, 1, 0, 1, 0}, {1, -1, 0, 1, 1}, {-1, -1, 0, 0, 1}};
constexpr DWORD CardFVF = D3DFVF_XYZ | D3DFVF_TEX1;
constexpr WORD BoxIndices[] = {0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 4, 1, 5,
                               2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5};
// Body, head, legs, sleeves and back equipment. Each part uses its own material.
constexpr std::array<float, 6> Parts[] = {
    {-.37f, .73f, -.21f, .37f, 1.52f, .21f},  {-.24f, 1.53f, -.23f, .24f, 2.01f, .23f},
    {-.32f, 0, -.16f, -.035f, .75f, .15f},    {.035f, 0, -.16f, .32f, .75f, .15f},
    {-.55f, .81f, -.13f, -.37f, 1.47f, .15f}, {.37f, .81f, -.13f, .55f, 1.47f, .15f},
    {-.33f, .92f, .21f, .33f, 1.48f, .38f}};
constexpr DWORD Colors[] = {0xff546b92, 0xffd9b591, 0xff394960, 0xff394960,
                            0xff7084a1, 0xff7084a1, 0xff9f804c};
template <class Buffer> void upload(Buffer *buffer, const void *source, UINT size, DWORD flags = 0) {
    void *destination = nullptr;
    check(buffer->Lock(0, size, &destination, flags), "buffer lock");
    std::memcpy(destination, source, size);
    check(buffer->Unlock(), "buffer unlock");
}
struct Resources {
    Com<IDirect3DVertexBuffer9> card, body;
    Com<IDirect3DIndexBuffer9> indices;
    std::array<Com<IDirect3DTexture9>, 256> textures;
    Com<IDirect3DQuery9> fence;
    Resources(IDirect3DDevice9 *d, const Scene &scene, bool ex) {
        check(d->CreateVertexBuffer(sizeof(Quad), D3DUSAGE_WRITEONLY, CardFVF, D3DPOOL_SYSTEMMEM, card.out(),
                                    nullptr),
              "system-memory card");
        upload(card.p, Quad, sizeof(Quad));
        std::vector<Position> positions;
        for (const auto &part : Parts)
            for (unsigned i = 0; i < 8; i++)
                positions.push_back({part[(i & 1) ? 3 : 0], part[(i & 2) ? 4 : 1], part[(i & 4) ? 5 : 2]});
        const auto size = UINT(positions.size() * sizeof(Position));
        check(
            d->CreateVertexBuffer(size, D3DUSAGE_WRITEONLY, D3DFVF_XYZ, D3DPOOL_DEFAULT, body.out(), nullptr),
            "body buffer");
        upload(body.p, positions.data(), size);
        check(d->CreateIndexBuffer(sizeof(BoxIndices), D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT,
                                   indices.out(), nullptr),
              "indices");
        upload(indices.p, BoxIndices, sizeof(BoxIndices));
        using LoadImage =
            HRESULT(WINAPI *)(IDirect3DDevice9 *, const void *, UINT, UINT, UINT, UINT, DWORD, D3DFORMAT,
                              D3DPOOL, DWORD, DWORD, D3DCOLOR, void *, PALETTEENTRY *, IDirect3DTexture9 **);
        LoadImage load = nullptr;
        if (!scene.images.front().empty()) {
            const auto library = LoadLibraryExW(L"d3dx9_43.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (library)
                load = reinterpret_cast<LoadImage>(
                    GetProcAddress(library, "D3DXCreateTextureFromFileInMemoryEx"));
            if (!load)
                throw std::runtime_error("The captured atlas fixture requires the system D3DX9_43 decoder");
        }
        for (UINT i = 0; i < scene.textures; i++) {
            if (load) {
                const auto &image = scene.images[i];
                check(load(d, image.data(), UINT(image.size()), UINT(-1), UINT(-1), 1,
                           ex ? D3DUSAGE_DYNAMIC : 0, D3DFMT_A8R8G8B8, ex ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED,
                           1, 1, 0, nullptr, nullptr, textures[i].out()),
                      "captured atlas");
                continue;
            }
            check(d->CreateTexture(32, 32, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT,
                                   textures[i].out(), nullptr),
                  "particle atlas");
            D3DLOCKED_RECT lock{};
            check(textures[i]->LockRect(0, &lock, nullptr, D3DLOCK_DISCARD), "atlas lock");
            for (int y = 0; y < 32; y++)
                for (int x = 0; x < 32; x++) {
                    const float dx = (x - 15.5f) / 16, dy = (y - 15.5f) / 16;
                    const float fade = std::max(0.f, 1.f - dx * dx - dy * dy);
                    auto row = reinterpret_cast<DWORD *>(static_cast<BYTE *>(lock.pBits) + y * lock.Pitch);
                    row[x] = (DWORD(fade * fade * 115) << 24) | ((0x7495c1u + i * 0x724du) & 0xffffffu);
                }
            check(textures[i]->UnlockRect(0), "atlas unlock");
        }
        check(d->CreateQuery(D3DQUERYTYPE_EVENT, fence.out()), "GPU fence");
    }
    void wait() const {
        check(fence->Issue(D3DISSUE_END), "fence issue");
        // Avoid flushing on every poll while keeping a queued or lost device from waiting forever.
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        auto nextFlush = start + std::chrono::milliseconds(100);
        HRESULT result = fence->GetData(nullptr, 0, D3DGETDATA_FLUSH);
        while (result == S_FALSE) {
            SwitchToThread();
            const auto now = Clock::now();
            if (now - start > std::chrono::seconds(30))
                throw std::runtime_error("GPU completion exceeded 30 seconds");
            const bool flush = now >= nextFlush;
            if (flush)
                nextFlush = now + std::chrono::milliseconds(100);
            result = fence->GetData(nullptr, 0, flush ? D3DGETDATA_FLUSH : 0);
        }
        check(result, "GPU completion");
    }
};
void actors(IDirect3DDevice9 *d, const Scene &scene, const Resources &resources) {
    check(d->SetFVF(D3DFVF_XYZ), "body FVF");
    check(d->SetIndices(resources.indices), "body indices");
    check(d->SetStreamSource(0, resources.body, 0, sizeof(Position)), "body stream");
    check(d->SetTexture(0, nullptr), "body material");
    check(d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR), "body color");
    check(d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE), "body depth");
    check(d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE), "body blend");
    check(d->SetRenderState(D3DRS_FOGENABLE, FALSE), "body fog");
    for (const auto &actor : scene.actors) {
        auto world = identity();
        world._41 = actor.x;
        world._42 = actor.y;
        world._43 = actor.z;
        if (!actor.player)
            world._22 = .68f;
        check(d->SetTransform(D3DTS_WORLD, &world), "actor position");
        const size_t count = actor.player ? std::size(Parts) : 2;
        for (size_t part = 0; part < count; part++) {
            check(d->SetRenderState(D3DRS_TEXTUREFACTOR, Colors[part]), "equipment color");
            check(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, INT(part * 8), 0, 8, 0, 12), "actor part");
        }
    }
}
#include "crowd_avatars.hpp"
#include "crowd_city.hpp"
#include "crowd_passes.hpp"
#include "crowd_instances.hpp"

// Only the unwrapped, multithreaded D3D9 control may present off-thread.
// The window owner still creates/destroys the device and issues every draw.
// One outstanding Present, joined before the next device call, even on failure.
class PresentWorker {
    IDirect3DDevice9 *device;
    HANDLE done{};
    PTP_WORK work{};
    HRESULT result{};
    std::chrono::steady_clock::time_point returned;

    static void CALLBACK present(PTP_CALLBACK_INSTANCE, void *context, PTP_WORK) {
        auto &self = *static_cast<PresentWorker *>(context);
        self.result = self.device->Present(nullptr, nullptr, nullptr, nullptr);
        self.returned = std::chrono::steady_clock::now();
        SetEvent(self.done);
    }

    void wait() {
        while (MsgWaitForMultipleObjects(1, &done, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1) {
            MSG msg;
            PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
        }
        WaitForThreadpoolWorkCallbacks(work, FALSE);
    }

  public:
    explicit PresentWorker(IDirect3DDevice9 *d) : device(d) {
        done = CreateEventW(nullptr, TRUE, TRUE, nullptr);
        if (done)
            work = CreateThreadpoolWork(present, this, nullptr);
        if (!work) {
            if (done)
                CloseHandle(done);
            throw std::runtime_error("Cannot initialize Present worker");
        }
    }
    PresentWorker(const PresentWorker &) = delete;
    ~PresentWorker() {
        wait();
        CloseThreadpoolWork(work);
        CloseHandle(done);
    }
    void start() {
        ResetEvent(done);
        SubmitThreadpoolWork(work);
    }
    auto join() {
        wait();
        check(result, "worker Present");
        return returned;
    }
};

void prepare(const Scene &scene, avatars::Crowd &crowd, UINT tick, CrowdPasses &passes) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    if (passes.moves)
        crowd.update(tick);
    const auto processed = Clock::now();
    crowd.selectVisible(scene);
    crowd.prepare(tick);
    passes.updateMs = std::chrono::duration<double, std::milli>(processed - start).count();
    passes.selectionMs = std::chrono::duration<double, std::milli>(Clock::now() - processed).count();
}

void frame(IDirect3DDevice9 *d, const Scene &scene, const Resources &resources, UINT density,
           avatars::Crowd *crowd, const city::Geometry *city, UINT tick, CrowdPasses *passes,
           bool ready = false, const ParticleInstances *instances = nullptr) {
    if (passes && !ready)
        prepare(scene, *crowd, tick, *passes);
    check(d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff202c3b, 1, 0), "clear");
    check(d->BeginScene(), "begin scene");
    using Clock = std::chrono::steady_clock;
    if (passes) {
        const auto selected = Clock::now();
        if (passes->shadows)
            passes->drawShadow(d, scene, *city, *crowd, tick);
        passes->shadowMs = std::chrono::duration<double, std::milli>(Clock::now() - selected).count();
    }
    check(d->SetTransform(D3DTS_VIEW, &scene.view), "view");
    check(d->SetTransform(D3DTS_PROJECTION, &scene.projection), "projection");
    check(d->SetRenderState(D3DRS_LIGHTING, FALSE), "lighting");
    check(d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE), "culling");
    check(d->SetRenderState(D3DRS_ZENABLE, TRUE), "depth test");
    check(d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1), "color op");
    check(d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE), "alpha op");
    check(d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE), "alpha sample");
    check(d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR), "alpha modulation");
    if (crowd) {
        if (city)
            city->render(d, scene, passes && passes->shadows ? passes->map.p : nullptr);
        check(d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE), "avatar depth");
        check(d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE), "avatar blend");
        check(d->SetRenderState(D3DRS_FOGENABLE, FALSE), "avatar fog");
        crowd->render(scene, tick);
        check(d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1), "particle color op");
        check(d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE), "particle alpha op");
    } else {
        actors(d, scene, resources);
    }
    check(d->SetFVF(CardFVF), "particle FVF");
    check(d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE), "particle color");
    check(d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE), "particle depth");
    check(d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE), "particle blend");
    check(d->SetRenderState(D3DRS_FOGVERTEXMODE, D3DFOG_LINEAR), "fog mode");
    check(d->SetRenderState(D3DRS_FOGSTART, std::bit_cast<DWORD>(48.f)), "fog start");
    check(d->SetRenderState(D3DRS_FOGEND, std::bit_cast<DWORD>(160.f)), "fog end");
    if(instances)instances->render(d,scene,resources);
    else for (UINT layer = 0; layer < density; layer++)
        for (size_t i = 0; i < scene.fans.size(); i++) {
            const auto &fan = scene.fans[i];
            auto world = fan.world;
            world._41 += layer * .55f;
            check(d->SetRenderState(D3DRS_SRCBLEND, fan.source), "particle source");
            check(d->SetRenderState(D3DRS_DESTBLEND, fan.dest), "particle destination");
            check(d->SetRenderState(D3DRS_FOGENABLE, fan.fog), "particle fog");
            check(d->SetRenderState(D3DRS_TEXTUREFACTOR, 0x88ffffffu + (DWORD(i % 24) << 24)),
                  "particle opacity");
            check(d->SetTexture(0, resources.textures[fan.texture]), "particle material");
            check(d->SetTransform(D3DTS_WORLD, &world), "particle position");
            check(d->SetStreamSource(0, resources.card, 0, sizeof(Card)), "particle stream");
            check(d->DrawPrimitive(D3DPT_TRIANGLEFAN, 0, 2), "native fan");
        }
    struct Screen {
        float x, y, z, w;
        DWORD color;
    };
    const Screen hud[] = {{12, 12, 0, 1, 0xffabbccc},
                          {90, 12, 0, 1, 0xffabbccc},
                          {12, 15, 0, 1, 0xffabbccc},
                          {90, 15, 0, 1, 0xffabbccc}};
    check(d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE), "HUD FVF");
    check(d->SetTexture(0, nullptr), "HUD material");
    check(d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE), "HUD color");
    check(d->SetRenderState(D3DRS_FOGENABLE, FALSE), "HUD fog");
    check(d->SetRenderState(D3DRS_ZENABLE, FALSE), "HUD depth");
    check(d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE), "HUD blend");
    check(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, hud, sizeof(Screen)), "HUD");
    if (passes && passes->signs) {
        const auto start = Clock::now();
        passes->drawShops(d, scene, *city);
        passes->shopMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }
    check(d->EndScene(), "end scene");
}
void capture(IDirect3DDevice9 *d, const std::filesystem::path &path) {
    Com<IDirect3DSurface9> target, copy, resolved;
    check(d->GetRenderTarget(0, target.out()), "target");
    D3DSURFACE_DESC desc{};
    check(target->GetDesc(&desc), "backbuffer description");
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
        check(d->CreateRenderTarget(Width, Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, resolved.out(),
                                    nullptr),
              "readback resolve target");
        check(d->StretchRect(target, nullptr, resolved, nullptr, D3DTEXF_NONE), "readback MSAA resolve");
    }
    check(d->CreateOffscreenPlainSurface(Width, Height, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, copy.out(),
                                         nullptr),
          "readback surface");
    check(d->GetRenderTargetData(resolved.p ? resolved.p : target.p, copy), "readback");
    D3DLOCKED_RECT lock{};
    check(copy->LockRect(&lock, nullptr, D3DLOCK_READONLY), "readback lock");
    BITMAPFILEHEADER file{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(BITMAPINFOHEADER);
    file.bfSize = file.bfOffBits + Width * Height * 4;
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = Width;
    info.biHeight = -LONG(Height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(&file), sizeof(file));
    out.write(reinterpret_cast<const char *>(&info), sizeof(info));
    std::vector<DWORD> row(Width);
    for (UINT y = 0; y < Height; y++) {
        auto pixels = reinterpret_cast<const DWORD *>(static_cast<const BYTE *>(lock.pBits) + y * lock.Pitch);
        for (UINT x = 0; x < Width; x++)
            row[x] = pixels[x] | 0xff000000u;
        out.write(reinterpret_cast<const char *>(row.data()), std::streamsize(row.size() * sizeof(DWORD)));
    }
    check(copy->UnlockRect(), "readback unlock");
    if (!out)
        throw std::runtime_error("Failed to save crowd frame");
}
double percentile(std::vector<double> samples, double p) {
    std::sort(samples.begin(), samples.end());
    return samples[size_t(std::ceil(samples.size() * p)) - 1];
}
IDirect3D9 *create9On12(HMODULE system) {
    // D3D9On12 uses the default D3D12 device and queue when both are omitted.
    struct Options {
        BOOL enabled;
        IUnknown *device, *queues[2];
        UINT count, nodeMask;
    } options{TRUE, nullptr, {}, 0, 0};
    using Create = IDirect3D9 *(WINAPI *)(UINT, Options *, UINT);
    const auto create = reinterpret_cast<Create>(GetProcAddress(system, "Direct3DCreate9On12"));
    return create ? create(D3D_SDK_VERSION, &options, 1) : nullptr;
}
#include "crowd_submission.hpp"
} // namespace
int wmain(int argc, wchar_t **argv) try {
    if (argc != 6 && argc != 8 && argc != 9 && argc != 10)
        throw std::runtime_error("Usage: crowd-benchmark scene.bin native|module.dll 9|9ex|9on12|legacy9 "
                                 "density output.bmp [avatars.bin full|bulk|pose|none|solo|reuse|jobs|jobs-bulk [city.bin "
                                 "[market|no-shadows|no-signs|no-update|single-sample]]]");
    const auto scene = loadScene(argv[1]);
    if (argc >= 8) {
        Width = 1920;
        Height = 1080;
    }
    const UINT density = std::stoul(argv[4]);
    if (density > 32 || (!density && argc < 8))
        throw std::runtime_error("Density must be 1 through 32, or zero in the avatar control");
    HMODULE system = LoadLibraryExW(L"d3d9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE module = nullptr;
    if (std::wstring_view(argv[2]) != L"native") {
        module = LoadLibraryW(std::filesystem::absolute(argv[2]).c_str());
        if (!module)
            throw std::runtime_error("Cannot load selected FENB DLL");
    }
    HWND window = CreateWindowW(L"STATIC", L"Offline Flyff crowd", WS_OVERLAPPED, 0, 0, Width, Height,
                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!system || !window)
        throw std::runtime_error("D3D9 or hidden test window unavailable");
    D3DPRESENT_PARAMETERS pp{};
    std::unique_ptr<CrowdPasses> passes;
    if (argc == 10) {
        passes = std::make_unique<CrowdPasses>(argv[9]);
        pp.MultiSampleType = D3DMULTISAMPLE_TYPE(passes->samples);
    }
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window;
    pp.BackBufferWidth = Width;
    pp.BackBufferHeight = Height;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    const char *test = std::getenv("FENB_BENCH_PRESENT");
    const bool worker = test && std::string_view(test) == "worker";
    if (test && ((!worker && std::string_view(test) != "mt") || module ||
                 std::wstring_view(argv[3]) != L"9" || !passes || !std::getenv("FENB_BENCH_QUEUED")))
        throw std::runtime_error("mt/worker requires queued native D3D9 market replay");
    Com<IDirect3D9> root;
    Com<IDirect3D9Ex> rootEx;
    Com<IDirect3DDevice9> normal;
    Com<IDirect3DDevice9Ex> extended;
    IDirect3DDevice9 *d = nullptr;
    if (std::wstring_view(argv[3]) == L"9ex") {
        auto create =
            reinterpret_cast<decltype(&Direct3DCreate9Ex)>(GetProcAddress(system, "Direct3DCreate9Ex"));
        if (!create)
            throw std::runtime_error("System Direct3D9Ex is unavailable");
        check(create(D3D_SDK_VERSION, rootEx.out()), "D3D9Ex");
        if (module) {
            auto wrap = reinterpret_cast<void(WINAPI *)(IDirect3D9Ex **)>(
                GetProcAddress(module, "FlyffMod_WrapDirect3D9Ex"));
            if (!wrap)
                throw std::runtime_error("Missing D3D9Ex mod callback");
            wrap(&rootEx.p);
        }
        check(rootEx->CreateDeviceEx(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp,
                                     nullptr, extended.out()),
              "create Ex device");
        d = extended;
    } else {
        const bool legacy = std::wstring_view(argv[3]) == L"legacy9";
        const bool on12 = std::wstring_view(argv[3]) == L"9on12";
        if ((legacy && !module) || (!legacy && !on12 && std::wstring_view(argv[3]) != L"9"))
            throw std::runtime_error("Expected 9, 9ex, 9on12 or an explicit historical DLL for legacy9");
        auto create = reinterpret_cast<decltype(&Direct3DCreate9)>(
            GetProcAddress(legacy ? module : system, "Direct3DCreate9"));
        if (!create || !(root.p = on12 ? create9On12(system) : create(D3D_SDK_VERSION)))
            throw std::runtime_error("System Direct3D9 is unavailable");
        if (module && !legacy) {
            auto wrap = reinterpret_cast<void(WINAPI *)(IDirect3D9 **)>(
                GetProcAddress(module, "FlyffMod_WrapDirect3D9"));
            if (!wrap)
                throw std::runtime_error("Missing D3D9 mod callback");
            wrap(&root.p);
        }
        const DWORD flags = D3DCREATE_HARDWARE_VERTEXPROCESSING | (test ? D3DCREATE_MULTITHREADED : 0);
        check(root->CreateDevice(0, D3DDEVTYPE_HAL, window, flags, &pp, normal.out()),
              "create device");
        d = normal;
        if (on12 && !module) {
            constexpr GUID bridgeId = {
                0xe7fda234, 0xb589, 0x4049, {0x94, 0x0d, 0x88, 0x78, 0x97, 0x75, 0x31, 0xc8}};
            Com<IUnknown> bridge;
            check(d->QueryInterface(bridgeId, reinterpret_cast<void **>(bridge.out())), "D3D9On12 bridge");
        }
    }
    Resources resources(d, scene, extended.p != nullptr);
    std::unique_ptr<avatars::Crowd> crowd;
    if (argc >= 8)
        crowd = std::make_unique<avatars::Crowd>(d, argv[6], avatars::parseMode(argv[7]),
                                                 extended.p != nullptr, scene);
    if (crowd && crowd->prepared() && !passes)
        throw std::runtime_error("Pose preparation requires the market workload");
    std::unique_ptr<city::Geometry> city;
    if (argc >= 9)
        city = std::make_unique<city::Geometry>(d, argv[8], extended.p != nullptr);
    if (passes) {
        Com<IDirect3DSurface9> mainTarget;
        D3DSURFACE_DESC actual{};
        check(d->GetRenderTarget(0, mainTarget.out()), "market backbuffer");
        check(mainTarget->GetDesc(&actual), "market sample count");
        if (UINT(actual.MultiSampleType) != passes->samples)
            throw std::runtime_error("Market MSAA differs from requested sample count");
        passes->initialize(d, scene, *city);
    }
    if(const char *file=std::getenv("FENB_BENCH_TERRAIN_TRACE")) {
        submission::replay(d,resources,file,argv[5]);
        return 0;
    }
    using Clock = std::chrono::steady_clock;
    std::vector<double> cpu, wall, pose, presented;
    std::vector<std::array<double, 4>> stageTimes;
    // Test builds can read a shared visual clock to compare time-dependent lighting and particles.
    const bool scriptClock = std::getenv("FENB_BENCH_CLOCK") != nullptr;
    auto visualTime = [&](UINT tick) {
        if (scriptClock) {
            const auto time = std::to_wstring(30000u + tick * 16u);
            if (!SetEnvironmentVariableW(L"FENB_BENCH_TICK", time.c_str()))
                throw std::runtime_error("Cannot set replay clock");
        }
    };
    UINT photoTick = 223;
    if (const auto *tick = std::getenv("FENB_BENCH_PHOTO_TICK"))
        photoTick = UINT(std::stoul(tick));
    const bool photoOnly = std::getenv("FENB_BENCH_CAPTURE_ONLY") != nullptr;
    const bool queued = std::getenv("FENB_BENCH_QUEUED") != nullptr;
    const auto *requested = std::getenv("FENB_BENCH_FRAMES");
    const unsigned long samples = requested ? std::stoul(requested) : 192;
    if (!samples || samples > 10000)
        throw std::runtime_error("Expected 1 to 10000 measured frames");
    std::unique_ptr<ParticleInstances> instances;
    if(density && std::getenv("FENB_BENCH_INSTANCES"))
        instances=std::make_unique<ParticleInstances>(d,scene,density);
    auto presenter = worker ? std::make_unique<PresentWorker>(d) : nullptr;
    auto measurementStart = Clock::now(), previousReturn = measurementStart;
    bool ready = false;
    for (UINT i = 0; i < (photoOnly ? 8 : 32 + samples); i++) {
        if (i == 32 && queued) {
            resources.wait();
            previousReturn = measurementStart = Clock::now();
        }
        visualTime(UINT(i));
        const auto begin = Clock::now();
        frame(d, scene, resources, density, crowd.get(), city.get(), UINT(i), passes.get(), ready, instances.get());
        const auto submitted = Clock::now();
        if (!queued && !photoOnly)
            resources.wait();
        const auto complete = Clock::now();
        if (passes && i >= 32)
            stageTimes.push_back({passes->updateMs, passes->selectionMs, passes->shadowMs, passes->shopMs});
        // Never carry prepared work over a warmup, drain or capture boundary.
        ready = worker && !photoOnly && i != 31 && i + 1 < 32 + samples;
        if (presenter) {
            presenter->start();
            if (ready)
                prepare(scene, *crowd, i + 1, *passes);
        } else
            check(d->Present(nullptr, nullptr, nullptr, nullptr), "present");
        const auto end = presenter ? presenter->join() : Clock::now();
        if (i >= 32) {
            cpu.push_back(std::chrono::duration<double, std::milli>(submitted - begin).count());
            if (!queued)
                wall.push_back(std::chrono::duration<double, std::milli>(complete - begin).count());
            pose.push_back(crowd ? crowd->poseMs : 0);
            presented.push_back(std::chrono::duration<double, std::milli>(
                                    end - (queued ? previousReturn : begin)).count());
            previousReturn = end;
        }
    }
    // Sample one deterministic pose outside timing so readback cannot distort a slow frame.
    resources.wait();
    const double measuredMs = std::chrono::duration<double, std::milli>(Clock::now() - measurementStart).count();
    visualTime(224);
    frame(d, scene, resources, density, crowd.get(), city.get(), photoTick, passes.get(),false,instances.get());
    resources.wait();
    capture(d, argv[5]);
    if(photoOnly && passes && instances) {
        passes->moves=false;
        for(int variant=0;variant<4;++variant){
            const bool grouped=variant==1 || variant==2;
            frame(d,scene,resources,density,crowd.get(),city.get(),photoTick,passes.get(),false,
                  grouped?instances.get():nullptr);
            resources.wait();
            capture(d,std::wstring(argv[5])+L".fans"+std::to_wstring(variant)+L".bmp");
        }
    }
    if(photoOnly && passes && city && std::getenv("FENB_BENCH_COMPARE_TERRAIN")) {
        passes->moves=false;
        for(int variant : {4,0,1,2,3}) {
            city->terrainForCapture(variant&1,variant&2);
            frame(d,scene,resources,density,crowd.get(),city.get(),photoTick,passes.get());
            resources.wait();
            capture(d,std::wstring(argv[5])+L".land"+std::to_wstring(variant)+L".bmp");
        }
    }
    if (photoOnly && passes && std::getenv("FENB_BENCH_COMPARE")) {
        // Keep the device, textures and simulation snapshot identical. Include
        // a second reference draw to measure any A/A variation on this GPU.
        passes->moves = false;
        for (auto name : {L"full", L"repeat", L"reuse", L"jobs", L"jobs-bulk"}) {
            crowd->switchForCapture(std::wstring_view(name) == L"repeat" ? avatars::Mode::full
                                                                        : avatars::parseMode(name));
            frame(d, scene, resources, density, crowd.get(), city.get(), photoTick, passes.get());
            resources.wait();
            capture(d, std::wstring(argv[5]) + L"." + name + L".bmp");
        }
    }
    if (photoOnly)
        return 0;
    if (const auto *file = std::getenv("FENB_BENCH_TIMINGS")) {
        std::ofstream out(file);
        out << "sample,cpu_ms,gpu_complete_ms,present_ms,pose_ms";
        if (passes)
            out << ",update_cpu_ms,visibility_cpu_ms,shadow_cpu_ms,shops_cpu_ms";
        out << '\n';
        for (size_t i = 0; i < cpu.size(); ++i) {
            out << i << ',' << cpu[i] << ',';
            if (!queued)
                out << wall[i];
            out << ',' << presented[i] << ',' << pose[i];
            if (passes)
                for (double stage : stageTimes[i])
                    out << ',' << stage;
            out << '\n';
        }
        if (!out)
            throw std::runtime_error("Cannot save frame timings");
    }
    if (queued) {
        printf("{\"samples\":%zu,\"meanMsIncludingDrain\":%.4f,\"present50\":%.4f,\"present99\":%.4f,"
               "\"maxMs\":%.4f,\"fanDraws\":%u,\"landPatches\":%u,\"landBatches\":%u,\"animatedPlayers\":%u,\"updatedPlayers\":%u,\"shadowDraws\":%u,\"shopSigns\":%u}\n",
               presented.size(), measuredMs / presented.size(), percentile(presented, .5),
               percentile(presented, .99), percentile(presented, 1),
               instances ? instances->calls() : UINT(density*scene.fans.size()), city ? city->originalLandDraws() : 0,
               city ? city->groupedLandDraws() : 0, crowd ? crowd->drawn : 0,
               crowd ? crowd->updatedPlayers() : 0, passes ? passes->shadowDraws : 0, passes ? passes->renderedSigns : 0);
        return 0;
    }
    printf(
        "{\"actors\":%zu,\"fans\":%zu,\"samples\":%zu,\"cpu50\":%.4f,\"cpu95\":%.4f,\"gpuComplete50\":%."
        "4f,\"gpuComplete95\":%.4f,\"gpuComplete99\":%.4f,\"maxMs\":%.4f,\"over20\":%zu,\"over16_67\":%zu,"
        "\"animatedPlayers\":%u,\"meshDraws\":%u,\"triangles\":%u,\"boneUploads\":%u,\"pose50\":%.4f,"
        "\"present99\":%.4f,\"updatedPlayers\":%u,\"shadowDraws\":%u,\"shopSigns\":%u,\"samplesPerPixel\":%u}\n",
        scene.actors.size(), scene.fans.size() * density, cpu.size(), percentile(cpu, .5),
        percentile(cpu, .95), percentile(wall, .5), percentile(wall, .95), percentile(wall, .99),
        percentile(wall, 1), size_t(std::count_if(wall.begin(), wall.end(), [](double t) { return t > 20; })),
        size_t(std::count_if(wall.begin(), wall.end(), [](double t) { return t > 1000. / 60; })),
        crowd ? crowd->drawn : 0, crowd ? crowd->calls : 0, crowd ? crowd->triangles : 0,
        crowd ? crowd->uploads : 0, percentile(pose, .5), percentile(presented, .99),
        crowd ? crowd->updatedPlayers() : 0, passes ? passes->shadowDraws : 0,
        passes ? passes->renderedSigns : 0, passes ? passes->samples : 0);
    return 0;
} catch (const std::exception &error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
