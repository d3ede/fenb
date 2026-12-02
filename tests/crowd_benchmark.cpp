// Offline comparison through the production modloader ABI or system D3D9.
#include "common.hpp"
#include <array>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>

namespace {
constexpr UINT Width = 1280, Height = 720;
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
                load = reinterpret_cast<LoadImage>(GetProcAddress(library, "D3DXCreateTextureFromFileInMemoryEx"));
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
        HRESULT result;
        while ((result = fence->GetData(nullptr, 0, D3DGETDATA_FLUSH)) == S_FALSE)
            SwitchToThread();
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
void frame(IDirect3DDevice9 *d, const Scene &scene, const Resources &resources, UINT density) {
    check(d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff202c3b, 1, 0), "clear");
    check(d->BeginScene(), "begin scene");
    check(d->SetTransform(D3DTS_VIEW, &scene.view), "view");
    check(d->SetTransform(D3DTS_PROJECTION, &scene.projection), "projection");
    check(d->SetRenderState(D3DRS_LIGHTING, FALSE), "lighting");
    check(d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE), "culling");
    check(d->SetRenderState(D3DRS_ZENABLE, TRUE), "depth test");
    check(d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1), "color op");
    check(d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE), "alpha op");
    check(d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE), "alpha sample");
    check(d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR), "alpha modulation");
    actors(d, scene, resources);
    check(d->SetFVF(CardFVF), "particle FVF");
    check(d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE), "particle color");
    check(d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE), "particle depth");
    check(d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE), "particle blend");
    check(d->SetRenderState(D3DRS_FOGVERTEXMODE, D3DFOG_LINEAR), "fog mode");
    check(d->SetRenderState(D3DRS_FOGSTART, std::bit_cast<DWORD>(48.f)), "fog start");
    check(d->SetRenderState(D3DRS_FOGEND, std::bit_cast<DWORD>(160.f)), "fog end");
    for (UINT layer = 0; layer < density; layer++)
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
    check(d->EndScene(), "end scene");
}
void capture(IDirect3DDevice9 *d, const std::filesystem::path &path) {
    Com<IDirect3DSurface9> target, copy;
    check(d->GetRenderTarget(0, target.out()), "target");
    check(d->CreateOffscreenPlainSurface(Width, Height, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, copy.out(),
                                         nullptr),
          "readback surface");
    check(d->GetRenderTargetData(target, copy), "readback");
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
    std::array<DWORD, Width> row{};
    for (UINT y = 0; y < Height; y++) {
        auto pixels = reinterpret_cast<const DWORD *>(static_cast<const BYTE *>(lock.pBits) + y * lock.Pitch);
        for (UINT x = 0; x < Width; x++)
            row[x] = pixels[x] | 0xff000000u;
        out.write(reinterpret_cast<const char *>(row.data()), sizeof(row));
    }
    check(copy->UnlockRect(), "readback unlock");
    if (!out)
        throw std::runtime_error("Failed to save crowd frame");
}
double percentile(std::vector<double> samples, double p) {
    std::sort(samples.begin(), samples.end());
    return samples[size_t(std::ceil(samples.size() * p)) - 1];
}
} // namespace
int wmain(int argc, wchar_t **argv) try {
    if (argc != 6)
        throw std::runtime_error(
            "Usage: crowd-benchmark scene.bin native|module.dll 9|9ex density output.bmp");
    const auto scene = loadScene(argv[1]);
    const UINT density = std::stoul(argv[4]);
    if (!density || density > 32)
        throw std::runtime_error("Density must be 1 through 32");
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
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window;
    pp.BackBufferWidth = Width;
    pp.BackBufferHeight = Height;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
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
        if (std::wstring_view(argv[3]) != L"9")
            throw std::runtime_error("Expected 9 or 9ex");
        auto create = reinterpret_cast<decltype(&Direct3DCreate9)>(GetProcAddress(system, "Direct3DCreate9"));
        if (!create || !(root.p = create(D3D_SDK_VERSION)))
            throw std::runtime_error("System Direct3D9 is unavailable");
        if (module) {
            auto wrap = reinterpret_cast<void(WINAPI *)(IDirect3D9 **)>(
                GetProcAddress(module, "FlyffMod_WrapDirect3D9"));
            if (!wrap)
                throw std::runtime_error("Missing D3D9 mod callback");
            wrap(&root.p);
        }
        check(root->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp,
                                 normal.out()),
              "create device");
        d = normal;
    }
    Resources resources(d, scene, extended.p != nullptr);
    using Clock = std::chrono::steady_clock;
    std::vector<double> cpu, wall;
    for (int i = 0; i < 224; i++) {
        const auto begin = Clock::now();
        frame(d, scene, resources, density);
        const auto submitted = Clock::now();
        resources.wait();
        const auto complete = Clock::now();
        if (i >= 32) {
            cpu.push_back(std::chrono::duration<double, std::milli>(submitted - begin).count());
            wall.push_back(std::chrono::duration<double, std::milli>(complete - begin).count());
        }
        if (i == 223)
            capture(d, argv[5]);
        check(d->Present(nullptr, nullptr, nullptr, nullptr), "present");
    }
    printf("{\"actors\":%zu,\"fans\":%zu,\"samples\":%zu,\"cpu50\":%.4f,\"cpu95\":%.4f,\"gpuComplete50\":%."
           "4f,\"gpuComplete95\":%.4f,\"gpuComplete99\":%.4f}\n",
           scene.actors.size(), scene.fans.size() * density, cpu.size(), percentile(cpu, .5),
           percentile(cpu, .95), percentile(wall, .5), percentile(wall, .95), percentile(wall, .99));
    return 0;
} catch (const std::exception &error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
