#include "effects.hpp"
#include "trees.hpp"
#include "sky_cycle.hpp"
#include "generated/terrain_cloud_art.hpp"
#include "state_guard.hpp"
#include <cstdio>
#include <cstring>
#include <array>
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
void Log(const char *s) {
    puts(s);
}
struct DepthCopyFixture {
    static void portable(DepthCopy &depth) { depth.portableOnly_ = true; }
};
struct SceneFXFixture {
    static void portable(SceneFX &fx) { DepthCopyFixture::portable(fx.depth_); }
    static UINT terrainDraws(const SceneFX &fx) { return fx.terrainDraws_; }
    static UINT actorDraws(const SceneFX &fx) { return fx.shadows_[1].draws; }
    static bool actorReady(const SceneFX &fx) { return fx.shadows_[1].ready && !fx.shadowFailed_; }
    static void skipFrames(SceneFX &fx) { fx.sceneryFrame_+=240; }
    static UINT shadowDraws(const SceneFX &fx) { return fx.shadows_[0].draws; }
    static int shadowCoverage(SceneFX &fx, IDirect3DDevice9 *d) {
        auto &map=fx.shadows_[0];
        Com<IDirect3DSurface9> read;
        if(!map.ready || FAILED(d->CreateOffscreenPlainSurface(map.size,map.size,D3DFMT_R32F,
                D3DPOOL_SYSTEMMEM,read.out(),nullptr)) ||
           FAILED(d->GetRenderTargetData(map.target.surface,read))) return -1;
        D3DLOCKED_RECT lock{};
        if(FAILED(read->LockRect(&lock,nullptr,D3DLOCK_READONLY))) return -1;
        int n=0;
        for(UINT y=0;y<map.size;++y) {
            const auto row=reinterpret_cast<const float *>(static_cast<const BYTE *>(lock.pBits)+y*lock.Pitch);
            for(UINT x=0;x<map.size;++x) n+=row[x]<.99f;
        }
        read->UnlockRect();
        return n;
    }
    static void occupyNativeSlots(SceneFX &fx) {
        fx.lights_=8;
        for (auto &color:fx.colors_) color[0]=color[1]=color[2]=0;
        for (auto &position:fx.positions_) position[3]=0;
    }
    static void puddleWater(SceneFX &fx, float water, float rain=0) {
        fx.puddles_.water=water;fx.puddleRain_=rain;
    }
    static void ageSources(SceneFX &fx, ULONGLONG milliseconds) {
        for(auto &source:fx.sources_) if(source.key) source.seen-=milliseconds;
    }
    static unsigned bulbs(const SceneFX &fx) { return fx.bulbCount_; }
    static void exhaustAtlasBudget(SceneFX &fx) { fx.emitterDraws_=96; }
    static unsigned sourceCount(const SceneFX &fx) {
        unsigned count=0;for(const auto &source:fx.sources_)count+=source.key!=0;return count;
    }
    static bool hasSkyBackdrop(const SceneFX &fx) {
        return fx.skyBackdrop_.texture.p != nullptr;
    }
    static float surfaceMaskMaximum(SceneFX &fx,IDirect3DDevice9 *d,unsigned channel=0) {
        Com<IDirect3DSurface9> read;
        if(FAILED(d->CreateOffscreenPlainSurface(fx.surfaceMask_.width,fx.surfaceMask_.height,
            fx.surfaceMask_.format,D3DPOOL_SYSTEMMEM,read.out(),nullptr)) ||
           FAILED(d->GetRenderTargetData(fx.surfaceMask_.surface,read)))return -1;
        D3DLOCKED_RECT lock{};if(FAILED(read->LockRect(&lock,nullptr,D3DLOCK_READONLY)))return -1;
        float maximum=0;
        for(UINT y=0;y<fx.surfaceMask_.height;++y)for(UINT x=0;x<fx.surfaceMask_.width;++x)
            maximum=std::max(maximum,((float *)((BYTE *)lock.pBits+y*lock.Pitch))[x*4+channel]);
        read->UnlockRect();return float(maximum);
    }
    static std::array<float, 3> sourcePosition(SceneFX &fx, IDirect3DDevice9 *d) {
        Com<IDirect3DSurface9> read;
        if (FAILED(d->CreateOffscreenPlainSurface(8, 4, D3DFMT_A16B16G16R16F, D3DPOOL_SYSTEMMEM, read.out(),
                                                  nullptr)) ||
            FAILED(d->GetRenderTargetData(fx.emitterPosition_[3].surface, read)))
            return {999, 999, 999};
        D3DLOCKED_RECT lock{};
        if (FAILED(read->LockRect(&lock, nullptr, D3DLOCK_READONLY)))
            return {999, 999, 999};
        auto half = [](unsigned h) {
            float v = (h & 1023) / 1024.f;
            int e = (h >> 10) & 31;
            return (h & 0x8000 ? -1.f : 1.f) * (e ? std::ldexp(1 + v, e - 15) : std::ldexp(v, -14));
        };
        auto *p = static_cast<unsigned short *>(lock.pBits);
        float weight = half(p[3]);
        std::array<float, 3> result{};
        for (int i = 0; i < 3; ++i)
            result[i] = half(p[i]) / std::max(.000001f, weight) + fx.sourceOrigin_[i];
        read->UnlockRect();
        return result;
    }
    static IDirect3DVertexShader9 *skyProgram(SceneFX &fx) {
        return fx.skyVS_;
    }
    static float lightMaximum(SceneFX &fx, IDirect3DDevice9 *d,
                              float expectedAlpha=-1,float *normalError=nullptr) {
        Com<IDirect3DSurface9> read;
        if (FAILED(d->CreateOffscreenPlainSurface(fx.localField_.width, fx.localField_.height,
                                                  D3DFMT_A16B16G16R16F, D3DPOOL_SYSTEMMEM, read.out(),
                                                  nullptr)) ||
            FAILED(d->GetRenderTargetData(fx.localField_.surface, read)))
            return -1;
        D3DLOCKED_RECT lock{};
        if (FAILED(read->LockRect(&lock, nullptr, D3DLOCK_READONLY)))
            return -1;
        auto half = [](unsigned h) {
            float v = (h & 1023) / 1024.f;
            int e = (h >> 10) & 31;
            return (h & 0x8000 ? -1.f : 1.f) * (e ? std::ldexp(1 + v, e - 15) : std::ldexp(v, -14));
        };
        auto energy=[&](UINT x,UINT y) {
            auto *pixel=(unsigned short *)((BYTE *)lock.pBits+y*lock.Pitch)+x*4;
            return half(pixel[0])+half(pixel[1])+half(pixel[2]);
        };
        float maximum = 0;
        unsigned normalSamples=0;
        for (UINT y = 0; y < fx.localField_.height; ++y)
            for (UINT x = 0; x < fx.localField_.width; ++x) {
                auto *p = (unsigned short *)((BYTE *)lock.pBits + y * lock.Pitch) + x * 4;
                maximum = std::max(maximum, half(p[0]) + half(p[1]) + half(p[2]));
                // MSAA silhouette samples may cover geometry outside the single-sample
                // material mask. Measure the plane's normal inside its lit interior.
                if(normalError && x>1 && y>1 && x+2<fx.localField_.width && y+2<fx.localField_.height &&
                   energy(x,y)>.05f && energy(x-2,y)>.05f && energy(x+2,y)>.05f &&
                   energy(x,y-2)>.05f && energy(x,y+2)>.05f) {
                    ++normalSamples;
                    *normalError=std::max(*normalError,std::abs(half(p[3])-expectedAlpha));
                }
            }
        if(normalError && normalSamples<100)*normalError=1;
        read->UnlockRect();
        return maximum;
    }
};
namespace {
UINT W = 640, H = 400;
std::vector<DWORD> Read(IDirect3DDevice9 *d) {
    Com<IDirect3DSurface9> rt, read, resolved;
    d->GetRenderTarget(0, rt.out());
    D3DSURFACE_DESC desc{};
    rt->GetDesc(&desc);
    IDirect3DSurface9 *source = rt;
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
        if (FAILED(d->CreateRenderTarget(W, H, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, resolved.out(),
                                         nullptr)) ||
            FAILED(d->StretchRect(rt, nullptr, resolved, nullptr, D3DTEXF_NONE)))
            return {};
        source = resolved;
    }
    if (FAILED(d->CreateOffscreenPlainSurface(W, H, desc.Format, D3DPOOL_SYSTEMMEM, read.out(), nullptr)) ||
        FAILED(d->GetRenderTargetData(source, read)))
        return {};
    D3DLOCKED_RECT l{};
    if (FAILED(read->LockRect(&l, nullptr, D3DLOCK_READONLY)))
        return {};
    std::vector<DWORD> out(W * H);
    for (UINT y = 0; y < H; ++y)
        memcpy(out.data() + y * W, (BYTE *)l.pBits + y * l.Pitch, W * 4);
    read->UnlockRect();
    return out;
}
bool Save(const std::vector<DWORD> &p, const wchar_t *path) {
    FILE *f = _wfopen(path, L"wb");
    if (!f)
        return false;
    BITMAPFILEHEADER h{};
    h.bfType = 0x4d42;
    h.bfOffBits = sizeof(h) + sizeof(BITMAPINFOHEADER);
    h.bfSize = h.bfOffBits + W * H * 4;
    BITMAPINFOHEADER i{};
    i.biSize = sizeof(i);
    i.biWidth = W;
    i.biHeight = -LONG(H);
    i.biPlanes = 1;
    i.biBitCount = 32;
    bool ok = fwrite(&h, 1, sizeof(h), f) == sizeof(h) && fwrite(&i, 1, sizeof(i), f) == sizeof(i) &&
              fwrite(p.data(), 4, p.size(), f) == p.size();
    fclose(f);
    return ok;
}
unsigned Difference(const std::vector<DWORD> &a, const std::vector<DWORD> &b) {
    unsigned n = 0;
    for (size_t i = 0; i < a.size(); ++i)
        n += a[i] != b[i];
    return n;
}
int Luma(DWORD p) {
    return int(p & 255) + int((p >> 8) & 255) + int((p >> 16) & 255);
}
unsigned ColorDifference(const std::vector<DWORD> &a,const std::vector<DWORD> &b) {
    // XRGB alpha is undefined; native MSAA resolves may round a channel by one.
    unsigned changed=0;
    for(size_t i=0;i<a.size();++i) {
        bool different=false;
        for(unsigned shift:{0u,8u,16u})
            different|=std::abs(int((a[i]>>shift)&255)-int((b[i]>>shift)&255))>1;
        changed+=different;
    }
    return changed;
}
// Optional local-asset verification reproduces the client's D3DX ARGB8 uploads.
// The shipping DLL has no D3DX dependency and no client artwork is copied into Git.
bool LoadMaterial(IDirect3DDevice9 *d,const wchar_t *path,Com<IDirect3DTexture9> &texture,D3DFORMAT format=D3DFMT_A8R8G8B8) {
    HMODULE module=LoadLibraryExW(L"d3dx9_43.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!module)return false;
    using Load=HRESULT(WINAPI *)(IDirect3DDevice9 *,LPCWSTR,UINT,UINT,UINT,DWORD,D3DFORMAT,
                                D3DPOOL,DWORD,DWORD,D3DCOLOR,void *,void *,IDirect3DTexture9 **);
    auto load=reinterpret_cast<Load>(GetProcAddress(module,"D3DXCreateTextureFromFileExW"));
    const bool ok=load && SUCCEEDED(load(d,path,0xffffffff,0xffffffff,1,0,format,
        D3DPOOL_MANAGED,1,1,0,nullptr,nullptr,texture.out()));
    FreeLibrary(module);return ok;
}
} // namespace
int main(int argc, char **argv) {
    {
        Settings s; s.puddles=true; s.puddleFillTime=10; s.puddleDryTime=20;
        puddle_detail::Accumulation a,b; a.update(s,1,0); b.update(s,1,0);
        for(unsigned i=1;i<=50;++i)a.update(s,1,i*100);
        for(unsigned i=1;i<=5;++i)b.update(s,1,i*1000);
        CHECK(std::abs(a.water-.5f)<.00001f && std::abs(a.water-b.water)<.00001f);
        a.update(s,0,6000); CHECK(std::abs(a.water-.45f)<.00001f);
        a.update(s,.25f,7000); CHECK(std::abs(a.water-.475f)<.00001f);
        a.update(s,1,8000,false); CHECK(std::abs(a.water-.475f)<.00001f);
        s.enabled=false; a.update(s,1,9000); CHECK(std::abs(a.water-.475f)<.00001f);
        s.enabled=true; a.update(s,1,999000); CHECK(std::abs(a.water-.575f)<.00001f);
        s.puddles=false; a.update(s,1,1000000); CHECK(a.water==0);
        s.puddles=true;s.language=Language::Russian;s.puddleCoverage=.8f;s.puddleGrass=.2f;
        CHECK(s.save(L"build/puddle-settings.ini"));Settings loaded;CHECK(loaded.load(L"build/puddle-settings.ini"));
        CHECK(loaded.puddles && loaded.puddleCoverage==.8f && loaded.puddleGrass==.2f);
        loaded.puddleSize=100;loaded.puddleDryTime=-5;loaded.sanitize();
        CHECK(loaded.puddleSize==12 && loaded.puddleDryTime==5);
        loaded.resetSceneSection(17);CHECK(loaded.puddles && loaded.puddleCoverage==Settings{}.puddleCoverage &&
            loaded.language==Language::Russian);
        DeleteFileW(L"build/puddle-settings.ini");
    }
    const bool lightBenchmark=argc>1&&!strcmp(argv[1],"--light-benchmark");
    const bool surfaceBenchmark=argc>1 && !strcmp(argv[1],"--surface-benchmark");
    bool nativeResolution=false;
    for(int i=1;i<argc;++i)if(!strcmp(argv[i],"--absolute-world"))nativeResolution=true;
    if(surfaceBenchmark || lightBenchmark || nativeResolution){W=1920;H=1080;}
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FENBSceneFixture";
    RegisterClassW(&wc);
    HWND window = CreateWindowW(wc.lpszClassName, L"Scene FX fixture", WS_OVERLAPPEDWINDOW, 0, 0, W, H,
                                nullptr, nullptr, wc.hInstance, nullptr);
    Com<IDirect3D9> root;
    root.p = Direct3DCreate9(D3D_SDK_VERSION);
    CHECK(root.p);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.hDeviceWindow = window;
    pp.BackBufferWidth = W;
    pp.BackBufferHeight = H;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24X8;
    bool surfaceOnly=nativeResolution,vegetationOnly=false;
    for(int i=1;i<argc;++i) {
        if(!strcmp(argv[i],"--depth16"))pp.AutoDepthStencilFormat=D3DFMT_D16;
        if(!strcmp(argv[i],"--msaa"))pp.MultiSampleType=D3DMULTISAMPLE_8_SAMPLES;
        if(!strcmp(argv[i],"--surface-tests"))surfaceOnly=true;
        if(!strcmp(argv[i],"--vegetation-tests"))vegetationOnly=true;
    }
    Com<IDirect3DDevice9> d;
    CHECK(SUCCEEDED(
        root->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, d.out())));
    D3DMATRIX id{};
    id._11 = id._22 = id._33 = id._44 = 1;
    D3DMATRIX view{};
    view._11 = 1;
    view._22 = .9486833f;
    view._23 = -.3162278f;
    view._32 = .3162278f;
    view._33 = .9486833f;
    view._42 = -1.264911f;
    view._43 = 8.854377f;
    view._44 = 1;
    D3DMATRIX projection{};
    projection._11 = 1.1f;
    projection._22 = 1.76f;
    projection._33 = 200 / 199.9f;
    projection._34 = 1;
    projection._43 = -.1f * 200 / 199.9f;
    Effects fx(d);
    TreeFX trees(d);
    IDirect3DTexture9 *canopy=nullptr;
    DWORD canopyAlpha=0;
    bool canopyReference=false,canopyGuard=false,constantFade=false;
    Settings settings;
    settings.bloom = settings.color = false;
    Com<IDirect3DTexture9> emitter;
    CHECK(SUCCEEDED(d->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, emitter.out(), nullptr)));
    D3DLOCKED_RECT lock{};
    CHECK(SUCCEEDED(emitter->LockRect(0, &lock, nullptr, 0)));
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x)
            *reinterpret_cast<DWORD *>((BYTE *)lock.pBits + y * lock.Pitch + x * 4) = 0xffffa040;
    emitter->UnlockRect(0);
    DWORD tag = lightBenchmark?257:1;
    emitter->SetPrivateData(EmitterTag, &tag, 4, 0); // Synthetic recognized source.
    bool character = false, fullNativeLights = false, glowDetail = false;
    Com<IDirect3DTexture9> darkonPost;
    bool showPost=false, busyAtlas=false;
    unsigned postTriangles=582, placements=1;
    Com<IDirect3DTexture9> streetPost;
    auto fixtureMaterial=[&](DWORD type) {
        if(FAILED(d->CreateTexture(2,2,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,streetPost.out(),nullptr)))return false;
        DWORD fixture=257|(type<<16);
        return SUCCEEDED(streetPost->SetPrivateData(EmitterTag,&fixture,4,0));
    };
    float clockMinutes=-1;
    bool alphaWindow = false;
    bool emit = false, nativePoint = true, occluded = false, foreground = false;
    float cameraYaw = 0, cameraHeight = 4, cameraRadius=12;
    bool cameraOrbit = false;
    bool planeOnly = false, moonBackdrop = false;
    bool grassCard = false, grassDepthGuard = true, grassBlend = true, grassWrites = true;
    DWORD grassAlpha = 0;
    DWORD grassAlphaTest=TRUE,grassAlphaFunc=D3DCMP_ALWAYS,grassAlphaRef=0;
    bool grassLateGround=false,grassLegacyNoDepth=false;
    Com<IDirect3DTexture9> nativeGrass;
    CHECK(SUCCEEDED(d->CreateTexture(2,2,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,nativeGrass.out(),nullptr)));
    CHECK(SUCCEEDED(nativeGrass->LockRect(0,&lock,nullptr,0)));
    for(int y=0;y<2;++y)for(int x=0;x<2;++x)
        ((DWORD *)((BYTE *)lock.pBits+y*lock.Pitch))[x]=0xff609020;
    nativeGrass->UnlockRect(0);
    DWORD grassTag=1024;
    nativeGrass->SetPrivateData(EmitterTag,&grassTag,4,0);
    bool nativeFogScene = false, horizonCube = false, hostilePostState = false, swapHudDepth = false;
    bool terrainCloud = false, recognizeTerrainCloud = true;
    IDirect3DTexture9 *nativeSizeCloud = nullptr;
    float terrainCloudPhase = 0;
    struct CloudVertex { float x, y, z, nx, ny, nz; DWORD color; float u, v; };
    constexpr DWORD cloudOpacity = 0xd6ffffff;
    const CloudVertex cloudSheet[] = {
        {-140, -2, -4, 0, 1, 0, cloudOpacity, 0, 0}, {140, -2, -4, 0, 1, 0, cloudOpacity, 9, 0},
        {-140, -2, 240, 0, 1, 0, cloudOpacity, 0, 9}, {140, -2, 240, 0, 1, 0, cloudOpacity, 9, 9}
    };
    Com<IDirect3DVertexBuffer9> cloudVertices;
    CHECK(SUCCEEDED(d->CreateVertexBuffer(sizeof(cloudSheet), D3DUSAGE_WRITEONLY, 0x152,
                                          D3DPOOL_MANAGED, cloudVertices.out(), nullptr)));
    void *cloudData = nullptr;
    CHECK(SUCCEEDED(cloudVertices->Lock(0, 0, &cloudData, 0)));
    memcpy(cloudData, cloudSheet, sizeof(cloudSheet));
    cloudVertices->Unlock();
    Com<IDirect3DTexture9> cloudArt;
    CHECK(SUCCEEDED(d->CreateTexture(32, 32, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, cloudArt.out(), nullptr)));
    CHECK(SUCCEEDED(cloudArt->LockRect(0, &lock, nullptr, 0)));
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            float cloud = .5f + .25f * std::sin(x * .19635f) * std::cos(y * .3927f)
                              + .16f * std::cos((x + y) * .58905f);
            DWORD v = DWORD(cloud * 255);
            ((DWORD *)((BYTE *)lock.pBits + y * lock.Pitch))[x] = D3DCOLOR_ARGB(221, v, v, v);
        }
    cloudArt->UnlockRect(0);
    Com<IDirect3DTexture9> nativeCloudArt;
    Com<IDirect3DTexture9> singleLevelCloudArt;
    const auto createCloudArt = [&](UINT levels, IDirect3DTexture9 **texture) {
        if (FAILED(d->CreateTexture(256, 256, levels, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, texture, nullptr)))
            return false;
        for (UINT level = 0; level < levels; ++level) {
            if (FAILED((*texture)->LockRect(level, &lock, nullptr, 0)))
                return false;
            const UINT blocks = std::max(1u, (256u >> level) / 4);
            for (UINT y = 0; y < blocks; ++y)
                for (UINT x = 0; x < blocks; ++x) {
                    const uint64_t opaqueWhite = 0x0000ffff;
                    memcpy(static_cast<BYTE *>(lock.pBits) + y * lock.Pitch + x * 8, &opaqueWhite, 8);
                }
            if (FAILED((*texture)->UnlockRect(level)))
                return false;
        }
        return true;
    };
    CHECK(createCloudArt(9, nativeCloudArt.out()));
    CHECK(createCloudArt(1, singleLevelCloudArt.out()));
    Com<IDirect3DCubeTexture9> fogSky;
    CHECK(SUCCEEDED(d->CreateCubeTexture(4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
                                       fogSky.out(), nullptr)));
    for (UINT face = 0; face < 6; ++face) {
        D3DLOCKED_RECT skyLock{};
        CHECK(SUCCEEDED(fogSky->LockRect(D3DCUBEMAP_FACES(face), 0, &skyLock, nullptr, 0)));
        for (UINT y = 0; y < 4; ++y)
            for (UINT x = 0; x < 4; ++x)
                ((DWORD *)((BYTE *)skyLock.pBits + y * skyLock.Pitch))[x] =
                    face == D3DCUBEMAP_FACE_POSITIVE_Y ? 0xff3070cc : 0xffb06030;
        fogSky->UnlockRect(D3DCUBEMAP_FACES(face), 0);
    }
    int moonShift = 0;
    float emitterFade = 1;
    DWORD solidColor = 0xff303030;
    auto disableEffect = [&](int group) {
        settings.resetSceneSection(group);
        switch (group) {
        case 0:
            settings.ssao = false;
            break;
        case 1:
            settings.sunRays = false;
            break;
        case 3:
            settings.fog = false;
            break;
        case 4:
            settings.dof = false;
            break;
        case 5:
            settings.adaptation = false;
            break;
        case 6:
            settings.localLighting = false;
            break;
        case 8:
            settings.fxaa = false;
            break;
        }
    };
    bool darkScene = false, balanceScene = false;
    unsigned farEmitters = 0;
    float emitterJitter = 0;
    std::array<float, 3> sceneOffset{};
    // Native building light maps can leave stage 1 selecting the unchanged stage-0 result.
    DWORD emitterStage1 = D3DTOP_DISABLE, emitterStage1Argument = D3DTA_CURRENT;
    bool surfaceFixture = false, surfaceGrass = false, atlasGrass = false, surfacePattern = false;
    unsigned surfaceTiles=1, surfaceUnknownTiles=0, surfaceLayers=1;
    bool surfaceBuffered=true, surfaceBlend=false, modulatedLayer=false, surfaceBadNormals=false, surfaceGradient=false;
    bool bridgeUV=false;
    bool surfaceInvisibleLayer=false, surfaceTerrainAlpha=false, surfaceModel=false;
    Com<IDirect3DVertexBuffer9> mirrorWall;
    bool buriedPaving=false, raisedTrim=false, flarisPaving=false, splitPaving=false;
    Com<IDirect3DTexture9> mirrorRed;
    bool extraCaster=false,terrainCaster=false,attachmentCaster=false;
    Com<IDirect3DIndexBuffer9> casterIndices;
    Com<IDirect3DVertexBuffer9> skinVertices;
    Com<IDirect3DVertexDeclaration9> skinLayout;
    float shadowSlope=0;
    bool pavingChecker=false, selfShadow=false;
    bool absoluteWorldVertices=false;
    float absoluteWorldStep=1;
    float surfaceDepthBias=0, surfaceSlopeBias=0;
    bool surfaceVerticesReady=false, surfaceVerticesGrass=false;
    Com<IDirect3DVertexBuffer9> surfaceVertices;
    Com<IDirect3DTexture9> paving;
    CHECK(SUCCEEDED(d->CreateTexture(2,2,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,paving.out(),nullptr)));
    CHECK(SUCCEEDED(paving->LockRect(0,&lock,nullptr,0)));
    for(int y=0;y<2;++y)for(int x=0;x<2;++x)
        ((DWORD *)((BYTE *)lock.pBits+y*lock.Pitch))[x]=0xff808080;
    paving->UnlockRect(0);
    DWORD pavingTag=32;
    paving->SetPrivateData(EmitterTag,&pavingTag,4,0);
    Com<IDirect3DTexture9> unknownPaving;
    CHECK(SUCCEEDED(d->CreateTexture(2,2,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,unknownPaving.out(),nullptr)));
    DWORD unknownPavingTag=4;unknownPaving->SetPrivateData(EmitterTag,&unknownPavingTag,4,0);
    Com<IDirect3DTexture9> surfaceCoverage;
    CHECK(SUCCEEDED(d->CreateTexture(32,32,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,surfaceCoverage.out(),nullptr)));
    auto setSurfaceCoverage=[&](BYTE alpha) {
        D3DLOCKED_RECT coverage{};if(FAILED(surfaceCoverage->LockRect(0,&coverage,nullptr,0)))return false;
        for(int y=0;y<32;++y)for(int x=0;x<32;++x)
            ((DWORD*)((BYTE*)coverage.pBits+y*coverage.Pitch))[x]=
                (DWORD(surfaceGradient && alpha?1+(x+3*y)%alpha:alpha)<<24)|0xffffff;
        surfaceCoverage->UnlockRect(0);return true;
    };
    CHECK(setSurfaceCoverage(255));
    Com<IDirect3DTexture9> transparentCoverage;
    CHECK(SUCCEEDED(d->CreateTexture(1,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,transparentCoverage.out(),nullptr)));
    CHECK(SUCCEEDED(transparentCoverage->LockRect(0,&lock,nullptr,0)));
    *(DWORD*)lock.pBits=0xffffff;transparentCoverage->UnlockRect(0);
    struct Vertex {
        float x, y, z;
        DWORD color;
    };
    Com<IDirect3DTexture9> grassMask,mistMask;
    Settings::Weather weather = Settings::Weather::None;
    bool weatherReplaced = false;
    ULONGLONG weatherTick = 0;
    auto render = [&](bool solid = false) {
        fx.sceneFX().beginFrame(flarisPaving,clockMinutes,weatherTick);
        d->SetVertexShader(nullptr);
        d->SetPixelShader(nullptr);
        d->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
        auto sceneWorld = id;
        for (int axis = 0; axis < 3; ++axis) sceneWorld.m[3][axis] = sceneOffset[axis];
        d->SetTransform(D3DTS_WORLD, &sceneWorld);
        D3DMATRIX currentView = view;
        if (cameraYaw != 0 || cameraOrbit) {
            // Orbit around the receiver while keeping the world and emissive geometry fixed.
            float ex = std::sin(cameraYaw) * cameraRadius, ez = 4 - std::cos(cameraYaw) * cameraRadius;
            float zx = -ex, zy = -cameraHeight, zz = 4 - ez;
            float length = std::sqrt(zx * zx + zy * zy + zz * zz);
            zx /= length;
            zy /= length;
            zz /= length;
            float xx = zz, xz = -zx;
            length = std::sqrt(xx * xx + xz * xz);
            xx /= length;
            xz /= length;
            float yx = zy * xz, yy = zz * xx - zx * xz, yz = -zy * xx;
            currentView = {xx,
                           yx,
                           zx,
                           0,
                           0,
                           yy,
                           zy,
                           0,
                           xz,
                           yz,
                           zz,
                           0,
                           -ex * xx - ez * xz,
                           -ex * yx - cameraHeight * yy - ez * yz,
                           -ex * zx - cameraHeight * zy - ez * zz,
                           1};
        }
        for (int axis = 0; axis < 3; ++axis)
            for (int component = 0; component < 3; ++component)
                currentView.m[3][axis] -= sceneOffset[component] * currentView.m[component][axis];
        d->SetTransform(D3DTS_VIEW, &currentView);
        d->SetTransform(D3DTS_PROJECTION, &projection);
        d->SetRenderState(D3DRS_ZENABLE, TRUE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        d->SetRenderState(D3DRS_LIGHTING, FALSE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        DWORD depthBias=0;memcpy(&depthBias,&surfaceDepthBias,4);
        d->SetRenderState(D3DRS_DEPTHBIAS,depthBias);
        DWORD slopeBias=0;memcpy(&slopeBias,&surfaceSlopeBias,4);
        d->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS,slopeBias);
        d->SetRenderState(D3DRS_FOGENABLE, FALSE);
        if (nativeFogScene) {
            float start = 0, end = 30; DWORD startBits = 0, endBits = 0;
            memcpy(&startBits, &start, 4); memcpy(&endBits, &end, 4);
            d->SetRenderState(D3DRS_FOGENABLE, TRUE);
            d->SetRenderState(D3DRS_FOGTABLEMODE, D3DFOG_NONE);
            d->SetRenderState(D3DRS_FOGVERTEXMODE, D3DFOG_LINEAR);
            d->SetRenderState(D3DRS_RANGEFOGENABLE, FALSE);
            d->SetRenderState(D3DRS_FOGSTART, startBits);
            d->SetRenderState(D3DRS_FOGEND, endBits);
            d->SetRenderState(D3DRS_FOGCOLOR, 0xffb06030);
        }
        d->SetTexture(0, nullptr);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        D3DLIGHT9 sun{};
        sun.Type = D3DLIGHT_DIRECTIONAL;
        sun.Direction = {-.1f, -.1f, -1};
        sun.Diffuse = darkScene ? D3DCOLORVALUE{.04f, .04f, .06f, 1} : D3DCOLORVALUE{.8f, .75f, .65f, 1};
        d->SetLight(0, &sun);
        d->LightEnable(0, TRUE);
        d->SetRenderState(D3DRS_AMBIENT, darkScene ? 0x08080c : 0x303030);
        D3DLIGHT9 light{};
        light.Type = D3DLIGHT_POINT;
        light.Position = {sceneOffset[0], 3 + sceneOffset[1], 10 + sceneOffset[2]};
        light.Diffuse = {2, .8f, .2f, 1};
        light.Range = 12;
        light.Attenuation0 = 1;
        d->SetLight(1, &light);
        d->LightEnable(1, nativePoint);
        d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,
                 solid ? solidColor : (balanceScene ? 0xff101827 : 0xff8faec4), 1, 0);
        if(moonBackdrop) {
            D3DRECT moon{LONG(W/2-30+moonShift),50,LONG(W/2+30+moonShift),110};
            d->Clear(1,&moon,D3DCLEAR_TARGET,0xffd0e8ff,1,0);
        }
        if (swapHudDepth) {
            Com<IDirect3DSurface9> world;
            if (FAILED(d->GetDepthStencilSurface(world.out())) ||
                FAILED(d->SetDepthStencilSurface(nullptr))) return false;
            fx.sceneFX().observe(settings);
            if (FAILED(d->SetDepthStencilSurface(world))) return false;
        }
        fx.sceneFX().observe(settings);
        if (character) {
            if (fullNativeLights) SceneFXFixture::occupyNativeSlots(fx.sceneFX());
            CharacterLight glow{{}, {0, .35f, 1}, CharacterLight::intensity(20,1), 7};
            for (int i=0;i<3;++i)
                glow.position[i] = (sceneOffset[0]-2)*currentView.m[0][i]+(sceneOffset[1]+1.1f)*currentView.m[1][i]+
                                   (sceneOffset[2]+2)*currentView.m[2][i]+currentView.m[3][i];
            fx.sceneFX().addCharacterLight(glow);
            fx.sceneFX().addCharacterLight(glow);
        }
        if (horizonCube)
            fx.sceneFX().skyEnvironment(fogSky);
        if (FAILED(d->BeginScene()))
            return false;
        std::vector<Vertex> lateGround;
        if (!solid) {
            std::vector<Vertex> floor;
            for (int z = -5; z < 100; ++z)
                for (int x = -15; x < 15; ++x) {
                    DWORD c = darkScene ? 0xff25211c : ((x + z) & 1 ? 0xff7c725a : 0xffb2a581);
                    if(planeOnly && !pavingChecker)c=0xff808080;
                    for (auto v : std::initializer_list<Vertex>{{float(x), 0, float(z), c},
                                                                {float(x), 0, float(z + 1), c},
                                                                {float(x + 1), 0, float(z), c},
                                                                {float(x + 1), 0, float(z), c},
                                                                {float(x), 0, float(z + 1), c},
                                                                {float(x + 1), 0, float(z + 1), c}})
                    {
                        v.y+=shadowSlope*v.x;
                        if(absoluteWorldVertices){v.x=v.x*absoluteWorldStep+sceneOffset[0];v.y+=sceneOffset[1];v.z=v.z*absoluteWorldStep+sceneOffset[2];}
                        floor.push_back(v);
                    }
                }
            if(absoluteWorldVertices)d->SetTransform(D3DTS_WORLD,&id);
            d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, UINT(floor.size() / 3), floor.data(), sizeof(Vertex));
            if (splitPaving) {
                for (auto &v : floor) {
                    v.x = std::min(v.x, 0.f);
                    v.y += .2f;
                }
                d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, UINT(floor.size()/3), floor.data(), sizeof(Vertex));
            }
            if(grassLateGround)lateGround=floor;
            if(surfaceFixture) {
                struct PavingVertex {float x,y,z,nx,ny,nz,u,v,u1,v1;};
                std::vector<PavingVertex> maskFloor;
                for(const auto &v:floor)maskFloor.push_back({v.x,v.y,v.z,surfaceBadNormals && v.x>0?.3f:0.f,1,0,
                    atlasGrass?.9f:bridgeUV?.12f:.3f,atlasGrass?.77f:.3f,v.x*.12f,v.z*.12f});
                d->SetFVF(surfaceModel?0x112:0x212); d->SetTexture(0,paving);
                if(surfaceTerrainAlpha)d->SetRenderState(D3DRS_ALPHATESTENABLE,TRUE);
                if(surfaceBlend) {
                    d->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
                    d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
                    d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
                    d->SetTexture(1,surfaceCoverage);
                    d->SetRenderState(D3DRS_ZWRITEENABLE,!modulatedLayer);
                    d->SetTextureStageState(1,D3DTSS_ALPHAOP,modulatedLayer?D3DTOP_MODULATE:D3DTOP_SELECTARG1);
                    d->SetTextureStageState(1,D3DTSS_ALPHAARG2,D3DTA_CURRENT);
                    d->SetTextureStageState(1,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
                    d->SetTextureStageState(1,D3DTSS_TEXCOORDINDEX,1);
                    d->SetTextureStageState(1,D3DTSS_TEXTURETRANSFORMFLAGS,0);
                }
                if(surfaceBuffered) {
                    if(!surfaceVertices.p && FAILED(d->CreateVertexBuffer(UINT(maskFloor.size()*sizeof(PavingVertex)),
                        D3DUSAGE_WRITEONLY,0x212,D3DPOOL_MANAGED,surfaceVertices.out(),nullptr)))return false;
                    if(!surfaceVerticesReady || surfaceVerticesGrass!=atlasGrass) {
                        void *data=nullptr;
                        if(FAILED(surfaceVertices->Lock(0,0,&data,0)))return false;
                        memcpy(data,maskFloor.data(),maskFloor.size()*sizeof(PavingVertex));surfaceVertices->Unlock();
                        surfaceVerticesReady=true;surfaceVerticesGrass=atlasGrass;
                    }
                    d->SetStreamSource(0,surfaceVertices,0,sizeof(PavingVertex));
                }
                for(unsigned layer=0;layer<surfaceLayers;++layer)for(unsigned tile=0;tile<surfaceTiles;++tile) {
                    const UINT first=UINT(maskFloor.size()/3)*tile/surfaceTiles;
                    const UINT end=UINT(maskFloor.size()/3)*(tile+1)/surfaceTiles;
                    fx.sceneFX().captureSurface(settings,[&] {
                        return surfaceBuffered?d->DrawPrimitive(D3DPT_TRIANGLELIST,first*3,end-first):
                            d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,end-first,maskFloor.data()+first*3,sizeof(PavingVertex));
                    },surfaceBuffered?SurfaceDraw{D3DPT_TRIANGLELIST,first*3,end-first}:SurfaceDraw{});
                }
                if (splitPaving) {
                    // The plaza is a raised rigid mesh over the buffered street.
                    d->SetFVF(0x112);
                    fx.sceneFX().captureSurface(settings,[&] {
                        return d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,UINT(maskFloor.size()/3),
                                                  maskFloor.data(),sizeof(PavingVertex));
                    });
                }
                if(buriedPaving || raisedTrim) {
                    // A later UP submission forces a batch boundary. Either a
                    // buried patch or narrow raised trim covers the centre tap.
                    for(auto &v:maskFloor) {
                        v.y+=buriedPaving?-3.f:.35f;
                        if(raisedTrim)v.x*=.035f;
                    }
                    fx.sceneFX().captureSurface(settings,[&] {
                        return d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,UINT(maskFloor.size()/3),
                                                  maskFloor.data(),sizeof(PavingVertex));
                    });
                }
                if(surfaceInvisibleLayer) {
                    // A zero-alpha layer at another height must not replace the receiver.
                    for(auto &v:maskFloor)v.y-=.5f;
                    d->SetTexture(0,unknownPaving);d->SetTexture(1,transparentCoverage);
                    fx.sceneFX().captureSurface(settings,[&] {
                        return d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,UINT(maskFloor.size()/3),maskFloor.data(),sizeof(PavingVertex));
                    });
                    d->SetTexture(0,paving);d->SetTexture(1,surfaceCoverage);
                }
                if(surfaceUnknownTiles) {
                    d->SetTexture(0,unknownPaving);
                    const UINT triangles=UINT(maskFloor.size()/3);
                    for(unsigned tile=0;tile<surfaceUnknownTiles;++tile) {
                        const UINT first=triangles*tile/surfaceUnknownTiles;
                        const UINT end=triangles*(tile+1)/surfaceUnknownTiles;
                        fx.sceneFX().captureSurface(settings,[&] {
                            return surfaceBuffered?d->DrawPrimitive(D3DPT_TRIANGLELIST,first*3,end-first):
                                d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,end-first,maskFloor.data()+first*3,sizeof(PavingVertex));
                        },surfaceBuffered?SurfaceDraw{D3DPT_TRIANGLELIST,first*3,end-first}:SurfaceDraw{});
                    }
                    d->SetTexture(0,paving);
                }
                if(surfaceGrass) {
                    // An opaque grass layer on the same depth plane must erase paving response.
                    DWORD unknown=4;paving->SetPrivateData(EmitterTag,&unknown,4,0);
                    d->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
                    d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
                    d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
                    fx.sceneFX().captureSurface(settings,[&] {
                        return d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,UINT(maskFloor.size()/3),maskFloor.data(),sizeof(PavingVertex));
                    });
                    paving->SetPrivateData(EmitterTag,&pavingTag,4,0);
                    d->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
                }
                if(surfaceBlend) {
                    d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
                    d->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
                    d->SetTexture(1,nullptr);d->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_DISABLE);
                }
                d->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);
                if (mirrorWall.p) {
                    // This red mesh is absent from the source image. Only the
                    // reflected camera can contribute red to the paving.
                    d->SetTexture(0,mirrorRed);
                    d->SetFVF(0x112);
                    d->SetStreamSource(0,mirrorWall,0,32);
                    if (selfShadow) {
                        d->SetStreamSource(0,surfaceVertices,0,sizeof(PavingVertex));
                        fx.sceneFX().captureShadow(settings,{D3DPT_TRIANGLELIST,0,UINT(maskFloor.size()/3)},false,0x112);
                    } else {
                        fx.sceneFX().captureShadow(settings,{D3DPT_TRIANGLELIST,0,2},false,0x112);
                    }
                    if(terrainCaster) {
                        // Two spans in one patch, repeated for each material.
                        d->SetIndices(casterIndices);
                        for(int layer=0;layer<2;++layer) for(UINT first:{0u,3u})
                            fx.sceneFX().captureShadow(settings,{D3DPT_TRIANGLELIST,first,1,0,6,0,true},false,0x212);
                    }
                    if(attachmentCaster) {
                        auto &scene=fx.sceneFX();
                        const SurfaceDraw tri{D3DPT_TRIANGLELIST,0,1,0,3,0,true};
                        auto gear=sceneWorld;
                        gear._41+=.4f;gear._42+=1;gear._43+=4;
                        d->SetIndices(casterIndices);
                        d->SetTransform(D3DTS_WORLD,&gear);
                        scene.captureShadow(settings,tri,false,0x112);
                        // Skin origin on the view axis. Test both sides of the
                        // skin draw and a stale fixed-function world matrix.
                        d->SetVertexDeclaration(skinLayout);
                        d->SetStreamSource(0,skinVertices,0,44);
                        const float depth=std::hypot(cameraRadius,cameraHeight);
                        float placement[4][4]{};
                        placement[0][3]=projection._31*depth;
                        placement[1][3]=projection._32*depth;
                        placement[3][3]=depth;
                        d->SetVertexShaderConstantF(84,placement[0],4);
                        scene.captureShadow(settings,tri,true,0);
                        d->SetFVF(0x112);
                        d->SetStreamSource(0,mirrorWall,0,32);
                        gear._41-=.8f;
                        d->SetTransform(D3DTS_WORLD,&gear);
                        scene.captureShadow(settings,tri,false,0x112);
                        d->SetTransform(D3DTS_WORLD,&sceneWorld);
                    }
                    if(extraCaster) {
                        auto edge=sceneWorld;
                        edge._41+=11;
                        d->SetTransform(D3DTS_WORLD,&edge);
                        fx.sceneFX().captureShadow(settings,{D3DPT_TRIANGLELIST,0,2},false,0x112);
                        d->SetTransform(D3DTS_WORLD,&sceneWorld);
                    }
                    fx.sceneFX().captureScenery(settings,{D3DPT_TRIANGLELIST,0,2},0x112);
                    fx.sceneFX().flushSurfaces();
                    if (fx.sceneFX().pendingSurfaces()) return false;
                }
                d->SetFVF(D3DFVF_XYZ|D3DFVF_DIFFUSE);d->SetTexture(0,nullptr);
            }
            d->SetTransform(D3DTS_WORLD,&sceneWorld);
            Vertex wall[] = {{-2, 0, 18, 0xff948674},
                             {2, 0, 18, 0xff948674},
                             {-2, 7, 18, 0xff948674},
                             {2, 7, 18, 0xff948674}};
            if (balanceScene)
                for (auto &v : wall)
                    v.color = 0xffc0c0c0;
            if (surfaceFixture)
                for (auto &v : wall) v.color=0xff2060d0;
            if(!planeOnly) {
                if(surfacePattern)for(int stripe=0;stripe<12;++stripe) {
                    const float left=-2+stripe/3.f,right=left+1/3.f;
                    const DWORD color=stripe&1?0xff1030e0:0xffd0a030;
                    Vertex band[]={{left,0,18,color},{right,0,18,color},{left,7,18,color},{right,7,18,color}};
                    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,band,sizeof(Vertex));
                }else d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, wall, sizeof(Vertex));
            }
            if (foreground) {
                Vertex character[] = {{-.35f, 0, 3, 0xff506070},
                                      {.35f, 0, 3, 0xff506070},
                                      {-.35f, 2, 3, 0xff506070},
                                      {.35f, 2, 3, 0xff506070}};
                d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, character, sizeof(Vertex));
            }
        }
        if (glowDetail) {
            // Alternating one-pixel blades and ground of identical colour
            // isolate variation in the lighting from the material itself.
            auto strip=[&](LONG left,LONG top,LONG right,LONG bottom,float z) {
                D3DRECT rect{left,top,right,bottom};
                return SUCCEEDED(d->Clear(1,&rect,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xff484848,
                                           projection._33+projection._43/z,0));
            };
            if(!strip(188,150,316,262,10.4f))return false;
            for(int x=188;x<316;x+=2)
                if(!strip(x,212,x+1,262,9.95f))return false;
            // A narrow foreground object outside the light radius.
            if(!strip(260,150,261,262,3.f))return false;
        }
        if (grassCard) {
            // Native proximity fade can blend invisible cards while still writing depth.
            struct G {float x,y,z;DWORD color;float u,v;};
            const DWORD color=(grassAlpha<<24)|0xffffff;
            G card[]={{-3,0,6,color,0,1},{3,0,6,color,1,1},
                      {-3,3,6,color,0,0},{3,3,6,color,1,0}};
            d->SetFVF(0x142);d->SetTexture(0,nativeGrass);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE,grassBlend);
            d->SetRenderState(D3DRS_ZWRITEENABLE,grassWrites);
            d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
            d->SetRenderState(D3DRS_ALPHATESTENABLE,grassAlphaTest);
            d->SetRenderState(D3DRS_ALPHAFUNC,grassAlphaFunc);
            d->SetRenderState(D3DRS_ALPHAREF,grassAlphaRef);
            d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
            d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
            d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_MODULATE);
            d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
            d->SetTextureStageState(0,D3DTSS_ALPHAARG2,D3DTA_DIFFUSE);
            if(grassDepthGuard)fx.sceneFX().beginGrassDepth(settings);
            DWORD writes=1;d->GetRenderState(D3DRS_ZWRITEENABLE,&writes);
            if(writes!=DWORD(grassWrites))return false;
            const bool clipped=grassDepthGuard&&grassWrites&&grassBlend&&(settings.ssao||settings.grass)&&(grassTag&1024)&&
                (!grassAlphaTest||grassAlphaFunc==D3DCMP_ALWAYS||(grassAlphaFunc==D3DCMP_GREATEREQUAL&&!grassAlphaRef));
            DWORD activeTest=0,activeFunc=0,activeRef=0;
            d->GetRenderState(D3DRS_ALPHATESTENABLE,&activeTest);d->GetRenderState(D3DRS_ALPHAFUNC,&activeFunc);
            d->GetRenderState(D3DRS_ALPHAREF,&activeRef);
            if(clipped&&(activeTest!=TRUE||activeFunc!=D3DCMP_GREATER||activeRef!=0))return false;
            if(grassLegacyNoDepth)d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
            if(FAILED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,card,sizeof(G))))return false;
            if(grassLegacyNoDepth)d->SetRenderState(D3DRS_ZWRITEENABLE,grassWrites);
            fx.sceneFX().endGrassDepth();
            d->GetRenderState(D3DRS_ZWRITEENABLE,&writes);if(writes!=DWORD(grassWrites))return false;
            DWORD test=0,func=0,ref=0;
            d->GetRenderState(D3DRS_ALPHATESTENABLE,&test);d->GetRenderState(D3DRS_ALPHAFUNC,&func);
            d->GetRenderState(D3DRS_ALPHAREF,&ref);
            if(test!=grassAlphaTest||func!=grassAlphaFunc||ref!=grassAlphaRef)return false;
            d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
            d->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);
            d->SetTexture(0,nullptr);d->SetFVF(D3DFVF_XYZ|D3DFVF_DIFFUSE);
            d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE);
            if(grassLateGround){
                // Terrain submitted after a native card must still fail depth
                // where its visible blades already wrote nearer depth.
                if(FAILED(d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,UINT(lateGround.size()/3),lateGround.data(),sizeof(Vertex))))return false;
            }
        }
        if (showPost) {
            // Native 0x112 opaque submeshes, without any translucent beam or halo.
            StateGuard state(d);
            d->SetFVF(0x112);
            d->SetTexture(0,streetPost.p?streetPost.p:darkonPost.p);
            d->SetRenderState(D3DRS_ZENABLE,TRUE);
            d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
            if(busyAtlas)SceneFXFixture::exhaustAtlasBudget(fx.sceneFX());
            bool replayed=false;
            auto capture=[&](unsigned triangles) {
                fx.sceneFX().captureEmitter(settings,[&](){replayed=true;return E_FAIL;},triangles);
            };
            for(unsigned i=0;i<placements;++i) {
                auto world=sceneWorld;
                world._43+=(glowDetail?2:9)+6.f*(i/7);
                world._41+=6.f*(int((i+3)%7)-3);
                if(postTriangles==69)world._42+=2.6f;
                d->SetTransform(D3DTS_WORLD,&world);
                capture(postTriangles);
                if(postTriangles==582)capture(76);
            }
            if(replayed)return false;
        }
        if (emit) {
            struct E {
                float x, y, z, u, v;
            };
            float z = glowDetail ? 2.f : occluded ? 24.f : 9.f;
            E quad[] = {
                {-.6f, 2.5f, z, 0, 1}, {-.6f, 3.5f, z, 0, 0}, {.6f, 2.5f, z, 1, 1}, {.6f, 3.5f, z, 1, 0}};
            d->SetFVF(D3DFVF_XYZ | D3DFVF_TEX1);
            d->SetTexture(0, emitter);
            d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
            d->SetRenderState(D3DRS_TEXTUREFACTOR, (DWORD(emitterFade * 255) << 24) | 0xffffff);
            d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
            d->SetTextureStageState(1, D3DTSS_COLOROP, emitterStage1);
            d->SetTextureStageState(1, D3DTSS_COLORARG1, emitterStage1Argument);
            d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
            d->SetTextureStageState(2, D3DTSS_COLOROP, D3DTOP_DISABLE);
            D3DMATERIAL9 mat{};
            mat.Diffuse = {1, 1, 1, 1};
            d->SetMaterial(&mat);
            for (unsigned i=0;i<farEmitters;++i) {
                auto distant=sceneWorld;distant._41+=lightBenchmark?(i%2?1.f:-1.f)*(1+i/2)*2:200+i*10.f;
                d->SetTransform(D3DTS_WORLD,&distant);
                fx.sceneFX().captureEmitter(settings,[&]() {
                    return d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(E));
                });
            }
            if(alphaWindow) {
                d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
                d->SetRenderState(D3DRS_LIGHTING,TRUE);
                d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
            }
            auto lamp=sceneWorld;lamp._41+=emitterJitter;
            d->SetTransform(D3DTS_WORLD,&lamp);
            fx.sceneFX().captureEmitter(
                settings, [&]() { return d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(E)); });
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(E));
        }
        Com<IDirect3DSurface9> bb;
        d->GetRenderTarget(0, bb.out());
        bool ok = true;
        if (terrainCloud) {
            d->SetTransform(D3DTS_WORLD, &id);
            const Vertex underCloud[] = {
                {-40,-4,10,0xff839bb7}, {-11,-4,10,0xff839bb7},
                {-40,-4,27,0xff839bb7}, {-11,-4,27,0xff839bb7}
            };
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, underCloud, sizeof(Vertex));
            const auto cloudTextureTransform = [&] {
                auto transform = id;
                transform._31 = transform._32 = terrainCloudPhase;
                return transform;
            }();
            d->SetTransform(D3DTS_TEXTURE0, &cloudTextureTransform);
            d->SetFVF(0x152);
            d->SetStreamSource(0, cloudVertices, 0, sizeof(CloudVertex));
            auto *sourceCloud = nativeSizeCloud ? nativeSizeCloud : cloudArt.p;
            d->SetTexture(0, sourceCloud);
            d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
            d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
            d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
            d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
            d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
            d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
            d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
            d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
            d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            const float constant[] = {.25f, .5f, .75f, 1};
            d->SetPixelShaderConstantF(24, constant, 1);
            d->SetVertexShaderConstantF(4, constant, 1);
            const bool enhanced = recognizeTerrainCloud && settings.sky && settings.skyStrength > 0;
            if (recognizeTerrainCloud)
                ok = fx.sceneFX().beginTerrainCloud(settings, {D3DPT_TRIANGLESTRIP, 0, 2}, sourceCloud) == enhanced;
            Com<IDirect3DBaseTexture9> bound;
            ok &= SUCCEEDED(d->GetTexture(0, bound.out())) && bound.p;
            if (nativeSizeCloud && settings.terrainClouds && bound.p &&
                bound->GetType() == D3DRTYPE_TEXTURE) {
                auto *replacement = static_cast<IDirect3DTexture9 *>(bound.p);
                D3DSURFACE_DESC description{};
                ok &= bound.p != sourceCloud && replacement->GetLevelCount() == sourceCloud->GetLevelCount() &&
                      SUCCEEDED(replacement->GetLevelDesc(0, &description)) &&
                      description.Format == D3DFMT_DXT1 && description.Width == 256 && description.Height == 256;
                if (bound.p != sourceCloud) {
                    const unsigned index = unsigned(settings.terrainCloudStyle) * terrain_cloud_art::TintCount +
                                           unsigned(settings.terrainCloudTint);
                    D3DLOCKED_RECT pixels{};
                    if (SUCCEEDED(replacement->LockRect(0, &pixels, nullptr, D3DLOCK_READONLY))) {
                        const auto expected = terrain_cloud_art::Data[index].unpack();
                        ok &= expected && memcmp(pixels.pBits, expected.get(), 256 / 4 * 8) == 0;
                        replacement->UnlockRect(0);
                    } else
                        ok = false;
                }
            } else {
                ok &= bound.p == sourceCloud;
            }
            ok &= SUCCEEDED(d->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2));
            fx.sceneFX().endTerrainCloud();
            ok &= SUCCEEDED(d->GetTexture(0, bound.out())) && bound.p == sourceCloud;
            float restored[4]{};
            DWORD fog = 0, blend = 0, depthWrite = 1;
            d->GetRenderState(D3DRS_FOGENABLE, &fog);
            d->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
            d->GetRenderState(D3DRS_ZWRITEENABLE, &depthWrite);
            ok &= bool(fog) == nativeFogScene && blend && !depthWrite;
            Com<IDirect3DVertexShader9> vertexShader;
            Com<IDirect3DPixelShader9> pixelShader;
            ok &= SUCCEEDED(d->GetVertexShader(vertexShader.out())) && !vertexShader.p &&
                  SUCCEEDED(d->GetPixelShader(pixelShader.out())) && !pixelShader.p;
            ok &= SUCCEEDED(d->GetPixelShaderConstantF(24, restored, 1)) &&
                memcmp(constant, restored, sizeof(constant)) == 0;
            ok &= SUCCEEDED(d->GetVertexShaderConstantF(4, restored, 1)) &&
                memcmp(constant, restored, sizeof(constant)) == 0;
            d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        }
        if (canopy) {
            StateGuard state(d);
            // Intersect a near, sloped leaf card. The test compares the native
            // fade, the corrected draw and an explicit coverage/depth reference.
            const float quad[][8]={{-1,2.4f,-6.9f,0,0,-1,0,1},{1,2.4f,-6.9f,0,0,-1,1,1},
                                   {-1,4.35f,-6,0,0,-1,0,0},{1,4.35f,-6,0,0,-1,1,0}};
            d->SetFVF(0x112);
            d->SetTransform(D3DTS_WORLD,&sceneWorld);
            d->SetTexture(0,canopy);
            d->SetRenderState(D3DRS_ZENABLE,TRUE);
            d->SetRenderState(D3DRS_ZWRITEENABLE,!canopyReference);
            d->SetRenderState(D3DRS_LIGHTING,FALSE);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
            d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
            d->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);
            d->SetRenderState(D3DRS_TEXTUREFACTOR,(canopyAlpha<<24)|0xffffff);
            d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
            d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
            d->SetTextureStageState(0,D3DTSS_ALPHAOP,canopyReference||!constantFade?D3DTOP_MODULATE:D3DTOP_SELECTARG1);
            d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TFACTOR);
            d->SetTextureStageState(0,D3DTSS_ALPHAARG2,D3DTA_TEXTURE);
            d->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE);
            if(!trees.begin(settings,true))return false;
            if(canopyGuard)trees.beginFade(0x112);
            const auto result=d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(quad[0]));
            trees.end();
            if(FAILED(result))return false;
        }
        Com<IDirect3DSurface9> mainDepth,hudDepth;
        if(swapHudDepth) {
            D3DSURFACE_DESC desc{};
            ok = SUCCEEDED(d->GetDepthStencilSurface(mainDepth.out())) && SUCCEEDED(mainDepth->GetDesc(&desc)) &&
                 SUCCEEDED(d->CreateDepthStencilSurface(W,H,D3DFMT_D16,desc.MultiSampleType,desc.MultiSampleQuality,
                                                       TRUE,hudDepth.out(),nullptr));
            if(!ok)return false;
            d->SetDepthStencilSurface(hudDepth);
            d->Clear(0,nullptr,D3DCLEAR_ZBUFFER,0,.05f,0); // UI/marker depth must not become world geometry.
        }
        if(hostilePostState) {
            const float plane[]={0,0,0,-1};
            d->SetClipPlane(0,plane);
            d->SetRenderState(D3DRS_CLIPPLANEENABLE,1);
            d->SetRenderState(D3DRS_MULTISAMPLEMASK,0);
            d->SetRenderState(D3DRS_WRAP0,D3DWRAP_U|D3DWRAP_V);
        }
        weatherReplaced = fx.sceneFX().replaceWeather(settings, weather, 1.f);
        // Match Runtime::finishWorld's early out for the isolated light benchmark.
        if (!lightBenchmark || settings.postEnabled(fx.sceneFX().localLights(settings))) {
            StateGuard state(d);
            if (fx.prepare(bb, settings)) {
                state.isolateTargets();
                fx.draw(bb, settings, grassMask, {nullptr,mistMask.p});
            } else if (settings.postEnabled())
                ok = false;
        }
        if(hostilePostState) {
            DWORD clips=0,mask=1,wrap=0;
            d->GetRenderState(D3DRS_CLIPPLANEENABLE,&clips);
            d->GetRenderState(D3DRS_MULTISAMPLEMASK,&mask);
            d->GetRenderState(D3DRS_WRAP0,&wrap);
            ok &= clips==1 && mask==0 && wrap==(D3DWRAP_U|D3DWRAP_V);
            d->SetRenderState(D3DRS_CLIPPLANEENABLE,0);
            d->SetRenderState(D3DRS_MULTISAMPLEMASK,0xffffffff);
            d->SetRenderState(D3DRS_WRAP0,0);
        }
        // Simulated HUD after the world processing must retain its exact RGB.
        if(swapHudDepth)d->SetDepthStencilSurface(mainDepth);
        D3DRECT rect{8, 8, 40, 28};
        d->Clear(1, &rect, D3DCLEAR_TARGET, 0xff40a0e0, 1, 0);
        d->EndScene();
        return ok;
    };
    if(lightBenchmark) {
        emit=true;nativePoint=false;
        const bool daytime=argc>2 && !strcmp(argv[2],"--day");
        clockMinutes=daytime?720.f:0.f;
        if(argc>2 && !strcmp(argv[2],"--street")) {
            CHECK(fixtureMaterial(2));
            showPost=true;postTriangles=182;placements=48;
            // Worst-case coverage on every receiver, plus the synthetic atlas workload.
            CHECK(SUCCEEDED(d->CreateTexture(1,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,grassMask.out(),nullptr)));
            CHECK(SUCCEEDED(grassMask->LockRect(0,&lock,nullptr,0)));
            *static_cast<DWORD *>(lock.pBits)=0xffffffff;
            grassMask->UnlockRect(0);
        }
        Com<IDirect3DQuery9> fence;CHECK(SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_EVENT,fence.out())));
        auto flush=[&] {
            if(FAILED(fence->Issue(D3DISSUE_END)))return false;
            const auto start=GetTickCount64();
            HRESULT status;
            while((status=fence->GetData(nullptr,0,D3DGETDATA_FLUSH))==S_FALSE)
                if(GetTickCount64()-start>5000)return false;
            return status==S_OK;
        };
        LARGE_INTEGER frequency{};QueryPerformanceFrequency(&frequency);
        for(bool detailed:{false,true})for(unsigned sources:{1u,12u,32u})for(bool enabled:{false,true}) {
            settings.localLighting=enabled;settings.sceneQuality=detailed;farEmitters=sources-1;
            // Each workload starts with an empty atlas, as after an idle Present.
            fx.idle(settings);
            for(int i=0;i<12;i++)CHECK(render());
            CHECK(flush());
            if(enabled)CHECK(SceneFXFixture::sourceCount(fx.sceneFX())==(daytime?0u:sources));
            if(showPost && enabled)CHECK(SceneFXFixture::bulbs(fx.sceneFX())==24);
            LARGE_INTEGER start{},end{};QueryPerformanceCounter(&start);
            for(int i=0;i<120;i++){cameraYaw=.28f*std::sin(.051f*i);CHECK(render());}
            CHECK(flush());QueryPerformanceCounter(&end);
            printf("LIGHT BENCH quality=%d sources=%u enabled=%d %.4f ms/frame\n",detailed,sources,enabled,
                double(end.QuadPart-start.QuadPart)*1000/frequency.QuadPart/120);
        }
        return 0;
    }
    if(surfaceBenchmark) {
        surfaceFixture=true;surfaceTiles=28;surfaceUnknownTiles=1800;
        settings.surfaceStrength=1;settings.surfaceDistance=100;settings.surfaceRoughness=.65f;
        Com<IDirect3DQuery9> fence;CHECK(SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_EVENT,fence.out())));
        auto flush=[&] {fence->Issue(D3DISSUE_END);const auto start=GetTickCount64();
            while(fence->GetData(nullptr,0,D3DGETDATA_FLUSH)==S_FALSE){if(GetTickCount64()-start>5000)return false;Sleep(0);}return true;};
        LARGE_INTEGER frequency{};QueryPerformanceFrequency(&frequency);
        for(bool detailed:{false,true})for(float yaw:{0.f,.8f,-.65f})for(bool enabled:{false,true}) {
            cameraYaw=yaw;settings.sceneQuality=detailed;settings.surfaceReflections=enabled;
            for(int i=0;i<4;++i)CHECK(render());CHECK(flush());
            LARGE_INTEGER start{},end{};QueryPerformanceCounter(&start);
            for(int i=0;i<16;++i)CHECK(render());CHECK(flush());QueryPerformanceCounter(&end);
            printf("SURFACE BENCH quality=%d yaw=%.2f enabled=%d: %.3f ms/frame (1080p, 28 paving + 1800 terrain draws)\n",
                detailed,yaw,enabled,double(end.QuadPart-start.QuadPart)*1000/frequency.QuadPart/16);
            if(enabled)CHECK(SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d)==0);
        }
        return 0;
    }
    bool portableWeather = argc>1 && !strcmp(argv[1], "--weather-portable");
    if (portableWeather) SceneFXFixture::portable(fx.sceneFX());
    CHECK(render());
    auto original = Read(d);
    CHECK(original.size() == W * H);
    CHECK(Save(original, L"build/scene-original.bmp"));
    if (!surfaceOnly) {
        auto saved = settings;
        settings.weatherFX = true;
        CHECK(render() && !weatherReplaced);
        auto clear = Read(d);
        weather = Settings::Weather::Rain;
        CHECK(render() && !weatherReplaced); // first frame keeps the native draw
        for (auto mode : {Settings::Weather::Rain, Settings::Weather::Snow, Settings::Weather::Sand}) {
            weather = mode;
            weatherTick = 800;
            CHECK(render() && weatherReplaced);
            auto first = Read(d);
            CHECK(ColorDifference(clear, first) > 10000);
            CHECK(first[12*W+12] == original[12*W+12]);
            CHECK(Save(first, mode == Settings::Weather::Rain ? L"build/weather-rain.bmp" :
                mode == Settings::Weather::Snow ? L"build/weather-snow.bmp" : L"build/weather-sand.bmp"));
            weatherTick += 280;
            CHECK(render() && weatherReplaced && ColorDifference(first, Read(d)) > 1000);
        }
        settings.weatherSand = false;
        CHECK(render() && !weatherReplaced);
        // MSAA resolve dithers checkerboard edges even between identical clear frames.
        auto disabled = Read(d);
        unsigned error = 0;
        for (size_t i = 0; i < clear.size(); ++i)
            for (int shift : {0, 8, 16})
                error += abs(int((clear[i]>>shift)&255) - int((disabled[i]>>shift)&255));
        CHECK(error <= (pp.MultiSampleType ? clear.size()/4 : 0));
        CHECK(disabled[12*W+12] == original[12*W+12]);
        settings.weatherFX = false;
        weather = Settings::Weather::Snow;
        CHECK(render() && !weatherReplaced);
        settings = saved;
        weather = Settings::Weather::None;
        weatherTick = 0;
        if (portableWeather) {
            D3DADAPTER_IDENTIFIER9 adapter{};
            root->GetAdapterIdentifier(0,0,&adapter);
            printf("PASS: WeatherFX without NVAPI on %s\n", adapter.Description);
            return 0;
        }
    }
    if(!surfaceOnly) {
    settings.color=true;settings.exposure=1;
    CHECK(render());auto normalPost=Read(d);
    hostilePostState=true;
    CHECK(render());auto isolatedPost=Read(d);
    unsigned postError=0;
    for(size_t i=0;i<normalPost.size();++i) for(int shift:{0,8,16})
        postError+=abs(int((normalPost[i]>>shift)&255)-int((isolatedPost[i]>>shift)&255));
    CHECK(postError < normalPost.size()); // Allow subpixel MSAA edge changes, never a missing color pass.
    CHECK(normalPost[(H-20)*W+W/2]==isolatedPost[(H-20)*W+W/2]);
    hostilePostState=false;settings.color=false;settings.exposure=0;
    settings.fog = true;
    settings.fogDensity = .025f;
    settings.fogStart = 0;
    CHECK(render());auto worldFog=Read(d);
    swapHudDepth=true;CHECK(render());auto markerDepthFog=Read(d);swapHudDepth=false;
    unsigned depthSourceError=0;
    for(size_t i=0;i<worldFog.size();++i)for(int shift:{0,8,16})
        depthSourceError+=abs(int((worldFog[i]>>shift)&255)-int((markerDepthFog[i]>>shift)&255));
    CHECK(depthSourceError < worldFog.size());
    settings.fogFalloff = 0;
    CHECK(render());
    CHECK(fx.sceneFX().depthReady());
    auto fog = Read(d);
    CHECK(Difference(original, fog) > 1000);
    CHECK(fog[12 * W + 12] == original[12 * W + 12]);
    CHECK(Save(fog, L"build/scene-fog.bmp"));
    // Fully fogged distant geometry converges to the actual sky drawn before the world.
    settings.fogDensity = 2;
    CHECK(render());
    auto horizon = Read(d);
    CHECK(std::abs(Luma(horizon[120 * W + W / 2]) - Luma(original[50 * W + 20])) <= 3);
    CHECK(horizon[50 * W + 20] == original[50 * W + 20]);
    CHECK(Save(horizon, L"build/scene-fog-horizon.bmp"));
    moonBackdrop=true;moonShift=-45;
    CHECK(render()); auto moonLeft=Read(d);
    moonShift=45;CHECK(render());auto moonRight=Read(d);
    unsigned leakedMoon=0;
    for(UINT y=60;y<120;++y)for(UINT x=W/2-20;x<W/2+20;++x)
        leakedMoon += std::abs(Luma(moonLeft[y*W+x])-Luma(moonRight[y*W+x]))>3;
    CHECK(leakedMoon==0);
    CHECK(Save(moonRight,L"build/scene-fog-no-moon-through-wall.bmp"));
    moonBackdrop=false;
    // Horizon color comes from world-space side faces, not a blue zenith/view average.
    horizonCube = true;
    CHECK(render());
    auto warmHorizon = Read(d);
    const DWORD expectedAir = 0xffb06030;
    for (int shift : {0, 8, 16})
        CHECK(abs(int((warmHorizon[120 * W + W / 2] >> shift) & 255) -
                  int((expectedAir >> shift) & 255)) <= 2);
    CHECK(Save(warmHorizon, L"build/scene-fog-warm-horizon.bmp"));
    nativeFogScene = true;
    settings.fog = false;
    CHECK(render()); auto nativeFogOnly = Read(d);
    settings.fog = true; settings.fogDensity = .001f;
    CHECK(render()); auto compatibleFog = Read(d);
    unsigned doubleFogged = 0;
    for (UINT y = H / 2; y < H - 10; ++y)
        for (UINT x = W / 4; x < W * 3 / 4; ++x)
            doubleFogged += abs(Luma(nativeFogOnly[y * W + x]) - Luma(compatibleFog[y * W + x])) > 3;
    printf("Native fog detail changed pixels: %u\n", doubleFogged);
    CHECK(doubleFogged == 0);
    CHECK(Save(compatibleFog, L"build/scene-fog-native-detail.bmp"));
    terrainCloud = true;
    nativeFogScene = horizonCube = false;
    settings.fog = settings.sky = false;
    CHECK(render()); auto stockTerrainCloud = Read(d);
    settings.sky = true;
    settings.skyStrength = .62f;
    CHECK(render()); auto enhancedTerrainCloud = Read(d);
    CHECK(Difference(stockTerrainCloud, enhancedTerrainCloud) > 10000);
    CHECK(stockTerrainCloud[(H - 25) * W + W / 2] == enhancedTerrainCloud[(H - 25) * W + W / 2]);
    unsigned stockHorizon = 0, enhancedHorizon = 0;
    for (UINT x = 12; x <= 140; ++x)
        for (int shift : {0, 8, 16}) {
            const int sky = (stockTerrainCloud[91 * W + x] >> shift) & 255;
            stockHorizon += abs(int((stockTerrainCloud[95 * W + x] >> shift) & 255) - sky);
            enhancedHorizon += abs(int((enhancedTerrainCloud[95 * W + x] >> shift) & 255) - sky);
        }
    CHECK(enhancedHorizon < stockHorizon * .75f);
    terrainCloudPhase = .25f;
    CHECK(render()); CHECK(Difference(enhancedTerrainCloud, Read(d)) > 10000);
    nativeFogScene = true;
    settings.sky = false;
    CHECK(render()); auto terrainNativeHaze = Read(d);
    settings.fog = true; settings.fogDensity = .025f;
    CHECK(render()); auto terrainAddedHaze = Read(d);
    recognizeTerrainCloud = false;
    CHECK(render()); auto terrainWithoutHazeContinuity = Read(d);
    recognizeTerrainCloud = true;
    CHECK(Save(stockTerrainCloud, L"build/scene-terrain-cloud-stock.bmp"));
    CHECK(Save(enhancedTerrainCloud, L"build/scene-terrain-cloud-enhanced.bmp"));
    CHECK(Save(terrainNativeHaze, L"build/scene-terrain-cloud-native-fog.bmp"));
    CHECK(Save(terrainAddedHaze, L"build/scene-terrain-cloud-fog.bmp"));
    CHECK(Save(terrainWithoutHazeContinuity, L"build/scene-terrain-cloud-unmasked-fog.bmp"));
    // The far receiver retains the fog color shared with the sky behind the translucent layer.
    const size_t farReceiver = (H * 3 / 10) * W + W * 5 / 8;
    for (int shift : {0, 8, 16})
        CHECK(abs(int((terrainNativeHaze[farReceiver] >> shift) & 255) -
                  int((terrainAddedHaze[farReceiver] >> shift) & 255)) <= 3);
    const size_t underCloud = 166 * W + 10;
    const size_t inFrontOfCloud = 178 * W + 10;
    CHECK(terrainAddedHaze[underCloud] == terrainNativeHaze[underCloud]);
    CHECK(std::abs(Luma(terrainWithoutHazeContinuity[underCloud]) - Luma(terrainNativeHaze[underCloud])) > 15);
    CHECK(std::abs(Luma(terrainAddedHaze[inFrontOfCloud]) - Luma(terrainNativeHaze[inFrontOfCloud])) > 15);
    CHECK(Difference(terrainWithoutHazeContinuity, terrainAddedHaze) > 1000);
    CHECK(Difference(terrainNativeHaze, terrainAddedHaze) > 1000);
    // A lower cloud pass must not force a warm native fog color onto clear daytime silhouettes.
    settings.sky = true;
    CHECK(render()); auto clearHaze = Read(d);
    CHECK((clearHaze[farReceiver] & 255) > (terrainAddedHaze[farReceiver] & 255) + 35);
    settings.weatherOverride = true;
    settings.weatherType = 1;
    settings.weatherIntensity = 100;
    CHECK(render()); auto rainyHaze = Read(d);
    CHECK((rainyHaze[farReceiver] & 255) < (clearHaze[farReceiver] & 255));
    settings.weatherOverride = false;
    settings.weatherType = 0;
    settings.snowOvercast = true;
    CHECK(render());
    auto overcastHaze = Read(d);
    for (int shift : {0, 8, 16}) {
        CHECK(abs(int((overcastHaze[farReceiver] >> shift) & 255) -
                  int((terrainAddedHaze[farReceiver] >> shift) & 255)) <= 3);
        // The translucent cloud masks almost all of the retinted terrain below.
        CHECK(abs(int((clearHaze[underCloud] >> shift) & 255) -
                  int((overcastHaze[underCloud] >> shift) & 255)) <= 3);
    }
    settings.snowOvercast = false;
    settings.sky = false;
    // Exercise texture switching with both SkyFX and fog inactive.
    settings.fog = false;
    nativeFogScene = false;
    nativeSizeCloud = nativeCloudArt.p;
    CHECK(render()); auto originalCloudArt = Read(d);
    settings.terrainClouds = true;
    for (unsigned style = 0; style < terrain_cloud_art::StyleCount; ++style)
        for (unsigned tint = 0; tint < terrain_cloud_art::TintCount; ++tint) {
            settings.terrainCloudStyle = float(style);
            settings.terrainCloudTint = float(tint);
            CHECK(render());
            CHECK(Difference(originalCloudArt, Read(d)) > 10000);
        }
    const auto lastCloudArt = Read(d);
    const unsigned changedPixels = Difference(lastCloudArt, originalCloudArt);
    // The binding and mip bytes are checked exactly above. Compare how close
    // the resolved frames are to the original and selected cloud renders.
    settings.terrainClouds = false;
    CHECK(render());
    CHECK(Difference(Read(d), originalCloudArt) < changedPixels / 2);
    settings.terrainClouds = true;
    CHECK(render());
    CHECK(Difference(Read(d), lastCloudArt) < changedPixels / 2);
    nativeSizeCloud = singleLevelCloudArt.p;
    CHECK(render());
    CHECK(Difference(Read(d), originalCloudArt) > 10000);
    nativeSizeCloud = nativeCloudArt.p;
    CHECK(render());
    settings.terrainClouds = false;
    settings.resetSceneSection(20);
    nativeSizeCloud = nullptr;
    terrainCloud = false;
    settings.sky = false;
    settings.fog = true;
    nativeFogScene = horizonCube = false;
    CHECK(render());
    CHECK(SceneFXFixture::hasSkyBackdrop(fx.sceneFX()));
    disableEffect(3);
    settings.nightFoliage = 0;
    settings.fxaa = true;
    CHECK(render());
    CHECK(!SceneFXFixture::hasSkyBackdrop(fx.sceneFX()));
    settings.fxaa = false;
    settings.ssao = true;
    settings.aoStrength = 2;
    settings.aoRadius = 3;
    CHECK(render());
    auto ao = Read(d);
    CHECK(Difference(original, ao) > 100);
    CHECK(Save(ao, L"build/scene-ssao.bmp"));
    CHECK(SUCCEEDED(d->CreateTexture(1,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,grassMask.out(),nullptr)));
    CHECK(SUCCEEDED(grassMask->LockRect(0,&lock,nullptr,0)));
    *static_cast<DWORD *>(lock.pBits)=0xffffffff;
    grassMask->UnlockRect(0);
    // Reuse the same color and depth snapshots. Re-rasterizing the scene
    // can vary checkerboard edge coverage under MSAA independently of AO.
    auto redrawAO=[&] {
        Com<IDirect3DSurface9> bb;
        if (FAILED(d->GetRenderTarget(0,bb.out()))) return false;
        StateGuard state(d);
        if (!state.valid() || FAILED(d->BeginScene())) return false;
        state.isolateTargets();
        fx.draw(bb,settings,grassMask);
        D3DRECT rect{8,8,40,28};
        d->Clear(1,&rect,D3DCLEAR_TARGET,0xff40a0e0,1,0);
        return SUCCEEDED(d->EndScene());
    };
    settings.aoGrassStrength=0;
    CHECK(redrawAO());
    auto noGrassAO=Read(d);
    CHECK(ColorDifference(noGrassAO,ao)>100);
    settings.aoStrength=4;
    CHECK(redrawAO() && ColorDifference(noGrassAO,Read(d))==0);
    settings.aoGrassStrength=2;
    CHECK(redrawAO() && ColorDifference(ao,Read(d))==0);
    grassMask.out();
    CHECK(redrawAO() && ColorDifference(ao,Read(d))>100);
    settings.aoStrength=2;
    settings.aoGrassStrength=Settings{}.aoGrassStrength;
    planeOnly=true;
    for(float yaw : {-.4f,0.f,.4f}) {
        cameraYaw=yaw;settings.ssao=false;CHECK(render());auto plain=Read(d);
        settings.ssao=true;CHECK(render());auto shaded=Read(d);
        unsigned banded=0;
        for(UINT y=H/2+30;y<H-5;++y)for(UINT x=W/4;x<W*3/4;++x)
            banded += std::abs(Luma(plain[y*W+x])-Luma(shaded[y*W+x]))>3;
        printf("Unoccluded slope AO band pixels: %u, yaw=%.2f\n",banded,yaw);
        CHECK(banded==0);
    }
    cameraYaw=0;
    for(float quality:{0.f,1.f})for(float yaw:{-.3f,0.f,.3f}) {
        settings.sceneQuality=quality;cameraYaw=yaw;
        grassCard=false;CHECK(render());auto withoutGrass=Read(d);
        grassCard=true;grassDepthGuard=false;CHECK(render());auto brokenGrass=Read(d);
        CHECK(Difference(withoutGrass,brokenGrass)>100);
        grassDepthGuard=true;CHECK(render());auto correctedGrass=Read(d);
        unsigned grassError=0, grassMaximum=0;
        for(size_t i=0;i<withoutGrass.size();++i)for(unsigned shift:{0u,8u,16u}) {
            const unsigned delta=std::abs(int((withoutGrass[i]>>shift)&255)-int((correctedGrass[i]>>shift)&255));
            grassError+=delta>1;grassMaximum=std::max(grassMaximum,delta);
        }
        printf("Invisible grass AO: quality=%.0f yaw=%.2f error=%u maximum=%u\n",quality,yaw,grassError,grassMaximum);
        CHECK(grassError==0);
        CHECK(correctedGrass[12*W+12]==withoutGrass[12*W+12]);
        if(yaw==0 && quality==1) {
            CHECK(Save(brokenGrass,L"build/scene-grass-ssao-before.bmp"));
            CHECK(Save(correctedGrass,L"build/scene-grass-ssao-after.bmp"));
        }
    }
    // Faded grass still contributes its original native color. Unknown textures
    // retain their native depth writes, and disabling SSAO bypasses the guard.
    grassAlpha=64;CHECK(render());CHECK(Save(Read(d),L"build/scene-grass-ssao-faded.bmp"));
    grassTag=4;nativeGrass->SetPrivateData(EmitterTag,&grassTag,4,0);CHECK(render());
    grassTag=1024;nativeGrass->SetPrivateData(EmitterTag,&grassTag,4,0);
    grassBlend=false;CHECK(render());grassBlend=true;
    grassWrites=false;CHECK(render());grassWrites=true;
    settings.ssao=false;CHECK(render());
    settings.grass=true;CHECK(render());settings.grass=false;
    // The old no-depth-write guard lets a later ground pass erase native grass.
    // Vary camera height/yaw and opacity, without image effects or replacement blades.
    settings.grass=true;grassLateGround=true;cameraOrbit=true;
    for(float height:{1.2f,4.f,10.f})for(float yaw:{-.65f,0.f,.65f})for(DWORD alpha:{64u,255u}){
        cameraHeight=height;cameraYaw=yaw;grassAlpha=alpha;
        grassDepthGuard=false;CHECK(render());auto native=Read(d);
        grassDepthGuard=true;CHECK(render());auto fixed=Read(d);
        const unsigned changed=ColorDifference(native,fixed);
        printf("Grass native parity height=%.1f yaw=%.2f alpha=%lu changed=%u\n",height,yaw,alpha,changed);
        // Switching an alpha test can round a native MSAA depth sub-sample at
        // the card/ground intersection. Bound that fringe to 16 pixels.
        CHECK(changed<=(pp.MultiSampleType==D3DMULTISAMPLE_NONE?0u:16u));
        grassLegacyNoDepth=true;CHECK(render());auto erased=Read(d);grassLegacyNoDepth=false;
        CHECK(ColorDifference(native,erased)>100);
        if(height==4 && yaw==0 && alpha==255){
            CHECK(Save(erased,L"build/scene-native-grass-angle-before.bmp"));
            CHECK(Save(native,L"build/scene-native-grass-angle-after.bmp"));
        }
    }
    grassLateGround=false;cameraOrbit=false;cameraHeight=4;cameraYaw=0;settings.grass=false;
    // Preserve strict and unusual native alpha tests and their visible coverage.
    for(auto func:{D3DCMP_LESS,D3DCMP_EQUAL,D3DCMP_LESSEQUAL,D3DCMP_GREATER,D3DCMP_NOTEQUAL,D3DCMP_GREATEREQUAL}){
        grassAlphaFunc=func;grassAlphaRef=80;grassAlpha=128;settings.grass=true;
        grassDepthGuard=false;CHECK(render());auto native=Read(d);
        grassDepthGuard=true;CHECK(render());CHECK(ColorDifference(native,Read(d))==0);
    }
    grassAlphaFunc=D3DCMP_GREATEREQUAL;grassAlphaRef=0;grassAlpha=0;CHECK(render());
    grassAlphaTest=FALSE;grassAlphaFunc=D3DCMP_LESS;grassAlphaRef=80;CHECK(render());
    grassAlphaTest=TRUE;grassAlphaFunc=D3DCMP_ALWAYS;grassAlphaRef=0;settings.grass=false;
    // Optional original-asset check exercises hashing, with no synthetic private tag.
    for(const auto *file:{L"X:/Games/Homesickness/Model/Texture/Obj_KaillunGrass01.dds",
                         L"X:/Games/Homesickness/Model/Texture/Obj_UpresiaGrass01.dds",
                         L"X:/Games/Homesickness/Model/Texture/Obj_MaCoPrGr07.dds",
                         L"X:/Games/Homesickness/Model/Texture/Obj_MaCoPrGr1.dds",
                         L"X:/Games/Homesickness/Model/Texture/Obj_MaCoPrGr3-01.dds",
                         L"X:/Games/Homesickness/Model/Texture/Obj_MaCoPrGr04.dds",
                         L"X:/Games/Homesickness/Model/Texture/Obj_MaCoPrGr06.dds",
                         L"X:/Games/Homesickness/Model/Texture/Obj_MaCoPrFl02-01.dds",
                         L"X:/Games/Homesickness/Model/Texture/Obj_MaCoPrFl03-2.dds",
                         L"X:/Games/Homesickness/Model/Texture/Obj_MaSaPuGrass01.DDS",
                         L"X:/Games/Homesickness/Model/Texture/Obj_NewFlbush01.dds",
                         L"X:/Games/Homesickness/Model/Texture/Obj_MaCoPrTr02-01.dds",
                         L"X:/Games/Homesickness/Model/Texture/Obj_AzriaTree01-2.dds"}) for(auto format:{D3DFMT_UNKNOWN,D3DFMT_A8R8G8B8}) {
        Com<IDirect3DTexture9> originalGrass;
        if(!LoadMaterial(d,file,originalGrass,format)) {puts("SKIP: optional native vegetation atlas unavailable");continue;}
        nativeGrass.out();nativeGrass.p=originalGrass.p;nativeGrass->AddRef();
        settings.ssao=true;grassCard=false;CHECK(render());auto cleanGround=Read(d);
        grassCard=true;grassAlpha=0;CHECK(render());CHECK(ColorDifference(cleanGround,Read(d))==0);
        grassAlpha=64;CHECK(render());CHECK(Difference(cleanGround,Read(d))>100);
        CHECK(Save(Read(d),L"build/scene-native-grass-ssao-faded.bmp"));
        if(wcsstr(file,L"Obj_MaCoPrGr1.dds")||wcsstr(file,L"Obj_MaCoPrGr3-01.dds")){
            settings.ssao=false;settings.grass=true;grassLateGround=true;cameraOrbit=true;
            unsigned erasedPixels=0;
            for(float height:{1.2f,4.f,10.f})for(float yaw:{-.65f,0.f,.65f}){
                cameraHeight=height;cameraYaw=yaw;grassAlpha=128;
                grassAlphaFunc=D3DCMP_GREATER;grassDepthGuard=false;CHECK(render());auto native=Read(d);
                grassAlphaFunc=D3DCMP_ALWAYS;grassDepthGuard=true;CHECK(render());
                CHECK(ColorDifference(native,Read(d))==0);
                grassLegacyNoDepth=true;CHECK(render());auto broken=Read(d);grassLegacyNoDepth=false;
                erasedPixels+=ColorDifference(native,broken);
                if(wcsstr(file,L"Obj_MaCoPrGr1.dds")&&height==4&&yaw==0&&format==D3DFMT_A8R8G8B8){
                    CHECK(Save(broken,L"build/scene-original-grass-angle-before.bmp"));
                    CHECK(Save(native,L"build/scene-original-grass-angle-after.bmp"));
                }
            }
            CHECK(erasedPixels>20);
            grassLateGround=false;cameraOrbit=false;cameraHeight=4;cameraYaw=0;settings.grass=false;
        }
    }
    // Similar file names and native tree bark must not opt into foliage handling.
    for(const auto *file:{L"X:/Games/Homesickness/Model/Texture/Obj_MaCoPrGrGe01-01.dds",
                         L"X:/Games/Homesickness/Model/Texture/Obj_MaCoPrTr02-02.dds"}) {
        Com<IDirect3DTexture9> opaque;
        if(!LoadMaterial(d,file,opaque))continue;
        nativeGrass.out();nativeGrass.p=opaque.p;nativeGrass->AddRef();grassTag=4;
        grassCard=true;grassAlpha=0;settings.ssao=true;CHECK(render());
    }
    grassCard=false;planeOnly=false;cameraYaw=0;
    if(vegetationOnly){puts("PASS: native vegetation depth, formats, grass-only mode, opaque exclusion and state restoration.");return 0;}
    disableEffect(0);
    settings.dof = true;
    settings.focusDistance = 8;
    settings.focusRange = 4;
    settings.dofRadius = 10;
    CHECK(render());
    auto dof = Read(d);
    CHECK(Difference(original, dof) > 1000);
    CHECK(dof[12 * W + 12] == original[12 * W + 12]);
    CHECK(Save(dof, L"build/scene-dof.bmp"));
    disableEffect(4);
    settings.sunRays = true;
    settings.rayStrength = 2;
    CHECK(render());
    auto rays = Read(d);
    CHECK(Difference(original, rays) > 100);
    CHECK(Save(rays, L"build/scene-rays.bmp"));
    // A strong directional game light over a dark sky must not synthesize a giant disc.
    solidColor = 0xff202030;
    settings.sunRays = false;
    CHECK(render(true));
    auto darkSkyWithoutRays = Read(d);
    settings.sunRays = true;
    CHECK(render(true));
    CHECK(Difference(darkSkyWithoutRays, Read(d)) == 0);
    solidColor = 0xff303030;
    darkScene = true;
    settings.sunRays = false;
    CHECK(render());
    auto nightWithoutRays = Read(d);
    settings.sunRays = true;
    CHECK(render());
    CHECK(!fx.sceneFX().sunOnScreen()); // A bright blue channel does not make a night light the sun.
    CHECK(Difference(nightWithoutRays, Read(d)) == 0);
    darkScene = false;
    disableEffect(1);
    settings.localLighting = true;
    CHECK(render());
    auto lit = Read(d);
    CHECK(fx.sceneFX().lightCount() == 1);
    CHECK(Difference(original, lit) > 100);
    CHECK(lit[50 * W + 20] == original[50 * W + 20]);
    CHECK(Save(lit, L"build/scene-lighting.bmp"));
    emit = true;
    nativePoint = false;
    settings.localStrength = 2;
    settings.localRange = 1.55f;
    settings.localLighting = false;
    CHECK(render());
    auto emitterOff = Read(d);
    settings.localLighting = true;
    // A flat receiver isolates the light from MSAA coverage variation on tile edges.
    emit=false;
    planeOnly=true;
    CHECK(render());
    auto characterOff=Read(d);
    const auto beforeCharacter=settings;
    settings.characterLights=settings.sfx=true;
    character=true;
    CHECK(render() && fx.sceneFX().lightCount()==1);
    auto characterOn=Read(d);
    CHECK(Difference(characterOn, characterOff)>100);
    int blueGain=0, redGain=0;
    for (size_t i=0;i<characterOn.size();++i) {
        blueGain+=int(characterOn[i]&255)-int(characterOff[i]&255);
        redGain+=int((characterOn[i]>>16)&255)-int((characterOff[i]>>16)&255);
    }
    CHECK(blueGain>redGain && blueGain>1000);
    CHECK(Save(characterOn,L"build/scene-character-light.bmp"));
    fullNativeLights=true;
    CHECK(render() && fx.sceneFX().lightCount()==9);
    CHECK(Difference(Read(d),characterOff)>100);
    fullNativeLights=false;
    glowDetail=true;
    settings.sceneQuality=false;
    CHECK(render());
    const auto coarse=Read(d);
    settings.sceneQuality=true;
    CHECK(render());
    const auto detailed=Read(d);
    CHECK(SUCCEEDED(d->CreateTexture(W,H,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,grassMask.out(),nullptr)));
    CHECK(SUCCEEDED(grassMask->LockRect(0,&lock,nullptr,0)));
    for(UINT y=0;y<H;++y) {
        auto *row=reinterpret_cast<DWORD*>(static_cast<BYTE*>(lock.pBits)+y*lock.Pitch);
        for(UINT x=0;x<W;++x)
            row[x]=y>=212 && y<262 && x>=188 && x<316 && x!=260 && !(x&1) ? 0xffffffff : 0;
    }
    grassMask->UnlockRect(0);
    CHECK(render());
    const auto filtered=Read(d);
    int noise=0, baseline=0, gain=0;
    for(int y=216;y<258;++y)for(int x=206;x<254;++x) {
        const auto i=y*W+x;
        CHECK(coarse[i]==detailed[i]);
        auto variation=[&](const auto &pixels) {
            return std::abs(2*int(pixels[i]&255)-int(pixels[i-1]&255)-int(pixels[i+1]&255));
        };
        baseline+=variation(detailed);
        noise+=variation(filtered);
        gain+=int(filtered[i]&255)-72;
    }
    printf("Equipment blade variation %d -> %d, blue gain %d\n",baseline,noise,gain);
    CHECK(baseline>1000 && noise<baseline && gain>10000);
    CHECK((filtered[230*W+260]&0xffffff)==0x484848);
    CHECK((filtered[186*W+252]&255)<100); // no hot spot inside the aura
    // Isolate the rigid lamp and the window atlas independently with equipment disabled.
    character=settings.characterLights=settings.sfx=false;
    CHECK(fixtureMaterial(2));
    postTriangles=182;showPost=true;
    settings.localRange=1;
    for(bool window:{false,true})for(bool high:{false,true}) {
        if(window && !high) {
            settings.localLighting=false;CHECK(render());settings.localLighting=true;
            DWORD windowTag=257|32768;
            emitter->SetPrivateData(EmitterTag,&windowTag,4,0);
            showPost=false;emit=alphaWindow=true;
            settings.localRange=.64f;
        }
        settings.sceneQuality=high;
        auto variation=[&](const auto &pixels) {
            int sum=0;
            for(int y=216;y<258;++y)for(int x=206;x<254;++x) {
                unsigned i=y*W+x;
                sum+=std::abs(2*int((pixels[i]>>16)&255)-int((pixels[i-1]>>16)&255)-int((pixels[i+1]>>16)&255));
            }
            return sum;
        };
        CHECK(render());const auto covered=Read(d);
        CHECK((covered[230*W+260]&0xffffff)==0x484848);
        Com<IDirect3DTexture9> savedMask;
        std::swap(savedMask.p,grassMask.p);
        CHECK(render());const auto plain=Read(d);
        std::swap(savedMask.p,grassMask.p);
        printf("World blade variation window=%d high=%d: %d -> %d, red=%lu\n",window,high,variation(plain),variation(covered),(covered[230*W+240]>>16)&255);
        CHECK(variation(covered)<variation(plain) && ((covered[230*W+240]>>16)&255)>80);
    }
    settings.localLighting=false;CHECK(render());
    settings.localLighting=true;settings.localRange=beforeCharacter.localRange;
    emit=alphaWindow=false;emitter->SetPrivateData(EmitterTag,&tag,4,0);
    streetPost.out();showPost=false;postTriangles=582;
    grassMask.out();
    glowDetail=false;
    settings.sceneQuality=beforeCharacter.sceneQuality;
    character=false;
    settings.characterLights=false;
    CHECK(render() && fx.sceneFX().lightCount()==0);
    const auto afterCharacter=Read(d);
    unsigned residual=0;
    for (size_t i=0;i<afterCharacter.size();++i)
        for (int shift : {0,8,16})
            residual+=abs(int((afterCharacter[i]>>shift)&255)-int((characterOff[i]>>shift)&255));
    printf("Character light blue gain=%d red gain=%d residual=%u\n",blueGain,redGain,residual);
    CHECK(residual==0 || (pp.MultiSampleType && residual<unsigned(blueGain)/10));
    settings=beforeCharacter;
    planeOnly=false;
    emit=true;
    CHECK(render());
    auto emitterOn = Read(d);
    unsigned illuminated = 0;
    for (UINT y = H / 2; y < H; ++y)
        for (UINT x = W / 4; x < W * 3 / 4; ++x)
            illuminated += Luma(emitterOn[y * W + x]) > Luma(emitterOff[y * W + x]) + 3;
    printf("Emissive geometry receiver pixels: %u\n", illuminated);
    CHECK(illuminated > 100);
    CHECK(Save(emitterOn, L"build/scene-emissive-lighting.bmp"));
    auto fixedSource = SceneFXFixture::sourcePosition(fx.sceneFX(), d);
    CHECK(std::abs(fixedSource[0]) < .05f && std::abs(fixedSource[1] - 3) < .05f &&
          std::abs(fixedSource[2] - 9) < .05f);
    for (float yaw : {-.65f, .35f, .8f}) {
        cameraYaw = yaw;
        CHECK(render());
        auto rotatedSource = SceneFXFixture::sourcePosition(fx.sceneFX(), d);
        for (int axis = 0; axis < 3; ++axis)
            CHECK(std::abs(rotatedSource[axis] - fixedSource[axis]) < .02f);
    }
    cameraYaw = 0;
    CHECK(render());
    // Teleport between distant maps without toggling local lighting. Relative FP16 positions
    // must rebase, discard the previous map's cached lights and match a freshly enabled pass.
    for (const auto offset : {std::array<float, 3>{32768, 512, -65536},
                              std::array<float, 3>{0, 0, 0}}) {
        sceneOffset = offset;
        for (float yaw : {0.f, -.65f, .8f}) {
            cameraYaw = yaw;
            CHECK(render());
            CHECK(SceneFXFixture::sourceCount(fx.sceneFX()) == 1);
            const auto source = SceneFXFixture::sourcePosition(fx.sceneFX(), d);
            printf("Teleport light: offset %.0f %.0f %.0f, yaw %.2f, source %.3f %.3f %.3f\n",
                   offset[0], offset[1], offset[2], yaw, source[0], source[1], source[2]);
            for (int axis = 0; axis < 3; ++axis)
                CHECK(std::abs(source[axis] - offset[axis] - fixedSource[axis]) < .1f);
            const float beforeToggle = SceneFXFixture::lightMaximum(fx.sceneFX(), d);
            CHECK(beforeToggle > 0);
            settings.localLighting = false; CHECK(render());
            settings.localLighting = true; CHECK(render());
            CHECK(std::abs(SceneFXFixture::lightMaximum(fx.sceneFX(), d) - beforeToggle) < .03f);
        }
    }
    cameraYaw = 0;
    CHECK(render());
    // A lit alpha-blended model pass needs a dedicated emission mask. Ordinary
    // particles under the same render states must not leave a permanent light.
    settings.localLighting=false;CHECK(render());
    alphaWindow=true;settings.localLighting=true;CHECK(render());
    CHECK(SceneFXFixture::sourceCount(fx.sceneFX())==0);
    DWORD windowTag=1|256|32768;
    emitter->SetPrivateData(EmitterTag,&windowTag,4,0);
    CHECK(render());
    CHECK(SceneFXFixture::sourceCount(fx.sceneFX())==1);
    // Compare identical receivers without the depth-writing window in either frame.
    emit=alphaWindow=false;CHECK(render());
    const float windowLight=SceneFXFixture::lightMaximum(fx.sceneFX(),d);
    CHECK(windowLight>.001f);
    SceneFXFixture::ageSources(fx.sceneFX(),60000);
    cameraYaw=.68f;CHECK(render());cameraYaw=0;CHECK(render());
    CHECK(std::abs(SceneFXFixture::lightMaximum(fx.sceneFX(),d)-windowLight)<.015f);
    fx.sceneFX().beginFrame(false,-1,0,false,42);
    CHECK(SceneFXFixture::sourceCount(fx.sceneFX())==0);
    emitter->SetPrivateData(EmitterTag,&tag,4,0);
    emit=true;
    // Real captured ARGB8 lamp and window identities, without seeding private tags.
    Com<IDirect3DTexture9> syntheticEmitter;
    syntheticEmitter.p=emitter.p;syntheticEmitter->AddRef();
    for(const wchar_t *name:{L"SFX/Texture/obj_GenLight01.dds",L"SFX/Texture/sfx_light02.dds",
                            L"Model/Texture/Obj_MaFlReq-light.dds",L"Model/Texture/Obj_MaFlHo01-light.dds",
                            L"Model/Texture/Obj_MaFlAr01-light.dds",L"Model/Texture/Obj_MaSaHo01-light.dds",
                            L"Model/Texture/Obj_MaDaPrLightSmall-light.dds",L"Model/Texture/Obj_MaDaPrLightBig-light.dds",
                            L"Model/Texture/Obj_MaFIPrLa02-01.dds",L"Model/Texture/Obj_MaFlPrLa03-01.dds",
                            L"Model/Texture/Obj_MaDaPrLightSmall-02.dds"}) {
        auto path=std::wstring(L"X:/Games/Homesickness/")+name;
        if(GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)continue;
        settings.localLighting=false;CHECK(render());
        if (wcsstr(name,L"PrLa")) {
            showPost=true;emit=false;
            postTriangles=wcsstr(name,L"PrLa02")?182:69;
            for(auto format:{D3DFMT_DXT1,D3DFMT_A8R8G8B8}) {
                CHECK(LoadMaterial(d,path.c_str(),streetPost,format));
                settings.localLighting=true;CHECK(render());
                CHECK(SceneFXFixture::bulbs(fx.sceneFX())==(postTriangles==182?2u:1u));
                settings.localLighting=false;CHECK(render());
            }
            showPost=false;emit=true;postTriangles=582;streetPost.out();
            continue;
        }
        if (wcsstr(name,L"LightSmall-02.dds")) {
            CHECK(LoadMaterial(d,path.c_str(),darkonPost));
            continue;
        }
        CHECK(LoadMaterial(d,path.c_str(),emitter));
        settings.localLighting=true;CHECK(render());
        DWORD actualTag=0,size=4;
        CHECK(SUCCEEDED(emitter->GetPrivateData(EmitterTag,&actualTag,&size)) && (actualTag&1));
        CHECK(SceneFXFixture::sourceCount(fx.sceneFX())==1);
        const float active=SceneFXFixture::lightMaximum(fx.sceneFX(),d);
        CHECK(active>.001f);
        if(actualTag&256) {
            emit=false;SceneFXFixture::ageSources(fx.sceneFX(),700);
            CHECK(render());const float held=SceneFXFixture::lightMaximum(fx.sceneFX(),d);
            CHECK(std::abs(held-active)<.015f);
            for(float yaw:{-.65f,.8f}) {cameraYaw=yaw;CHECK(render());
                CHECK(SceneFXFixture::lightMaximum(fx.sceneFX(),d)>.001f);}
            cameraYaw=0;
            SceneFXFixture::ageSources(fx.sceneFX(),60000);CHECK(render());
            CHECK(std::abs(SceneFXFixture::lightMaximum(fx.sceneFX(),d)-active)<.015f);
            fx.sceneFX().beginFrame(false,-1,0,false,42);
            CHECK(SceneFXFixture::sourceCount(fx.sceneFX())==0);
            emit=true;
        }
        printf("Actual lamp/window upload recognized; persistent=%d, light=%.3f\n",bool(actualTag&256),active);
    }
    settings.localLighting=false;CHECK(render());Drop(emitter.p);
    emitter.p=syntheticEmitter.p;emitter->AddRef();
    settings.localLighting=true;CHECK(render());
    const float directEmission = SceneFXFixture::lightMaximum(fx.sceneFX(), d);
    settings.localLighting = false; CHECK(render());
    emitterStage1 = D3DTOP_SELECTARG1;
    settings.localLighting = true; CHECK(render());
    CHECK(SceneFXFixture::sourceCount(fx.sceneFX()) == 1);
    CHECK(std::abs(SceneFXFixture::lightMaximum(fx.sceneFX(), d) - directEmission) < .01f);
    CHECK(Save(Read(d), L"build/scene-window-lighting.bmp"));
    settings.localLighting = false; CHECK(render());
    emitterStage1Argument = D3DTA_TEXTURE; // An actual second texture is not a pass-through.
    settings.localLighting = true; CHECK(render());
    CHECK(SceneFXFixture::sourceCount(fx.sceneFX()) == 0);
    settings.localLighting = false; CHECK(render());
    emitterStage1Argument = D3DTA_CURRENT;
    emitterStage1 = D3DTOP_MODULATE; // Nor is a color-changing operation on CURRENT.
    settings.localLighting = true; CHECK(render());
    CHECK(SceneFXFixture::sourceCount(fx.sceneFX()) == 0);
    emitterStage1 = D3DTOP_DISABLE;
    CHECK(render());
    for (int frame=0;frame<40;++frame) {
        emitterJitter=(frame&1)?.0002f:-.0002f;
        CHECK(render());
        CHECK(SceneFXFixture::sourceCount(fx.sceneFX())==1);
        CHECK(SceneFXFixture::lightMaximum(fx.sceneFX(),d)>0);
    }
    emitterJitter=0;
    settings.localLighting=false;CHECK(render());
    settings.localLighting=true;farEmitters=40;
    CHECK(render());
    CHECK(SceneFXFixture::sourceCount(fx.sceneFX())==32);
    CHECK(SceneFXFixture::lightMaximum(fx.sceneFX(),d)>0);
    farEmitters=0;
    settings.localLighting=false;CHECK(render());
    settings.localLighting=true;CHECK(render());
    // A foreground body cannot stamp displaced copies into the light field.
    foreground = true;
    settings.localLighting = false;
    CHECK(render());
    auto bodyOff = Read(d);
    settings.localLighting = true;
    CHECK(render());
    auto bodyOn = Read(d);
    unsigned phantomPixels = 0, receiverPixels = 0;
    for (UINT y = H / 2 + 3; y < H - 3; ++y)
        for (UINT x = 3; x < W - 3; ++x) {
            bool sameReceiver = true;
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx)
                    sameReceiver &= bodyOff[(y + dy) * W + x + dx] == emitterOff[(y + dy) * W + x + dx];
            if (sameReceiver) {
                ++receiverPixels;
                phantomPixels += std::abs(Luma(bodyOn[y * W + x]) - Luma(emitterOn[y * W + x])) > 6;
            }
        }
    printf("Unchanged receiver pixels=%u, phantom light silhouettes=%u\n", receiverPixels, phantomPixels);
    CHECK(receiverPixels > 50000 && phantomPixels * 1000 < receiverPixels);
    CHECK(Save(bodyOn, L"build/scene-light-no-phantoms.bmp"));
    foreground = false;
    CHECK(render());
    float fullEmission = SceneFXFixture::lightMaximum(fx.sceneFX(), d);
    emitterFade = .25f;
    CHECK(render());
    float fadedEmission = SceneFXFixture::lightMaximum(fx.sceneFX(), d);
    CHECK(fadedEmission > 0 && fadedEmission < fullEmission * .4f);
    emitterFade = 0;
    CHECK(render());
    CHECK(SceneFXFixture::lightMaximum(fx.sceneFX(), d) == 0);
    emitterFade = 1;
    occluded = true;
    settings.localLighting = true;
    settings.localStrength = 1;
    CHECK(render());
    // The bulb being hidden from the camera must not switch off illumination everywhere.
    // These are unshadowed lights; camera depth is not a substitute for light-space shadow maps.
    CHECK(SceneFXFixture::lightMaximum(fx.sceneFX(), d) > 0);
    // A lamp must visibly light a dark night receiver, not just multiply its nearly black color.
    occluded = false;
    darkScene = true;
    settings.localLighting = false;
    CHECK(render());
    auto nightOff = Read(d);
    settings.localLighting = true;
    settings.localStrength = 2;
    settings.localRange = 1.55f;
    CHECK(render());
    auto nightOn = Read(d);
    unsigned nightLit = 0;
    for (UINT y = H / 2; y < H; ++y)
        for (UINT x = W / 4; x < W * 3 / 4; ++x)
            nightLit += Luma(nightOn[y * W + x]) > Luma(nightOff[y * W + x]) + 30;
    CHECK(nightLit > 100);
    CHECK(nightOn[50 * W + 20] == nightOff[50 * W + 20]); // Empty sky is not a receiver.
    CHECK(nightOn[12 * W + 12] == nightOff[12 * W + 12]); // HUD remains exact.
    CHECK(Save(nightOff, L"build/scene-night-light-off.bmp"));
    CHECK(Save(nightOn, L"build/scene-night-light-on.bmp"));
    CHECK(sky_cycle::lampWeight(0)==1 && sky_cycle::lampWeight(1440)==1 && sky_cycle::lampWeight(720)==0);
    CHECK(sky_cycle::lampWeight(380)==.5f && sky_cycle::lampWeight(1135)==.5f);
    CHECK(sky_cycle::lampWeight(-1)==1);
    emit=false;settings.localLighting=false;CHECK(render());const auto noPost=Read(d);
    if(!darkonPost.p) {
        darkonPost.p=emitter.p;darkonPost->AddRef();
        DWORD fixture=1|256|65536;
        darkonPost->SetPrivateData(EmitterTag,&fixture,4,0);
    }
    settings.localLighting=true;showPost=true;clockMinutes=720;
    CHECK(render() && !fx.sceneFX().hasLightSource());
    clockMinutes=0;CHECK(render() && fx.sceneFX().hasLightSource());
    const auto postLit=Read(d);
    unsigned brightPaving=0;
    for(UINT y=H/2;y<H;++y)for(UINT x=W/4;x<W*3/4;++x)
        brightPaving+=Luma(postLit[y*W+x])>Luma(noPost[y*W+x])+30;
    printf("Darkon post: %u illuminated ground pixels without native beam\n",brightPaving);
    CHECK(brightPaving>1000);
    CHECK(Save(postLit,L"build/scene-darkon-light.bmp"));
    showPost=false;cameraYaw=.45f;CHECK(render());cameraYaw=0;CHECK(render());
    CHECK(Difference(postLit,Read(d))<W*H/100);
    clockMinutes=720;CHECK(render() && !fx.sceneFX().hasLightSource());
    for(unsigned triangles:{490u,442u,102u,182u,69u}) {
        const unsigned kind=triangles>=442?1:triangles==69?3:2;
        const unsigned count=kind==1?3:triangles==182?2:1;
        CHECK(fixtureMaterial(kind));
        postTriangles=triangles;
        showPost=busyAtlas=cameraOrbit=true;
        clockMinutes=0;cameraRadius=38;
        CHECK(render() && SceneFXFixture::bulbs(fx.sceneFX())==count);
        const auto first=Read(d);
        CHECK(SceneFXFixture::lightMaximum(fx.sceneFX(),d)>.01f);
        showPost=busyAtlas=false;
        for(float yaw:{-.75f,.2f,.9f,2.7f}) {
            cameraYaw=yaw;cameraRadius=12;
            CHECK(render() && SceneFXFixture::bulbs(fx.sceneFX())==count);
        }
        if (triangles==182) {
            // Both shades now lie behind the eye, within range of the visible ground.
            cameraYaw=3.14159265f;cameraHeight=1;cameraRadius=1;
            CHECK(render() && SceneFXFixture::bulbs(fx.sceneFX())==2);
            CHECK(SceneFXFixture::lightMaximum(fx.sceneFX(),d)>.01f);
            cameraHeight=4;
        }
        cameraRadius=38;cameraYaw=0;CHECK(render());
        CHECK(Difference(first,Read(d))<W*H/100);
        clockMinutes=720;CHECK(render() && !fx.sceneFX().hasLightSource());
        CHECK(Difference(first,Read(d))>100);
    }
    streetPost.out();postTriangles=582;cameraRadius=12;cameraOrbit=false;
    clockMinutes=-1;
    }
    darkScene = false;
    emit = occluded = false;
    nativePoint = true;
    disableEffect(6);
    surfaceFixture=true;
    // Keep the same color-resolve path for MSAA when comparing the optional reflection.
    settings.surfaceReflections=true; settings.surfaceStrength=0; CHECK(render()); const auto pavingOff=Read(d);
    {
        const Settings saved=settings;
        settings.surfaceReflections=false;settings.puddles=true;settings.puddleStrength=1;
        settings.puddleCoverage=1;settings.puddleGrass=1;settings.puddleSoil=1;settings.puddleCity=1;
        auto unchanged=[&](const auto &before,const auto &after) {
            unsigned maximum=0;
            for(size_t i=0;i<before.size();++i)for(unsigned shift:{0u,8u,16u})
                maximum=std::max(maximum,unsigned(std::abs(int((before[i]>>shift)&255)-int((after[i]>>shift)&255))));
            // Native MSAA color resolves can differ by one coverage step at grid edges.
            return maximum<=(pp.MultiSampleType?32u:0u);
        };
        unsigned cityPixels=0;
        for(DWORD tag:{32u,2048u,4096u,4u}) {
            paving->SetPrivateData(EmitterTag,&tag,4,0);
            SceneFXFixture::puddleWater(fx.sceneFX(),0);CHECK(render());const auto dry=Read(d);
            SceneFXFixture::puddleWater(fx.sceneFX(),.5f);CHECK(render());const auto half=Read(d);
            SceneFXFixture::puddleWater(fx.sceneFX(),1);CHECK(render());const auto full=Read(d);
            const unsigned changed=Difference(dry,full),growing=Difference(dry,half);
            printf("Puddle material %lu: half=%u full=%u\n",tag,growing,changed);
            if(tag==4)CHECK(unchanged(dry,full));
            else {
                CHECK(changed>100 && changed>growing);
                CHECK(full[12*W+12]==dry[12*W+12] && full[50*W+20]==dry[50*W+20]);
                if(tag==32) { cityPixels=changed; CHECK(Save(full,L"build/puddles-city.bmp")); }
                if(tag==2048) { CHECK(changed!=cityPixels);CHECK(Save(full,L"build/puddles-grass.bmp")); }
                if(tag==4096)CHECK(Save(full,L"build/puddles-soil.bmp"));
                if(tag==2048 || tag==4096) {
                    surfaceTerrainAlpha=true;CHECK(render());CHECK(unchanged(full,Read(d)));
                    surfaceTerrainAlpha=false;
                }
                settings.puddleCoverage=0;CHECK(render());CHECK(unchanged(dry,Read(d)));
                settings.puddleCoverage=1;
                float &coverage=tag==32?settings.puddleCity:tag==2048?settings.puddleGrass:settings.puddleSoil;
                coverage=0;CHECK(render());CHECK(unchanged(dry,Read(d)));coverage=1;
                settings.puddleStrength=0;CHECK(render());CHECK(unchanged(dry,Read(d)));settings.puddleStrength=1;
                SceneFXFixture::puddleWater(fx.sceneFX(),1,1);CHECK(render());const auto ripples=Read(d);
                CHECK(Difference(full,ripples)>0);
                CHECK(ripples[12*W+12]==dry[12*W+12]);
                SceneFXFixture::puddleWater(fx.sceneFX(),1);
            }
        }
        settings=saved;paving->SetPrivateData(EmitterTag,&pavingTag,4,0);
        SceneFXFixture::puddleWater(fx.sceneFX(),0);
    }
    settings.surfaceReflections=true; settings.surfaceStrength=1; settings.surfaceRoughness=.5f;
    CHECK(render()); const auto pavingOn=Read(d);
    printf("Paving reflection pixels: %u\n",Difference(pavingOff,pavingOn));
    CHECK(Difference(pavingOff,pavingOn)>100);
    surfaceTerrainAlpha=true;
    CHECK(render() && Difference(pavingOff,Read(d))>100);
    surfaceTerrainAlpha=false;
    unsigned reflectedBlue=0;
    for(UINT y=145;y<H;++y)for(UINT x=0;x<W;++x) {
        const auto a=pavingOff[y*W+x],b=pavingOn[y*W+x];
        reflectedBlue+=int(b&255)>int(a&255)+4 && int((a>>16)&255)>int((b>>16)&255)+2;
    }
    printf("Blue object reflected on paving: %u pixels\n",reflectedBlue);
    CHECK(reflectedBlue>200); // Native MSAA resolve differences alone cannot satisfy this.
    CHECK(pavingOn[12*W+12]==pavingOff[12*W+12]);
    CHECK(pavingOn[50*W+20]==pavingOff[50*W+20]);
    CHECK(Save(pavingOff,L"build/surface-reflections-off.bmp"));
    CHECK(Save(pavingOn,L"build/surface-reflections-on.bmp"));
    // Off-center perspective used by the alternative camera.
    projection._32=-.18f;
    settings.surfaceReflections=false;
    CHECK(render()); const auto shiftedOff=Read(d);
    settings.surfaceReflections=true;
    CHECK(render() && fx.sceneFX().depthReady());
    const auto shiftedOn=Read(d);
    unsigned shiftedBlue=0;
    for(UINT y=145;y<H;++y)for(UINT x=0;x<W;++x) {
        const auto a=shiftedOff[y*W+x],b=shiftedOn[y*W+x];
        shiftedBlue+=int(b&255)>int(a&255)+4 && int((a>>16)&255)>int((b>>16)&255)+2;
    }
    printf("Off-center paving reflection: %u pixels\n",shiftedBlue);
    CHECK(shiftedBlue>200);
    {
        const bool quality=settings.sceneQuality;
        const float wall[][8]={{-3,0,18,0,0,-1,0,0},{3,0,18,0,0,-1,1,0},{-3,7,18,0,0,-1,0,1},
                               {-3,7,18,0,0,-1,0,1},{3,0,18,0,0,-1,1,0},{3,7,18,0,0,-1,1,1}};
        CHECK(SUCCEEDED(d->CreateTexture(1,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,mirrorRed.out(),nullptr)));
        CHECK(SUCCEEDED(mirrorRed->LockRect(0,&lock,nullptr,0)));
        *static_cast<DWORD *>(lock.pBits)=0xffff1010;
        mirrorRed->UnlockRect(0);
        CHECK(SUCCEEDED(d->CreateVertexBuffer(sizeof(wall),D3DUSAGE_WRITEONLY,0x112,D3DPOOL_MANAGED,
                                              mirrorWall.out(),nullptr)));
        void *vertices=nullptr;
        CHECK(SUCCEEDED(mirrorWall->Lock(0,0,&vertices,0)));
        memcpy(vertices,wall,sizeof(wall));
        mirrorWall->Unlock();
        {
            const auto saved=settings;
            // Retain the same MSAA resolve path for the shadow-free reference.
            settings.surfaceStrength=0;
            settings.timeOverride=true;
            settings.timeMinutes=495;
            planeOnly=true;
            settings.shadowLighting=0;
            CHECK(render());
            const auto unlit=Read(d);
            settings.shadowFX=true;
            CHECK(render() && fx.sceneFX().depthReady());
            const auto shaded=Read(d);
            CHECK(ColorDifference(unlit,shaded)>100);
            CHECK(shaded[12*W+12]==unlit[12*W+12]);
            // A band of daylight mist crosses the lit and shadowed plane.
            CHECK(SUCCEEDED(d->CreateTexture(W,H,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,mistMask.out(),nullptr)));
            CHECK(SUCCEEDED(mistMask->LockRect(0,&lock,nullptr,0)));
            for(UINT y=0;y<H;++y) {
                auto *row=reinterpret_cast<DWORD *>(static_cast<BYTE *>(lock.pBits)+y*lock.Pitch);
                for(UINT x=0;x<W;++x)row[x]=(x%32<16)?0x80000000u:0;
            }
            mistMask->UnlockRect(0);
            CHECK(render());
            const auto glowing=Read(d);
            unsigned restored=0,isolated=0;
            for(size_t i=0;i<shaded.size();++i) {
                const bool covered=(i%W)%32<16;
                if(!covered || shaded[i]==unlit[i])CHECK(glowing[i]==shaded[i]);
                if(Luma(unlit[i])>Luma(shaded[i])+8) {
                    if(covered)restored+=Luma(glowing[i])>Luma(shaded[i])+8;
                    else ++isolated;
                }
            }
            CHECK(restored>50 && isolated>50);
            mistMask.out();
            {
                const auto beforeCanopy=settings;
                settings.trees=settings.treeFoliage=true;
                settings.aoStrength=1.9f;
                settings.shadowStrength=.92f;
                const auto *leaf=std::find_if(std::begin(TreeAssets),std::end(TreeAssets),[](const TreeAsset &a){
                    return a.kind==VegetationKind::Foliage && a.alternate!=a.winter;
                });
                CHECK(leaf!=std::end(TreeAssets));
                unsigned treeId=unsigned(leaf-TreeAssets)+1;
                Com<IDirect3DTexture9> source;
                CHECK(SUCCEEDED(d->CreateTexture(1,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,source.out(),nullptr)));
                CHECK(SUCCEEDED(source->SetPrivateData(TreeTag,&treeId,4,0)));
                for(unsigned mode=0;mode<4;++mode) {
                    settings.shadowFX=(mode&1)!=0;
                    settings.ssao=(mode&2)!=0;
                    settings.treeWinterFoliage=mode==2;
                    settings.treeAlternativeStyle=mode==1;
                    cameraYaw=(int(mode)-2)*.012f;
                    canopy=nullptr;CHECK(render());const auto clean=Read(d);
                    canopy=source;
                    canopyAlpha=0;canopyGuard=true;canopyReference=false;constantFade=false;
                    CHECK(render() && ColorDifference(clean,Read(d))==0);
                    canopyAlpha=72;
                    canopyGuard=false;canopyReference=true;
                    CHECK(render());const auto reference=Read(d);
                    CHECK(ColorDifference(clean,reference)>100);
                    canopyReference=false;
                    for(bool constant:{false,true}) {
                        constantFade=constant;
                        canopyGuard=false;CHECK(render());const auto broken=Read(d);
                        canopyGuard=true;CHECK(render());const auto fixed=Read(d);
                        const auto bad=ColorDifference(reference,broken),remaining=ColorDifference(reference,fixed);
                        printf("Canopy fade shadow=%d AO=%d factor=%d: %u -> %u mismatched pixels\n",
                               settings.shadowFX,settings.ssao,constant,bad,remaining);
                        CHECK(remaining==0);
                        if(constant || mode==3)CHECK(bad>100);
                        if(mode==3 && constant) {
                            CHECK(Save(broken,L"build/canopy-before.bmp"));
                            CHECK(Save(fixed,L"build/canopy-after.bmp"));
                        }
                    }
                }
                canopy=nullptr;cameraYaw=0;settings=beforeCanopy;
                CHECK(render());
            }
            // A distant wall must not block a nearby downward lamp. Check
            // only receivers actually darkened by the directional shadow.
            if(darkonPost.p) {
                const auto noLamp=settings;
                settings.localLighting=true;settings.localRange=2;settings.localStrength=2;
                showPost=true;CHECK(render());const auto relit=Read(d);
                unsigned shadowPixels=0,litShadowPixels=0;
                for(size_t i=0;i<shaded.size();++i)if(Luma(unlit[i])>Luma(shaded[i])+8) {
                    ++shadowPixels;
                    litShadowPixels+=Luma(relit[i])>Luma(shaded[i])+8;
                }
                printf("Darkon light inside directional shadow: %u/%u pixels\n",litShadowPixels,shadowPixels);
                CHECK(litShadowPixels>100);
                showPost=false;settings=noLamp;
                CHECK(render());
            }
            {
                StateGuard restore(d);
                CHECK(restore.valid());
                Com<IDirect3DTexture9> native;
                CHECK(SUCCEEDED(d->CreateTexture(2048,2048,1,D3DUSAGE_RENDERTARGET,D3DFMT_R5G6B5,
                                                 D3DPOOL_DEFAULT,native.out(),nullptr)));
                d->SetPixelShader(nullptr);
                d->SetTextureStageState(2,D3DTSS_COLOROP,D3DTOP_MODULATE);
                d->SetTextureStageState(2,D3DTSS_COLORARG1,D3DTA_CURRENT);
                d->SetTextureStageState(2,D3DTSS_COLORARG2,D3DTA_TEXTURE);
                d->SetTextureStageState(2,D3DTSS_TEXCOORDINDEX,D3DTSS_TCI_CAMERASPACEPOSITION);
                d->SetTextureStageState(2,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_COUNT2);
                auto op=[&] {
                    DWORD value=0;
                    d->GetTextureStageState(2,D3DTSS_COLOROP,&value);
                    return value;
                };
                d->SetTexture(2,mirrorRed);
                fx.sceneFX().muteNativeShadow(settings);
                CHECK(op()==D3DTOP_MODULATE);
                d->SetTexture(2,native);
                auto disabled=settings;
                disabled.shadowFX=false;
                fx.sceneFX().muteNativeShadow(disabled);
                CHECK(op()==D3DTOP_MODULATE);
                fx.sceneFX().muteNativeShadow(settings);
                CHECK(op()==D3DTOP_SELECTARG1);
                fx.sceneFX().restoreNativeShadow();
                CHECK(op()==D3DTOP_MODULATE);
                auto &scene=fx.sceneFX();
                auto actorsOnly=settings;
                actorsOnly.shadowWorld=false;
                scene.beginFrame(false,839);
                scene.observe(actorsOnly);
                d->SetTextureStageState(2,D3DTSS_COLORARG1,D3DTA_TEXTURE);
                d->SetTextureStageState(2,D3DTSS_COLORARG2,D3DTA_CURRENT);
                for (DWORD count : {3u,4u}) {
                    d->SetTextureStageState(2,D3DTSS_TEXTURETRANSFORMFLAGS,count|D3DTTFF_PROJECTED);
                    scene.muteNativeShadow(actorsOnly);
                    CHECK(op()==D3DTOP_SELECTARG2);
                    scene.restoreNativeShadow();
                    CHECK(op()==D3DTOP_MODULATE);
                }
                Com<IDirect3DSurface9> rt,depth;
                CHECK(SUCCEEDED(native->GetSurfaceLevel(0,rt.out())) &&
                      SUCCEEDED(d->GetDepthStencilSurface(depth.out())));
                CHECK(SUCCEEDED(d->SetDepthStencilSurface(nullptr)));
                scene.observeShadowTarget(rt);
                CHECK(SUCCEEDED(d->SetDepthStencilSurface(depth)));
                scene.beginFrame(false,839,0,true);
                scene.observe(settings);
                d->SetTextureStageState(2,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_DISABLE);
                d->SetTextureStageState(2,D3DTSS_COLOROP,D3DTOP_MODULATE2X);
                scene.muteNativeShadow(settings);
                CHECK(op()==D3DTOP_SELECTARG2);
                scene.restoreNativeShadow();
                CHECK(op()==D3DTOP_MODULATE2X);
                auto zero=settings;
                zero.shadowStrength=0;
                scene.muteNativeShadow(zero);
                CHECK(op()==D3DTOP_MODULATE2X);
                scene.beginFrame(false,839);
                scene.observe(settings);
                scene.muteNativeShadow(settings);
                CHECK(op()==D3DTOP_MODULATE2X);
            }
            settings.shadowWorld=false;
            CHECK(render() && ColorDifference(unlit,Read(d))<100);
            settings.shadowWorld=true;
            settings.shadowDetailed=true;
            settings.timeMinutes=1060;
            CHECK(render() && ColorDifference(shaded,Read(d))>100);
            // Lighting can extend well beyond the shadow map without
            // changing its scale or the size of the caster silhouette.
            cameraOrbit=true;cameraRadius=32;cameraHeight=16;
            settings.shadowDistance=16;settings.shadowLightDistance=16;
            settings.shadowLighting=1;
            CHECK(render());
            const auto shortRange=Read(d);
            const auto coverage=SceneFXFixture::shadowCoverage(fx.sceneFX(),d);
            settings.shadowLightDistance=110;
            CHECK(render() && ColorDifference(shortRange,Read(d))>100);
            CHECK(SceneFXFixture::shadowCoverage(fx.sceneFX(),d)==coverage);
            const auto distant=Read(d);
            settings.shadowDetailed=false;
            CHECK(render());
            const auto economy=Read(d);
            unsigned stripes=0;
            for(UINT y=H/4;y<H*3/4;++y) for(UINT x=W/2-24;x<W/2+24;++x) {
                const UINT k=y*W+x;
                auto step=[&](const auto &pixels) {
                    return std::abs(int(pixels[k]&255)-int(pixels[k-W]&255));
                };
                if(step(economy)>step(distant)+4) ++stripes;
            }
            printf("ShadowFX distant lighting: striped pixels=%u\n",stripes);
            CHECK(stripes<50);
            settings.shadowDistance=44;settings.shadowLighting=0;
            cameraRadius=12;cameraHeight=4;
            CHECK(SUCCEEDED(d->CreateIndexBuffer(12,0,D3DFMT_INDEX16,D3DPOOL_MANAGED,casterIndices.out(),nullptr)));
            CHECK(SUCCEEDED(casterIndices->Lock(0,0,&vertices,0)));
            for(WORD i=0;i<6;++i) static_cast<WORD *>(vertices)[i]=i;
            casterIndices->Unlock();
            const D3DVERTEXELEMENT9 layout[]={
                {0,0,D3DDECLTYPE_FLOAT3,0,D3DDECLUSAGE_POSITION,0},
                {0,12,D3DDECLTYPE_FLOAT2,0,D3DDECLUSAGE_BLENDWEIGHT,0},
                {0,20,D3DDECLTYPE_SHORT2,0,D3DDECLUSAGE_BLENDINDICES,0},
                {0,24,D3DDECLTYPE_FLOAT3,0,D3DDECLUSAGE_NORMAL,0},
                {0,36,D3DDECLTYPE_FLOAT2,0,D3DDECLUSAGE_TEXCOORD,0}, D3DDECL_END()};
            CHECK(SUCCEEDED(d->CreateVertexDeclaration(layout,skinLayout.out())));
            CHECK(SUCCEEDED(d->CreateVertexBuffer(132,0,0,D3DPOOL_MANAGED,skinVertices.out(),nullptr)));
            CHECK(SUCCEEDED(skinVertices->Lock(0,0,&vertices,0)));
            memset(vertices,0,132);
            skinVertices->Unlock();
            attachmentCaster=true;
            CHECK(render() && SceneFXFixture::actorDraws(fx.sceneFX())==3);
            CHECK(SceneFXFixture::actorReady(fx.sceneFX()) && SceneFXFixture::shadowDraws(fx.sceneFX())==1);
            settings.shadowActors=false;
            CHECK(render() && SceneFXFixture::actorDraws(fx.sceneFX())==0 && SceneFXFixture::shadowDraws(fx.sceneFX())==1);
            settings.shadowActors=true;
            attachmentCaster=false;
            // A stationary caster can move by whole texels in the light map,
            // but camera rotation alone must not change its silhouette area.
            sceneOffset={6994,100,3263};
            cameraOrbit=true;
            int lo=INT_MAX,hi=0;
            for(int i=0;i<12;++i) {
                cameraYaw=(i-6)*.026f;
                CHECK(render());
                const int n=SceneFXFixture::shadowCoverage(fx.sceneFX(),d);
                CHECK(n>100);
                lo=std::min(lo,n);
                hi=std::max(hi,n);
            }
            printf("ShadowFX rotating camera: coverage=%d..%d\n",lo,hi);
            CHECK(hi-lo<5);
            // Stable caster area alone cannot detect a flashing receiver.
            // A tiny orbit should move a soft shadow by less than a pixel.
            for(bool detailed:{false,true}){
                settings.shadowDetailed=detailed;
                settings.shadowLighting=.72f;
                cameraYaw=.08f;
                settings.shadowFX=false;
                CHECK(render());
                const auto baseline=Read(d);
                settings.shadowFX=true;
                CHECK(render());
                const auto before=Read(d);
                cameraYaw+=.0002f;
                CHECK(render());
                const auto after=Read(d);
                CHECK(before.size()==W*H && after.size()==before.size() && baseline.size()==before.size());
                unsigned jumps=0,covered=0;
                for(UINT y=H/2;y<H-16;++y)for(UINT x=W/4;x<3*W/4;++x){
                    const auto i=y*W+x;
                    jumps+=std::abs(Luma(before[i])-Luma(after[i]))>16;
                    covered+=std::abs(Luma(before[i])-Luma(baseline[i]))>12;
                }
                printf("ShadowFX subpixel orbit: detailed=%d jumps=%u covered=%u\n",int(detailed),jumps,covered);
                CHECK(covered>100 && jumps<W*H/1000);
            }
            settings.shadowLighting=0;
            cameraOrbit=false;
            cameraYaw=0;
            sceneOffset={};
            // The client stops submitting a stationary mesh at the frustum
            // edge. Keep its shadow until the mesh is written or replaced.
            extraCaster=terrainCaster=true;
            CHECK(render() && render());
            CHECK(SceneFXFixture::terrainDraws(fx.sceneFX())==2);
            extraCaster=terrainCaster=false;
            SceneFXFixture::skipFrames(fx.sceneFX());
            CHECK(render() && SceneFXFixture::shadowDraws(fx.sceneFX())==2);
            CHECK(SceneFXFixture::terrainDraws(fx.sceneFX())==2);
            CHECK(SUCCEEDED(mirrorWall->FreePrivateData(SceneryTag)));
            CHECK(render() && SceneFXFixture::shadowDraws(fx.sceneFX())==1);
            CHECK(SceneFXFixture::terrainDraws(fx.sceneFX())==0);
            // The rigid plaza is also a receiver. At grazing angles a sign error
            // in the tap-depth adjustment draws parallel stripes on the plaza.
            selfShadow=true;
            for (float slope : {0.f,.32f,-.42f}) for (bool detailed : {false,true}) {
                shadowSlope=slope;
                cameraYaw=slope*.7f;
                surfaceVerticesReady=false;
                settings.shadowDetailed=detailed;
                settings.shadowFX=false;
                CHECK(render());
                const auto reference=Read(d);
                settings.shadowFX=true;
                CHECK(render());
                const auto flat=Read(d);
                unsigned bands=0;
                for (UINT y=H*3/4; y<H-8; ++y)
                    for (UINT x=W/4; x<W*3/4; ++x)
                        bands+=Luma(reference[y*W+x])-Luma(flat[y*W+x])>12;
                printf("ShadowFX self-shadow pixels: slope=%.2f detailed=%d bands=%u\n",slope,int(detailed),bands);
                CHECK(bands<10);
            }
            cameraYaw=shadowSlope=0;
            surfaceVerticesReady=false;
            selfShadow=false;
            // A thin post at Flaris coordinates, viewed from a fixed camera.
            // Advance one game second at a time around 18:06. Tiny changes
            // in sun direction must not resample the whole silhouette.
            {
                const auto initial=settings;
                const float post[][8]={{1.8f,0,1,0,0,-1,0,0},{2.2f,0,1,0,0,-1,1,0},{1.8f,3,1,0,0,-1,0,1},
                                      {1.8f,3,1,0,0,-1,0,1},{2.2f,0,1,0,0,-1,1,0},{2.2f,3,1,0,0,-1,1,1}};
                Com<IDirect3DVertexBuffer9> pole;
                CHECK(SUCCEEDED(d->CreateVertexBuffer(sizeof(post),D3DUSAGE_WRITEONLY,0x112,D3DPOOL_MANAGED,pole.out(),nullptr)));
                CHECK(SUCCEEDED(pole->Lock(0,0,&vertices,0)));
                memcpy(vertices,post,sizeof(post));
                pole->Unlock();
                std::swap(mirrorWall.p,pole.p);
                sceneOffset={6994,100,3263};
                cameraOrbit=true;
                settings.timeOverride=false;
                settings.shadowDistance=60;
                settings.shadowSoftness=.78f;
                settings.shadowStrength=.95f;
                settings.shadowLighting=0;
                for(bool detailed:{false,true}) {
                    settings.shadowDetailed=detailed;
                    clockMinutes=1086;
                    settings.shadowFX=false;
                    CHECK(render());const auto plain=Read(d);
                    settings.shadowFX=true;
                    CHECK(render());auto prev=Read(d);
                    CHECK(plain.size()==W*H && prev.size()==plain.size());
                    // An attached mesh must enter and leave immediately,
                    // even while the scenery mask has a valid history.
                    attachmentCaster=true;
                    CHECK(render() && SceneFXFixture::actorReady(fx.sceneFX()));
                    CHECK(ColorDifference(prev,Read(d))>10);
                    attachmentCaster=false;
                    CHECK(render() && ColorDifference(prev,Read(d))==0);
                    unsigned covered=0,jumps=0,total=0,peak=0;
                    for(UINT i=0;i<W*H;++i)covered+=Luma(plain[i])-Luma(prev[i])>12;
                    for(int step=1;step<=48;++step) {
                        clockMinutes=1086+step/60.f;
                        CHECK(render());auto frame=Read(d);
                        CHECK(frame.size()==prev.size());
                        for(UINT i=0;i<W*H;++i) {
                            const unsigned change=std::abs(Luma(frame[i])-Luma(prev[i]));
                            jumps+=change>8;
                            peak=std::max(peak,change);
                            total+=change;
                        }
                        prev.swap(frame);
                    }
                    printf("ShadowFX moving sun: detailed=%d coverage=%u jumps=%u total=%u peak=%u\n",
                           int(detailed),covered,jumps,total,peak);
                    CHECK(covered>100 && jumps<covered && total<covered*55);
                    cameraYaw=.14f;
                    CHECK(render());const auto turned=Read(d);
                    settings.timeOverride=settings.freezeTime=true;
                    CHECK(render() && ColorDifference(turned,Read(d))==0);
                    settings.timeOverride=false;
                    cameraYaw=0;
                }
                std::swap(mirrorWall.p,pole.p);
                sceneOffset={};
                cameraOrbit=false;
                clockMinutes=-1;
                settings=initial;
            }
            planeOnly=false;
            settings=saved;
        }
        unsigned baseline=0;
        for (int pass=0;pass<4;++pass) {
            settings.sceneQuality=pass!=3;
            buriedPaving=pass==1;
            raisedTrim=pass==2;
            CHECK(render());
            const auto image=Read(d);
            unsigned red=0;
            for(UINT y=145;y<H;++y)for(UINT x=0;x<W;++x) {
                DWORD pixel=image[y*W+x];
                red+=int((pixel>>16)&255)>int(pixel&255)+70;
            }
            printf("Planar red reflection (quality %d, buried %d, trim %d): %u pixels\n",
                   int(settings.sceneQuality),int(buriedPaving),int(raisedTrim),red);
            if(pass==0){baseline=red;CHECK(red>200);}
            if(buriedPaving)CHECK(red>=baseline*99/100);
            if(raisedTrim)CHECK(red>baseline/2);
            if(!settings.sceneQuality)CHECK(red==0);
        }
        // Move the seam across the plane selector's center sample. The red
        // wall is absent from the source image, so neither half can use SSR.
        settings.sceneQuality=true;
        splitPaving=true;
        for (float shift : {-.08f, .08f}) {
            projection._31=shift;
            CHECK(render());
            const auto image=Read(d);
            CHECK(image.size()==W*H);
            unsigned left=0,right=0;
            const int seam=int((1+shift)*W/2);
            for (UINT y=145;y<H;++y) for (int x=0;x<int(W);++x) {
                DWORD pixel=image[y*W+x];
                if (int((pixel>>16)&255)<=int(pixel&255)+70) continue;
                left+=x<seam-4;
                right+=x>seam+4;
            }
            printf("Split plaza shift %.2f: raised=%u street=%u\n",shift,left,right);
            CHECK(left>80 && right>80);
        }
        projection._31=0;
        splitPaving=false;
        // The Flaris correction is local to this frame, including when
        // sky capture falls back to the daylight gradient.
        settings.sceneQuality=true;
        cameraOrbit=true;
        cameraHeight=20; // Reflect the blue zenith of the test cube.
        for (bool captured : {false,true}) {
            horizonCube=captured;
            CHECK(render()); const auto saint=Read(d);
            flarisPaving=true;
            CHECK(render()); const auto flaris=Read(d);
            flarisPaving=false;
            CHECK(render()); const auto returned=Read(d);
            unsigned cooler=0, restored=0;
            for (UINT y=H*3/4; y<H-2; ++y) for (UINT x=2; x<W-2; ++x) {
                const auto at=y*W+x;
                auto tint=[](DWORD p){return int(p&255)-int((p>>16)&255);};
                if (tint(saint[at])>tint(flaris[at])+5) {
                    ++cooler;
                    if (std::abs(tint(saint[at])-tint(returned[at]))<=2) ++restored;
                }
            }
            printf("Saint Morning sky (cube %d): %u cooler pixels, %u restored\n",
                   int(captured),cooler,restored);
            CHECK(cooler>W*H/100 && restored>cooler*95/100);
        }
        // A steep tilt can remove the native panorama for one frame.
        // Overhead paving must keep the same clock colour without that cube.
        const auto savedSky=settings.sky;
        settings.sky=true;flarisPaving=true;clockMinutes=720;
        cameraHeight=38;
        horizonCube=true;CHECK(render());const auto overhead=Read(d);
        horizonCube=false;CHECK(render());const auto culled=Read(d);
        unsigned delta=0;
        for(UINT y=H*3/4;y<H-2;++y)for(UINT x=2;x<W-2;++x)
            for(unsigned shift:{0u,8u,16u})
                delta=std::max(delta,unsigned(std::abs(int((overhead[y*W+x]>>shift)&255)-int((culled[y*W+x]>>shift)&255))));
        printf("Overhead sky culling delta: %u\n",delta);
        CHECK(delta<=(pp.MultiSampleType?32u:2u));
        settings.sky=savedSky;flarisPaving=false;clockMinutes=-1;
        cameraHeight=4;
        cameraOrbit=false;
        horizonCube=false;
        mirrorWall.out();
        mirrorRed.out();
        settings.sceneQuality=quality;
    }
    projection._32=0;
    CHECK(render());
    auto maximumDelta=[](const auto &a,const auto &b) {
        unsigned maximum=0;
        for(size_t i=0;i<a.size();++i)for(unsigned shift:{0u,8u,16u})
            maximum=std::max(maximum,unsigned(std::abs(int((a[i]>>shift)&255)-int((b[i]>>shift)&255))));
        return maximum;
    };
    CHECK(maximumDelta(pavingOff,pavingOn)>10);
    // Native terrain can first introduce paving with partial blend-map coverage.
    // Coverage changes reflectance, never the receiver depth or the reflected silhouette.
    surfaceBlend=true;
    unsigned previousBlue=0;unsigned long long previousEnergy=0;
    for(BYTE coverage:{BYTE(64),BYTE(128),BYTE(192),BYTE(255)}) {
        CHECK(setSurfaceCoverage(coverage));CHECK(render());const auto partial=Read(d);
        modulatedLayer=true;CHECK(render());const auto modulated=Read(d);modulatedLayer=false;
        CHECK(maximumDelta(partial,modulated)<=(pp.MultiSampleType?32u:1u));
        unsigned blue=0;unsigned long long energy=0;
        for(UINT y=145;y<H;++y)for(UINT x=0;x<W;++x) {
            const auto a=pavingOff[y*W+x],b=partial[y*W+x];
            blue+=int(b&255)>int(a&255)+2 && int((a>>16)&255)>int((b>>16)&255)+1;
            if(int(b&255)>int(a&255))energy+=int(b&255)-int(a&255);
        }
        printf("Blended paving coverage %u: reflected pixels=%u, energy=%llu\n",unsigned(coverage),blue,energy);
        CHECK(blue>200 && blue>=previousBlue && energy>previousEnergy);previousBlue=blue;previousEnergy=energy;
        CHECK(partial[12*W+12]==pavingOff[12*W+12]);
        if(coverage==128)CHECK(Save(partial,L"build/surface-blended-paving.bmp"));
        if(coverage==255) {
            printf("Opaque/fully blended paving delta: %u\n",maximumDelta(partial,pavingOn));
            CHECK(maximumDelta(partial,pavingOn)<=(pp.MultiSampleType?32u:1u));
        }
    }
    surfaceBlend=false;
    // Smoothed artist normals must not cut holes in an otherwise flat paving triangle.
    // Native MSAA color resolves may differ by one 8-sample coverage step at grid edges.
    const unsigned pavingResolveTolerance=pp.MultiSampleType?32u:1u;
    surfaceBuffered=false;surfaceBadNormals=true;CHECK(render());
    CHECK(maximumDelta(pavingOn,Read(d))<=pavingResolveTolerance);surfaceBadNormals=false;
    sceneOffset={7000,100,3300};CHECK(render());const auto offsetStone=Read(d);
    unsigned offsetBlue=0;
    for(UINT y=145;y<H;++y)for(UINT x=0;x<W;++x) {
        const auto a=pavingOff[y*W+x],b=offsetStone[y*W+x];
        offsetBlue+=int(b&255)>int(a&255)+4 && int((a>>16)&255)>int((b>>16)&255)+2;
    }
    CHECK(offsetBlue>reflectedBlue*9/10);
    sceneOffset={};
    surfaceBuffered=false;CHECK(render());
    CHECK(maximumDelta(pavingOn,Read(d))<=pavingResolveTolerance);
    surfaceBuffered=true;
    surfacePattern=true;settings.surfaceRoughness=0;CHECK(render());const auto sharpStone=Read(d);
    settings.surfaceRoughness=1;CHECK(render());const auto roughStone=Read(d);
    CHECK(Difference(sharpStone,roughStone)>100);
    // The reflected blue and gold stripes should merge on rough stone.
    // Measure chroma below the wall, excluding the neutral checkerboard.
    auto stripeContrast=[&](const auto &frame) {
        unsigned contrast=0;
        for(UINT y=H*39/100;y<H/2;++y)for(UINT x=W*47/100;x<W*53/100;++x) {
            const auto rgb=frame[y*W+x];
            contrast+=std::abs(int(rgb&255)-int((rgb>>16)&255));
        }
        return contrast;
    };
    CHECK(stripeContrast(roughStone)<stripeContrast(sharpStone));
    CHECK(Save(sharpStone,L"build/surface-polished.bmp"));CHECK(Save(roughStone,L"build/surface-rough.bmp"));
    surfacePattern=false;settings.surfaceRoughness=.5f;
    planeOnly=true;horizonCube=true;settings.surfaceStrength=0;CHECK(render());const auto dryStone=Read(d);
    settings.surfaceStrength=1;CHECK(render());const auto skyStone=Read(d);
    CHECK(Difference(dryStone,skyStone)>500);
    CHECK(skyStone[50*W+20]==dryStone[50*W+20] && skyStone[12*W+12]==dryStone[12*W+12]);
    CHECK(Save(skyStone,L"build/surface-sky-gloss.bmp"));
    // An empty, horizontal receiver cannot reflect its own paving. Changing the
    // search range must leave the captured-sky fallback intact at overhead angles.
    cameraOrbit=true;cameraYaw=.3f;
    for(bool detailed:{false,true})for(const auto bias:std::array<std::array<float,2>,5>{{
        {0,0},{-.0000005f,0},{-.000001f,0},{0,-1},{0,1}}})for(float elevation:{4.f,12.f,35.f,65.f,120.f,180.f}) {
        cameraHeight=elevation;surfaceDepthBias=bias[0];surfaceSlopeBias=bias[1];settings.sceneQuality=detailed;
        settings.surfaceStrength=0;CHECK(render());const auto bareStone=Read(d);settings.surfaceStrength=1;
        settings.surfaceDistance=0;CHECK(render());const auto skyOnlyStone=Read(d);
        settings.surfaceDistance=50;CHECK(render());const auto tracedStone=Read(d);
        printf("Overhead paving height %.0f bias=%.7f slope=%.1f detailed=%d: range mismatch=%u, delta=%u\n",elevation,bias[0],bias[1],detailed,
            Difference(skyOnlyStone,tracedStone),maximumDelta(skyOnlyStone,tracedStone));
        unsigned untouched=0,interior=0;
        for(UINT y=4;y+4<H;++y)for(UINT x=4;x+4<W;++x) {
            const size_t at=y*W+x;
            if((bareStone[at]&0xffffff)!=0x808080 || (bareStone[at-4]&0xffffff)!=0x808080 ||
               (bareStone[at+4]&0xffffff)!=0x808080 || (bareStone[at-4*W]&0xffffff)!=0x808080 ||
               (bareStone[at+4*W]&0xffffff)!=0x808080)continue;
            ++interior;untouched+=(tracedStone[at]&0xffffff)==0x808080;
        }
        printf("Overhead paving coverage: unchanged=%u / %u interior pixels\n",untouched,interior);
        CHECK(Save(tracedStone,L"build/surface-overhead.bmp"));
        if(!pp.MultiSampleType && !detailed && bias[0]==-.000001f && !bias[1] && elevation==180)
            CHECK(Save(tracedStone,L"build/surface-overhead-fixed.bmp"));
        CHECK(maximumDelta(skyOnlyStone,tracedStone)<=(pp.MultiSampleType?32u:1u));
        CHECK(interior>100 && untouched<interior/50);
    }
    // Contrast on an empty receiver exposes false self-hits as displaced tile textures.
    // Sweep fractional camera positions with the native game's D16 path as well as D24.
    surfaceDepthBias=surfaceSlopeBias=0;pavingChecker=true;
    for(bool detailed:{false,true})for(float elevation:{12.f,35.f,65.f,120.f,180.f})for(int motion=0;motion<3;++motion) {
        settings.sceneQuality=detailed;cameraHeight=elevation+.17f*motion;cameraYaw=.3f+.003f*motion;
        settings.surfaceDistance=0;CHECK(render());const auto environmentOnly=Read(d);
        settings.surfaceDistance=100;CHECK(render());const auto traced=Read(d);
        printf("Textured empty paving: height=%.2f detailed=%d delta=%u\n",cameraHeight,detailed,maximumDelta(environmentOnly,traced));
        CHECK(maximumDelta(environmentOnly,traced)<=pavingResolveTolerance);
    }
    pavingChecker=false;
    // Quantized depth must not turn a known horizontal receiver's light normal into
    // a staircase. Test both field resolutions while the camera moves above the lamp.
    settings.localLighting=true;nativePoint=true;settings.localRange=8;
    for(bool detailed:{false,true})for(int motion=0;motion<6;++motion) {
        settings.sceneQuality=detailed;cameraHeight=35+.17f*motion;cameraYaw=.3f+.003f*motion;
        CHECK(render());float error=0;
        const float expectedAlpha=(1-cameraHeight/std::sqrt(cameraHeight*cameraHeight+144))*.5f;
        const float energy=SceneFXFixture::lightMaximum(fx.sceneFX(),d,expectedAlpha,&error);
        printf("Moving paving light: detailed=%d frame=%d energy=%.3f normal error=%.5f\n",detailed,motion,energy,error);
        CHECK(energy>.05f && error<.005f);
    }
    settings.localLighting=false;nativePoint=false;settings.localRange=1.55f;
    // The native terrain stores absolute world coordinates in its vertex buffer;
    // a translated local mesh does not exercise the same fixed-function precision.
    absoluteWorldVertices=true;sceneOffset={6994,100,3263};surfaceVerticesReady=false;
    const auto savedProjection=projection;
    for(bool nativeProjection:{false,true}) {
        projection=savedProjection;absoluteWorldStep=nativeProjection?8.f:1.f;surfaceVerticesReady=false;
        if(nativeProjection){projection._11=1.357995f;projection._22=2.4142134f;projection._33=1.00095797f;projection._43=-.49046943f;}
        cameraRadius=nativeProjection?14.11f:12.f;
        for(int motion=0;motion<6;++motion) {
            cameraHeight=16.73364f+.17f*motion;cameraYaw=.3f+.003f*motion;
            settings.surfaceStrength=0;CHECK(render());const auto bare=Read(d);
            settings.surfaceStrength=1;CHECK(render());const auto coated=Read(d);unsigned interior=0,missing=0;
            for(UINT y=4;y+4<H;++y)for(UINT x=4;x+4<W;++x) {
                const size_t at=y*W+x;
                if((bare[at]&0xffffff)!=0x808080 || (bare[at-4]&0xffffff)!=0x808080 ||
                   (bare[at+4]&0xffffff)!=0x808080 || (bare[at-4*W]&0xffffff)!=0x808080 ||
                   (bare[at+4*W]&0xffffff)!=0x808080)continue;
                ++interior;missing+=(coated[at]&0xffffff)==0x808080;
            }
            printf("Absolute-world paving: frame=%d missing=%u/%u\n",motion,missing,interior);
            CHECK(Save(coated,L"build/surface-absolute-world.bmp"));
            CHECK(interior>100 && missing<std::max(4u,interior/2000));
        }
    }
    absoluteWorldVertices=false;surfaceVerticesReady=false;projection=savedProjection;cameraRadius=12;
    surfaceBlend=true;sceneOffset={7000,100,3300};
    // Both constant and spatially varying coverage must remain continuous while
    // camera height changes through fractional values during a jump.
    for(bool buffered:{false,true})for(bool gradient:{false,true})for(const auto layers:std::array<std::array<unsigned,2>,3>{{{16,16},{16,64},{32,4}}})for(float elevation:{4.f,12.f,35.f,65.f,120.f}) {
        surfaceBuffered=buffered;
        surfaceGradient=gradient;
        surfaceLayers=layers[0];CHECK(setSurfaceCoverage(BYTE(layers[1])));cameraHeight=elevation;
        for(int motion=0;motion<6;++motion) {
            cameraHeight=elevation+std::sin(float(motion+1))*.73f;
            cameraYaw=.3f+motion*.002f;settings.surfaceStrength=0;CHECK(render());const auto bare=Read(d);
            settings.surfaceStrength=1;CHECK(render());const auto coated=Read(d);unsigned untouched=0,interior=0;
            for(UINT y=4;y+4<H;++y)for(UINT x=4;x+4<W;++x) {
                const size_t at=y*W+x;
                if((bare[at]&0xffffff)!=0x808080 || (bare[at-4]&0xffffff)!=0x808080 ||
                   (bare[at+4]&0xffffff)!=0x808080 || (bare[at-4*W]&0xffffff)!=0x808080 ||
                   (bare[at+4*W]&0xffffff)!=0x808080)continue;
                ++interior;untouched+=(coated[at]&0xffffff)==0x808080;
            }
            printf("Moving layered paving: buffered=%d gradient=%d layers=%u alpha=%u height=%.3f frame=%d missing=%u/%u\n",
                buffered,gradient,layers[0],layers[1],cameraHeight,motion,untouched,interior);
            CHECK(Save(coated,L"build/surface-moving-layers.bmp"));
            CHECK(interior>100 && untouched<std::max(4u,interior/2000));
        }
    }
    surfaceGradient=false;surfaceLayers=1;sceneOffset={};cameraHeight=4.37f;
    CHECK(setSurfaceCoverage(255));CHECK(render());const auto visibleReceiver=Read(d);
    surfaceInvisibleLayer=true;CHECK(render());
    CHECK(maximumDelta(visibleReceiver,Read(d))==0);
    surfaceInvisibleLayer=false;surfaceBlend=false;
    cameraOrbit=false;cameraYaw=0;cameraHeight=4;surfaceDepthBias=surfaceSlopeBias=0;settings.surfaceDistance=50;settings.sceneQuality=false;
    foreground=true;settings.surfaceStrength=0;CHECK(render());const auto nativeBody=Read(d);
    settings.surfaceStrength=1;CHECK(render());const auto reflectedGround=Read(d);unsigned bodyPixels=0;
    for(UINT y=1;y+1<H;++y)for(UINT x=1;x+1<W;++x) {
        const size_t at=y*W+x;
        if((nativeBody[at]&0xffffff)!=0x506070 || (nativeBody[at-1]&0xffffff)!=0x506070 ||
           (nativeBody[at+1]&0xffffff)!=0x506070 || (nativeBody[at-W]&0xffffff)!=0x506070 ||
           (nativeBody[at+W]&0xffffff)!=0x506070)continue;
        ++bodyPixels;CHECK((reflectedGround[at]&0xffffff)==0x506070);
    }
    CHECK(bodyPixels>50);foreground=false;
    planeOnly=false;horizonCube=false;
    surfaceGrass=true; CHECK(render());
    printf("Grass reflection mismatch pixels: %u, mask maximum: %.0f\n",Difference(pavingOff,Read(d)),
           SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d));
    CHECK(Save(Read(d),L"build/surface-grass.bmp"));
    CHECK(SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d)==0);
    // Hardware MSAA resolves can vary by one coverage step at checkerboard edges after
    // switching away from the native multisampled target. No reflection may remain.
    CHECK(maximumDelta(pavingOff,Read(d))<=(pp.MultiSampleType?32u:0u));
    surfaceGrass=false;
    // On identical texels worn paving must stay dimmer and rougher than polished tile.
    {
        const auto saved=settings;
        settings.surfaceRoughness=.8f;
        float worn[2]{};
        for (DWORD profile : {32u|(21u<<16)|(96u<<24),32u|(64u<<16)|(53u<<24)}) {
            paving->SetPrivateData(EmitterTag,&profile,4,0);
            CHECK(render());
            const float light=SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d);
            const float rough=SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d,1);
            CHECK(light>0 && rough>0);
            if (!worn[0]) { worn[0]=light; worn[1]=rough; }
            else CHECK(light>worn[0] && rough<worn[1]);
        }
        paving->SetPrivateData(EmitterTag,&pavingTag,4,0);
        settings=saved;
    }
    // Current Flaris plaza model atlases must be recognized independently of terrain.
    // Its planter grass shares one texture with the paving and must remain matte.
    Com<IDirect3DTexture9> syntheticPaving;
    syntheticPaving.p=paving.p;syntheticPaving->AddRef();
    for(const wchar_t *name:{L"Model/Texture/Obj_NewFlbrdg01.dds",
                            L"World/Texture/flaris_winter_cobble.dds",L"World/Texture/flaris_winter_pavers.dds",
                            L"World/Texture/brick_MaFl01.dds",L"World/Texture/brick_MaFl01_new.dds",L"World/Texture/Obj_FLGR01.dds",
                            L"Model/Texture/Obj_NewFlsenCent01.dds",L"Model/Texture/Obj_NewFlEastCent01.dds",
                            L"Model/Texture/Obj_NewFlNorthCent01.dds",L"World/Texture/5da3e18d.tga",
                            L"World/Texture/Darkon_Iron03.dds",L"Model/Texture/Obj_market_floor01.dds"}) {
        auto path=std::wstring(L"X:/Games/Homesickness/")+name;
        if(GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)continue;
        const bool bridge=std::wcsstr(name,L"brdg")!=nullptr;
        const bool snowy=std::wcsstr(name,L"winter")!=nullptr;
        const bool circle=std::wcsstr(name,L"Obj_FLGR01")!=nullptr;
        if(bridge || snowy || circle || std::wcsstr(name,L"brick_MaFl")) {
            surfaceModel=bridge;
            for(auto format:{D3DFMT_UNKNOWN,D3DFMT_A8R8G8B8}) {
                CHECK(LoadMaterial(d,path.c_str(),paving,format));
                bridgeUV=bridge;
                surfaceVerticesReady=false;
                CHECK(render());
                DWORD tag=0,size=4;
                CHECK(SUCCEEDED(paving->GetPrivateData(EmitterTag,&tag,&size)));
                CHECK((tag&32) && bool(tag&8192)==bridge && bool(tag&16384)==snowy);
                CHECK(SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d)>0);
                if (circle || std::wcsstr(name,L"brick_MaFl01_new"))
                    CHECK((tag>>16)==(42u | (94u<<8)));
                if (snowy) {
                    // Compare the seasonal replay with an explicit profile on identical
                    // source texels. Toggling summer must not invalidate the texture tag.
                    const bool pavers=std::wcsstr(name,L"pavers")!=nullptr;
                    const bool savedSummer=settings.flarisSummer;
                    flarisPaving=true;
                    for (bool summer : {true,false}) {
                        settings.flarisSummer=summer;
                        CHECK(render());
                        const float polish=SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d);
                        const float rough=SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d,1);
                        CHECK(polish>0 && rough>0);
                        const DWORD summerProfile=pavers ? (42u | (94u<<8)) : (55u | (80u<<8));
                        const DWORD winterProfile=pavers ? (38u | (76u<<8)) : (24u | (90u<<8));
                        DWORD expected=32u | ((summer ? summerProfile : winterProfile)<<16);
                        paving->SetPrivateData(EmitterTag,&expected,4,0);
                        CHECK(render());
                        CHECK(polish==SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d));
                        CHECK(rough==SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d,1));
                        paving->SetPrivateData(EmitterTag,&tag,4,0);
                    }
                    settings.flarisSummer=savedSummer;
                    flarisPaving=false;
                }
                if(bridge) {
                    bridgeUV=false;
                    surfaceVerticesReady=false;
                    CHECK(render());
                    CHECK(SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d)==0);
                }
            }
            surfaceModel=false;
            continue;
        }
        const bool market=std::wcsstr(name,L"market_floor")!=nullptr;
        if(market || std::wcsstr(name,L"Darkon_Iron")) {
            surfaceModel=market;
            for(auto format:{D3DFMT_UNKNOWN,D3DFMT_A8R8G8B8}) {
                CHECK(LoadMaterial(d,path.c_str(),paving,format) && render());
                DWORD tag=0,size=4;
                CHECK(SUCCEEDED(paving->GetPrivateData(EmitterTag,&tag,&size)));
                CHECK(((tag>>16)&255)==(market?29:61) && (tag>>24)==(market?89:55));
                CHECK(SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d)>0);
            }
            surfaceModel=false;
            continue;
        }
        CHECK(LoadMaterial(d,path.c_str(),paving));
        settings.surfaceStrength=1;CHECK(render());
        DWORD actualTag=0,size=4;
        CHECK(SUCCEEDED(paving->GetPrivateData(EmitterTag,&actualTag,&size)) && (actualTag&(32|64|512)));
        CHECK(SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d)>0);
        CHECK(maximumDelta(pavingOff,Read(d))>10);
        if(std::wcsstr(name,L".tga")) {
            const float roughness=settings.surfaceRoughness;
            for(float rough:{0.f,.55f,1.f}) {
                settings.surfaceRoughness=rough;CHECK(render());
                CHECK(SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d)>0);
                const auto road=Read(d);unsigned blue=0;
                for(UINT y=145;y<H;++y)for(UINT x=0;x<W;++x) {
                    const DWORD a=pavingOff[y*W+x],b=road[y*W+x];
                    blue+=int(b&255)>int(a&255)+4 && int((a>>16)&255)>int((b>>16)&255)+2;
                }
                printf("Actual TGA road reflection: roughness=%.2f, blue pixels=%u\n",rough,blue);
                CHECK(blue>100);
            }
            settings.surfaceRoughness=roughness;
        }
        if(actualTag&512) {
            atlasGrass=true;CHECK(render());
            CHECK(SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d)==0);
            atlasGrass=false;
        }
    }
    Drop(paving.p);paving.p=syntheticPaving.p;paving->AddRef();
    settings.surfaceStrength=0;CHECK(render());
    CHECK(maximumDelta(pavingOff,Read(d))<=(pp.MultiSampleType?32u:0u));
    settings.surfaceReflections=false; surfaceFixture=false;
    if(surfaceOnly) {
        fx.invalidate();DestroyWindow(window);
        puts("PASS: surface reflections, moving receivers, local paving lighting and HUD isolation.");
        return 0;
    }
    settings.fxaa = true;
    CHECK(render());
    auto antialias = Read(d);
    CHECK(Difference(original, antialias) > 1000);
    CHECK(antialias[12 * W + 12] == original[12 * W + 12]);
    CHECK(Save(antialias, L"build/scene-fxaa.bmp"));
    settings.fog = true;
    settings.fogDensity = .01f;
    CHECK(render());
    CHECK(Save(Read(d), L"build/scene-fog-fxaa.bmp"));
    disableEffect(3);
    disableEffect(8);
    settings.smaa = true;
    CHECK(render());
    auto morphological = Read(d);
    CHECK(Difference(original, morphological) > 100);
    CHECK(morphological[12 * W + 12] == original[12 * W + 12]);
    CHECK(morphological[50 * W + 20] == original[50 * W + 20]);
    CHECK(Save(morphological, L"build/scene-smaa.bmp"));
    settings.fog = true;
    CHECK(render());
    CHECK(Save(Read(d), L"build/scene-fog-smaa.bmp"));
    disableEffect(3);
    settings.smaa = false;
    disableEffect(6);
    settings.adaptation = true;
    settings.adaptDark = 5;
    settings.adaptBright = 5;
    CHECK(render(true));
    auto first = Read(d);
    CHECK(Luma(first[H / 2 * W + W / 2]) >= 144 && Luma(first[H / 2 * W + W / 2]) <= 156);
    for (int frame = 0; frame < 80; ++frame) {
        Sleep(16);
        CHECK(render(true));
    }
    auto adapted = Read(d);
    CHECK(Luma(adapted[H / 2 * W + W / 2]) > Luma(first[H / 2 * W + W / 2]) + 15);
    CHECK(Luma(adapted[H / 2 * W + W / 2]) < 3 * 75);
    CHECK(adapted[12 * W + 12] == original[12 * W + 12]);
    CHECK(Save(adapted, L"build/scene-adaptation.bmp"));
    solidColor = 0xffc0c0c0;
    CHECK(render(true));
    auto brightFirst = Read(d);
    for (int frame = 0; frame < 80; ++frame) {
        Sleep(16);
        CHECK(render(true));
    }
    auto brightAdapted = Read(d);
    CHECK(Luma(brightAdapted[H / 2 * W + W / 2]) < Luma(brightFirst[H / 2 * W + W / 2]) - 30);
    CHECK(Luma(brightAdapted[H / 2 * W + W / 2]) > 300);
    solidColor = 0xff303030;
    disableEffect(5);
    CHECK(render(true));
    auto neutral = Read(d);
    CHECK((neutral[H / 2 * W + W / 2] & 0xffffff) == 0x303030);
    balanceScene = darkScene = true;
    nativePoint = false;
    CHECK(render());
    auto balanceOff = Read(d);
    settings.lightingBalance = true;
    settings.lightingBalanceStrength = .8f;
    CHECK(render());
    auto balanceOn = Read(d);
    unsigned lifted = 0, restrained = 0;
    for (UINT i = 0; i < W * H; ++i) {
        int before = Luma(balanceOff[i]), after = Luma(balanceOn[i]);
        lifted += before > 0 && before < 150 && after > before + 5;
        restrained += before > 400 && after < before - 20;
    }
    CHECK(lifted > 1000 && restrained > 100);
    CHECK(balanceOn[12 * W + 12] == balanceOff[12 * W + 12]);
    CHECK(Save(balanceOff, L"build/scene-balance-off.bmp"));
    CHECK(Save(balanceOn, L"build/scene-balance-on.bmp"));
    settings.lightingBalanceStrength = 0;
    CHECK(render());
    auto zeroBalance = Read(d);
    for (UINT i = 0; i < W * H; ++i)
        CHECK(std::abs(Luma(zeroBalance[i]) - Luma(balanceOff[i])) <= 3);
    settings.lightingBalance = false;
    balanceScene = darkScene = false;
    nativePoint = true;
    Com<IDirect3DTexture9> skyArt;
    CHECK(SUCCEEDED(d->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, skyArt.out(), nullptr)));
    CHECK(SUCCEEDED(skyArt->LockRect(0, &lock, nullptr, 0)));
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x)
            ((DWORD *)((BYTE *)lock.pBits + y * lock.Pitch))[x] =
                ((x / 8 + y / 8) % 3) ? 0xff3098db : 0xffe0e8eb;
    skyArt->UnlockRect(0);
    D3DMATRIX skyView = id, skyWorld = id;
    DWORD skyBackground = 0;
    bool dryBush = false;
    auto materialFrame = [&](bool sky, bool improve, bool day, bool blueNight = false,
                             bool universalFill = false, bool scroll = false, bool neutralSky = false,
                             DWORD skyTag = 3, IDirect3DTexture9 *nativeFoliage = nullptr, float minutes = -1,
                             ULONGLONG windMs = 0, bool stars = true, bool separateStars = false, bool cube = false) {
        fx.sceneFX().beginFrame(false, minutes, windMs);
        d->SetVertexShader(nullptr);
        d->SetPixelShader(nullptr);
        d->SetTransform(D3DTS_WORLD, sky ? &skyWorld : &id);
        d->SetTransform(D3DTS_VIEW, sky ? &skyView : &view);
        d->SetTransform(D3DTS_PROJECTION, &projection);
        D3DVIEWPORT9 vp{0, 0, W, H, 0, 1};
        d->SetViewport(&vp);
        d->SetRenderState(D3DRS_ZENABLE, sky ? FALSE : TRUE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, sky ? FALSE : TRUE);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, skyBackground != 0);
        if (skyBackground) {
            d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
            d->SetRenderState(D3DRS_FOGCOLOR, skyBackground);
        }
        d->SetRenderState(D3DRS_FOGENABLE, FALSE);
        d->SetRenderState(D3DRS_LIGHTING, sky ? FALSE : TRUE);
        d->SetRenderState(D3DRS_AMBIENT, 0xff080810);
        d->SetTexture(0, sky ? skyArt.p : emitter.p);
        d->SetTextureStageState(0, D3DTSS_COLOROP, sky ? D3DTOP_SELECTARG1 : D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        D3DMATRIX skyUV = id;
        skyUV._31 = .125f;
        skyUV._32 = .25f;
        skyUV._41 = .3125f;
        skyUV._42 = .0625f;
        d->SetTransform(D3DTS_TEXTURE0, &skyUV);
        if (scroll)
            d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
        d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        D3DMATERIAL9 material{};
        material.Ambient = material.Diffuse = {1, 1, 1, 1};
        if (dryBush) material.Specular = {.9f,.9f,.9f,0};
        d->SetMaterial(&material);
        D3DLIGHT9 sun{};
        sun.Type = D3DLIGHT_DIRECTIONAL;
        sun.Direction = {0, 0, 1};
        float value = day ? .8f : .04f;
        sun.Diffuse = {value, value, value, 1};
        if (blueNight)
            sun.Diffuse = {.04f, .04f, .6f, 1};
        d->SetLight(0, &sun);
        d->LightEnable(0, TRUE);
        Settings s;
        s.sky = improve;
        if (!stars) s.skyStars = 0;
        s.nightFoliage = .8f;
        if (universalFill) {
            s.lightingBalance = improve;
            s.nightFoliage = 0;
        }
        if (neutralSky) {
            s.skyStrength = 0;
            s.sunHalo = 0;
            s.cloudContrast = 1;
            s.skyDetail = 0;
            s.skyStars = 0;
        }
        fx.sceneFX().observe(s);
        d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff000000 | skyBackground, 1, 0);
        d->BeginScene();
        bool ok = true;
        if (sky) {
            struct V {
                float x, y, z;
                DWORD color;
                float u, v;
            };
            V q[] = {{-2, -1, 1, 0xff000000, 0, 1},
                     {-2, 1, 1, 0xff000000, 0, 0},
                     {2, -1, 1, 0xff000000, 1, 1},
                     {2, 1, 1, 0xff000000, 1, 0}};
            d->SetFVF(0x142);
            if (improve)
                ok = fx.sceneFX().beginSky(s, skyTag, separateStars, cube);
            if (!fx.sceneFX().skyCovered())
                d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
            fx.sceneFX().endSky();
            if (fx.sceneFX().skyCovered()) return false;
        } else {
            struct V {
                float x, y, z, nx, ny, nz, u, v;
            };
            V q[] = {{-3, 1, 10, 0, 0, -1, 0, 1},
                     {-3, 7, 10, 0, 0, -1, 0, 0},
                     {3, 1, 10, 0, 0, -1, 1, 1},
                     {3, 7, 10, 0, 0, -1, 1, 0}};
            d->SetFVF(0x112);
            DWORD foliage = dryBush ? (1024u | (1u<<16)) : universalFill ? 4 : 2;
            if (nativeFoliage) {
                DWORD unknown = 0;
                emitter->SetPrivateData(EmitterTag, &unknown, 4, 0);
                if (!dryBush) nativeFoliage->SetPrivateData(EmitterTag, &foliage, 4, 0);
            } else {
                emitter->SetPrivateData(EmitterTag, &foliage, 4, 0);
            }
            if (improve)
                fx.sceneFX().beginFoliage(s, nativeFoliage);
            D3DMATERIAL9 applied{};
            if (dryBush && improve && !day)
                ok = SUCCEEDED(d->GetMaterial(&applied)) && applied.Specular.r < .25f &&
                     applied.Diffuse.r < .6f && applied.Diffuse.a == 1 && applied.Ambient.r > .75f;
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
            fx.sceneFX().endFoliage();
            if (dryBush)
                ok = ok && SUCCEEDED(d->GetMaterial(&applied)) && !memcmp(&material,&applied,sizeof(material));
            DWORD restored = 0;
            d->GetRenderState(D3DRS_AMBIENT, &restored);
            ok = ok && restored == 0xff080810;
        }
        d->EndScene();
        return ok;
    };
    CHECK(materialFrame(true, false, false));
    auto oldSky = Read(d);
    CHECK(materialFrame(true, true, false));
    auto newSky = Read(d);
    CHECK(Difference(oldSky, newSky) > 1000);
    CHECK(Save(newSky, L"build/scene-skyfx.bmp"));
    CHECK(materialFrame(true, false, true, false, false, true, true));
    auto nativeScrolledSky = Read(d);
    CHECK(materialFrame(true, true, true, false, false, true, true));
    auto replacedScrolledSky = Read(d);
    unsigned wrongUV = 0;
    for (UINT i = 0; i < W * H; ++i)
        wrongUV += std::abs(Luma(nativeScrolledSky[i]) - Luma(replacedScrolledSky[i])) > 6;
    printf("Sky neutral native-stage/scroll mismatch pixels: %u\n", wrongUV);
    CHECK(wrongUV < 100);
    CHECK(materialFrame(true, true, false, false, false, false, false, 5));
    auto fixedNightStars = Read(d);
    CHECK(materialFrame(true, true, false, false, false, true, false, 5));
    CHECK(Difference(fixedNightStars, Read(d)) > 1000); // Keep the owner's intended native sky motion.
    CHECK(materialFrame(true, false, false, false, false, true, true, 5));
    auto nativeNightStars = Read(d);
    CHECK(materialFrame(true, true, false, false, false, true, true, 5));
    CHECK(Difference(nativeNightStars, Read(d)) == 0); // Detail zero retains native animation.
    auto skyProgram = SceneFXFixture::skyProgram(fx.sceneFX());
    Settings skyOnly;
    skyOnly.sky = true;
    skyOnly.bloom = skyOnly.color = false;
    fx.idle(skyOnly);
    CHECK(fx.bytes() == 0 && skyProgram == SceneFXFixture::skyProgram(fx.sceneFX()));
    // All cloud layers must wrap at midnight.
    auto timedSky = [&](float minutes, ULONGLONG windMs = 0) {
        return materialFrame(true, true, true, false, false, false, false, 3, nullptr, minutes, windMs);
    };
    d->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    CHECK(timedSky(0));
    auto midnightSky = Read(d);
    CHECK(materialFrame(true, true, true, false, false, true, false, sky_cycle::Night, nullptr, 0));
    CHECK(ColorDifference(midnightSky, Read(d)) == 0);
    DWORD originalMask = 0, mask = 0;
    CHECK(SUCCEEDED(d->GetRenderState(D3DRS_COLORWRITEENABLE, &originalMask)) && originalMask);
    for (auto layer : {sky_cycle::Clouds, sky_cycle::Nebula, sky_cycle::Moon}) {
        CHECK(fx.sceneFX().beginSky(skyOnly, layer));
        CHECK(SUCCEEDED(d->GetRenderState(D3DRS_COLORWRITEENABLE, &mask)) && !mask);
        fx.sceneFX().endSky();
        CHECK(SUCCEEDED(d->GetRenderState(D3DRS_COLORWRITEENABLE, &mask)) && mask == originalMask);
    }
    // Include the whole lunar disc even at the narrower native field of view.
    const float oldScale = projection._22;
    projection._22 = 1.2f;
    CHECK(timedSky(0));
    auto wideSky = Read(d);
    auto moon = sky_cycle::moon(0);
    int mx = int(.5f * W * (1 + projection._11 * moon.x / moon.z));
    int my = int(.5f * H * (1 - projection._22 * moon.y / moon.z));
    CHECK((wideSky[my * W + mx] & 255) > 160);
    CHECK(materialFrame(true, true, true, false, false, false, false, sky_cycle::Night, nullptr, 0, 0, false));
    auto withoutStars = Read(d);
    CHECK(ColorDifference(wideSky, withoutStars) > 50);
    CHECK((withoutStars[my * W + mx] & 255) > 160);
    // Stars must survive the mirror capture exclusively in alpha. A second
    // copy in RGB would stretch into streaks during wave displacement.
    {
        StateGuard guard(d);
        Com<IDirect3DSurface9> capture;
        CHECK(guard.valid());
        guard.isolateTargets();
        CHECK(SUCCEEDED(d->CreateRenderTarget(W, H, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE,
                                              capture.out(), nullptr)));
        CHECK(SUCCEEDED(d->SetRenderTarget(0, capture)));
        CHECK(materialFrame(true, true, true, false, false, false, false, sky_cycle::Night, nullptr, 0, 0, true, true));
        auto mirror = Read(d);
        CHECK(mirror.size() == W * H && ColorDifference(withoutStars, mirror) == 0);
        unsigned points = 0;
        for (auto pixel : mirror) points += (pixel >> 24) > 8;
        CHECK(points > 10 && points < W * H / 20);
        CHECK(materialFrame(true, true, true, false, false, false, false, sky_cycle::Night, nullptr, 0, 0, false, true));
        for (auto pixel : Read(d)) CHECK((pixel >> 24) == 0);
        // The small environment cube must contain visibility, never baked star points.
        CHECK(materialFrame(true, true, true, false, false, false, false, sky_cycle::Night, nullptr, 0, 0, true, true, true));
        const auto environment = Read(d);
        CHECK(ColorDifference(withoutStars, environment) == 0);
        unsigned clearSky = 0;
        for (auto pixel : environment) clearSky += (pixel >> 24) > 8;
        CHECK(clearSky > W * H / 4);
        CHECK(materialFrame(true, true, true, false, false, false, false, sky_cycle::Night, nullptr, 0, 0, false, true, true));
        CHECK(Difference(environment, Read(d)) == 0);
    }
    // Measure the native horizon fade independently of the sky artwork
    // by changing just the clear colour. Mirrors keep alpha for stars.
    {
        StateGuard saved(d);
        CHECK(saved.valid());
        skyBackground = 0xff000000;
        CHECK(timedSky(720));
        const auto black = Read(d);
        skyBackground = 0xffffffff;
        CHECK(timedSky(720));
        const auto white = Read(d);
        CHECK(black.size() == W*H && white.size() == W*H);
        for (float slope : {0.f, .05f, .10f, .20f}) {
            UINT row = UINT(std::round(.5f*H*(1-projection._22*slope)));
            UINT i = row*W + W/2;
            float expected = 255.f*(110.f/150.f)*(1-2.f*row/H)/projection._22;
            CHECK(std::abs((Luma(white[i])-Luma(black[i]))/3.f-expected)<1.5f);
        }
        for (bool cube : {false,true}) {
            CHECK(materialFrame(true,true,true,false,false,false,false,3,nullptr,720,0,true,true,cube));
            CHECK(ColorDifference(white, Read(d)) == 0);
        }
        skyView._22 = skyView._33 = 0;
        skyView._23 = 1;
        skyView._32 = -1;
        CHECK(timedSky(720));
        const auto pole = Read(d);
        skyBackground = 0xff000000;
        CHECK(timedSky(720));
        const auto darkPole = Read(d);
        const UINT center = (H/2)*W+W/2;
        CHECK(Luma(pole[center]) == Luma(darkPole[center]));
        skyBackground = 0;
        skyView = id;
    }
    // Look straight up with a wide lens and a native dome that misses the
    // viewport. Verify stars at the pole and the two reflection paths.
    {
        const auto lens = projection;
        projection._22 = 1.f / std::tan(101.f * 3.14159265f / 360.f);
        projection._11 = projection._22 * H / W;
        skyView._22 = skyView._33 = 0;
        skyView._23 = 1;
        skyView._32 = -1;
        skyWorld._41 = 100;
        CHECK(timedSky(0));
        const auto zenith = Read(d);
        CHECK(materialFrame(true, true, true, false, false, false, false, sky_cycle::Night, nullptr, 0, 0, false));
        const auto unlit = Read(d);
        auto centerChanges = [&](const auto &a, const auto &b) {
            if (a.size()!=W*H || b.size()!=W*H) return 0u;
            unsigned changed = 0;
            for (UINT y = H/3; y < 2*H/3; ++y)
                for (UINT x = W/3; x < 2*W/3; ++x)
                    changed += ((a[y*W+x]^b[y*W+x]) & 0x00ffffff) != 0;
            return changed;
        };
        CHECK(centerChanges(zenith, unlit) > 10);
        CHECK(timedSky(720));
        const auto dayPole = Read(d);
        CHECK(centerChanges(zenith, dayPole) > W*H/12);
        // Same upward direction after mirroring a downward view about Y.
        skyView._32 = 1;
        CHECK(materialFrame(true, true, true, false, false, false, false, 3, nullptr, 720, 0, true, true));
        const auto mirror = Read(d);
        CHECK(centerChanges(zenith, mirror) > W*H/12);
        // Pixel centres are integral in D3D9. Row zero has no mirror
        // inside the viewport. Allow for derivative rounding at cloud edges.
        auto expected = mirror;
        for (UINT y=1; y<H; ++y)
            std::copy_n(dayPole.begin()+(H-y)*W, W, expected.begin()+y*W);
        CHECK(ColorDifference(expected, mirror) < W*H/100);
        CHECK(ColorDifference(dayPole, mirror) > W*H/20);
        skyView._32 = -1;
        CHECK(materialFrame(true, true, true, false, false, false, false, 3, nullptr, 720, 0, true, true, true));
        CHECK(ColorDifference(dayPole, Read(d)) == 0);
        skyView = skyWorld = id;
        projection = lens;
    }
    // Face +X at solar noon, even with the native light pointing along Z.
    skyView._11 = skyView._33 = skyWorld._11 = skyWorld._33 = 0;
    skyView._13 = skyWorld._31 = 1;
    skyView._31 = skyWorld._13 = -1;
    CHECK(timedSky(765));
    const auto noon = sky_cycle::sun(765);
    CHECK(noon.x > .85f && std::abs(noon.y - .5f) < .001f);
    const auto noonY = UINT(.5f * H * (1 - projection._22 * noon.y / noon.x));
    CHECK(Luma(Read(d)[noonY * W + W / 2]) > 650);
    skyView = skyWorld = id;
    projection._22 = oldScale;
    CHECK(timedSky(1440));
    CHECK(Difference(midnightSky, Read(d)) == 0);
    CHECK(timedSky(1439.9999f));
    CHECK(ColorDifference(midnightSky, Read(d)) < W * H / 1000);
    CHECK(timedSky(720));
    CHECK(Difference(midnightSky, Read(d)) > 1000);
    CHECK(timedSky(880));
    auto afternoon = Read(d);
    // Changing the painted panorama UV must not move daylight clouds.
    CHECK(materialFrame(true, true, true, false, false, true, false, 3, nullptr, 880));
    CHECK(ColorDifference(afternoon, Read(d)) == 0);
    // Wind moves even with frozen lighting and wraps independently of midnight.
    CHECK(timedSky(880, 60000));
    CHECK(Difference(afternoon, Read(d)) > 1000);
    CHECK(timedSky(880, 3600000));
    CHECK(ColorDifference(afternoon, Read(d)) == 0);
    CHECK(timedSky(1146));
    CHECK(Difference(afternoon, Read(d)) > 1000);
    DWORD restoredAddress = 0;
    CHECK(SUCCEEDED(d->GetSamplerState(1, D3DSAMP_ADDRESSU, &restoredAddress)));
    CHECK(restoredAddress == D3DTADDRESS_CLAMP);
    CHECK(materialFrame(false, false, false));
    auto darkLeaves = Read(d);
    CHECK(materialFrame(false, true, false));
    auto liftedLeaves = Read(d);
    CHECK(Difference(darkLeaves, liftedLeaves) > 1000);
    CHECK(materialFrame(false, true, false, false, false, false, false, 3, skyArt.p));
    CHECK(liftedLeaves == Read(d)); // Night fill follows the native identity across a texture substitution.
    CHECK(Save(liftedLeaves, L"build/scene-night-foliage.bmp"));
    CHECK(materialFrame(false, false, false, true));
    auto blueLeaves = Read(d);
    CHECK(materialFrame(false, true, false, true));
    CHECK(Difference(blueLeaves, Read(d)) > 1000);
    CHECK(materialFrame(false, false, false, false, true));
    auto darkProp = Read(d);
    CHECK(materialFrame(false, true, false, false, true));
    CHECK(Difference(darkProp, Read(d)) > 1000); // Unknown opaque prop, not a foliage catalog match.
    CHECK(Save(Read(d), L"build/scene-night-prop.bmp"));
    CHECK(materialFrame(false, false, true, false, true));
    auto dayProp = Read(d);
    CHECK(materialFrame(false, true, true, false, true));
    CHECK(dayProp == Read(d));
    CHECK(materialFrame(false, false, true));
    auto dayLeaves = Read(d);
    CHECK(materialFrame(false, true, true));
    CHECK(dayLeaves == Read(d));
    CHECK(fx.sceneFX().trailDaylight()==1.f);
    CHECK(materialFrame(false, true, false));
    CHECK(fx.sceneFX().trailDaylight()==0.f);
    dryBush = true;
    CHECK(materialFrame(false, true, false));
    for (auto format : {D3DFMT_UNKNOWN,D3DFMT_A8R8G8B8}) {
        Com<IDirect3DTexture9> bush;
        const auto *path = _wgetenv(L"FENB_TEST_DESERT_BUSH");
        if (path) {
            CHECK(LoadMaterial(d,path,bush,format));
            CHECK(materialFrame(false,true,false,false,false,false,false,3,bush));
            puts("Desert shrub material recognized and restored");
        }
    }
    CHECK(materialFrame(false, true, true));
    CHECK(dayLeaves == Read(d));
    dryBush = false;
    // The exact lens-flare material becomes a smooth halo while preserving native fade/state.
    DWORD flareTag = 8;
    emitter->SetPrivateData(EmitterTag, &flareTag, 4, 0);
    auto flareFrame = [&](bool replace, float strength) {
        d->SetTransform(D3DTS_WORLD, &id);
        d->SetTransform(D3DTS_VIEW, &id);
        d->SetTransform(D3DTS_PROJECTION, &projection);
        d->SetVertexShader(nullptr);
        d->SetPixelShader(nullptr);
        d->SetFVF(0x142);
        d->SetTexture(0, emitter);
        d->SetRenderState(D3DRS_LIGHTING, FALSE);
        d->SetRenderState(D3DRS_ZENABLE, FALSE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        d->SetRenderState(D3DRS_FOGENABLE, TRUE);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff203040, 1, 0);
        d->BeginScene();
        Settings s;
        s.sky = true;
        s.sunHalo = strength;
        if (replace)
            fx.sceneFX().beginFlare(s);
        Com<IDirect3DPixelShader9> activeFlare;
        d->GetPixelShader(activeFlare.out());
        struct V {
            float x, y, z;
            DWORD color;
            float u, v;
        };
        V q[] = {{-1, -1, 2, 0xffffffff, 0, 1},
                 {-1, 1, 2, 0xffffffff, 0, 0},
                 {1, -1, 2, 0xffffffff, 1, 1},
                 {1, 1, 2, 0xffffffff, 1, 0}};
        HRESULT flareResult = d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
        fx.sceneFX().endSky();
        d->EndScene();
        DWORD fogState = 0;
        d->GetRenderState(D3DRS_FOGENABLE, &fogState);
        return fogState == TRUE && SUCCEEDED(flareResult);
    };
    CHECK(flareFrame(true, 1));
    auto softFlare = Read(d);
    CHECK(Save(softFlare, L"build/scene-soft-sun-flare.bmp"));
    CHECK(flareFrame(false, 1));
    CHECK(Save(Read(d), L"build/scene-native-sun-flare.bmp"));
    CHECK(Luma(softFlare[H / 2 * W + W / 2]) > Luma(0xff203040));
    CHECK((softFlare[(H / 2 + 150) * W + 160] & 0xffffff) == 0x203040);
    CHECK(flareFrame(true, 0));
    CHECK((Read(d)[H / 2 * W + W / 2] & 0xffffff) == 0x203040);
    // The real sun disc is deliberately distinct from the rainbow lens ghosts.
    DWORD sunDiscTag=128;
    emitter->SetPrivateData(EmitterTag,&sunDiscTag,4,0);
    CHECK(flareFrame(true,.3f));
    auto sunDisc=Read(d);
    CHECK(Luma(sunDisc[H/2*W+W/2])>Luma(softFlare[H/2*W+W/2])+50);
    CHECK((sunDisc[(H/2+150)*W+160]&0xffffff)==0x203040);
    CHECK(Save(sunDisc,L"build/scene-sun-disc.bmp"));
    CHECK(flareFrame(true,0));auto nativeDisc=Read(d);
    CHECK(flareFrame(false,0));CHECK(nativeDisc==Read(d));
    DWORD unknownTag = 4;
    emitter->SetPrivateData(EmitterTag, &unknownTag, 4, 0);
    CHECK(flareFrame(true, 1));
    auto unknownFlare = Read(d);
    CHECK(flareFrame(false, 1));
    CHECK(unknownFlare == Read(d));
    surfaceFixture=true; settings.surfaceReflections=true; settings.surfaceStrength=1;
    CHECK(render());
    CHECK(SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d)>0);
    fx.invalidate();
    CHECK(fx.bytes() == 0);
    CHECK(SUCCEEDED(d->Reset(&pp)));
    settings.fog = true;
    CHECK(render());
    CHECK(SceneFXFixture::surfaceMaskMaximum(fx.sceneFX(),d)>0);
    fx.invalidate();
    DestroyWindow(window);
    puts("PASS: depth SSAO, fog, DoF, sun occlusion, native point-light receiver shading, GPU exposure, HUD, "
         "Reset.");
}
