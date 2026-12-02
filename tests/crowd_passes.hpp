// Additional passes reconstructed from the city trace and the vendor-panel layout.
struct CrowdPasses {
    bool shadows = true, signs = true, moves = true;
    UINT samples = 8, shadowDraws{}, renderedSigns{};
    double updateMs{}, selectionMs{}, shadowMs{}, shopMs{};
    Com<IDirect3DTexture9> map, font;
    Com<IDirect3DSurface9> target;
    Com<IDirect3DVertexBuffer9> textBuffer;
    struct Sprite {
        float x, y, z, w, u, v;
    };
    struct Glyph {
        float x, y, z, w;
        DWORD color;
        float u, v;
    };
    struct Shop {
        Actor actor;
        const char *text;
    };
    std::vector<Shop> shops;
    std::array<int, 128> widths{};

    explicit CrowdPasses(std::wstring_view control) {
        if (control == L"no-shadows")
            shadows = false;
        else if (control == L"no-signs")
            signs = false;
        else if (control == L"no-update")
            moves = false;
        else if (control == L"single-sample")
            samples = 0;
        else if (control != L"market")
            throw std::runtime_error("Unknown market control");
    }

    static bool project(const Actor &a, const D3DMATRIX &vp, float &x, float &y) {
        float c[4];
        for (int j = 0; j < 4; ++j)
            c[j] = a.x * vp.m[0][j] + (a.y + 2) * vp.m[1][j] + a.z * vp.m[2][j] + vp.m[3][j];
        if (c[3] <= 0 || c[2] <= 0 || c[2] >= c[3])
            return false;
        x = Width * (.5f + .5f * c[0] / c[3]);
        y = Height * (.5f - .5f * c[1] / c[3]);
        return x >= 0 && x < Width && y >= 0 && y < Height;
    }
    void initialize(IDirect3DDevice9 *d, const Scene &scene, const city::Geometry &city) {
        if (!city.casterCount() || !city.signCount)
            throw std::runtime_error("Generate the city with --crowd-passes");
        check(d->CreateTexture(2048, 2048, 1, D3DUSAGE_RENDERTARGET, D3DFMT_R5G6B5, D3DPOOL_DEFAULT,
                               map.out(), nullptr),
              "RGB565 shadow map");
        check(map->GetSurfaceLevel(0, target.out()), "shadow surface");
        // The capture retains sign draws but not the text or its owners. Assign anonymous captions.
        constexpr const char *labels[] = {"Selling clean armor", "S> Ancient weapons", "Scrolls and cards",
                                          "Buying penya items",  "Angel swords",       "Shop open"};
        auto vp = avatars::product(scene.view, scene.projection);
        std::vector<std::pair<float, float>> placed;
        for (const auto &a : scene.actors) {
            float x, y;
            if (!a.player || !project(a, vp, x, y) || x < 120 || x > Width - 120 || y < 105 ||
                y > Height - 30)
                continue;
            if (std::any_of(placed.begin(), placed.end(), [&](auto p) {
                    return std::abs(x - p.first) < 165 && std::abs(y - p.second) < 52;
                }))
                continue;
            placed.emplace_back(x, y);
            shops.push_back({a, labels[shops.size() % std::size(labels)]});
            if (shops.size() == city.signCount)
                break;
        }
        if (shops.size() != city.signCount)
            throw std::runtime_error("Insufficient visible shop owners");
        // Cache glyph pixels once, as in the client's managed font atlas. Build text vertices each draw.
        HDC dc = CreateCompatibleDC(nullptr);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = 512;
        info.bmiHeader.biHeight = -512;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void *pixels = nullptr;
        HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        HFONT face =
            CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                        CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial");
        if (!dc || !bitmap || !face)
            throw std::runtime_error("Cannot initialize the shop glyph atlas");
        auto previousBitmap = SelectObject(dc, bitmap), previousFont = SelectObject(dc, face);
        std::memset(pixels, 0, 512 * 512 * 4);
        SetBkColor(dc, RGB(0, 0, 0));
        SetTextColor(dc, RGB(255, 255, 255));
        for (int i = 32; i < 127; ++i) {
            const wchar_t ch = wchar_t(i);
            SIZE size{};
            if (!GetTextExtentPoint32W(dc, &ch, 1, &size) ||
                !TextOutW(dc, (i % 16) * 24, (i / 16) * 24, &ch, 1))
                throw std::runtime_error("Cannot rasterize a shop glyph");
            widths[i] = size.cx;
        }
        GdiFlush();
        check(d->CreateTexture(512, 512, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, font.out(),
                               nullptr),
              "shop font atlas");
        D3DLOCKED_RECT lock{};
        check(font->LockRect(0, &lock, nullptr, D3DLOCK_DISCARD), "shop atlas lock");
        for (int y = 0; y < 512; ++y) {
            auto row = reinterpret_cast<DWORD *>(static_cast<BYTE *>(lock.pBits) + y * lock.Pitch);
            for (int x = 0; x < 512; ++x)
                row[x] = 0xffffff | ((static_cast<DWORD *>(pixels)[512 * y + x] & 255) << 24);
        }
        check(font->UnlockRect(0), "shop atlas upload");
        SelectObject(dc, previousBitmap);
        SelectObject(dc, previousFont);
        DeleteObject(face);
        DeleteObject(bitmap);
        DeleteDC(dc);
        check(d->CreateVertexBuffer(600 * sizeof(Glyph), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0x144,
                                    D3DPOOL_DEFAULT, textBuffer.out(), nullptr),
              "shop text stream");
    }
    void drawShadow(IDirect3DDevice9 *d, const Scene &scene, const city::Geometry &city,
                    avatars::Crowd &crowd, UINT tick) {
        Com<IDirect3DSurface9> restore, depth;
        D3DVIEWPORT9 vp{};
        check(d->GetRenderTarget(0, restore.out()), "save backbuffer");
        check(d->GetDepthStencilSurface(depth.out()), "save depth");
        check(d->GetViewport(&vp), "save viewport");
        check(d->SetDepthStencilSurface(nullptr), "shadow without depth buffer");
        check(d->SetRenderTarget(0, target), "bind shadow target");
        check(d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xffffffff, 1, 0), "clear shadow map");
        check(d->SetTransform(D3DTS_VIEW, &city.lightView), "light view");
        check(d->SetTransform(D3DTS_PROJECTION, &city.lightProjection), "light projection");
        check(d->SetRenderState(D3DRS_ZENABLE, FALSE), "shadow depth");
        check(d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE), "shadow blending");
        check(d->SetRenderState(D3DRS_LIGHTING, FALSE), "shadow lighting");
        check(d->SetRenderState(D3DRS_FOGENABLE, FALSE), "shadow fog");
        check(d->SetRenderState(D3DRS_TEXTUREFACTOR, 0xff999999), "caster shade");
        check(d->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL), "cutout compare");
        check(d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1), "shadow color operation");
        check(d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR), "shadow color");
        check(d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1), "caster alpha operation");
        check(d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE), "caster alpha");
        city.shadowCasters(d);
        const auto light = avatars::product(city.lightView, city.lightProjection);
        crowd.render(scene, tick, &light);
        shadowDraws = city.casterCount() + crowd.calls;
        check(d->SetRenderTarget(0, restore), "restore backbuffer");
        check(d->SetDepthStencilSurface(depth), "restore depth after shadow");
        check(d->SetViewport(&vp), "restore viewport after shadow");
    }
    void drawShops(IDirect3DDevice9 *d, const Scene &scene, const city::Geometry &city) {
        auto vp = avatars::product(scene.view, scene.projection);
        check(d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE), "shop blend");
        check(d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA), "shop source");
        check(d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA), "shop destination");
        check(d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE), "shop alpha");
        check(d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE), "shop opacity");
        check(d->SetRenderState(D3DRS_TEXTUREFACTOR, 0xc8ffffff), "shop panel opacity");
        renderedSigns = 0;
        for (const auto &shop : shops) {
            float x, y;
            if (!project(shop.actor, vp, x, y))
                continue;
            int width = 0;
            for (const char *p = shop.text; *p; ++p)
                width += widths[int(*p)];
            width = (width + 31) / 16 * 16;
            x = std::floor(x - width * .5f) - .5f;
            y = std::floor(y) - 74.5f;
            check(d->SetFVF(0x104), "shop panel layout");
            check(d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1), "shop art color");
            check(d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE), "shop color texture");
            check(d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR), "shop panel alpha");
            for (int tile = 0; tile < 3; ++tile) {
                const float left = x + (tile == 0   ? -24
                                        : tile == 1 ? 8
                                                    : 8 + width),
                            right = left + (tile == 1 ? width : 32);
                const Sprite q[] = {{left, y, 0, 1, 0, 0},
                                    {right, y, 0, 1, 1, 0},
                                    {left, y + 32, 0, 1, 0, 1},
                                    {right, y + 32, 0, 1, 1, 1}};
                check(d->SetTexture(0, city.signTextures[tile]), "shop tile");
                check(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(Sprite)), "shop sign");
            }
            std::array<Glyph, 600> vertices;
            UINT n = 0;
            x += 8;
            y += 10;
            for (const char *p = shop.text; *p; ++p) {
                const int c = *p, w = widths[c];
                float u = float(c % 16 * 24) / 512, v = float(c / 16 * 24) / 512;
                const DWORD ink = renderedSigns % 2 ? 0xfaff0000 : 0xfa00ffff;
                const Glyph a{x, y, 0, 1, ink, u, v}, b{x + w, y, 0, 1, ink, u + w / 512.f, v},
                    c1{x, y + 18, 0, 1, ink, u, v + 18 / 512.f},
                    e{x + w, y + 18, 0, 1, ink, u + w / 512.f, v + 18 / 512.f};
                for (auto g : {a, b, c1, c1, b, e})
                    vertices[n++] = g;
                x += w;
            }
            upload(textBuffer.p, vertices.data(), n * sizeof(Glyph), D3DLOCK_DISCARD);
            check(d->SetFVF(0x144), "shop glyph layout");
            check(d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE), "glyph color");
            check(d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE), "glyph ink");
            check(d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE), "glyph alpha");
            check(d->SetTexture(0, font), "shop font");
            check(d->SetStreamSource(0, textBuffer, 0, sizeof(Glyph)), "shop glyph stream");
            check(d->DrawPrimitive(D3DPT_TRIANGLELIST, 0, n / 3), "shop glyphs");
            ++renderedSigns;
        }
    }
};
