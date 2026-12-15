#include "water.hpp"
#include "scene_fx.hpp"
#include <cstdio>
#include <cstring>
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
struct WaterFXFixture {
    static bool seed(WaterFX &water, IDirect3DDevice9 *d) {
        return water.reflectionSurface_.p &&
               SUCCEEDED(d->ColorFill(water.reflectionSurface_, nullptr, 0xff00ffff));
    }
    static std::vector<DWORD> reflection(WaterFX &water, IDirect3DDevice9 *d) {
        if (!water.reflectionSurface_.p) return {};
        D3DSURFACE_DESC desc{}; water.reflectionSurface_->GetDesc(&desc);
        Com<IDirect3DSurface9> read;
        if (FAILED(d->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format,
                                                D3DPOOL_SYSTEMMEM, read.out(), nullptr)) ||
            FAILED(d->GetRenderTargetData(water.reflectionSurface_, read))) return {};
        D3DLOCKED_RECT data{};
        if (FAILED(read->LockRect(&data, nullptr, D3DLOCK_READONLY))) return {};
        std::vector<DWORD> pixels(desc.Width * desc.Height);
        for (UINT y = 0; y < desc.Height; ++y)
            memcpy(pixels.data() + y * desc.Width, (BYTE *)data.pBits + y * data.Pitch, desc.Width * 4);
        read->UnlockRect();
        // The production target stores premultiplied radiance so bilinear filtering
        // cannot introduce black seams. Compare physical source colors after decoding.
        for (auto &pixel : pixels) {
            unsigned alpha = pixel >> 24;
            if (!alpha) continue;
            DWORD decoded = pixel & 0xff000000;
            for (unsigned shift : {0u, 8u, 16u})
                decoded |= std::min<DWORD>(255, (((pixel >> shift) & 255) * 255 + alpha / 2) / alpha) << shift;
            pixel = decoded;
        }
        return pixels;
    }
};
namespace {
constexpr UINT Width = 640, Height = 400;
float ReadRiverLevel(IDirect3DDevice9 *d, SceneFX &scene) {
    Com<IDirect3DSurface9> plane, read;
    D3DLOCKED_RECT data{};
    if (!scene.riverPlane() || FAILED(scene.riverPlane()->GetSurfaceLevel(0,plane.out())) ||
        FAILED(d->CreateOffscreenPlainSurface(1,1,D3DFMT_A32B32G32R32F,D3DPOOL_SYSTEMMEM,read.out(),nullptr)) ||
        FAILED(d->GetRenderTargetData(plane,read)) || FAILED(read->LockRect(&data,nullptr,D3DLOCK_READONLY)))
        return -1e7f;
    float height = *static_cast<const float *>(data.pBits);
    read->UnlockRect();
    return height;
}
std::vector<DWORD> ReadFrame(IDirect3DDevice9 *d) {
    Com<IDirect3DSurface9> bb, resolved, read;
    d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, bb.out());
    D3DSURFACE_DESC desc{};
    bb->GetDesc(&desc);
    IDirect3DSurface9 *source = bb;
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
        if (FAILED(d->CreateRenderTarget(Width, Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE,
                                         resolved.out(), nullptr)) ||
            FAILED(d->StretchRect(bb, nullptr, resolved, nullptr, D3DTEXF_NONE)))
            return {};
        source = resolved;
    }
    if (FAILED(d->CreateOffscreenPlainSurface(Width, Height, desc.Format, D3DPOOL_SYSTEMMEM, read.out(),
                                              nullptr)) ||
        FAILED(d->GetRenderTargetData(source, read)))
        return {};
    D3DLOCKED_RECT lock{};
    if (FAILED(read->LockRect(&lock, nullptr, D3DLOCK_READONLY)))
        return {};
    std::vector<DWORD> result(Width * Height);
    for (UINT y = 0; y < Height; ++y)
        memcpy(result.data() + y * Width, (BYTE *)lock.pBits + y * lock.Pitch, Width * 4);
    read->UnlockRect();
    return result;
}
bool Save(const std::vector<DWORD> &pixels, const wchar_t *path) {
    FILE *f = _wfopen(path, L"wb");
    if (!f)
        return false;
    BITMAPFILEHEADER h{};
    h.bfType = 0x4d42;
    h.bfOffBits = sizeof(h) + sizeof(BITMAPINFOHEADER);
    h.bfSize = h.bfOffBits + Width * Height * 4;
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = Width;
    info.biHeight = -LONG(Height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    bool ok = fwrite(&h, 1, sizeof(h), f) == sizeof(h) && fwrite(&info, 1, sizeof(info), f) == sizeof(info) &&
              fwrite(pixels.data(), 4, pixels.size(), f) == pixels.size();
    fclose(f);
    return ok;
}
int Difference(DWORD a, DWORD b) {
    return std::abs(int((a >> 16) & 255) - int((b >> 16) & 255)) +
           std::abs(int((a >> 8) & 255) - int((b >> 8) & 255)) + std::abs(int(a & 255) - int(b & 255));
}
} // namespace
int main(int argc, char **argv) {
    bool msaa = false, depth24 = false;
    for (int i = 1; i < argc; ++i) {
        msaa |= !strcmp(argv[i], "--msaa");
        depth24 |= !strcmp(argv[i], "--depth24");
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FENBWaterSceneTest";
    RegisterClassW(&wc);
    HWND window = CreateWindowW(wc.lpszClassName, L"FENB water scene fixture", WS_OVERLAPPEDWINDOW, 0, 0,
                                Width, Height, nullptr, nullptr, wc.hInstance, nullptr);
    Com<IDirect3D9> root;
    root.p = Direct3DCreate9(D3D_SDK_VERSION);
    CHECK(root.p);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.hDeviceWindow = window;
    pp.BackBufferWidth = Width;
    pp.BackBufferHeight = Height;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = depth24 ? D3DFMT_D24X8 : D3DFMT_D16;
    if (msaa) {
        if (FAILED(root->CheckDeviceMultiSampleType(0, D3DDEVTYPE_HAL, pp.BackBufferFormat, TRUE,
                                                    D3DMULTISAMPLE_8_SAMPLES, nullptr))) {
            puts("SKIP: 8x MSAA unavailable");
            return 0;
        }
        pp.MultiSampleType = D3DMULTISAMPLE_8_SAMPLES;
    }
    Com<IDirect3DDevice9> d;
    CHECK(SUCCEEDED(
        root->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, d.out())));
    {
        DepthCopy probe(d);
        d->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, .5f, 0);
        CHECK(SUCCEEDED(d->BeginScene()));
        CHECK(probe.capture(Width, Height));
        CHECK(SUCCEEDED(d->EndScene()));
        CHECK(probe.quantum() == (depth24 ? 1.f / 16777215.f : 1.f / 65535.f));
    }
    Com<IDirect3DTexture9> texture;
    CHECK(SUCCEEDED(d->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, texture.out(), nullptr)));
    D3DLOCKED_RECT lock{};
    CHECK(SUCCEEDED(texture->LockRect(0, &lock, nullptr, 0)));
    *(DWORD *)lock.pBits = 0xffffffff;
    texture->UnlockRect(0);
    DWORD tag = 1;
    texture->SetPrivateData(WaterTag, &tag, sizeof(tag),
                            0); // Synthetic fixture; exact resource recognition is tested in water_test.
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
    projection._33 = 100.f / 99.9f;
    projection._34 = 1;
    projection._43 = -.1f * 100 / 99.9f;
    struct Floor {
        float x, y, z;
        DWORD color;
    };
    struct Vertex {
        float x, y, z, nx, ny, nz;
        DWORD color;
        float u, v;
    };
    Vertex vertices[] = {{-8, 0, -5, 0, 1, 0, 0x00ffffff, 0, 0},
                         {-8, 0, 60, 0, 1, 0, 0x00ffffff, 0, 1},
                         {8, 0, -5, 0, 1, 0, 0x00ffffff, 1, 0},
                         {8, 0, 60, 0, 1, 0, 0x00ffffff, 1, 1}};
    WaterFX water(d);
    SceneFX scene(d);
    Com<IDirect3DVertexBuffer9> bank;
    Settings settings;
    settings.waterWaves = 0;
    settings.waterRipples = 0;
    settings.waterSpeed = 0;
    settings.waterTexture = 0;
    settings.waterGlints = 0;
    settings.waterSky = .75f;
    settings.waterOpacity = .49f;
    settings.waterRefraction = .4f;
    float sceneLight = -1;
    float riverTime = -1;
    float wallSlope = 0, bankSlope = 0;
    bool foldedWall = false;
    bool wideWall = false;
    bool rampWall = false;
    bool steppedMesh = false;
    bool foregroundBank = false;
    bool translatedScene = false;
    bool blendedBank = false, denseTerrain = false, remoteTile = false, culled = false;
    Com<IDirect3DTexture9> bankMask,bankArt;
    Com<IDirect3DIndexBuffer9> bankIndices;
    bool layeredBank=false;
    bool bakedScene = false, distantWall = false;
    bool cutoutFoliage = false;
    uint32_t waterWorld = 0;
    float level = 100;
    int waterSlit = -1, slitWidth = 14;
    auto render = [&](float floorY, bool wall, bool replace) {
        water.beginFrame(!settings.iceWater, true, !settings.iceWater, settings.waterCaustics > 0, settings.iceWater, waterWorld);
        d->SetRenderState(D3DRS_ZENABLE, TRUE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d->SetRenderState(D3DRS_LIGHTING, FALSE);
        d->SetRenderState(D3DRS_FOGENABLE, FALSE);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        d->SetVertexShader(nullptr);
        d->SetPixelShader(nullptr);
        D3DMATRIX sceneWorld = id, sceneView = view;
        if (translatedScene || bakedScene) {
            if (!bakedScene) {
                sceneWorld._41 = 7000;
                sceneWorld._42 = level;
                sceneWorld._43 = 3300;
            }
            for (int axis = 0; axis < 3; ++axis)
                sceneView.m[3][axis] -=
                    7000 * view.m[0][axis] + level * view.m[1][axis] + 3300 * view.m[2][axis];
        }
        auto bake = [&](auto &list) {
            if (bakedScene) for (auto &vertex : list) {
                vertex.x += 7000; vertex.y += level; vertex.z += 3300;
            }
        };
        d->SetTransform(D3DTS_WORLD, &sceneWorld);
        d->SetTransform(D3DTS_VIEW, &sceneView);
        d->SetTransform(D3DTS_PROJECTION, &projection);
        d->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
        d->SetTexture(0, nullptr);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff9cb8cc, 1, 0);
        d->BeginScene();
        scene.beginFrame(false,-1,0,false,waterWorld); // Present
        if (settings.waterV2) scene.beginFrame(false, -1, 0, true,waterWorld); // full backbuffer Clear
        if (settings.waterV2) {
            scene.observe(settings);
            d->SetFVF(blendedBank ? 0x212 : 0x112);
            d->SetTexture(0, texture);
            d->SetStreamSource(0, bank, 0, 40);
            if (denseTerrain) {
                // Neuz submits the terrain layers before the bridge. Off-camera
                // patches consume draw calls but cannot cover the visible bank.
                D3DMATRIX farWorld = sceneWorld;
                farWorld._41 += 500;
                d->SetTransform(D3DTS_WORLD, &farWorld);
                d->SetFVF(0x212);
                for (int i=0; i<3100; ++i) scene.captureScenery(settings, {D3DPT_TRIANGLELIST, 0, 2}, 0x212);
                d->SetTransform(D3DTS_WORLD, &sceneWorld);
                d->SetFVF(0x112);
            }
            if (blendedBank) {
                d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
                d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
                d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
                d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
            }
            if (riverTime < 0 && !culled) {
                auto placement = sceneWorld;
                placement._43 += 14;
                d->SetTransform(D3DTS_WORLD, &placement);
                const SurfaceDraw patch{D3DPT_TRIANGLELIST,0,2,0,81,0,blendedBank};
                if (blendedBank) d->SetIndices(bankIndices);
                scene.captureScenery(settings,patch,blendedBank ? 0x212 : 0x112);
                if (layeredBank) {
                    d->SetTexture(0,bankArt);
                    d->SetTexture(1,bankMask);
                    d->SetTextureStageState(1,D3DTSS_TEXCOORDINDEX,1);
                    d->SetTextureStageState(1,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_DISABLE);
                    d->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
                    d->SetTextureStageState(1,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
                    scene.captureScenery(settings,patch,0x212);
                    d->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_DISABLE);
                    d->SetTexture(1,nullptr);
                    d->SetTexture(0,texture);
                }
                if (blendedBank) d->SetIndices(nullptr);
                d->SetTransform(D3DTS_WORLD, &sceneWorld);
            }
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            d->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
            d->SetTexture(0, nullptr);
        }
        Floor floor[] = {{-12, floorY, -5, 0xff827050},
                         {-12, floorY, 60, 0xff827050},
                         {12, floorY, -5, 0xff827050},
                         {12, floorY, 60, 0xff827050}};
        for(auto &v:floor)v.y-=v.x*bankSlope;
        bake(floor);
        d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, floor, sizeof(Floor));
        Floor object[] = {{-2, 0, 18, 0xffd05028}, {2, 0, 18, 0xffd05028}, {-2, 8, 18+8*wallSlope, 0xffd05028},
                          {-2, 8, 18+8*wallSlope, 0xffd05028}, {2, 0, 18, 0xffd05028}, {2, 8, 18+8*wallSlope, 0xffd05028}};
        if(wideWall)for(auto &vertex:object){vertex.x*=5;vertex.z+=vertex.x*.75f;}
        if(rampWall)for(auto &vertex:object)vertex.color=0xff000020|
            (DWORD(64+160*(vertex.x+2)/4)<<16)|(DWORD(64+160*vertex.y/8)<<8);
        if(distantWall)for(auto &vertex:object){vertex.x*=8;vertex.y*=4;vertex.z+=142;}
        bake(object);
        if (wall && foldedWall) {
            const float crease=.013f;
            Floor fold[]={{-2,0,26,0xffd05028},{crease,0,18,0xffd05028},{-2,8,26,0xffd05028},{crease,8,18,0xffd05028},
                          {crease,0,18,0xffd05028},{2,0,26,0xffd05028},{crease,8,18,0xffd05028},{2,8,26,0xffd05028}};
            bake(fold);
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,fold,sizeof(Floor));
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,fold+4,sizeof(Floor));
        } else if (wall)
            d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, object, sizeof(Floor));
        if (cutoutFoliage) {
            // Disconnected leaf quads expose depth jumps and MSAA color coverage
            // without relying on game assets or on the SSR implementation.
            for (int row=0;row<19;++row)for(int column=0;column<24;++column) {
                float x=-5+column*.43f,y=.2f+row*.43f;
                Floor leaf[]={{x,y,12,0xff20d020},{x+.19f,y,12,0xff20d020},
                              {x,y+.19f,12,0xff20d020},{x+.19f,y+.19f,12,0xff20d020}};
                bake(leaf);
                d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,leaf,sizeof(Floor));
            }
        }
        if (foregroundBank) {
            Floor bank[] = {
                  {1, 0, 5, 0xff20d020}, {5, 0, 8, 0xff20d020}, {1, 9, 5, 0xff20d020}, {5, 9, 8, 0xff20d020}};
            bake(bank);
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, bank, sizeof(Floor));
        }
        // Simulate a river glimpsed between two foreground banks. The centre
        // column is occluded even though the distant water is visible on the right.
        if (waterSlit >= 0) {
            D3DRECT banks[] = {{0,0,waterSlit,Height},{waterSlit+slitWidth,0,Width,Height}};
            if (FAILED(d->Clear(2,banks,D3DCLEAR_ZBUFFER,0,0,0))) return false;
        }
        bool ok = true;
        if (replace) {
            if (sceneLight >= 0) {
                d->SetRenderState(D3DRS_LIGHTING, TRUE);
                D3DMATERIAL9 material{};
                material.Ambient = material.Diffuse = {1, 1, 1, 1};
                d->SetMaterial(&material);
                D3DLIGHT9 light{};
                light.Type = D3DLIGHT_DIRECTIONAL;
                light.Direction.y = -1;
                light.Diffuse = {.7f * sceneLight, .7f * sceneLight, .7f * sceneLight, 1};
                d->SetLight(0, &light);
                d->LightEnable(0, TRUE);
                BYTE ambient = BYTE(76 * sceneLight);
                d->SetRenderState(D3DRS_AMBIENT, D3DCOLOR_XRGB(ambient, ambient, ambient));
            }
            d->SetFVF(0x152);
            d->SetTexture(0, texture);
            d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            Vertex localVertices[4];memcpy(localVertices,vertices,sizeof(vertices));bake(localVertices);
            if (remoteTile) {
                Vertex remote[4];
                memcpy(remote, localVertices, sizeof(remote));
                for (auto &vertex : remote) { vertex.y -= 10; vertex.x += 500; }
                scene.finishRiver({D3DPT_TRIANGLESTRIP, 2, remote, sizeof(Vertex)},
                                  {sceneWorld, sceneView, projection}, nullptr);
            }
            ok = water.begin(settings, sizeof(Vertex), &scene,
                             {D3DPT_TRIANGLESTRIP, 2, localVertices, sizeof(Vertex)});
            if (settings.waterV2) {
                if (riverTime >= 0) {
                    float eye[4], subsurface[4];
                    d->GetPixelShaderConstantF(0, eye, 1);
                    eye[3] = riverTime;
                    d->SetVertexShaderConstantF(12, eye, 1);
                    d->SetPixelShaderConstantF(0, eye, 1);
                    d->GetPixelShaderConstantF(20, subsurface, 1);
                    subsurface[0] = 0; // isolate foam from the independently timed caustic pass
                    d->SetPixelShaderConstantF(20, subsurface, 1);
                }
                DWORD writes = FALSE;
                d->GetRenderState(D3DRS_ZWRITEENABLE, &writes);
                float ripple[4]{};
                d->GetPixelShaderConstantF(1, ripple, 1);
                float mode[4]{};
                d->GetPixelShaderConstantF(24, mode, 1);
                ok = ok && writes && ripple[0] == .435f && ripple[2] == 1 && mode[3] == float(waterWorld);
            }
            float optics[4]{};
            d->GetPixelShaderConstantF(14, optics, 1);
            ok = ok && (settings.iceWater ||
                 optics[0] ==
                     ((settings.waterDepth > 0 || settings.waterSSR > 0 || settings.waterCaustics > 0) ? 1.f
                                                                                                       : 0.f));
            if (ok && !steppedMesh) {
                water.reflect(
                    [&]() { return d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, localVertices, sizeof(Vertex)); });
                ok = SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, localVertices, sizeof(Vertex)));
            } else if (ok) {
                Vertex left[4], right[4];
                memcpy(left, vertices, sizeof(vertices));
                memcpy(right, vertices, sizeof(vertices));
                left[1].z = left[3].z = 10;
                right[0].z = right[2].z = 10;
                for (auto &vertex : right)
                    vertex.y = -.2f;
                Vertex skirt[] = {{-8, 0, 10, 0, 0, -1, 0x00ffffff, 0, 0},
                                  {-8, -.2f, 10, 0, 0, -1, 0x00ffffff, 0, 1},
                                  {8, 0, 10, 0, 0, -1, 0x00ffffff, 1, 0},
                                  {8, -.2f, 10, 0, 0, -1, 0x00ffffff, 1, 1}};
                ok = SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, left, sizeof(Vertex))) &&
                     SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, right, sizeof(Vertex))) &&
                     SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, skirt, sizeof(Vertex)));
            }
            water.end(true);
            DWORD writes = TRUE;
            d->GetRenderState(D3DRS_ZWRITEENABLE, &writes);
            ok = ok && !writes;
        }
        d->EndScene();
        return ok;
    };
    {
        const auto oldView=view, oldProjection=projection;
        const auto beforeFlight=settings;
        settings.waterV2=true;settings.water=false;
        // Match the projected pixel size of a 1080p flight in the smaller test target.
        projection._11=1920*.99f/Width;projection._22=1080*1.76f/Height;
        projection._33=512.f/511.9f;projection._43=-.1f*projection._33;
        riverTime=12;
        bakedScene=true;
        bankSlope=.115f;
        for(unsigned world:{1u,3u})for(float range:{30.f,85.f,150.f}) {
            waterWorld=world;
            view._22=.6f;view._23=-.8f;view._32=.8f;view._33=.6f;
            view._42=-12*view._32;
            std::vector<DWORD> previous;
            unsigned total=0,jumps=0,peak=0,samples=0,white=0,wet=0;
            for(int step=0;step<24;++step) {
                // Dolly along the optical axis. The shoreline stays at x=Width/2.
                view._43=range+step*.023f-12*view._33;
                CHECK(render(0,false,true));
                auto frame=ReadFrame(d);
                CHECK(frame.size()==Width*Height);
                for(int y=Height/2-9;y<=Height/2+9;++y)for(int x=0;x<11;++x) {
                    const auto i=y*Width+Width/2+x;
                    white+=int(frame[i]&255)>125;
                    wet+=Difference(frame[i],frame[i-6-x])>18;
                    if(!previous.empty()) {
                        const unsigned jump=std::abs(int(frame[i]&255)-int(previous[i]&255));
                        total+=jump;
                        peak=std::max(peak,jump);
                        jumps+=jump>10;
                        ++samples;
                    }
                }
                previous.swap(frame);
            }
            printf("Flight world=%u range=%.0f >10=%u/%u avg=%.2f peak=%u foam=%u wet=%u\n",
                   world,range,jumps,samples,float(total)/samples,peak,white,wet);
            CHECK(peak<24 && jumps<samples/20 && total<samples*3);
            // Reject a silent fix that just makes the water or foam disappear.
            if(depth24 && world==1 && range==85)CHECK(white>500 && wet>samples/2);
            if(depth24 && world==3 && range==30)CHECK(white>500 && wet>samples/2);
        }
        bankSlope=0;bakedScene=false;riverTime=-1;waterWorld=0;
        view=oldView;projection=oldProjection;settings=beforeFlight;
    }
    {
        const auto saved=settings;
        // The second frame replays a rigid bank above a nonzero water plane.
        const float mesh[81][10] = {
            {-4,0,0,0,0,-1,0,0}, {4,0,0,0,0,-1,1,0}, {-4,6,0,0,0,-1,0,1},
            {4,0,0,0,0,-1,1,0}, {4,6,0,0,0,-1,1,1}, {-4,6,0,0,0,-1,0,1}};
        CHECK(SUCCEEDED(d->CreateVertexBuffer(sizeof(mesh),0,0x112,D3DPOOL_MANAGED,bank.out(),nullptr)));
        void *dst=nullptr;
        CHECK(SUCCEEDED(bank->Lock(0,sizeof(mesh),&dst,0)));
        memcpy(dst,mesh,sizeof(mesh));
        bank->Unlock();
        const WORD topology[]={0,1,2,3,4,5};
        CHECK(SUCCEEDED(d->CreateIndexBuffer(sizeof(topology),D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,
                                             D3DPOOL_MANAGED,bankIndices.out(),nullptr)));
        CHECK(SUCCEEDED(bankIndices->Lock(0,sizeof(topology),&dst,0)));
        memcpy(dst,topology,sizeof(topology));
        bankIndices->Unlock();
        settings.waterV2=true;
        settings.water=false;
        translatedScene=true;
        CHECK(render(-2,false,true));
        CHECK(!scene.riverReflection());
        auto first=ReadFrame(d);
        CHECK(render(-2,false,true));
        CHECK(scene.riverReflection() && scene.riverPlane() && !scene.pendingSurfaces());
        auto second=ReadFrame(d);
        CHECK(first.size()==Width*Height && first.size()==second.size());
        unsigned reflected=0;
        for (size_t i=0;i<first.size();++i) reflected+=Difference(first[i],second[i])>50;
        CHECK(reflected>100);
        // At x=346..359 none of the old 16 columns sees the river.
        // Change levels too so reusing the initial height cannot pass the test.
        const auto savedView = view;
        level += 3;
        unsigned lost = 0;
        for (int step=0; step<=16; ++step) {
            waterSlit = step == 7 ? 328 : 346 + step*2;
            slitWidth = step == 7 ? 3 : 14; // a gap even the denser grid misses
            const float tilt = .32f + .004f*step;
            view._22 = view._33 = std::cos(tilt);
            view._32 = std::sin(tilt);
            view._23 = -view._32;
            view._41 = .025f*step;
            view._42 = -4*view._22 + 8*view._32;
            view._43 = -4*view._23 + 8*view._33;
            CHECK(render(-2,false,true));
            if (step && std::abs(ReadRiverLevel(d,scene)-level) > .005f) ++lost;
        }
        printf("Moving shore: %u/16 missed mirror levels\n",lost);
        CHECK(!lost);
        waterSlit = -1;
        view = savedView;
        level -= 3;
        CHECK(render(-2,false,true) && render(-2,false,true));
        // Tilt down until the entire source mesh is above the native frustum.
        // Compare the recovered planar image to an actual draw at the new pitch.
        const auto initialView=view;
        auto pitch=[&](float a) {
            view._22=view._33=std::cos(a); view._32=std::sin(a); view._23=-view._32;
            view._42=-4*view._22+8*view._32; view._43=-4*view._23+8*view._33;
        };
        culled=true;
        // Pass the pivot while another stretch of water remains visible.
        // On the return tilt the object is still outside the direct view.
        view._42=-4*view._22-20*view._32;
        view._43=-4*view._23-20*view._33;
        CHECK(render(-2,false,true) && scene.riverReflection());
        for(float angle : {.71f,.76f,.74f}) {
            pitch(angle);
            CHECK(render(-2,false,true) && scene.riverReflection());
        }
        auto recovered=ReadFrame(d);
        culled=false;
        CHECK(render(-2,false,true));
        const auto submitted=ReadFrame(d);
        culled=true;
        settings.flarisSummer=!settings.flarisSummer;
        CHECK(render(-2,false,true) && !scene.riverReflection());
        const auto absent=ReadFrame(d);
        unsigned support=0, matched=0;
        for(size_t i=0;i<submitted.size();++i) if(Difference(submitted[i],absent[i])>50) {
            ++support;
            matched+=Difference(submitted[i],recovered[i])<24;
        }
        printf("Tilted off-screen reflection: %u/%u matched pixels\n",matched,support);
        CHECK(support>100 && matched>support*9/10);
        settings.flarisSummer=!settings.flarisSummer;
        culled=false;
        CHECK(render(-2,false,true) && render(-2,false,true));
        bank->FreePrivateData(SceneryTag); // same revision change as a write lock
        culled=true;
        CHECK(render(-2,false,true) && !scene.riverReflection());
        culled=false;
        view=initialView;
        CHECK(render(-2,false,true));
        // A dry interval must not reuse a completed image. Rebuild on the
        // first returning frame, but retire the plane after a longer absence.
        scene.beginFrame();
        scene.beginFrame(false, -1, 0, true);
        CHECK(!scene.riverReflection() && !scene.pendingSurfaces());
        CHECK(render(-2,false,true) && scene.riverReflection());
        CHECK(std::abs(ReadRiverLevel(d,scene)-level) < .005f);
        for (int i=0; i<7; ++i) scene.beginFrame();
        CHECK(render(-2,false,true));
        CHECK(!scene.riverReflection());
        CHECK(render(-2,false,true));
        CHECK(scene.riverReflection());
        // The bank is submitted only to planar replay, so SSR cannot fake a hit.
        // Exercise both the rigid draw budget and selection of the visible level.
        denseTerrain=true;
        remoteTile=true;
        for (int frame=0; frame<2; ++frame) {
            CHECK(render(-2,false,true));
            const auto crowded=ReadFrame(d);
            CHECK(crowded.size()==first.size());
            unsigned hits=0;
            for (size_t i=0;i<first.size();++i) hits+=Difference(first[i],crowded[i])>50;
            printf("WaterFX dense terrain, frame %d: reflected pixels=%u\n",frame,hits);
            CHECK(hits>100);
            denseTerrain=false;
        }
        remoteTile=false;
        // Retire the separate far-away patch from the budget stress test.
        CHECK(SUCCEEDED(bank->FreePrivateData(SceneryTag)));
        // The captured mainland terrain uses two UV sets, blend on, alpha test off.
        blendedBank=true;
        CHECK(render(-2,false,true));
        CHECK(scene.riverReflection() && scene.riverPlane());
        auto terrain=ReadFrame(d);
        CHECK(terrain.size()==first.size());
        reflected=0;
        for (size_t i=0;i<first.size();++i) reflected+=Difference(first[i],terrain[i])>50;
        CHECK(reflected>100);
        // A terrain patch can disappear independently of the tree on it.
        // Its base and mask share one vertex range. Match the live submission
        // at a different camera pitch, including a brief gap without water.
        auto solidTexture=[&](Com<IDirect3DTexture9> &target,DWORD color) {
            if (FAILED(d->CreateTexture(1,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,target.out(),nullptr)) ||
                FAILED(target->LockRect(0,&lock,nullptr,0))) return false;
            *static_cast<DWORD *>(lock.pBits)=color;
            return SUCCEEDED(target->UnlockRect(0));
        };
        CHECK(solidTexture(bankMask,0xd0ffffff) && solidTexture(bankArt,0xffe62018));
        layeredBank=true;
        CHECK(render(-2,false,true) && render(-2,false,true));
        culled=true;
        scene.beginFrame(false,-1,0,false,waterWorld);
        scene.beginFrame(false,-1,0,false,waterWorld);
        CHECK(render(-2,false,true) && scene.riverReflection());
        pitch(.78f);
        CHECK(render(-2,false,true) && scene.riverReflection());
        pitch(.74f);
        CHECK(render(-2,false,true) && scene.riverReflection());
        const auto hiddenBank=ReadFrame(d);
        culled=false;
        CHECK(render(-2,false,true));
        const auto directBank=ReadFrame(d);
        layeredBank=false;
        CHECK(render(-2,false,true));
        const auto plainBank=ReadFrame(d);
        unsigned masked=0,same=0;
        for(size_t i=0;i<directBank.size();++i) if(Difference(directBank[i],plainBank[i])>50) {
            ++masked;
            same+=Difference(hiddenBank[i],directBank[i])<24;
        }
        printf("Off-screen layered bank: %u/%u matched pixels\n",same,masked);
        CHECK(masked>100 && same>masked*9/10);
        layeredBank=true;
        CHECK(render(-2,false,true));
        culled=true;
        CHECK(SUCCEEDED(bankMask->FreePrivateData(SceneryTag)));
        CHECK(render(-2,false,true) && !scene.riverReflection());
        culled=false;
        CHECK(render(-2,false,true));
        culled=true;
        CHECK(SUCCEEDED(bankIndices->FreePrivateData(SceneryTag)));
        CHECK(render(-2,false,true) && !scene.riverReflection());
        layeredBank=culled=false;
        CHECK(render(-2,false,true));
        culled=true;
        CHECK(SUCCEEDED(bank->FreePrivateData(SceneryTag)));
        CHECK(render(-2,false,true) && !scene.riverReflection());
        view=initialView;
        culled=blendedBank=false;
        // A shallow shelf stays bright but does not flash as small ripples move.
        waterWorld=1;
        riverTime=12;
        CHECK(render(-.09f,false,true));
        const auto shelf=ReadFrame(d);
        riverTime+=.1f;
        CHECK(render(-.09f,false,true));
        const auto later=ReadFrame(d);
        CHECK(shelf.size()==Width*Height && later.size()==shelf.size());
        unsigned samples=0, bright=0, flashing=0;
        for (UINT y=Height*2/3;y<Height*9/10;++y) for (UINT x=Width/3;x<Width*2/3;++x) {
            const size_t i=y*Width+x;
            ++samples;
            bright+=int(shelf[i]&255)>110;
            flashing+=Difference(shelf[i],later[i])>12;
        }
        printf("River foam: bright=%u flashing=%u samples=%u\n",bright,flashing,samples);
        CHECK(bright>samples*3/4 && flashing<samples/100);
        riverTime=-1;
        // The first submitted tile in the recorded frame is at 96, another at 86.
        // A visible wall missing from the rigid replay must still reflect on the
        // second plane. Count only water below the wall, never its original pixels.
        for (auto world : {1u, 3u, 0u}) {
            waterWorld=world;
            level=world==0 ? 119 : 96;
            CHECK(render(-2,false,true));
            level-=10;
            CHECK(render(-2,true,true));
            CHECK(scene.riverReflection());
            const auto pixels=ReadFrame(d);
            CHECK(pixels.size()==Width*Height);
            unsigned red=0;
            for(UINT y=Height/2;y<Height;++y)for(UINT x=Width*2/5;x<Width*3/5;++x) {
                DWORD pixel=pixels[y*Width+x];
                red+=int((pixel>>16)&255)>int(pixel&255)+32;
            }
            printf("WaterFX secondary level: world=%u reflected red pixels=%u\n",world,red);
            CHECK(red>30);
        }
        // Compare identical submerged geometry after each world change. A cold inlet
        // and a tropical beach must not retain the last world's color.
        auto redSum=[&](uint32_t world, float height) {
            waterWorld=world;
            level=height;
            if(!render(-8,false,true) || !render(-8,false,true))return -1.;
            const auto pixels=ReadFrame(d);
            if(pixels.size()!=Width*Height)return -1.;
            double red=0;
            for(auto pixel:pixels)red+=(pixel>>16)&255;
            return red/pixels.size();
        };
        const double coral=redSum(3,115), azria=redSum(2,100);
        const double kronna=redSum(0,109), mainland=redSum(1,109);
        printf("WaterFX mean red: coral %.2f azria %.2f kronna %.2f mainland %.2f\n",coral,azria,kronna,mainland);
        CHECK(azria>0 && coral>azria+2 && std::abs(coral-kronna)<.5);
        CHECK(mainland>kronna+.5 && std::abs(redSum(0,100)-mainland)<.5);
        // With an identity world matrix the level is only present in the vertices.
        translatedScene=false;
        bakedScene=true;
        const double bakedCoast=redSum(3,109), bakedRiver=redSum(1,109);
        CHECK(bakedCoast>0 && bakedRiver>bakedCoast+.5);
        CHECK(std::abs(redSum(0,109)-bakedCoast)<.5);
        CHECK(std::abs(redSum(0,100)-bakedRiver)<.5);
        bakedScene=false;
        waterWorld=0;
        level=100;
        settings=saved;
    }
    {
        const auto saved=settings;
        settings.iceWater=true;sceneLight=1;
        CHECK(render(-2,false,true));auto day=ReadFrame(d);CHECK(day.size()==Width*Height);
        settings.waterWaves=1;settings.waterSpeed=3;
        CHECK(render(-2,false,true));auto repeated=ReadFrame(d);CHECK(repeated.size()==day.size());
        int drift=0;unsigned moved=0;
        for(size_t i=0;i<day.size();++i){drift=std::max(drift,Difference(day[i],repeated[i]));moved+=Difference(day[i],repeated[i])>6;}
        printf("Ice temporal stability: RGB delta=%d moved=%u MSAA=%u\n",drift,moved,unsigned(pp.MultiSampleType));
        CHECK(!moved);
        sceneLight=.13f;CHECK(render(-2,false,true));auto night=ReadFrame(d);
        unsigned blue=0,darkened=0,detail=0;
        for(UINT y=Height/2;y<Height*9/10;++y)for(UINT x=Width/3;x<Width*2/3;++x) {
            size_t i=y*Width+x;
            blue+=int(day[i]&255)>int((day[i]>>16)&255)+12;
            darkened+=int(night[i]&255)<int(day[i]&255)/2;
            detail+=Difference(day[i],day[i+3])>5;
        }
        CHECK(blue>1000&&darkened>1000&&detail>100);
        CHECK(Save(day,L"build/ice-water-day.bmp"));CHECK(Save(night,L"build/ice-water-night.bmp"));
        settings=saved;sceneLight=-1;water.invalidate();
    }
    for (int reset = 0; reset < 2; ++reset) {
        translatedScene = reset != 0;
        settings.waterSSRQuality = reset;
        settings.waterSSR = 0;
        CHECK(render(-2, true, true));
        auto off = ReadFrame(d);
        CHECK(off.size() == Width * Height);
        settings.waterSSR = 1;
        CHECK(render(-2, true, true));
        auto on = ReadFrame(d);
        CHECK(on.size() == off.size());
        unsigned reflected = 0;
        for (UINT y = Height * 4 / 10; y < Height * 8 / 10; ++y)
            for (UINT x = Width * 4 / 10; x < Width * 6 / 10; ++x) {
                auto index = y * Width + x;
                if (int((on[index] >> 16) & 255) - int((off[index] >> 16) & 255) > 8)
                    ++reflected;
            }
        printf("SSR reflected object pixels: %u, MSAA=%u\n", reflected, unsigned(pp.MultiSampleType));
        CHECK(reflected > 100);
        settings.waterRipples = .8f;
        CHECK(render(-2, true, true));
        auto rippled = ReadFrame(d);
        unsigned changedNormals = 0;
        for (UINT y = Height * 4 / 10; y < Height * 8 / 10; ++y)
            for (UINT x = Width * 3 / 10; x < Width * 7 / 10; ++x)
                if (Difference(rippled[y * Width + x], on[y * Width + x]) > 3)
                    ++changedNormals;
        CHECK(changedNormals > 100);
        settings.waterRipples = 0;
        CHECK(on[80 * Width + 320] == off[80 * Width + 320]); // Real object stays unchanged above water.
        if (reset == 0) {
            CHECK(Save(off, L"build/water-scene-ssr-off.bmp"));
            CHECK(Save(on, L"build/water-scene-ssr-on.bmp"));
        }
        if (!reset) {
            CHECK(WaterFXFixture::seed(water, d));
            CHECK(render(-2, false, true));
            auto fresh = WaterFXFixture::reflection(water, d);
            CHECK(fresh.size() == Width * Height && (fresh[0] >> 24) == 0);
            auto fullProjection = projection;
            projection._33 = 60.f / 59.9f;
            projection._43 = -.1f * projection._33;
            CHECK(render(-2, false, true));
            unsigned skyHits = 0;
            for (DWORD pixel : WaterFXFixture::reflection(water, d))
                skyHits += (pixel >> 24) != 0;
            printf("SSR false sky-plane hits: %u\n", skyHits);
            CHECK(skyHits == 0);
            projection = fullProjection;
            auto savedView = view;
            settings.waterRefraction = 0;
            // Red reflection pixels must lie inside the analytic reflection of the actual red wall.
            // Repeat with camera yaw and an intersecting foreground bank, rather than only a static view.
            for (float slope : {0.f, 2.f}) {
              wallSlope = slope;
              for (float yaw : {-.4f, 0.f, .4f}) {
                float ex = std::sin(yaw) * 8, ey = 4, ez = -std::cos(yaw) * 8;
                float zx = -ex, zy = -ey, zz = 12 - ez;
                float len = std::sqrt(zx * zx + zy * zy + zz * zz);
                zx /= len;
                zy /= len;
                zz /= len;
                float xx = zz, xz = -zx;
                len = std::sqrt(xx * xx + xz * xz);
                xx /= len;
                xz /= len;
                float yx = zy * xz, yy = zz * xx - zx * xz, yz = -zy * xx;
                view = {xx,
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
                        -ex * yx - ey * yy - ez * yz,
                        -ex * zx - ey * zy - ez * zz,
                        1};
                foregroundBank = slope == 0;
                settings.waterSSR = 0;
                CHECK(render(-2, true, true));
                auto noMirror = ReadFrame(d);
                settings.waterSSR = 1;
                CHECK(render(-2, true, true));
                auto mirror = ReadFrame(d);
                unsigned hits = 0, invalid = 0,nearHits=0,nearInvalid=0;
                for (UINT y = 0; y < Height; ++y)
                    for (UINT x = 0; x < Width; ++x) {
                        auto i = y * Width + x;
                        int dr = int((mirror[i] >> 16) & 255) - int((noMirror[i] >> 16) & 255);
                        int dg = int((mirror[i] >> 8) & 255) - int((noMirror[i] >> 8) & 255);
                        int db = int(mirror[i] & 255) - int(noMirror[i] & 255);
                        float vx = (float(x) / Width * 2 - 1) / projection._11;
                        float vy = (1 - float(y) / Height * 2) / projection._22;
                        float rx = vx * xx + vy * yx + zx, ry = vy * yy + zy, rz = vx * xz + vy * yz + zz;
                        float t = -ey / ry;
                        float wx = ex + rx * t, wz = ez + rz * t;
                        if(foregroundBank && dg>6 && dg-dr>8 && dg-db>8){
                            ++nearHits;
                            float bt=(4.25f+.75f*wx-wz)/(rz-.75f*rx);
                            float bx=wx+rx*bt,by=-ry*bt;
                            nearInvalid+=!(t>0 && bt>0 && bx>.8f && bx<5.2f && by>-.2f && by<9.2f);
                        }
                        if (dr <= 6 || dr - dg <= 8 || dr - db <= 8)continue;
                        ++hits;
                        float reflectedT = (18 - wz) / (rz + slope * ry);
                        float hx = wx + rx * reflectedT, hy = -ry * reflectedT;
                        invalid +=
                            !(t > 0 && reflectedT > 0 && hx > -2.2f && hx < 2.2f && hy > -.2f && hy < 8.2f);
                    }
                printf("SSR slope=%.1f camera yaw=%.2f: hits=%u outside analytic mirror=%u\n", slope, yaw, hits, invalid);
                if(foregroundBank){
                    printf("Foreground reflection: hits=%u outside analytic mirror=%u\n",nearHits,nearInvalid);
                    CHECK(nearHits>100 && nearInvalid*100<nearHits);
                }
                CHECK(Save(mirror, yaw < 0   ? L"build/water-orbit-left.bmp"
                                   : yaw > 0 ? L"build/water-orbit-right.bmp"
                                             : L"build/water-orbit-center.bmp"));
                CHECK(hits > 100 && invalid * 100 < hits * 2);
              }
            }
            wallSlope = 0;
            foregroundBank = false;
            view = savedView;
            settings.waterRefraction = .4f;
            foldedWall=true;
            settings.waterRefraction=0;
            CHECK(render(-2,true,true));
            auto folded=WaterFXFixture::reflection(water,d);
            unsigned creaseNotches=0,creaseRows=0;
            for(UINT y=Height/3;y<Height*3/4;++y) {
                const UINT center=Width/2;
                if((folded[y*Width+center-5]>>24)>40 && (folded[y*Width+center+5]>>24)>40) {
                    ++creaseRows;
                    for(UINT x=center-2;x<=center+2;++x)
                        creaseNotches+=(folded[y*Width+x]>>24)+24<std::min(folded[y*Width+x-3]>>24,folded[y*Width+x+3]>>24);
                }
            }
            printf("Continuous folded bank: rows=%u reflection notches=%u\n",creaseRows,creaseNotches);
            CHECK(creaseRows>50 && creaseNotches<10);
            CHECK(Save(folded,L"build/water-folded-reflection.bmp"));
            foldedWall=false;settings.waterRefraction=.4f;
            wideWall=true;wallSlope=2;settings.waterRefraction=0;
            // A diagonal slope exposes subpixel depth stair steps hidden by axis-aligned walls.
            for(int quality:{0,1})for(bool translated:{false,true})for(float shift:{0.f,.007f,.019f}){
                settings.waterSSRQuality=quality;translatedScene=translated;
                view=savedView;view._41=shift;
                CHECK(render(-2,true,true));
                auto bank=WaterFXFixture::reflection(water,d);
                unsigned holes=0,interior=0,jagged=0;
                for(UINT y=Height/3+8;y<Height*3/4-8;++y)
                    for(UINT x=Width/4;x<Width*3/4;++x){
                        auto a=bank[y*Width+x]>>24;
                        auto surround=std::min({bank[y*Width+x-4]>>24,bank[y*Width+x+4]>>24,
                                                bank[(y-4)*Width+x]>>24,bank[(y+4)*Width+x]>>24});
                        if(surround>30){++interior;holes+=a*2<surround;
                            jagged+=std::abs(int(a)*2-int(bank[y*Width+x-1]>>24)-int(bank[y*Width+x+1]>>24))>6;}
                    }
                printf("Continuous sloping bank quality=%d translated=%d shift=%.3f: interior=%u holes=%u jagged=%u\n",
                       quality,translated,shift,interior,holes,jagged);
                CHECK(interior>6000 && holes<3 && jagged<8);
                CHECK(Save(bank,L"build/water-sloping-reflection.bmp"));
            }
            wideWall=false;wallSlope=0;view=savedView;settings.waterRefraction=.4f;translatedScene=false;
            rampWall=true;
            CHECK(render(-2,true,true));
            auto ramp=WaterFXFixture::reflection(water,d);
            unsigned checked=0,bad=0;float error=0;
            for(UINT y=0;y<Height;++y)for(UINT x=0;x<Width;++x){
                auto color=ramp[y*Width+x];if((color>>24)<100)continue;
                float vx=(float(x)/Width*2-1)/projection._11;
                float vy=(1-float(y)/Height*2)/projection._22;
                float rx=vx,ry=vy*savedView._22+savedView._23,rz=vy*savedView._32+savedView._33;
                float t=-4/ry,wx=rx*t,wz=-8+rz*t,rt=(18-wz)/rz;
                float hx=wx+rx*rt,hy=-ry*rt;
                if(t<=0||rt<=0||hx< -1.8f||hx>1.8f||hy<.2f||hy>7.8f)continue;
                float delta=std::max(std::abs(float((color>>16)&255)-(64+160*(hx+2)/4)),
                                     std::abs(float((color>>8)&255)-(64+160*hy/8)));
                ++checked;bad+=delta>3;error+=delta;
            }
            printf("Analytic reflected color: pixels=%u wrong=%u mean error=%.3f\n",checked,bad,error/std::max(1u,checked));
            CHECK(checked>3000 && bad<5 && error/std::max(1u,checked)<.7f);
            rampWall=false;
            // A bank more than 80 world units away must still reflect. Native Neuz
            // stores large coordinates in vertices as well as in world transforms.
            distantWall=true;projection._33=512.f/511.9f;projection._43=-.1f*projection._33;
            for(int quality:{0,1})for(bool baked:{false,true}){
                bakedScene=baked;settings.waterSSRQuality=quality;
                CHECK(render(-2,true,true));
                unsigned hits=0;
                for(auto pixel:WaterFXFixture::reflection(water,d))
                    hits+=(pixel>>24)>30 && ((pixel>>16)&255)>150 && ((pixel>>8)&255)<120;
                printf("Distant bank quality=%d baked=%d reflection hits=%u\n",quality,baked,hits);
                CHECK(hits>80);
            }
            bakedScene=false;distantWall=false;projection=fullProjection;
            cutoutFoliage=true;
            for(int quality:{0,1})for(bool baked:{false,true})for(float yaw:{-.2f,0.f,.2f})
              for(float shift:{0.f,.007f,.019f}) {
                settings.waterSSRQuality=quality;bakedScene=baked;view=savedView;
                float c=std::cos(yaw),sn=std::sin(yaw);
                view._11=c;view._12=sn*savedView._32;view._13=sn*savedView._33;
                view._31=-sn;view._32=c*savedView._32;view._33=c*savedView._33;
                view._41=-8*sn+shift*view._11;
                view._42=-4*view._22+8*view._32+shift*view._12;
                view._43=-4*view._23+8*view._33+shift*view._13;
                CHECK(render(-2,true,true));
                auto leaves=WaterFXFixture::reflection(water,d);
                unsigned accepted=0;float maximumError=0;
                for(UINT y=0;y<Height;++y)for(UINT x=0;x<Width;++x) {
                    auto pixel=leaves[y*Width+x];
                    if((pixel>>24)<20 || int((pixel>>8)&255)<int((pixel>>16)&255)+25)continue;
                    ++accepted;
                    // Intersect the exact mirrored ray with the known leaf plane.
                    float vx=(float(x)/Width*2-1)/projection._11,vy=(1-float(y)/Height*2)/projection._22;
                    float rx=vx*view._11+vy*view._12+view._13;
                    float ry=vx*view._21+vy*view._22+view._23;
                    float rz=vx*view._31+vy*view._32+view._33;
                    float waterT=-4/ry,wx=-shift+rx*waterT,wz=-8+rz*waterT;
                    float reflectionT=(12-wz)/rz,hx=wx+rx*reflectionT,hy=-ry*reflectionT;
                    float column=std::clamp(std::round((hx+5-.095f)/.43f),0.f,23.f);
                    float row=std::clamp(std::round((hy-.2f-.095f)/.43f),0.f,18.f);
                    float left=-5+column*.43f,top=.2f+row*.43f;
                    float dx=std::max({left-hx,hx-left-.19f,0.f});
                    float dy=std::max({top-hy,hy-top-.19f,0.f});
                    float sourcePixel=(hx*view._13+12*view._33+hy*view._23+view._43)/(projection._11*Width*.5f);
                    if (!(waterT>0 && reflectionT>0 && sourcePixel>0))
                        printf("Invalid leaf ray pixel=%u,%u rgba=%08lx waterT=%f reflectionT=%f sourcePixel=%f\n",x,y,pixel,waterT,reflectionT,sourcePixel);
                    CHECK(waterT>0 && reflectionT>0 && sourcePixel>0);
                    maximumError=std::max(maximumError,std::hypot(dx,dy)/sourcePixel);
                }
                printf("Leaf reflection quality=%d baked=%d yaw=%.2f shift=%.3f: accepted=%u max source-pixel error=%.2f\n",
                       quality,baked,yaw,shift,accepted,maximumError);
                CHECK(accepted>100 && maximumError<2.5f);
                CHECK(Save(leaves,L"build/water-leaf-reflection.bmp"));
            }
            cutoutFoliage=false;bakedScene=false;view=savedView;
            // Each exposed mode/resolution must change the actual GPU allocation,
            // keep visible mirror content, and release both targets in Sky Only.
            settings.waterReflectionMethod=0;
            CHECK(render(-2,true,true));
            CHECK(WaterFXFixture::reflection(water,d).empty());
            for(int method:{1,2}) for(int resolution:{50,75,100}) {
                settings.waterReflectionMethod=method;settings.waterReflectionResolution=resolution;
                settings.waterRaySteps=method==1?24:64;settings.waterRefinementSteps=16;
                settings.waterTraceDistance=256;settings.waterTraceThickness=1.1f;
                settings.waterReflectionConfidence=.1f;
                CHECK(render(-2,true,true));
                const auto scaled=WaterFXFixture::reflection(water,d);
                CHECK(scaled.size()==size_t(Width*resolution/100)*(Height*resolution/100));
                unsigned reflected=0;for(auto pixel:scaled)reflected+=(pixel>>24)>30;
                printf("Reflection controls: mode=%d resolution=%d hits=%u\n",method,resolution,reflected);
                CHECK(reflected>100);
            }
            settings.waterReflectionMethod=-1;settings.waterReflectionResolution=100;
            settings.waterRaySteps=0;settings.waterRefinementSteps=12;settings.waterTraceDistance=512;
            settings.waterTraceThickness=1;settings.waterReflectionConfidence=0;
        }
        settings.waterSSR = 0;
        CHECK(render(-.02f, false, false));
        auto bare = ReadFrame(d);
        CHECK(render(-.02f, false, true));
        auto shallow = ReadFrame(d);
        CHECK(render(-3, false, true));
        auto deep = ReadFrame(d);
        auto sample = 270 * Width + 320;
        int nearDifference = Difference(bare[sample], shallow[sample]);
        int deepDifference = Difference(bare[sample], deep[sample]);
        printf("Depth absorption: shallow=%d deep=%d\n", nearDifference, deepDifference);
        CHECK(nearDifference < 20 && deepDifference > nearDifference + 20);
        // Shallow and coplanar flats keep a visible layer on the original water mesh.
        // Original geometry/depth testing keeps it off the dry background outside that mesh.
        auto originalSettings = settings;
        settings.waterOpacity = .74f;
        settings.waterDepth = 2;
        settings.waterShore = 2.35f;
        settings.waterRipples = .8f;
        settings.waterSky = .74f;
        CHECK(render(-.08f, false, false));
        auto shallowBare = ReadFrame(d);
        CHECK(render(-.08f, false, true));
        auto shallowLayer = ReadFrame(d);
        int layerDifference = Difference(shallowBare[sample], shallowLayer[sample]);
        CHECK(layerDifference > 10);
        CHECK(render(0, false, false));
        auto edgeBare = ReadFrame(d);
        CHECK(render(0, false, true));
        auto contact = ReadFrame(d);
        int contactDifference = Difference(edgeBare[sample], contact[sample]);
        printf("Shallow layer: %d, zero-depth contact: %d\n", layerDifference, contactDifference);
        CHECK(contactDifference > 10);
        CHECK(contact[20 * Width + 20] == edgeBare[20 * Width + 20]);
        if (reset == 0) {
            CHECK(Save(shallowBare, L"build/water-shallow-bare.bmp"));
            CHECK(Save(shallowLayer, L"build/water-shallow-layer.bmp"));
        }
        settings = originalSettings;
        // Wave amplitude must not relocate the reflected object across the water.
        settings.waterSky = 0;
        settings.waterRefraction = 0;
        auto reflectionMask = [&](float amplitude) {
            settings.waterWaves = amplitude;
            settings.waterSSR = 0;
            render(-2, true, true);
            auto background = ReadFrame(d);
            settings.waterSSR = 1;
            render(-2, true, true);
            auto reflectedFrame = ReadFrame(d);
            std::vector<bool> mask(Width * Height);
            for (UINT y = Height * 4 / 10; y < Height * 8 / 10; ++y)
                for (UINT x = Width * 3 / 10; x < Width * 7 / 10; ++x) {
                    UINT i = y * Width + x;
                    mask[i] = int((reflectedFrame[i] >> 16) & 255) > int((background[i] >> 16) & 255);
                }
            return mask;
        };
        auto flatMask = reflectionMask(0), waveMask = reflectionMask(.15f);
        unsigned shared = 0, total = 0;
        for (size_t i = 0; i < flatMask.size(); ++i) {
            shared += flatMask[i] && waveMask[i];
            total += flatMask[i] || waveMask[i];
        }
        CHECK(total > 100 && shared * 100 > total * 90);
        printf("Reflection footprint overlap at maximum waves: %.2f%%\n", 100.f * shared / total);
        settings.waterDepth = 0;
        settings.waterSSR = 0;
        settings.waterRefraction = 0;
        settings.waterOpacity = 1;
        settings.waterWaves = 0;
        steppedMesh = true;
        CHECK(render(-3, false, true));
        auto stitchedFlat = ReadFrame(d);
        settings.waterWaves = .15f;
        CHECK(render(-3, false, true));
        auto stitchedWaves = ReadFrame(d);
        CHECK(stitchedFlat == stitchedWaves); // Adjacent tiles and their vertical skirt remain welded.
        steppedMesh = false;
        settings.waterWaves = 0;
        settings.waterSky = .75f;
        sceneLight = 1;
        CHECK(render(-3, false, true));
        auto day = ReadFrame(d);
        sceneLight = .07f;
        CHECK(render(-3, false, true));
        auto night = ReadFrame(d);
        auto luminance = [](DWORD pixel) {
            return int((pixel >> 16) & 255) + int((pixel >> 8) & 255) + int(pixel & 255);
        };
        CHECK(luminance(night[sample]) < luminance(day[sample]) / 3);
        printf("Water lighting: day=%d night=%d\n", luminance(day[sample]), luminance(night[sample]));
        sceneLight = -1;
        // Caustics light only the transmitted underwater scene, not the real object above it.
        settings.waterSky = 0;
        settings.waterWaves = .03f;
        settings.waterRipples = .7f;
        settings.waterDepth = .8f;
        sceneLight = 1;
        settings.waterCaustics = 0;
        CHECK(render(-2, true, true));
        auto unlitFloor = ReadFrame(d);
        settings.waterCaustics = 1;
        CHECK(render(-2, true, true));
        auto focusedFloor = ReadFrame(d);
        unsigned focused = 0;
        for (UINT y = Height / 2; y < Height; ++y)
            for (UINT x = Width / 4; x < Width * 3 / 4; ++x)
                focused += Difference(unlitFloor[y * Width + x], focusedFloor[y * Width + x]) > 3;
        printf("Caustic receiver pixels: %u depth24=%d\n", focused, depth24);
        CHECK(focused > 100);
        CHECK(unlitFloor[80 * Width + 320] == focusedFloor[80 * Width + 320]);
        const auto quarterBytes = water.bytes();
        settings.waterCausticScale = 2;
        CHECK(render(-2, true, true));
        CHECK(water.bytes() == quarterBytes + Width * Height * 3 / 4);
        settings.waterCausticScale = 4;
        sceneLight = .07f;
        settings.waterCaustics = 0;
        CHECK(render(-2, true, true));
        auto nightOff = ReadFrame(d);
        CHECK(water.bytes() == quarterBytes - Width * Height / 4);
        settings.waterCaustics = 1;
        CHECK(render(-2, true, true));
        auto nightOn = ReadFrame(d);
        unsigned dayDifference = 0, nightDifference = 0;
        for (UINT y = Height / 2; y < Height; ++y)
            for (UINT x = Width / 4; x < Width * 3 / 4; ++x) {
                auto i = y * Width + x;
                dayDifference += Difference(unlitFloor[i], focusedFloor[i]);
                nightDifference += Difference(nightOff[i], nightOn[i]);
            }
        CHECK(dayDifference > nightDifference * 4);
        sceneLight = 1;
        if (!reset) {
            CHECK(Save(unlitFloor, L"build/water-caustics-off.bmp"));
            CHECK(Save(focusedFloor, L"build/water-caustics-on.bmp"));
        }
        settings.waterWaves = settings.waterRipples = 0;
        CHECK(render(-2, false, true));
        auto flatFocused = ReadFrame(d);
        settings.waterCaustics = 0;
        CHECK(render(-2, false, true));
        CHECK(flatFocused == ReadFrame(d));
        settings.waterSky = .75f;
        sceneLight = -1;
        settings.waterDepth = 1;
        settings.waterRefraction = .4f;
        settings.waterOpacity = .49f;
        water.beginFrame(false, false, false, false);
        CHECK(water.bytes() == 87380); // Only the small managed normal mip chain remains.
        water.invalidate();
        CHECK(water.bytes() == 0);
        CHECK(SUCCEEDED(d->Reset(&pp)));
    }
    DestroyWindow(window);
    puts("PASS: real MSAA depth, SSR object reflection, depth absorption, shore continuity, Reset "
         "recreation.");
}
