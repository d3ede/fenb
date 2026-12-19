#include "sfx.hpp"
#include "generated/flycam_effects.hpp"
#include <cstdio>
#include <array>
#include <cwchar>

struct SfxFXFixture {
    static void cloudPhase(SfxFX &effect,float phase){effect.trailConstants_[7][3]=phase;}
    static bool captured(SfxFX &effect,IDirect3DDevice9 *device){
        return effect.skipNativeDraw();
    }
};

#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            printf("FAIL %d: %s\n", __LINE__, #x);                                                           \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)
namespace {
constexpr UINT W = 320, H = 240;
struct MistStateSnapshot {
    DWORD fvf,states[15],samplers[6];
    UINT offset,stride,frequency;
    void *bindings[8];
    float vs[13][4],ps[11][4];
    D3DMATRIX matrices[4];D3DVIEWPORT9 viewport;RECT scissor;
    bool read(IDirect3DDevice9 *d){
        memset(this,0,sizeof(*this));
        constexpr D3DRENDERSTATETYPE keys[]={D3DRS_FOGENABLE,D3DRS_ZENABLE,D3DRS_ZWRITEENABLE,
            D3DRS_ALPHATESTENABLE,D3DRS_CULLMODE,D3DRS_ALPHABLENDENABLE,D3DRS_SRCBLEND,
            D3DRS_DESTBLEND,D3DRS_BLENDOP,D3DRS_SEPARATEALPHABLENDENABLE,D3DRS_LIGHTING,
            D3DRS_COLORWRITEENABLE,D3DRS_ALPHAREF,D3DRS_SCISSORTESTENABLE,D3DRS_SRGBWRITEENABLE};
        constexpr D3DSAMPLERSTATETYPE filters[]={D3DSAMP_MINFILTER,D3DSAMP_MAGFILTER,D3DSAMP_MIPFILTER,
            D3DSAMP_ADDRESSU,D3DSAMP_ADDRESSV,D3DSAMP_SRGBTEXTURE};
        for(unsigned i=0;i<std::size(keys);++i)if(FAILED(d->GetRenderState(keys[i],&states[i])))return false;
        for(unsigned i=0;i<std::size(filters);++i)if(FAILED(d->GetSamplerState(0,filters[i],&samplers[i])))return false;
        unsigned i=0;for(auto kind:{D3DTS_WORLD,D3DTS_VIEW,D3DTS_PROJECTION,D3DTS_TEXTURE0})
            if(FAILED(d->GetTransform(kind,&matrices[i++])))return false;
        Com<IDirect3DVertexDeclaration9> declaration;Com<IDirect3DVertexShader9> vertex;
        Com<IDirect3DPixelShader9> pixel;Com<IDirect3DBaseTexture9> texture;
        Com<IDirect3DVertexBuffer9> stream;Com<IDirect3DIndexBuffer9> indices;
        Com<IDirect3DSurface9> target,depth;
        if(FAILED(d->GetVertexDeclaration(declaration.out()))||FAILED(d->GetVertexShader(vertex.out()))||
           FAILED(d->GetPixelShader(pixel.out()))||FAILED(d->GetTexture(0,texture.out()))||
           FAILED(d->GetStreamSource(0,stream.out(),&offset,&stride))||FAILED(d->GetIndices(indices.out()))||
           FAILED(d->GetRenderTarget(0,target.out()))||FAILED(d->GetDepthStencilSurface(depth.out())))return false;
        bindings[0]=declaration.p;bindings[1]=vertex.p;bindings[2]=pixel.p;bindings[3]=texture.p;
        bindings[4]=stream.p;bindings[5]=indices.p;bindings[6]=target.p;bindings[7]=depth.p;
        return SUCCEEDED(d->GetFVF(&fvf))&&SUCCEEDED(d->GetViewport(&viewport))&&
            SUCCEEDED(d->GetScissorRect(&scissor))&&SUCCEEDED(d->GetStreamSourceFreq(0,&frequency))&&
            SUCCEEDED(d->GetVertexShaderConstantF(0,vs[0],13))&&SUCCEEDED(d->GetPixelShaderConstantF(0,ps[0],11));
    }
};
std::vector<DWORD> Read(IDirect3DDevice9 *d,IDirect3DTexture9 *coverage=nullptr) {
    Com<IDirect3DSurface9> target, resolved, read;
    if (coverage) coverage->GetSurfaceLevel(0,target.out());
    else d->GetRenderTarget(0, target.out());
    D3DSURFACE_DESC desc{};
    target->GetDesc(&desc);
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
        if (FAILED(d->CreateRenderTarget(W, H, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, resolved.out(),
                                         nullptr)) ||
            FAILED(d->StretchRect(target, nullptr, resolved, nullptr, D3DTEXF_NONE)))
            return {};
    }
    if (FAILED(d->CreateOffscreenPlainSurface(W, H, desc.Format, D3DPOOL_SYSTEMMEM, read.out(), nullptr)) ||
        FAILED(d->GetRenderTargetData(resolved.p ? resolved.p : target.p, read)))
        return {};
    D3DLOCKED_RECT lock{};
    if (FAILED(read->LockRect(&lock, nullptr, D3DLOCK_READONLY)))
        return {};
    std::vector<DWORD> pixels(W * H);
    for (UINT y = 0; y < H; ++y)
        memcpy(pixels.data() + y * W, (BYTE *)lock.pBits + y * lock.Pitch, W * 4);
    read->UnlockRect();
    return pixels;
}
void Save(const std::vector<DWORD> &pixels, const wchar_t *path) {
    FILE *f = _wfopen(path, L"wb");
    if (!f || pixels.size() != W * H) {
        if (f)
            fclose(f);
        return;
    }
    BITMAPFILEHEADER file{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(BITMAPINFOHEADER);
    file.bfSize = file.bfOffBits + W * H * 4;
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = W;
    info.biHeight = -int(H);
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biCompression = BI_RGB;
    fwrite(&file, sizeof(file), 1, f);
    fwrite(&info, sizeof(info), 1, f);
    fwrite(pixels.data(), 4, pixels.size(), f);
    fclose(f);
}
unsigned Difference(const std::vector<DWORD> &a, const std::vector<DWORD> &b, int tolerance = 3) {
    if (a.size() != W * H || b.size() != W * H)
        return ~0u;
    unsigned n = 0;
    for (size_t i = 0; i < a.size(); ++i)
        for (int shift : {0, 8, 16})
            if (abs(int((a[i] >> shift) & 255) - int((b[i] >> shift) & 255)) > tolerance) {
                ++n;
                break;
            }
    return n;
}
} // namespace
int main(int argc, char **argv) {
    const bool benchmark = argc > 1 && !strcmp(argv[1], "--benchmark");
    // The camera catalog covers all compressed weapon layers, including
    // marks that have no particle shader entry of their own.
    for (const auto &layer : FlyCamEffects) {
        const auto *entry=std::lower_bound(std::begin(SfxIdentities),std::end(SfxIdentities),layer.hash,
            [](const SfxIdentity &s,const BYTE *hash){return memcmp(s.hash,hash,32)<0;});
        CHECK(entry!=std::end(SfxIdentities) && !memcmp(entry->hash,layer.hash,32));
        if (layer.shared) CHECK(!(entry->kind & SfxWeaponLayer));
        else CHECK((entry->kind & SfxWeaponLayer) || (entry->kind>=8 && entry->kind<=10));
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FENBSfxTest";
    RegisterClassW(&wc);
    HWND window = CreateWindowW(wc.lpszClassName, L"SFX material fixture", WS_OVERLAPPEDWINDOW, 0, 0, W, H,
                                nullptr, nullptr, wc.hInstance, nullptr);
    Com<IDirect3D9> root;
    root.p = Direct3DCreate9(D3D_SDK_VERSION);
    CHECK(root.p);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = W;
    pp.BackBufferHeight = H;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.hDeviceWindow = window;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D16;
    if (argc > 1 && !benchmark) {
        pp.MultiSampleType = D3DMULTISAMPLE_8_SAMPLES;
        if (FAILED(root->CheckDeviceMultiSampleType(0, D3DDEVTYPE_HAL, pp.BackBufferFormat, TRUE,
                                                    pp.MultiSampleType, nullptr))) {
            puts("SKIP: 8x MSAA unsupported");
            return 0;
        }
    }
    Com<IDirect3DDevice9> d;
    CHECK(SUCCEEDED(
        root->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, d.out())));
    SfxFX sfx(d);
    Settings settings;
    settings.sfx = true; // Exercise the opt-in effect independently of shipped profile defaults.
    Com<IDirect3DTexture9> texture;
    CHECK(
        SUCCEEDED(d->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, texture.out(), nullptr)));
    D3DLOCKED_RECT lock{};
    CHECK(SUCCEEDED(texture->LockRect(0, &lock, nullptr, 0)));
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            float r = std::hypot((x - 31.5f) / 31.5f, (y - 31.5f) / 31.5f);
            unsigned c = unsigned(std::exp(-std::pow((r - .6f) * 22, 2)) * 255);
            ((DWORD *)((BYTE *)lock.pBits + y * lock.Pitch))[x] = 0xff000000 | (c << 16) | (c << 8) | c;
        }
    texture->UnlockRect(0);
    DWORD tag = 1;
    texture->SetPrivateData(SfxTag, &tag, 4, 0);
    struct V {
        float x, y, z;
        DWORD color;
        float u, v;
    };
    V quad[] = {{-1, 1, 0, 0x80ff8040, 0, 0},
                {1, 1, 0, 0x80ff8040, 1, 0},
                {-1, -1, 0, 0x80ff8040, 0, 1},
                {1, -1, 0, 0x80ff8040, 1, 1}};
    struct WakeV {
        float x, y, z, u, v;
    };
    WakeV wake[] = {{-1, 1, 0, 0, 0}, {1, 1, 0, 1, 0}, {-1, -1, 0, 0, 1}, {1, -1, 0, 1, 1}};
    D3DMATRIX id{};
    id._11 = id._22 = id._33 = id._44 = 1;
    D3DMATRIX world = id, view = id, projection{};
    view._43 = 3;
    projection._11 = 1.5f;
    projection._22 = 2;
    projection._33 = 100.f / 99.9f;
    projection._34 = 1;
    projection._43 = -.1f * projection._33;
    bool water = false, occlude = false, flatBackground = false, depthEnabled = true, fixedCurtainTime = false;
    int layers = 1, precedingEffects = 0;
    DWORD fade = 0x80ff8040;
    bool nativeBlend = true;
    auto setup = [&] {
        d->SetVertexShader(nullptr);
        d->SetPixelShader(nullptr);
        d->SetFVF(water ? 0x102 : 0x142);
        d->SetTransform(D3DTS_WORLD, &world);
        d->SetTransform(D3DTS_VIEW, &view);
        d->SetTransform(D3DTS_PROJECTION, &projection);
        d->SetTransform(D3DTS_TEXTURE0, &id);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d->SetRenderState(D3DRS_LIGHTING, FALSE);
        d->SetRenderState(D3DRS_FOGENABLE, FALSE);
        d->SetRenderState(D3DRS_ZENABLE, depthEnabled);
        d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
        d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
        d->SetTexture(0, texture);
        d->SetTexture(1, nullptr);
        d->SetTextureStageState(0, D3DTSS_COLOROP, water ? D3DTOP_SELECTARG1 : D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG1, water ? D3DTA_DIFFUSE : D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        for (auto key : {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER})
            d->SetSamplerState(0, key, D3DTEXF_LINEAR);
    };
    auto background = [&] {
        d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff304050, 1, 0);
        std::vector<D3DRECT> tiles;
        for (int y = 0; y < int(H); y += 12)
            for (int x = 0; x < int(W); x += 12)
                if ((x / 12 + y / 12) % 2)
                    tiles.push_back({x, y, x + 12, y + 12});
        if (!flatBackground)
            d->Clear(UINT(tiles.size()), tiles.data(), D3DCLEAR_TARGET, 0xff506060, 1, 0);
        if (occlude) {
            D3DRECT r{0, 0, int(W / 2), int(H)};
            d->Clear(1, &r, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff202020, 0, 0);
        }
    };
    CharacterLight sampled;
    {
        Com<IDirect3DSurface9> mainTarget;
        CHECK(SUCCEEDED(d->GetRenderTarget(0,mainTarget.out())));
        auto submit=[&]{return d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(V));};
        DrawCall call(submit);
        const auto original=settings;
        occlude=true;
        for (bool style : {false,true}) {
            settings.sfx=style;
            // Compare with the original equipment path, including non-neutral
            // styling. Neither an MRT nor an MSAA replay should cover gear.
            settings.sfxIntensity=1.2f;
            settings.sfxSaturation=1.12f;
            for (DWORD layer : {9u,10u,SfxWeaponLayer|1u,SfxWeaponLayer|2u,SfxWeaponLayer,
                                SfxGradedLayer|1u,SfxGradedModel|1u}) {
                CHECK(SUCCEEDED(texture->SetPrivateData(SfxTag,&layer,sizeof(layer),0)));
                std::vector<DWORD> expected;
                for (bool adaptive : {false,true}) {
                    sfx.beginFrame(true);
                    background();
                    setup();
                    d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
                    sfx.observe();
                    d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
                    CHECK(SUCCEEDED(d->BeginScene()));
                    CHECK(sfx.begin(settings,false,true,{},nullptr,false,adaptive?mainTarget.p:nullptr,&call)
                          == (style && layer!=SfxWeaponLayer));
                    CHECK(SUCCEEDED(submit()));
                    sfx.end(true);
                    CHECK(SUCCEEDED(d->EndScene()) && !sfx.coverage().skills);
                    if (!adaptive) expected=Read(d);
                    else CHECK(Difference(expected,Read(d),0)==0);
                }
            }
            // A mixed weapon shares some layers with skills. Confirm the
            // weapon inside one render scope and reuse the art in a new one.
            sfx.beginFrame(true);
            background();
            setup();
            d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
            sfx.observe();
            d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
            CHECK(SUCCEEDED(d->BeginScene()));
            int weapon=0,spell=0;
            auto layerDraw=[&](DWORD layer) {
                CHECK(SUCCEEDED(texture->SetPrivateData(SfxTag,&layer,sizeof(layer),0)));
                sfx.begin(settings,false,true,{},nullptr,false,mainTarget,&call);
                CHECK(SUCCEEDED(submit()));
                sfx.end(true);
                return 0;
            };
            {
                native_refinement::Scope scope(&weapon);
                CHECK(layerDraw(SfxWeaponLayer|2u)==0 && layerDraw(1)==0);
                CHECK(!sfx.coverage().skills);
            }
            {
                native_refinement::Scope scope(&weapon);
                CHECK(layerDraw(SfxGradedModel|1u)==0 && layerDraw(1)==0);
                CHECK(!sfx.coverage().skills);
            }
            {
                native_refinement::Scope scope(&spell);
                DWORD hand=SfxHandLayer|1u;
                CHECK(SUCCEEDED(texture->SetPrivateData(SfxTag,&hand,sizeof(hand),0)));
                ParticleDraw fan{D3DPT_TRIANGLEFAN,2,quad,sizeof(V)};
                sfx.begin(settings,false,true,fan,nullptr,false,mainTarget,&call);
                CHECK(SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLEFAN,2,quad,sizeof(V))));
                sfx.end(true);
                CHECK(!sfx.coverage().skills);
                CHECK(layerDraw(hand)==0); // A spell reuses the art as a strip.
            }
            CHECK(SUCCEEDED(d->EndScene()) && sfx.coverage().skills);
            CHECK(SUCCEEDED(texture->SetPrivateData(SfxTag,&tag,sizeof(tag),0)));
            sfx.beginFrame(true);
            background();
            setup();
            d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
            sfx.observe();
            d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
            d->SetRenderState(D3DRS_COLORWRITEENABLE1,5);
            MistStateSnapshot before{},after{};
            CHECK(SUCCEEDED(d->BeginScene()) && before.read(d));
            const bool replaced=sfx.begin(settings,false,true,{},nullptr,false,mainTarget,&call);
            CHECK(!style || replaced);
            CHECK(SUCCEEDED(submit()));
            sfx.end(true);
            CHECK(after.read(d) && !memcmp(&before,&after,sizeof(before)));
            DWORD writes=0;
            CHECK(SUCCEEDED(d->GetRenderState(D3DRS_COLORWRITEENABLE1,&writes)) && writes==5);
            Com<IDirect3DSurface9> other;
            CHECK(FAILED(d->GetRenderTarget(1,other.out())) && !other.p);
            CHECK(SUCCEEDED(d->EndScene()));
            auto *light=sfx.coverage().skills;
            CHECK(light);
            const auto pixels=Read(d,light);
            CHECK(pixels.size()==W*H);
            const auto scene=Read(d);
            CHECK(scene.size()==pixels.size());
            unsigned visible=0;
            for (UINT y=0;y<H;++y) for (UINT x=0;x<W;++x) {
                CHECK(!(pixels[y*W+x]>>24)); // No armor coverage from skills.
                if (!(pixels[y*W+x]&0xffffff)) continue;
                CHECK(x>=W/2);
                ++visible;
            }
            CHECK(visible>100);
            sfx.beginFrame(true);
            CHECK(!sfx.coverage().skills);
            if (!style) {
                background();
                setup();
                CHECK(SUCCEEDED(d->BeginScene()) && SUCCEEDED(submit()) && SUCCEEDED(d->EndScene()));
                CHECK(!Difference(scene,Read(d),1));
            }
        }
        d->SetRenderState(D3DRS_COLORWRITEENABLE1,15);
        // Isolate the same elemental stroke over sand at three sun intensities.
        // Exercise both additive conventions and the shipped unstyled profile.
        occlude=false;
        auto elementFrame=[&](DWORD layer,float daylight,DWORD tint,DWORD source,
                              std::vector<DWORD> &pixels)->int {
            CHECK(SUCCEEDED(texture->SetPrivateData(SfxTag,&layer,sizeof(layer),0)));
            for(auto &v:quad)v.color=tint;
            sfx.beginFrame(true);
            setup();
            d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xffbb955a,1,0);
            d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
            sfx.observe();
            d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
            d->SetRenderState(D3DRS_SRCBLEND,source);
            MistStateSnapshot before{},after{};
            CHECK(SUCCEEDED(d->BeginScene()) && before.read(d));
            sfx.begin(settings,false,true,{},nullptr,false,mainTarget,&call,daylight);
            CHECK(SUCCEEDED(submit()));
            sfx.end(true);
            CHECK(after.read(d) && !memcmp(&before,&after,sizeof(before)));
            CHECK(SUCCEEDED(d->EndScene()) && !sfx.coverage().skills);
            pixels=Read(d);
            CHECK(pixels.size()==W*H);
            return 0;
        };
        for(bool style:{false,true}) {
            settings.sfx=style;
            std::vector<DWORD> low,mid,high;
            for(DWORD layer:{9u,10u,SfxWeaponLayer,SfxWeaponLayer|1u,SfxWeaponLayer|2u}) {
                for(DWORD source:{D3DBLEND_ONE,D3DBLEND_SRCALPHA}) {
                    constexpr DWORD blue=0x631538c0;
                    CHECK(!elementFrame(layer,0,blue,source,low));
                    CHECK(!elementFrame(layer,.5f,blue,source,mid));
                    CHECK(!elementFrame(layer,1,blue,source,high));
                    auto contrast=[](DWORD c){return int(c&255)-int((c>>16)&255);};
                    unsigned stronger=0;
                    for(size_t i=0;i<low.size();++i)
                        stronger+=contrast(high[i])>contrast(mid[i])+5 && contrast(mid[i])>contrast(low[i])+5;
                    CHECK(stronger>100);
                }
            }
            CHECK(!elementFrame(9,1,0x001538c0,D3DBLEND_SRCALPHA,high));
            for(auto c:high) CHECK((c&0xffffff)==0xbb955a);
            CHECK(!elementFrame(9,0,0x60ffffff,D3DBLEND_SRCALPHA,low));
            CHECK(!elementFrame(9,1,0x60ffffff,D3DBLEND_SRCALPHA,high));
            CHECK(!Difference(low,high,1));
            for(DWORD layer:{7u,8u,SfxGradedLayer|1u,SfxGradedModel|1u}) {
                settings.sfxSmoothAura=false;
                CHECK(!elementFrame(layer,0,0x701538c0,D3DBLEND_SRCALPHA,low));
                CHECK(!elementFrame(layer,1,0x701538c0,D3DBLEND_SRCALPHA,high));
                CHECK(low==high);
            }
        }
        for(auto &v:quad)v.color=fade;
        CHECK(SUCCEEDED(texture->SetPrivateData(SfxTag,&tag,sizeof(tag),0)));
        sfx.invalidate();
        CHECK(!sfx.bytes());
        settings=original;
        occlude=false;
        puts("Particle coverage: elemental weapon parity, native and styled depth, state restoration and frame lifetime PASS");
    }
    auto render = [&](bool enhance, bool canSnapshot = true) {
        sfx.beginFrame(settings.sfx);
        background();
        setup();
        d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        sfx.observe();
        d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        d->BeginScene();
        // Populate the real draw budget without rasterizing unrelated effects on the aura.
        if(enhance && precedingEffects) {
            auto hidden=world;hidden._41+=10000;d->SetTransform(D3DTS_WORLD,&hidden);
            for(int i=0;i<precedingEffects;++i) {
                if(!sfx.begin(settings,false,canSnapshot))break;
                d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(V));sfx.end(true);
            }
            d->SetTransform(D3DTS_WORLD,&world);
        }
        sampled = {};
        bool applied = enhance && sfx.begin(settings, water, canSnapshot,
            {D3DPT_TRIANGLESTRIP,2,quad,sizeof(V)}, &sampled);
        if (applied && fixedCurtainTime) {
            float screen[4]{};
            d->GetPixelShaderConstantF(7, screen, 1); screen[3] = 17;
            d->SetPixelShaderConstantF(7, screen, 1);
        }
        if (applied && !water) {
            DWORD src = 0, dst = 0;
            d->GetRenderState(D3DRS_SRCBLEND, &src);
            d->GetRenderState(D3DRS_DESTBLEND, &dst);
            nativeBlend &= src == D3DBLEND_SRCALPHA && dst == D3DBLEND_ONE;
        }
        for (auto &v : quad)
            v.color = fade;
        HRESULT result = S_OK;
        for (int layer = 0; layer < layers; ++layer)
            result = water ? d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, wake, sizeof(WakeV))
                           : d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(V));
        sfx.end(true);
        d->EndScene();
        if (FAILED(result))
            puts("Draw failed");
        return applied;
    };
    {
        const Settings original = settings;
        settings.localLighting = true;
        settings.sfxWeaponCustomColor = settings.sfxAuraCustomColor = true;
        settings.sfxWeaponR=1; settings.sfxWeaponB=0;
        settings.sfxAuraR=0; settings.sfxAuraB=1;
        auto material = [&](DWORD value) { texture->SetPrivateData(SfxTag,&value,4,0); };
        material(8);
        CHECK(render(true) && sampled.power==0);
        settings.characterLights=true;
        CHECK(render(true) && sampled.power>0 && sampled.color[0]==1 && sampled.color[2]==0);
        CHECK(sampled.position[2]==3);
        for (DWORD layer : {9u,10u}) {
            material(layer);
            for (DWORD hue : {0x00ff00u,0x0000ffu}) {
                texture->SetPrivateData(GlowTag,&hue,4,0);
                CHECK(render(true) && sampled.kind==8 && sampled.elemental && sampled.power>0);
                CHECK(sampled.color[0]==0 && sampled.color[hue==0x00ff00 ? 1 : 2]==1);
            }
        }
        texture->FreePrivateData(GlowTag);
        auto nativeFan = [&](DWORD tag, UINT count) {
            material(tag);
            sfx.beginFrame(true);
            setup();
            d->SetFVF(0x102);
            d->SetTransform(D3DTS_WORLD,&id);
            d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
            sfx.observe();
            d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
            d->SetStreamSource(0,nullptr,0,0);
            ParticleDraw fan{};
            fan.buffered={D3DPT_TRIANGLEFAN,0,count};
            sampled={};
            if (!sfx.begin(settings,false,true,fan,&sampled)) return false;
            sfx.end();
            return true;
        };
        CHECK(nativeFan(9,2) && sampled.kind==8 && sampled.position[2]==3 && sampled.power>0);
        CHECK(nativeFan(7,2) && sampled.kind==7 && sampled.color[2]==1 && sampled.power>0);
        CHECK(nativeFan(9,4) && sampled.power==0);
        CHECK(nativeFan(1,2) && sampled.power==0);
#ifdef FENB_ENGINE_OPTIMIZATIONS
        for (auto pool : {D3DPOOL_MANAGED,D3DPOOL_SYSTEMMEM}) {
            // Different world matrices and texture factors, same art and pipeline.
            // Compare all pixels and the restored native device, including constants.
            Com<IDirect3DVertexBuffer9> stream;
            const float quad[4][5]={{-.32f,.32f,0,0,0},{.32f,.32f,0,1,0},
                                    {.32f,-.32f,0,1,1},{-.32f,-.32f,0,0,1}};
            CHECK(SUCCEEDED(d->CreateVertexBuffer(sizeof(quad),D3DUSAGE_WRITEONLY,0x102,
                                                  pool,stream.out(),nullptr)));
            void *data=nullptr;
            CHECK(SUCCEEDED(stream->Lock(0,0,&data,0)));
            particle_buffer::Write write(stream);
            write.begin(stream,0,0,data,0);
            memcpy(data,quad,sizeof(quad));
            write.finish(stream);
            CHECK(SUCCEEDED(stream->Unlock()));
            ParticleDraw fan{D3DPT_TRIANGLEFAN,2};
            fan.buffered={D3DPT_TRIANGLEFAN,0,2};
            std::vector<DWORD> reference,empty;
            if (pool==D3DPOOL_SYSTEMMEM) {
                // Cross the batch boundary and exercise a short tail. Check
                // the entire borrowed register range, streams and shader state.
                const auto savedSettings=settings;
                settings.sfxSmoothAura=true;
                settings.sfxAura=.85f;
                std::vector<DWORD> plain;
                for (bool reuse : {false,true}) {
                    CHECK(nativeFan(7,2));
                    CHECK(SUCCEEDED(d->SetStreamSource(0,stream,0,20)));
                    d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
                    d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
                    d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_MODULATE);
                    d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
                    d->SetTextureStageState(0,D3DTSS_ALPHAARG2,D3DTA_TFACTOR);
                    float seed[192][4], restored[192][4];
                    for (int i=0;i<192;++i) for (int j=0;j<4;++j) seed[i][j]=float(i*4+j);
                    CHECK(SUCCEEDED(d->SetVertexShaderConstantF(13,seed[0],192)));
                    d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xff000000,1,0);
                    CHECK(SUCCEEDED(d->BeginScene()));
                    MistStateSnapshot before{},after{};
                    CHECK(before.read(d));
                    auto start=performance::visibilityStats.spriteSaved;
                    for (unsigned j=0;j<68;++j) {
                        auto m=id;
                        m._41=(float(j%9)-4)*.36f;
                        m._42=(float(j/9)-2.5f)*.38f;
                        m._43=float(j%4)*.06f;
                        d->SetTransform(D3DTS_WORLD,&m);
                        d->SetRenderState(D3DRS_TEXTUREFACTOR,((11+j*37)%233)<<24);
                        if (!reuse || !j) {
                            CHECK(sfx.begin(settings,false,true,fan,nullptr,reuse));
                            CHECK(SUCCEEDED(d->DrawPrimitive(D3DPT_TRIANGLEFAN,0,2)));
                            if (!reuse) sfx.end();
                        } else {
                            HRESULT hr=E_FAIL;
                            CharacterLight light;
                            CHECK(sfx.nextFan(settings,light,hr) && SUCCEEDED(hr));
                        }
                    }
                    sfx.end();
                    CHECK(performance::visibilityStats.spriteSaved-start==(reuse?63u:0u));
                    CHECK(SUCCEEDED(d->GetVertexShaderConstantF(13,restored[0],192)));
                    CHECK(!memcmp(seed,restored,sizeof(seed)));
                    d->SetTransform(D3DTS_WORLD,&id);
                    CHECK(after.read(d) && !memcmp(&before,&after,sizeof(before)));
                    CHECK(SUCCEEDED(d->EndScene()));
                    if (!reuse) plain=Read(d);
                    else CHECK(!plain.empty() && Difference(plain,Read(d),2)==0);
                }
                settings=savedSettings;
                sfx.invalidate();
            }
            for (unsigned run=0;run<4;++run) {
                const bool reuse=run!=0;
                if (run==3) {
                    // Partial locks invalidate even an otherwise identical upload.
                    CHECK(SUCCEEDED(stream->Lock(0,4,&data,0)));
                    write.begin(stream,0,4,data,0);
                    memcpy(data,quad,4);
                    write.finish(stream);
                    CHECK(SUCCEEDED(stream->Unlock()));
                }
                const auto initial=performance::fanStats;
                CHECK(nativeFan(1,2));
                CHECK(SUCCEEDED(d->SetStreamSource(0,stream,0,20)));
                d->SetTextureStageState(0,D3DTSS_COLORARG2,D3DTA_TFACTOR);
                d->SetTextureStageState(0,D3DTSS_ALPHAARG2,D3DTA_TFACTOR);
                d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xff000000,1,0);
                if (!reuse) empty=Read(d);
                CHECK(SUCCEEDED(d->BeginScene()));
                MistStateSnapshot before{},after{};
                CHECK(before.read(d));
                for (int j=0;j<4;++j) {
                    auto transform=id;
                    transform._41=(j-1.5f)*.38f;
                    d->SetTransform(D3DTS_WORLD,&transform);
                    d->SetRenderState(D3DRS_TEXTUREFACTOR,0x40ff2050u+j*0x30001002u);
                    if (!reuse || !j) {
                        CHECK(sfx.begin(settings,false,true,fan,nullptr,reuse));
                        CHECK(sfx.keepFan()==reuse);
                        CHECK(SUCCEEDED(d->DrawPrimitive(D3DPT_TRIANGLEFAN,0,2)));
                        if (!reuse) sfx.end();
                    } else {
                        HRESULT hr=E_FAIL;
                        CharacterLight light;
                        CHECK(sfx.nextFan(settings,light,hr) && SUCCEEDED(hr));
                    }
                }
                sfx.end();
                CHECK(!sfx.keepFan());
                const auto &stats=performance::fanStats;
                const bool mirrored=pool==D3DPOOL_SYSTEMMEM && (run==1 || run==2);
                CHECK(stats.mirrored-initial.mirrored==(mirrored?4u:0u));
                CHECK(stats.uploads-initial.uploads==(mirrored && run==1?1u:0u));
                Com<IDirect3DVertexBuffer9> bound;
                UINT offset=1,stride=0;
                CHECK(SUCCEEDED(d->GetStreamSource(0,bound.out(),&offset,&stride)));
                CHECK(bound.p==stream.p && !offset && stride==20);
                d->SetTransform(D3DTS_WORLD,&id);
                CHECK(after.read(d) && !memcmp(&before,&after,sizeof(before)));
                CHECK(SUCCEEDED(d->EndScene()));
                if (!reuse) {reference=Read(d); CHECK(!reference.empty() && reference!=empty);}
                else CHECK(reference==Read(d));
            }
            d->SetStreamSource(0,nullptr,0,0);
        }
#endif
        material(8);
        settings.sfxWeaponCustomColor=false;
        float previous=0;
        for (DWORD tier=6;tier<=10;++tier) {
            const DWORD glow=(tier<<24)|0xff4400;
            texture->SetPrivateData(GlowTag,&glow,4,0);
            CHECK(render(true) && sampled.power>previous && sampled.color[0]==1 && sampled.color[2]==0);
            previous=sampled.power;
        }
        for (auto &vertex:quad) vertex.color &= 0xffffff;
        CHECK(render(true) && sampled.power==0);
        for (auto &vertex:quad) vertex.color=0x80ff8040;
        texture->FreePrivateData(GlowTag);
        material(7);
        CHECK(render(true) && sampled.power>0 && sampled.color[0]==0 && sampled.color[2]==1);
        settings.sfxAura=0;
        CHECK(render(true) && sampled.power==0);
        settings.sfxAura=1;
        material(6);
        CHECK(render(true) && sampled.power==0);
        material(8);
        settings.sfx=false;
        CHECK(!render(true) && sampled.power==0);
        CHECK(CharacterLight::intensity(0,1)==0);
        for(int level=1;level<=20;++level)
            CHECK(CharacterLight::intensity(level,2)>CharacterLight::intensity(level-1,2));
        CHECK(CharacterLight::intensity(21,2)==CharacterLight::intensity(20,2));
        CHECK(CharacterLight::intensity(20,2)<.46f);
        CharacterLightFilter filter;
        const float eye[]={8400,100,3600};
        CharacterLight armor{{0,1,10},{0,.4f,1},.3f,7};
        CharacterLight weapon{{.5f,.7f,10},{1,.1f,0},.3f,8};
        CharacterLight wind{{.5f,.7f,10},{0,1,0},.2f,8,true};
        for (bool first : {true,false}) {
            filter.add(first ? wind : weapon);
            filter.add(first ? weapon : wind);
            CHECK(filter.count==1 && filter.lights[0].color[1]==1 && filter.lights[0].power==.2f);
            filter.clear();
        }
        filter.add(armor);
        armor.position[0]=.2f;
        filter.add(armor);
        filter.add(weapon);
        filter.resolve(id,eye,1000);
        CHECK(filter.count==2 && std::abs(filter.lights[0].position[0]-.1f)<.001f);
        filter.beginFrame();
        const float moved[]={8401,100,3600};
        filter.resolve(id,moved,1030);
        CHECK(filter.count==2 && filter.lights[0].power==.3f);
        CHECK(std::abs(filter.lights[0].position[0]+.9f)<.001f);
        filter.beginFrame();
        armor.position[0]=0;
        armor.power=.1f;
        filter.add(armor);
        filter.resolve(id,moved,1090);
        CHECK(filter.count==2 && filter.lights[0].power>.1f && filter.lights[0].power<.3f);
        CHECK(std::abs(filter.lights[0].position[0])<.101f);
        CHECK(filter.lights[1].power>0 && filter.lights[1].power<.3f);
        filter.beginFrame();
        filter.resolve(id,moved,1300);
        CHECK(!filter.count);
        for(int i=0;i<8;++i) {
            weapon.position[0]=6.f+i*2;
            weapon.position[2]=8;
            filter.add(weapon);
        }
        filter.add(armor);
        CHECK(filter.count==8 && filter.lights[7].kind==7);
        filter.clear();
        filter.resolve(id,moved,1301);
        CHECK(!filter.count);
        settings=original;
        material(tag);
    }
    settings.sfxIntensity = 1;
    settings.sfxGlow = 0;
    settings.sfxSaturation = 1;
    settings.sfxSoftness = 0;
    settings.sceneQuality = true;
    if (benchmark) {
        world._11 = world._22 = world._33 = .015f;
        render(true); // Warm shaders and material identity before timing steady-state draws.
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        for (bool enhance : {false, true}) {
            double elapsed = 0;
            for (int frame = 0; frame < 5; ++frame) {
                render(false);
                d->BeginScene();
                LARGE_INTEGER start{}, finish{};
                QueryPerformanceCounter(&start);
                for (int i = 0; i < 2000; ++i) {
                    if (enhance && !sfx.begin(settings, false))
                        return 2;
                    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(V));
                    if (enhance)
                        sfx.end(true);
                }
                QueryPerformanceCounter(&finish);
                d->EndScene();
                elapsed += double(finish.QuadPart - start.QuadPart) * 1000 / frequency.QuadPart;
            }
            printf("BENCH %s: %.3f ms / 2000 particle draws\n", enhance ? "SFX" : "native", elapsed / 5);
        }
        return 0;
    }
    render(false);
    auto native = Read(d);
    CHECK(render(true));
    auto neutral = Read(d);
    printf("Neutral parity pixels: %u\n", Difference(native, neutral));
    CHECK(Difference(native, neutral) == 0);
    settings.sfxIntensity = 1.7f;
    settings.sfxGlow = .8f;
    settings.sfxSaturation = 1.2f;
    settings.sfxSoftness = .5f;
    float savedVS[13][4]{}, savedPS[11][4]{};
    for (int i = 0; i < 13; ++i)
        for (int j = 0; j < 4; ++j)
            savedVS[i][j] = float(i * 4 + j) * .125f;
    for (int i = 0; i < 11; ++i)
        for (int j = 0; j < 4; ++j)
            savedPS[i][j] = float(i * 4 + j) * .25f;
    d->SetVertexShaderConstantF(0, savedVS[0], 13);
    d->SetPixelShaderConstantF(0, savedPS[0], 11);
    CHECK(render(true));
    float restoredVS[13][4]{}, restoredPS[11][4]{};
    CHECK(SUCCEEDED(d->GetVertexShaderConstantF(0, restoredVS[0], 13)));
    CHECK(SUCCEEDED(d->GetPixelShaderConstantF(0, restoredPS[0], 11)));
    CHECK(!memcmp(savedVS, restoredVS, sizeof(savedVS)) && !memcmp(savedPS, restoredPS, sizeof(savedPS)));
    auto styled = Read(d);
    CHECK(Difference(native, styled) > 100);
    Save(native, L"build/sfx-native.bmp");
    Save(styled, L"build/sfx-styled.bmp");
    DWORD value = 0;
    d->GetRenderState(D3DRS_DESTBLEND, &value);
    CHECK(value == D3DBLEND_ONE);
    d->GetFVF(&value);
    CHECK(value == 0x142);
    Com<IDirect3DVertexShader9> vs;
    Com<IDirect3DPixelShader9> ps;
    d->GetVertexShader(vs.out());
    d->GetPixelShader(ps.out());
    CHECK(!vs.p && !ps.p);
    layers = 8;
    render(false);
    auto stackedNative = Read(d);
    CHECK(render(true));
    auto stackedStyled = Read(d);
    unsigned nativeWhite = 0, styledWhite = 0;
    for (size_t i = 0; i < stackedNative.size(); ++i) {
        auto white = [](DWORD p) {
            return (p & 255) >= 250 && ((p >> 8) & 255) >= 250 && ((p >> 16) & 255) >= 250;
        };
        nativeWhite += white(stackedNative[i]);
        styledWhite += white(stackedStyled[i]);
    }
    printf("Overlapping particle clipped pixels: native=%u styled=%u\n", nativeWhite, styledWhite);
    CHECK(nativeWhite > 50 && nativeBlend);
    Save(stackedNative, L"build/sfx-overlap-native.bmp");
    Save(stackedStyled, L"build/sfx-overlap-styled.bmp");
    d->GetRenderState(D3DRS_SRCBLEND, &value);
    CHECK(value == D3DBLEND_SRCALPHA);
    layers = 1;
    fade = 0x00ff8040;
    render(false);
    auto faded = Read(d);
    CHECK(render(true));
    CHECK(Difference(faded, Read(d)) == 0);
    fade = 0x80ff8040;
    tag = 4;
    texture->SetPrivateData(SfxTag, &tag, 4, 0);
    CHECK(!render(true));
    tag = 1;
    texture->SetPrivateData(SfxTag, &tag, 4, 0);
    setup();
    sfx.beginFrame(true);
    d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    sfx.observe();
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    CHECK(!sfx.begin(settings, false));
    setup();
    auto portrait = view;
    portrait._11 = .9f;
    d->SetTransform(D3DTS_VIEW, &portrait);
    CHECK(!sfx.begin(settings, false));
    occlude = true;
    render(false);
    auto blocked = Read(d);
    CHECK(render(true));
    auto occluded = Read(d);
    for (UINT y = 0; y < H; ++y)
        for (UINT x = 0; x < W / 2; ++x)
            CHECK(blocked[y * W + x] == occluded[y * W + x]);
    occlude = false;
    // Always exercise the refinement path, even without proprietary client artwork.
    auto verifyRefinement=[&](bool luminous=true) -> int {
        const auto savedSettings=settings;
        const auto savedFade=fade; const bool savedTime=fixedCurtainTime;
        fixedCurtainTime=true;settings=Settings{};settings.sfx=true;
        settings.sfxIntensity=settings.sfxSaturation=1;settings.sfxGlow=settings.sfxSoftness=0;
        settings.sfxAura=0;settings.sceneQuality=true;fade=0xd0ffffff;
        render(false);const auto untreated=Read(d);
        CHECK(render(true) && Difference(untreated,Read(d))==0);
        settings=Settings{};settings.sfx=true;
        settings.sfxSmoothAura=false;settings.sceneQuality=false;fade=0xd0ffffff;
        CHECK(render(true));const auto economicalAura=Read(d);
        settings.sfxSmoothAura=true;
        CHECK(render(true)); const auto wisps=Read(d);
        CHECK((!luminous || Difference(economicalAura,wisps)>100) && sfx.bytes()==0);
        settings.sceneQuality=true;CHECK(render(true));CHECK(Difference(wisps,Read(d))==0);
        precedingEffects=240;CHECK(render(true));CHECK(Difference(wisps,Read(d))==0);
        precedingEffects=0;
        sfx.invalidate();CHECK(render(true));CHECK(Difference(wisps,Read(d))==0);
        float priorVS[13][4]{},priorPS[11][4]{},afterVS[13][4]{},afterPS[11][4]{};
        d->GetVertexShaderConstantF(0,priorVS[0],13);d->GetPixelShaderConstantF(0,priorPS[0],11);
        CHECK(render(true));
        d->GetVertexShaderConstantF(0,afterVS[0],13);d->GetPixelShaderConstantF(0,afterPS[0],11);
        CHECK(!memcmp(priorVS,afterVS,sizeof(priorVS)) && !memcmp(priorPS,afterPS,sizeof(priorPS)));
        // The slowly flowing material must evolve without a discontinuity at phase wrap.
        auto phaseRender=[&](float phase) {
            CHECK(render(true));
            d->BeginScene(); background(); setup(); CHECK(sfx.begin(settings,false));
            float screen[4]{};d->GetPixelShaderConstantF(7,screen,1);screen[3]=phase;
            d->SetPixelShaderConstantF(7,screen,1);
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(V));sfx.end(true);d->EndScene();
            return 0;
        };
        CHECK(phaseRender(0)==0); const auto phaseStart=Read(d);
        CHECK(phaseRender(6.28318530718f)==0);CHECK(Difference(phaseStart,Read(d),1)==0);
        CHECK(phaseRender(1)==0);CHECK(!luminous || Difference(phaseStart,Read(d))>100);
        unsigned previousEnergy=0;
        for(DWORD alpha : {0u,16u,64u,128u,208u,255u}) {
            fade=(alpha<<24)|0x00ffffff;CHECK(render(true));const auto step=Read(d);
            unsigned energy=0;
            render(false); // Zero fade must match the invisible native draw.
            const auto stepNative=Read(d);
            if(alpha==0)CHECK(Difference(step,stepNative)==0);
            for(DWORD pixel:step)energy+=((pixel>>16)&255)+((pixel>>8)&255)+(pixel&255);
            CHECK(energy>=previousEnergy);previousEnergy=energy;
        }
        occlude=true;render(false);const auto nativeDepth=Read(d);
        CHECK(render(true));const auto wispDepth=Read(d);
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W/2;++x)
            CHECK(nativeDepth[y*W+x]==wispDepth[y*W+x]);
        occlude=false;
        settings.sfx=false;CHECK(!render(true));
        puts("Refinement wisps: flow, periodic continuity, monotone fade, crowd/depth isolation PASS");
        settings=savedSettings;fade=savedFade;fixedCurtainTime=savedTime;
        return 0;
    };
    tag=7;texture->SetPrivateData(SfxTag,&tag,4,0);
    CHECK(verifyRefinement()==0);
    tag=1;texture->SetPrivateData(SfxTag,&tag,4,0);
    // Real GPU coverage: replace two sparse streams with one connected cloud.
    {
        Com<IDirect3DTexture9> previous;previous.p=texture.p;previous->AddRef();
        CHECK(SUCCEEDED(d->CreateTexture(64,64,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,texture.out(),nullptr)));
        CHECK(SUCCEEDED(texture->LockRect(0,&lock,nullptr,0)));
        for(int y=0;y<64;++y)for(int x=0;x<64;++x)
            ((DWORD*)((BYTE*)lock.pBits+y*lock.Pitch))[x]=0xff309fff;
        texture->UnlockRect(0);tag=7;texture->SetPrivateData(SfxTag,&tag,4,0);
        auto saved=settings;settings=Settings{};settings.sfx=true;settings.sceneQuality=true;
        flatBackground=true;
        bool sand=false;
        float daylight=0;
        Com<IDirect3DSurface9> trailTarget;
        auto clouds=[&](bool continuous,float amount,float phase=17,bool buffered=false,bool separateModels=false,
                        unsigned modelsCount=1,unsigned pointsCount=6,float grassHeight=0,bool moving=false,bool reuse=false,bool batch=false)->int {
            sfx.beginFrame(true);background();setup();
            if(sand)d->Clear(0,nullptr,D3DCLEAR_TARGET,0xffbb955a,1,0);
            Com<IDirect3DVertexBuffer9> fan;
            if(buffered){
                CHECK(SUCCEEDED(d->CreateVertexBuffer(80,D3DUSAGE_WRITEONLY,0x102,D3DPOOL_SYSTEMMEM,fan.out(),nullptr)));
                struct NativeVertex{float x,y,z,u,v;};
                NativeVertex quad[]={{-.5f,.5f,0,0,0},{.5f,.5f,0,1,0},{.5f,-.5f,0,1,1},{-.5f,-.5f,0,0,1}};
                void *data=nullptr;CHECK(SUCCEEDED(fan->Lock(0,0,&data,0)));
                particle_buffer::Write upload(fan);upload.begin(fan,0,0,data,0);
                memcpy(data,quad,sizeof(quad));upload.finish(fan);CHECK(SUCCEEDED(fan->Unlock()));
                d->SetStreamSource(0,fan,0,20);d->SetFVF(0x102);
                d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
                d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_MODULATE);
                d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
                d->SetTextureStageState(0,D3DTSS_ALPHAARG2,D3DTA_TFACTOR);
            }
            d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);sfx.observe();d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
            d->BeginScene();
            for(unsigned model=0;model<modelsCount;++model)for(int owner=0;owner<(separateModels?2:1);++owner){
                native_refinement::Scope scope(&model);
                for(int point=int(pointsCount)-1;point>=0;--point)for(int side:{-1,1}){
                    const int i=point%6;
                    if(separateModels&&side!=(owner?1:-1))continue;
                    auto matrix=id;matrix._41=side*.09f;matrix._42=.8f-i*.28f;
                    if(moving)matrix._43=i*.35f;
                    if(buffered){matrix._11=.07f;matrix._22=.2f;}
                    d->SetTransform(D3DTS_WORLD,&matrix);
                    DWORD color=(DWORD(amount*(1-i*.13f)*200)<<24)|0x00ffffff;
                    V particle[]={{-.035f,.10f,0,color,0,0},{.035f,.10f,0,color,1,0},
                                  {-.035f,-.10f,0,color,0,1},{.035f,-.10f,0,color,1,1}};
                    ParticleDraw geometry{D3DPT_TRIANGLESTRIP,2,particle,sizeof(V)};
                    if(buffered){geometry={D3DPT_TRIANGLEFAN,2,nullptr,0,nullptr,D3DFMT_UNKNOWN,0,0,{D3DPT_TRIANGLEFAN,0,2}};d->SetRenderState(D3DRS_TEXTUREFACTOR,color);}
                    if (reuse && sfx.keepFan()) {
                        CharacterLight light{};
                        HRESULT hr=E_FAIL;
                        if(sfx.nextFan(settings,light,hr)){
                            CHECK(SUCCEEDED(hr) && sfx.skipNativeDraw());
                            continue;
                        }
                        sfx.end();
                    }
                    CHECK(sfx.begin(settings,false,true,continuous?geometry:ParticleDraw{},nullptr,reuse,
                                    trailTarget,nullptr,daylight));
                    if(continuous&&settings.sfxSmoothAura)CHECK(SfxFXFixture::captured(sfx,d));
                    if(grassHeight>0)sfx.grassClearance(grassHeight);
                    if(!sfx.skipNativeDraw()){
                        if(buffered)d->DrawPrimitive(D3DPT_TRIANGLEFAN,0,2);
                        else d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,particle,sizeof(V));
                    }
                    if(!sfx.keepFan()) {
                        sfx.end(!buffered);
                        CHECK(!sfx.skipNativeDraw());
                    }
                }
                CHECK(!continuous || !settings.sfxSmoothAura || scope.context.finish);
                if(scope.context.finish&&modelsCount==1){
                    d->SetRenderState(D3DRS_LIGHTING,TRUE);d->SetRenderState(D3DRS_ALPHATESTENABLE,TRUE);
                    d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);d->SetRenderState(D3DRS_CULLMODE,D3DCULL_CCW);
                }
                MistStateSnapshot beforeState{},afterState{};CHECK(beforeState.read(d));
                if(batch)sfx.enableTrailBatch();
                if(scope.context.finish){SfxFXFixture::cloudPhase(sfx,phase);scope.context.finish(scope.context.consumer);scope.context.finish=nullptr;}
                CHECK(sfx.keepFan()==batch);
                if(batch && (model+1<modelsCount || (separateModels && !owner)))continue;
                if (reuse) sfx.end();
                CHECK(!sfx.keepFan());
                CHECK(afterState.read(d));CHECK(!memcmp(&beforeState,&afterState,sizeof(beforeState)));
                d->SetRenderState(D3DRS_LIGHTING,FALSE);d->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);
                d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);d->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
                DWORD src=0,dst=0,z=0;d->GetRenderState(D3DRS_SRCBLEND,&src);d->GetRenderState(D3DRS_DESTBLEND,&dst);
                d->GetRenderState(D3DRS_ZWRITEENABLE,&z);
                CHECK(src==D3DBLEND_SRCALPHA&&dst==D3DBLEND_ONE&&!z);
            }
            d->EndScene();return 0;
        };
        CHECK(clouds(false,1)==0);const auto strips=Read(d);
        CHECK(clouds(true,1)==0);const auto mist=Read(d);
        sand=true;
        CHECK(clouds(true,1)==0);const auto washed=Read(d);
        daylight=1;
        CHECK(clouds(true,1)==0);const auto sunlit=Read(d);
        auto blueContrast=[](DWORD c){return int(c&255)-int((c>>16)&255);};
        unsigned readable=0;
        for(size_t i=0;i<sunlit.size();++i)
            readable+=blueContrast(sunlit[i])>blueContrast(washed[i])+10;
        CHECK(readable>50);
        const auto daylightSettings=settings;
        settings.shadowFX=settings.shadowWorld=true;
        settings.shadowStrength=1;
        CHECK(SUCCEEDED(d->GetRenderTarget(0,trailTarget.out())));
        CHECK(clouds(true,1)==0 && !Difference(sunlit,Read(d),0));
        auto masks=sfx.coverage();
        CHECK(!masks.skills && masks.mist);
        auto alpha=Read(d,masks.mist);
        CHECK(alpha.size()==W*H);
        unsigned covered=0;
        for(DWORD pixel:alpha){
            CHECK(!(pixel&0xffffff));
            covered+=(pixel>>24)>8;
        }
        CHECK(covered>50 && covered<W*H/2);
        // A later skill may share the same pixels. Both MRT and replay
        // must preserve the existing trail channel across that draw.
        DWORD skill=1;
        CHECK(SUCCEEDED(texture->SetPrivateData(SfxTag,&skill,sizeof(skill),0)));
        setup();
        auto drawSkill=[&]{return d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(V));};
        DrawCall callSkill(drawSkill);
        CHECK(SUCCEEDED(d->BeginScene()));
        sfx.begin(settings,false,true,{},nullptr,false,trailTarget,&callSkill,1);
        CHECK(SUCCEEDED(drawSkill()));
        sfx.end(true);
        CHECK(SUCCEEDED(d->EndScene()));
        const auto mixed=sfx.coverage();
        CHECK(mixed.skills && mixed.skills==mixed.mist);
        const auto combined=Read(d,mixed.skills);
        CHECK(combined.size()==alpha.size());
        unsigned overlap=0;
        for(size_t i=0;i<alpha.size();++i){
            // Separate MSAA resolves can round a partially covered edge
            // to neighboring UNORM8 values.
            const int delta=int(combined[i]>>24)-int(alpha[i]>>24);
            CHECK(std::abs(delta)<=(pp.MultiSampleType==D3DMULTISAMPLE_NONE?0:1));
            overlap+=alpha[i] && (combined[i]&0xffffff);
        }
        CHECK(overlap>50);
        CHECK(SUCCEEDED(texture->SetPrivateData(SfxTag,&tag,sizeof(tag),0)));
        CHECK(clouds(true,0)==0);
        for(DWORD pixel:Read(d))CHECK((pixel&0xffffff)==0xbb955a);
        if(auto *mask=sfx.coverage().mist)for(DWORD pixel:Read(d,mask))CHECK(!pixel);
        daylight=0;
        CHECK(clouds(true,1)==0 && !sfx.coverage().mist);
        settings=daylightSettings;
        trailTarget.out();
        sfx.beginFrame(false);
        CHECK(!sfx.bytes());
        sand=false;
        CHECK(clouds(true,1,17,true)==0);CHECK(Difference(mist,Read(d),1)==0);
        settings.sceneQuality=false;CHECK(clouds(true,1,17,true)==0);CHECK(Difference(mist,Read(d),1)==0);
        settings.sfxSmoothAura=false;CHECK(clouds(true,1,17,true)==0);CHECK(Difference(mist,Read(d))>100);
        settings.sfxSmoothAura=true;settings.sceneQuality=true;
        CHECK(clouds(true,1,17,true,false,180)==0); // 2,160 native source quads; no city fallback.
        CHECK(clouds(true,1,17,true,false,1,160)==0); // More than one bounded batch in a model.
        Save(Read(d),L"build/refinement-buffered-mist.bmp");
        CHECK(Difference(strips,mist)>100&&sfx.bytes()==0);
        Save(strips,L"build/refinement-paired-before.bmp");Save(mist,L"build/refinement-connected-after.bmp");
        unsigned filled=0;
        for(UINT y=65;y<150;++y)filled+=((mist[y*W+W/2]&255)>(strips[y*W+W/2]&255)+2);
        CHECK(filled>60); // No empty stripe between the two native emitters.
#ifdef FENB_ENGINE_OPTIMIZATIONS
        // Model boundaries are not guaranteed to include a native state call.
        for (auto split : {false,true}) {
            CHECK(clouds(true,1,17,true,split,2,6)==0);
            auto plain=Read(d);
            auto before=performance::trailStats;
            CHECK(clouds(true,1,17,true,split,2,6,0,false,true)==0);
            CHECK(plain==Read(d));
            CHECK(performance::trailStats.captured-before.captured==24);
            CHECK(performance::trailStats.reused-before.reused==(split?20:22));
            // Adjacent models share the same validated vertex stream. No
            // original state can be observed before the batch is drained.
            before=performance::trailStats;
            CHECK(clouds(true,1,17,true,split,2,6,0,false,true,true)==0);
            CHECK(plain==Read(d));
            CHECK(performance::trailStats.captured-before.captured==24);
            CHECK(performance::trailStats.reused-before.reused==23);
        }
        auto before=performance::trailStats;
        CHECK(clouds(true,1,17,true,false,1,160,0,false,true)==0);
        CHECK(performance::trailStats.captured-before.captured==320);
        CHECK(performance::trailStats.reused-before.reused==318);
#endif
        CHECK(clouds(true,1,17,true,true)==0);const auto separateMist=Read(d);
        unsigned separateFilled=0;
        for(UINT y=65;y<150;++y)separateFilled+=((separateMist[y*W+W/2]&255)>(strips[y*W+W/2]&255)+2);
        CHECK(separateFilled>60); // The client's two foot models remain independent but overlap softly.
        Save(separateMist,L"build/refinement-two-model-mist.bmp");
        // Follow a fixed position behind the emitter through a native particle
        // birth. Zoom only the vertical axis so fast, sparse trails remain visible.
        auto emissionCycle=[&](float spacing,float fraction)->int{
            sfx.beginFrame(true);background();setup();
            auto zoom=projection;zoom._22=.3f/spacing;d->SetTransform(D3DTS_PROJECTION,&zoom);
            d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);sfx.observe();d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
            float origin[]={0,2.6f*spacing,0};int owner=0;d->BeginScene();
            {
                native_refinement::Scope scope(&owner,origin);
                for(int i=5;i>=0;--i){
                    auto world=id;world._42=origin[1]-(i+fraction)*spacing;d->SetTransform(D3DTS_WORLD,&world);
                    DWORD tint=(DWORD(.56f*(1-(i+fraction)/6)*255)<<24)|0xffffff;
                    V quad[]={{-.04f,.1f,0,tint,0,0},{.04f,.1f,0,tint,1,0},
                              {-.04f,-.1f,0,tint,0,1},{.04f,-.1f,0,tint,1,1}};
                    ParticleDraw geometry{D3DPT_TRIANGLESTRIP,2,quad,sizeof(V)};
                    CHECK(sfx.begin(settings,false,true,geometry)&&sfx.skipNativeDraw());sfx.end(true);
                }
            }
            d->EndScene();return 0;
        };
        for(float spacing:{.3f,4.f,8.f,16.f,32.f}){
            unsigned low=UINT_MAX,high=0;
            for(int phase=0;phase<=20;++phase){
                CHECK(emissionCycle(spacing,phase/20.f)==0);const auto pixels=Read(d);
                unsigned energy=0;
                for(UINT y=104;y<114;++y)for(UINT x=W/2-4;x<W/2+4;++x)energy+=(pixels[y*W+x]&255)-0x50;
                low=std::min(low,energy);high=std::max(high,energy);
            }
            printf("GPU emission spacing %.1f: fixed-region energy %u..%u\n",spacing,low,high);
            CHECK(low>100&&high-low<low*3/100); // No empty gap or periodic birth flash.
        }
        {
            sfx.beginFrame(true);background();setup();
            d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);sfx.observe();d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
            d->SetTransform(D3DTS_WORLD,&id);d->BeginScene();
            int model=0;
            {
                native_refinement::Scope scope(&model);
                Com<IDirect3DVertexBuffer9> boundStream;Com<IDirect3DIndexBuffer9> boundIndices;
                CHECK(SUCCEEDED(d->CreateVertexBuffer(96,0,0x142,D3DPOOL_SYSTEMMEM,boundStream.out(),nullptr)));
                CHECK(SUCCEEDED(d->CreateIndexBuffer(12,0,D3DFMT_INDEX16,D3DPOOL_SYSTEMMEM,boundIndices.out(),nullptr)));
                d->SetStreamSource(0,boundStream,0,sizeof(V));d->SetIndices(boundIndices);
                V particle[]={{-.04f,.1f,0,0x80ffffff,0,0},{.04f,.1f,0,0x80ffffff,1,0},
                              {-.04f,-.1f,0,0x80ffffff,0,1},{.04f,-.1f,0,0x80ffffff,1,1}};
                WORD indices[]={0,1,2,2,1,3};
                ParticleDraw geometry{D3DPT_TRIANGLELIST,2,particle,sizeof(V),indices,D3DFMT_INDEX16,0,4};
                MistStateSnapshot before{},after{};CHECK(before.read(d));
                CHECK(sfx.begin(settings,false,true,geometry)&&sfx.skipNativeDraw());
                CHECK(after.read(d));CHECK(!memcmp(&before,&after,sizeof(before))); // Capture binds no per-particle shader.
                sfx.end(true,true);CHECK(!sfx.skipNativeDraw());
                Com<IDirect3DVertexBuffer9> stream;Com<IDirect3DIndexBuffer9> index;UINT offset=1,stride=1;
                CHECK(SUCCEEDED(d->GetStreamSource(0,stream.out(),&offset,&stride))&&!stream.p);
                CHECK(SUCCEEDED(d->GetIndices(index.out()))&&!index.p);
            }
            d->EndScene();
        }
        settings.sfxAuraCustomColor=true;
        auto checkColor=[&](float red,float green,float blue,bool continuous)->int {
            settings.sfxAuraR=red;settings.sfxAuraG=green;settings.sfxAuraB=blue;
            CHECK(clouds(continuous,1)==0);const auto pixels=Read(d);
            unsigned lit=0;
            for(DWORD p:pixels){
                const int r=int((p>>16)&255)-0x30,g=int((p>>8)&255)-0x40,b=int(p&255)-0x50;
                if(red==0)CHECK(r==0);if(green==0)CHECK(g==0);if(blue==0)CHECK(b==0);
                lit+=(r+g+b)>5;
            }
            CHECK((red+green+blue==0)?lit==0:lit>50);
            return 0;
        };
        for(bool detailed:{false,true}){
            settings.sceneQuality=detailed;
            CHECK(checkColor(1,0,0,false)==0); // Both native-material fallback quality tiers.
        }
        CHECK(checkColor(1,0,0,true)==0);Save(Read(d),L"build/refinement-color-red.bmp");
        CHECK(checkColor(0,1,0,true)==0);Save(Read(d),L"build/refinement-color-green.bmp");
        CHECK(checkColor(0,0,1,true)==0);
        CHECK(checkColor(0,0,0,true)==0);
        // Independent weapon color must not inherit the armor color; pet beads stay native.
        tag=8;texture->SetPrivateData(SfxTag,&tag,4,0);
        settings.sfxWeaponCustomColor=false;
        CHECK(clouds(false,1)==0);const auto nativeWeapon=Read(d);
        settings.sfxAuraR=1;settings.sfxAuraG=0;settings.sfxAuraB=0;
        CHECK(clouds(false,1)==0);CHECK(Difference(nativeWeapon,Read(d))==0);
        settings.sfxWeaponCustomColor=true;settings.sfxWeaponR=0;settings.sfxWeaponG=1;settings.sfxWeaponB=0;
        CHECK(clouds(false,1)==0);CHECK(Difference(nativeWeapon,Read(d))>50);
        for(DWORD pixel:Read(d))CHECK(((pixel>>16)&255)==0x30&&(pixel&255)==0x50);
        tag=6;texture->SetPrivateData(SfxTag,&tag,4,0);
        CHECK(clouds(false,1)==0);const auto otherAuras=Read(d);
        settings.sfxAuraCustomColor=false;CHECK(clouds(false,1)==0);CHECK(Difference(otherAuras,Read(d))==0);
        tag=7;texture->SetPrivateData(SfxTag,&tag,4,0);
        CHECK(clouds(true,1)==0);CHECK(Difference(mist,Read(d),1)==0);
        CHECK(clouds(true,1,0)==0);const auto initialPhase=Read(d);
        CHECK(clouds(true,1,6.28318530718f)==0);CHECK(Difference(initialPhase,Read(d),1)==0);
        CHECK(clouds(true,1,1)==0);CHECK(Difference(initialPhase,Read(d))==0); // No periodic brightness modulation.
        unsigned previousEnergy=0;
        for(float amount:{0.f,.1f,.3f,.6f,1.f}){
            CHECK(clouds(true,amount)==0);const auto pixels=Read(d);unsigned energy=0;
            for(DWORD p:pixels)energy+=p&255;
            CHECK(energy>=previousEnergy);previousEnergy=energy;
            if(amount==0)for(DWORD p:pixels)CHECK((p&0xffffff)==0x304050);
        }
        occlude=true;CHECK(clouds(false,1)==0);const auto blocked=Read(d);
        CHECK(clouds(true,1)==0);const auto blockedMist=Read(d);
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W/2;++x)CHECK(blocked[y*W+x]==blockedMist[y*W+x]);
        CHECK(clouds(true,1,17,false,false,1,6,.55f)==0);
        CHECK(Difference(blockedMist,Read(d))==0); // Grass clearance must not lift an attached aura.
        CHECK(clouds(true,1,17,false,false,1,6,0,true)==0);const auto movingMist=Read(d);
        CHECK(clouds(true,1,17,false,false,1,6,.55f,true)==0);const auto raisedMist=Read(d);
        CHECK(Difference(movingMist,raisedMist)>100);
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W/2;++x)CHECK(blocked[y*W+x]==raisedMist[y*W+x]);
        occlude=false;sfx.invalidate();CHECK(clouds(true,1)==0);CHECK(Difference(mist,Read(d),1)==0);
        flatBackground=false;settings=saved;Drop(texture.p);texture.p=previous.p;previous.p=nullptr;
        puts("PASS: continuous refinement mist fills paired gaps, fades to zero, preserves depth/state and recreates resources");
    }
    // Use a real rune material as well as the synthetic ring: detailed quality must
    // change sampling without fading the native additive effect into translucent smoke.
    for (const wchar_t *material : {L"sfx_SklAssCheAccura01.dds", L"obj_skylighting02.dds",
                                   L"sfx_EffectEnchant.dds", L"sfx_EffectEnchant_black.dds",
                                   L"sfx_EffectEnchant_gold.dds", L"sfx_EffectEnchant_green.dds",
                                   L"sfx_EffectEnchant_purple.dds", L"sfx_EffectEnchant_red.dds",
                                   L"sfx_EffectEnchant_white.dds", L"sfx_buffpet01-01.dds",
                                   L"fly_weaponfx_white_color_1.dds",L"sfx_ItemFire.dds",
                                   L"fly_weaponfx_wind_color_1.dds",L"sfx_ItemWater.dds"})
      if (FILE *file = _wfopen((std::wstring(L"X:/Games/Homesickness/SFX/Texture/") + material).c_str(), L"rb")) {
        const bool curtain = std::wcsstr(material, L"skylighting") != nullptr;
        const bool refinement = std::wcsstr(material, L"Enchant") != nullptr;
        const bool weapon = std::wcsstr(material,L"weaponfx")||std::wcsstr(material,L"sfx_Item");
        const bool elemental = weapon && !std::wcsstr(material,L"white");
        const bool luminous = !refinement || !std::wcsstr(material,L"_black");
        const bool aura = refinement || weapon || std::wcsstr(material, L"buffpet");
        depthEnabled = !curtain; fixedCurtainTime = curtain || refinement;
        DWORD header[32]{};
        CHECK(fread(header, 1, 128, file) == 128);
        const UINT w = header[4], h = header[3];
        const auto format = D3DFORMAT(header[21]);
        CHECK(format == D3DFMT_DXT1 || format == D3DFMT_DXT3 || format == D3DFMT_DXT5);
        const UINT rowBytes = (w + 3) / 4 * (format == D3DFMT_DXT1 ? 8 : 16), rows = (h + 3) / 4;
        std::vector<BYTE> data(rowBytes * rows);
        CHECK(fread(data.data(), 1, data.size(), file) == data.size());
        fclose(file);
        Com<IDirect3DTexture9> previous;
        previous.p = texture.p; previous->AddRef();
        CHECK(SUCCEEDED(d->CreateTexture(w, h, 1, 0, format, D3DPOOL_MANAGED, texture.out(), nullptr)));
        CHECK(SUCCEEDED(texture->LockRect(0, &lock, nullptr, 0)));
        for (UINT y = 0; y < rows; ++y)
            memcpy((BYTE *)lock.pBits + y * lock.Pitch, data.data() + y * rowBytes, rowBytes);
        texture->UnlockRect(0);
        auto savedSettings = settings;
        settings = Settings{};
        settings.sfx = true;
        world._11 = world._22 = 2;
        fade = 0xd0ffffff;
        render(false); auto runeNative = Read(d);
        settings.sfxIntensity = settings.sfxSaturation = 1;
        settings.sfxGlow = settings.sfxSoftness = 0;
        settings.sfxAura = 0;
        CHECK(render(true) && Difference(runeNative, Read(d)) == 0);
        settings = Settings{};
        settings.sfx = true;
        settings.sceneQuality = false;
        CHECK(render(true)); auto economical = Read(d);
        settings.sceneQuality = true;
        CHECK(render(true)); auto detailed = Read(d);
        CHECK((!luminous || (refinement?Difference(economical,detailed)==0:Difference(economical,detailed)>100)) && nativeBlend);
        if(!luminous)CHECK(Difference(runeNative,detailed)==0);
        Save(runeNative, aura ? L"build/sfx-aura-native.bmp" : curtain ? L"build/sfx-aurora-native.bmp" : L"build/sfx-rune-native.bmp");
        Save(economical, aura ? L"build/sfx-aura-economical.bmp" : curtain ? L"build/sfx-aurora-economical.bmp" : L"build/sfx-rune-economical.bmp");
        Save(detailed, aura ? L"build/sfx-aura-detailed.bmp" : curtain ? L"build/sfx-aurora-detailed.bmp" : L"build/sfx-rune-detailed.bmp");
        if (aura) {
            DWORD actualKind=0, size=4;
            CHECK(SUCCEEDED(texture->GetPrivateData(SfxTag,&actualKind,&size)) && actualKind==(refinement?7u:elemental?10u:weapon?8u:6u));
            if(weapon){
                settings.sfxAuraCustomColor=true;settings.sfxAuraR=1;settings.sfxAuraG=settings.sfxAuraB=0;
                CHECK(render(true));CHECK(Difference(detailed,Read(d))==0);
                settings.localLighting=settings.characterLights=true;
                settings.sfxWeaponCustomColor=true;settings.sfxWeaponR=1;settings.sfxWeaponG=settings.sfxWeaponB=0;
                CHECK(render(true));
                const auto recolored=Read(d);
                world._11=world._22=1; // Sample a particle within the native two-unit size limit.
                CHECK(render(true) && sampled.power>0 && sampled.elemental==elemental);
                world._11=world._22=2;
                if(elemental) {
                    CHECK(Difference(detailed,recolored)==0);
                    if(std::wcsstr(material,L"wind")) CHECK(sampled.color[1]==1 && sampled.color[0]<.5f);
                    if(std::wcsstr(material,L"Water")) CHECK(sampled.color[2]==1 && sampled.color[0]<.5f);
                } else CHECK(Difference(detailed,recolored)>100 && sampled.color[0]==1 && sampled.color[2]==0);
                settings.sfxAuraCustomColor=settings.sfxWeaponCustomColor=false;
            }
            settings.sceneQuality=false; settings.sfxAura=0;
            CHECK(render(true)); const auto auraOff=Read(d);
            settings.sfxAura=1; CHECK(render(true)); const auto auraOn=Read(d);
            CHECK((!luminous || Difference(auraOff,auraOn)>100) && sfx.bytes()==0);
            unsigned brighter=0;
            for(size_t i=0;i<auraOn.size();++i)
                brighter+=((auraOn[i]>>16)&255)+((auraOn[i]>>8)&255)+(auraOn[i]&255) >
                          ((auraOff[i]>>16)&255)+((auraOff[i]>>8)&255)+(auraOff[i]&255)+6;
            CHECK(!luminous || brighter>100); // Black additive artwork must not acquire invented light.
            precedingEffects=240;CHECK(render(true));
            CHECK(Difference(auraOn,Read(d))==0); // Crowds must not fade equipment glow.
            precedingEffects=0;
            fade=0; render(false); const auto fadedAura=Read(d);
            CHECK(render(true) && Difference(fadedAura,Read(d))==0);
            Save(auraOff,L"build/sfx-aura-boost-off.bmp"); Save(auraOn,L"build/sfx-aura-boost-on.bmp");
            if(refinement) {
                Save(detailed,(std::wstring(L"build/refinement-")+material+L".bmp").c_str());
                Save(runeNative,L"build/sfx-refinement-native.bmp");
                Save(detailed,L"build/sfx-refinement-wisps.bmp");
                CHECK(verifyRefinement(luminous)==0);
            }
        }
        Drop(texture.p); texture.p = previous.p; previous.p = nullptr;
        settings = savedSettings; world = id; fade = 0x80ff8040;
        depthEnabled = true; fixedCurtainTime = false;
        puts(curtain ? "Actual world-light curtain: depth-off guard, neutral parity and material flow PASS" :
                       "Actual rune DDS: native additive blending and detailed sampling PASS");
    }
    water = true;
    settings.sfx = false; // Water footsteps must remain active independently of skill styling.
    tag = 3;
    texture->SetPrivateData(SfxTag, &tag, 4, 0);
    world = id;
    world._22 = 0;
    world._23 = 1;
    world._32 = -1;
    world._33 = 0;
    view = id;
    view._22 = 0;
    view._23 = -1;
    view._32 = 1;
    view._33 = 0;
    view._43 = 3;
    render(false);
    auto whiteRings = Read(d);
    CHECK(render(true));
    auto refracted = Read(d);
    CHECK(Difference(whiteRings, refracted) > 500);
    CHECK(sfx.bytes() == W * H * 4);
    Save(whiteRings, L"build/wake-native.bmp");
    Save(refracted, L"build/wake-refracted.bmp");
    flatBackground = true;
    background();
    auto flat = Read(d);
    CHECK(render(true));
    CHECK(Difference(flat, Read(d)) == 0);
    flatBackground = false;
    // Verify the actual native water-ring material, without requiring assets in clean checkouts.
    if (FILE *file = _wfopen(L"X:\\Games\\Homesickness\\SFX\\Texture\\water.dds", L"rb")) {
        DWORD header[32]{};
        CHECK(fread(header, 1, 128, file) == 128);
        CHECK(header[4] == 128 && header[3] == 128 && header[21] == D3DFMT_DXT1);
        std::array<BYTE, 8192> pixels{};
        CHECK(fread(pixels.data(), 1, pixels.size(), file) == pixels.size());
        fclose(file);
        CHECK(SUCCEEDED(
            d->CreateTexture(128, 128, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, texture.out(), nullptr)));
        CHECK(SUCCEEDED(texture->LockRect(0, &lock, nullptr, 0)));
        for (unsigned row = 0; row < 32; ++row)
            memcpy(static_cast<BYTE *>(lock.pBits) + row * lock.Pitch, pixels.data() + row * 256, 256);
        texture->UnlockRect(0);
        CHECK(render(true));
        DWORD actualKind = 0, size = 4;
        CHECK(SUCCEEDED(texture->GetPrivateData(SfxTag, &actualKind, &size)) && actualKind == 3);
        Save(Read(d), L"build/wake-native-material-refracted.bmp");
        puts("Native water DDS fingerprint and replacement PASS");
    }
    d->GetRenderState(D3DRS_DESTBLEND, &value);
    CHECK(value == D3DBLEND_ONE);
    // A late draw must never take its refraction source from the already drawn HUD.
    CHECK(!render(true, false));
    settings.sfxWake = 0;
    CHECK(!render(true));
    {
        // WaterFX 2.0 owns the wake even when manual wakes and skill styling are off.
        settings.waterV2 = true;
        water_wake::Motion motion;
        float player[]={-.2f,0,0};
        motion.frame(player,3,1000);
        player[0]=0;
        motion.frame(player,3,1033);
        auto run=motion.sample(world,.396f);
        CHECK(run.moving && !run.impact && run.forwardX>.99f);
        player[2]=.3f;
        player[1]=1;
        motion.frame(player,3,1100);
        auto older=motion.sample(world,1.18f);
        CHECK(older.forwardX==run.forwardX && older.age>run.age);
        auto landing=world;
        landing._43=.75f;
        player[2]=.75f;
        player[1]=0;
        motion.frame(player,3,1300);
        CHECK(motion.sample(landing,.396f).impact);
        CHECK(motion.sample(landing,.788f).impact);
        landing._43=1.25f;
        CHECK(!motion.sample(landing,.396f).impact);
        motion.frame(player,2,1333);
        CHECK(!motion.sample(world,.396f).moving);
        motion.frame(nullptr,4,1370);
        CHECK(!motion.sample(world,1.18f).moving);
        auto inferred=motion.sample(landing,.396f);
        CHECK(inferred.moving && inferred.forwardZ>.99f && !inferred.impact);

        // Exercise a buffered fan like the client. The internal spray UP draw
        // must leave the game's stream, shaders and constants undisturbed.
        Com<IDirect3DVertexBuffer9> fan;
        CHECK(SUCCEEDED(d->CreateVertexBuffer(sizeof(wake),D3DUSAGE_WRITEONLY,0x102,
                                               D3DPOOL_SYSTEMMEM,fan.out(),nullptr)));
        void *ptr=nullptr;
        CHECK(SUCCEEDED(fan->Lock(0,0,&ptr,0)));
        WakeV ordered[]={wake[0],wake[1],wake[3],wake[2]};
        memcpy(ptr,ordered,sizeof(ordered));
        CHECK(SUCCEEDED(fan->Unlock()));
        float start[]={-.25f,0,0}, end[]={0,0,0};
        sfx.beginFrame(true,false,start,3,2000);
        sfx.beginFrame(true,false,end,3,2033);
        background();
        setup();
        d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
        sfx.observe();
        d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
        CHECK(SUCCEEDED(d->SetStreamSource(0,fan,0,sizeof(WakeV))));
        CHECK(SUCCEEDED(d->BeginScene()));
        MistStateSnapshot before{},after{};
        CHECK(before.read(d));
        CHECK(sfx.begin(settings,true));
        CHECK(SUCCEEDED(d->DrawPrimitive(D3DPT_TRIANGLEFAN,0,2)));
        sfx.end();
        CHECK(after.read(d) && !memcmp(&before,&after,sizeof(before)));
        CHECK(SUCCEEDED(d->EndScene()));
        auto soft=Read(d);
        CHECK(soft.size()==W*H && Difference(whiteRings,soft)>500);
        background();
        CHECK(Difference(Read(d),soft)>20);
        Save(soft,L"build/wake-v2.bmp");
        // Same native buffered fan with a texture-factor fade, separate
        // destination alpha and a different particle near/far range.
        setup();
        d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE,TRUE);
        d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
        d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TFACTOR);
        auto particleProjection=projection;
        particleProjection._43*=.9f;
        d->SetTransform(D3DTS_PROJECTION,&particleProjection);
        ParticleDraw nativeFan{D3DPT_TRIANGLEFAN,2};
        nativeFan.buffered={D3DPT_TRIANGLEFAN,0,2};
        CHECK(SUCCEEDED(d->BeginScene()));
        CHECK(before.read(d));
        CHECK(!sfx.begin(settings,false,true,nativeFan));
        CHECK(sfx.begin(settings,true,true,nativeFan));
        CHECK(SUCCEEDED(d->DrawPrimitive(D3DPT_TRIANGLEFAN,0,2)));
        sfx.end();
        CHECK(after.read(d) && !memcmp(&before,&after,sizeof(before)));
        CHECK(SUCCEEDED(d->EndScene()));
        setup();
        d->SetStreamSource(0,nullptr,0,0);
        CHECK(!render(true,false));
        const auto horizontal=world;
        world=id; // A vertical spell using the ring texture is not a water wake.
        CHECK(!render(true));
        world=horizontal;
        settings.waterV2=false;
    }
    settings.sfxWake = .7f;
    sfx.invalidate();
    CHECK(sfx.bytes() == 0);
    CHECK(render(true));
    sfx.invalidate();
    CHECK(sfx.bytes() == 0);
    sfx.beginFrame(false);
    CHECK(sfx.bytes() == 0);
    puts(
        "SFX: neutral parity, style, fade, HUD/camera/depth guards, refractive wake and resource reset PASS");
    return 0;
}
