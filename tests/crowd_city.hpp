namespace city {
struct Draw {
    UINT block;
    D3DMATRIX world;
    UINT state[9];
    D3DVECTOR direction;
    D3DCOLORVALUE diffuse;
};
static_assert(sizeof(Draw) == 132);
struct Block {
    UINT texture, vertices, triangles;
    Com<IDirect3DVertexBuffer9> vb;
    Com<IDirect3DIndexBuffer9> ib;
};
class Geometry {
    struct Caster {
        UINT block;
        D3DMATRIX world;
        DWORD alpha, ref, cull;
    };
    std::vector<Caster> casters;
    struct Patch {
        D3DVECTOR low, high;
    };
    struct Layer {
        bool base;
        Com<IDirect3DTexture9> color, mask;
        std::array<UINT, 256> enabled{};
        UINT start{}, triangles{};
    };
    bool batchLand = std::getenv("FENB_BENCH_TERRAIN_BATCH") != nullptr;
    bool simdLand = std::getenv("FENB_BENCH_TERRAIN_SIMD") != nullptr;
    std::vector<WORD> tileIndices;
    mutable Com<IDirect3DIndexBuffer9> grouped;
    mutable std::array<bool,256> lastVisible{};
    mutable UINT patchDraws{}, layerDraws{};
    Com<IDirect3DVertexBuffer9> land;
    Com<IDirect3DIndexBuffer9> topology;
    std::array<Patch, 256> patches{};
    std::vector<std::unique_ptr<Layer>> layers;
    std::vector<std::unique_ptr<Com<IDirect3DTexture9>>> textures;
    std::vector<std::unique_ptr<Block>> blocks;
    std::vector<Draw> draws;
    void loadTerrain(IDirect3DDevice9 *d, std::ifstream &in, D3DPOOL pool) {
        const UINT tileX = avatars::count(in, 1024), tileZ = avatars::count(in, 1024);
        const auto heights = avatars::array<float>(in, 129 * 129);
        struct Vertex {
            float x, y, z, nx, ny, nz, u, v, mu, mv;
        };
        std::vector<Vertex> vertices;
        for (UINT patch = 0; patch < 256; ++patch) {
            const UINT x0 = (patch % 16) * 8, z0 = (patch / 16) * 8;
            auto &p = patches[patch];
            p.low = {float(tileX * 512 + x0 * 4), 10000, float(tileZ * 512 + z0 * 4)};
            p.high = {p.low.x + 32, -10000, p.low.z + 32};
            for (UINT z = z0; z <= z0 + 8; ++z)
                for (UINT x = x0; x <= x0 + 8; ++x) {
                    const float y = heights[z * 129 + x];
                    p.low.y = std::min(p.low.y, y);
                    p.high.y = std::max(p.high.y, y);
                    const float dx =
                        heights[z * 129 + std::min(128u, x + 1)] - heights[z * 129 + (x ? x - 1 : 0)];
                    const float dz =
                        heights[std::min(128u, z + 1) * 129 + x] - heights[(z ? z - 1 : 0) * 129 + x];
                    const float inv = 1 / std::sqrt(dx * dx + 64 + dz * dz);
                    vertices.push_back({float(tileX * 512 + x * 4), y, float(tileZ * 512 + z * 4), -dx * inv,
                                        8 * inv, -dz * inv, x * .25f, z * .25f, (x * 7.f / 8.f + .5f) / 128.f,
                                        (z * 7.f / 8.f + .5f) / 128.f});
                }
        }
        std::vector<WORD> indices;
        for (WORD z = 0; z < 8; z += 2)
            for (WORD x = 0; x < 8; x += 2) {
                WORD a = z * 9 + x, b = a + 2, c = a + 18, e = c + 2;
                indices.insert(indices.end(), {a, c, b, b, c, e});
            }
        const UINT bytes = UINT(vertices.size() * sizeof(Vertex));
        tileIndices=indices;
        check(d->CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, 0x212, pool, land.out(), nullptr), "land VB");
        upload(land.p, vertices.data(), bytes);
        const UINT ib = UINT(indices.size() * 2);
        check(d->CreateIndexBuffer(ib, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, pool, topology.out(), nullptr),
              "land IB");
        upload(topology.p, indices.data(), ib);
        const UINT count = avatars::count(in, 128);
        for (UINT i = 0; i < count; ++i) {
            auto layer = std::make_unique<Layer>();
            layer->base = avatars::count(in, 1) != 0;
            auto tex = avatars::array<BYTE>(in, avatars::count(in, 16 * 1024 * 1024));
            avatars::loadTexture(d, tex, pool, layer->color.out());
            const auto mask = avatars::array<DWORD>(in, 128 * 128);
            check(d->CreateTexture(128, 128, 1, pool == D3DPOOL_DEFAULT ? D3DUSAGE_DYNAMIC : 0,
                                   D3DFMT_A8R8G8B8, pool, layer->mask.out(), nullptr),
                  "terrain mask");
            D3DLOCKED_RECT lock{};
            check(layer->mask->LockRect(0, &lock, nullptr, 0), "terrain mask lock");
            for (UINT y = 0; y < 128; ++y)
                std::memcpy(static_cast<BYTE *>(lock.pBits) + y * lock.Pitch, mask.data() + y * 128, 512);
            check(layer->mask->UnlockRect(0), "terrain mask upload");
            read(in, layer->enabled);
            layers.push_back(std::move(layer));
        }
    }
    // Static geometry, immutable layer masks. Rebuild only on a visibility
    // transition. Keep the original layer, patch, triangle and vertex order.
    void groupTerrain(IDirect3DDevice9 *d, const std::array<bool,256> &visible) const {
        if(visible==lastVisible)return;
        std::vector<WORD> indices;
        patchDraws=layerDraws=0;
        for(const auto &layer:layers) {
            layer->start=UINT(indices.size());
            for(UINT i=0;i<256;++i)if(visible[i] && layer->enabled[i]) {
                ++patchDraws;
                for(WORD k:tileIndices)indices.push_back(WORD(i*81+k));
            }
            layer->triangles=UINT(indices.size()-layer->start)/3;
            if(layer->triangles)++layerDraws;
        }
        if(!indices.empty()) {
            const auto bytes=UINT(indices.size()*sizeof(WORD));
            check(d->CreateIndexBuffer(bytes,D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_DEFAULT,
                                       grouped.out(),nullptr),"grouped terrain indices");
            upload(grouped.p,indices.data(),bytes);
        }
        lastVisible=visible;
    }
    void terrain(IDirect3DDevice9 *d, const Scene &scene) const {
        if (layers.empty())
            return;
        const D3DMATRIX vp = avatars::product(scene.view, scene.projection);
        std::array<bool, 256> visible{};
        for (UINT i = 0; i < 256; ++i) {
            const auto &p = patches[i];
            unsigned outside = 63;
            for (int corner = 0; corner < 8; ++corner) {
                const float v[] = {corner & 1 ? p.high.x : p.low.x, corner & 2 ? p.high.y : p.low.y,
                                   corner & 4 ? p.high.z : p.low.z, 1};
                float clip[4]{};
                if(simdLand) {
                    // Four clip coordinates, same separate mul/add sequence.
                    __m128 xyzw=_mm_setzero_ps();
                    for(int k=0;k<4;++k)
                        xyzw=_mm_add_ps(xyzw,_mm_mul_ps(_mm_set1_ps(v[k]),_mm_loadu_ps(vp.m[k])));
                    _mm_storeu_ps(clip,xyzw);
                } else for (int j = 0; j < 4; ++j)
                    for (int k = 0; k < 4; ++k)
                        clip[j] += v[k] * vp.m[k][j];
                const auto [x, y, z, w] = clip;
                outside &= (x < -w) | ((x > w) << 1) | ((y < -w) << 2) | ((y > w) << 3) | ((z < 0) << 4) |
                           ((z > w) << 5);
            }
            visible[i] = outside == 0;
        }
        const auto world = identity();
        check(d->SetTransform(D3DTS_WORLD, &world), "land world");
        check(d->SetFVF(0x212), "land FVF");
        check(d->SetStreamSource(0, land, 0, 40), "land vertices");
        if(batchLand)groupTerrain(d,visible);
        check(d->SetIndices(batchLand && layerDraws ? grouped.p : topology.p), "land indices");
        check(d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE), "land depth");
        check(d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE), "land blend");
        check(d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA), "land source blend");
        check(d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA), "land destination blend");
        check(d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE), "land source color");
        check(d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1), "land texture");
        check(d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_MODULATE2X), "land lighting");
        check(d->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_CURRENT), "land albedo");
        check(d->SetTextureStageState(1, D3DTSS_COLORARG2, D3DTA_TEXTURE), "land light map");
        check(d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1), "land alpha");
        check(d->SetTextureStageState(1, D3DTSS_ALPHAARG1, D3DTA_TEXTURE), "land mask");
        for (const auto &layer : layers) {
            check(d->SetRenderState(D3DRS_ALPHABLENDENABLE, !layer->base), "terrain layer blend");
            check(d->SetTexture(0, layer->color), "land texture");
            check(d->SetTexture(1, layer->mask), "land mask texture");
            if(batchLand) {
                if(layer->triangles)
                    check(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,256*81,layer->start,
                                                  layer->triangles),"grouped land layer");
                continue;
            }
            for (UINT i = 0; i < 256; ++i)
                if (visible[i] && layer->enabled[i])
                    check(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, INT(i * 81), 0, 81, 0, 32),
                          "land patch");
        }
        if(batchLand)check(d->SetIndices(topology),"restore land indices");
        check(d->SetTexture(1, nullptr), "end land mask");
        check(d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE), "end land stage");
        check(d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE), "end land alpha");
    }

  public:
    D3DMATRIX lightView{}, lightProjection{};
    UINT signCount{};
    void terrainForCapture(bool batch, bool simd) { batchLand=batch;simdLand=simd; }
    UINT originalLandDraws() const { return patchDraws; }
    UINT groupedLandDraws() const { return layerDraws; }
    std::array<Com<IDirect3DTexture9>, 3> signTextures;
    UINT casterCount() const { return UINT(casters.size()); }
    Geometry(IDirect3DDevice9 *d, const std::filesystem::path &file, bool ex) {
        std::ifstream in(file, std::ios::binary);
        if (avatars::count(in, 0x43545931) != 0x43545931)
            throw std::runtime_error("Invalid city header");
        const auto pool = ex ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED;
        const UINT materials = avatars::count(in, 1024);
        for (UINT i = 0; i < materials; ++i) {
            auto tex = std::make_unique<Com<IDirect3DTexture9>>();
            auto bytes = avatars::array<BYTE>(in, avatars::count(in, 32 * 1024 * 1024));
            avatars::loadTexture(d, bytes, pool, tex->out());
            textures.push_back(std::move(tex));
        }
        const UINT n = avatars::count(in, 8192);
        for (UINT i = 0; i < n; ++i) {
            auto b = std::make_unique<Block>();
            b->texture = avatars::count(in, 1024);
            if (b->texture >= materials)
                throw std::runtime_error("Invalid city texture");
            auto v = avatars::array<BYTE>(in, avatars::count(in, 4 * 1024 * 1024));
            const UINT indexBytes = avatars::count(in, 2 * 1024 * 1024);
            if (v.empty() || v.size() % 32 || !indexBytes || indexBytes % 6)
                throw std::runtime_error("Invalid city mesh");
            auto ix = avatars::array<WORD>(in, indexBytes / 2);
            b->vertices = UINT(v.size() / 32);
            b->triangles = indexBytes / 6;
            if (*std::max_element(ix.begin(), ix.end()) >= b->vertices)
                throw std::runtime_error("Invalid city indices");
            check(
                d->CreateVertexBuffer(UINT(v.size()), D3DUSAGE_WRITEONLY, 0x112, pool, b->vb.out(), nullptr),
                "city VB");
            check(d->CreateIndexBuffer(indexBytes, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, pool, b->ib.out(),
                                       nullptr),
                  "city IB");
            upload(b->vb.p, v.data(), UINT(v.size()));
            upload(b->ib.p, ix.data(), indexBytes);
            blocks.push_back(std::move(b));
        }
        draws = avatars::array<Draw>(in, avatars::count(in, 16384));
        for (const auto &draw : draws)
            if (draw.block >= n)
                throw std::runtime_error("Invalid city mesh index");
        if (avatars::count(in, 1))
            loadTerrain(d, in, pool);
        if (in.peek() != std::char_traits<char>::eof()) {
            if (avatars::count(in, 0x43505831) != 0x43505831)
                throw std::runtime_error("Invalid crowd passes");
            read(in, lightView);
            read(in, lightProjection);
            casters = avatars::array<Caster>(in, avatars::count(in, 16384));
            for (const auto &caster : casters)
                if (caster.block >= blocks.size())
                    throw std::runtime_error("Invalid shadow mesh");
            signCount = avatars::count(in, 256);
            for (auto &t : signTextures) {
                auto bytes = avatars::array<BYTE>(in, avatars::count(in, 65536));
                avatars::loadTexture(d, bytes, pool, t.out());
            }
        }
        if (in.peek() != std::char_traits<char>::eof())
            throw std::runtime_error("Unexpected city data");
    }
    void shadowCasters(IDirect3DDevice9 *d) const {
        check(d->SetFVF(0x112), "shadow prop layout");
        for (const auto &caster : casters) {
            const auto &b = *blocks[caster.block];
            check(d->SetTransform(D3DTS_WORLD, &caster.world), "shadow prop matrix");
            check(d->SetRenderState(D3DRS_ALPHATESTENABLE, caster.alpha), "shadow alpha");
            check(d->SetRenderState(D3DRS_ALPHAREF, caster.ref), "shadow threshold");
            check(d->SetRenderState(D3DRS_CULLMODE, caster.cull), "shadow cull");
            check(d->SetTexture(0, textures[b.texture]->p), "shadow cutout");
            check(d->SetStreamSource(0, b.vb, 0, 32), "shadow geometry");
            check(d->SetIndices(b.ib), "shadow indices");
            check(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, b.vertices, 0, b.triangles),
                  "shadow prop");
        }
    }
    void render(IDirect3DDevice9 *d, const Scene &scene, IDirect3DTexture9 *shadow = nullptr) const {
        constexpr D3DRENDERSTATETYPE states[] = {D3DRS_ALPHATESTENABLE, D3DRS_ALPHAREF, D3DRS_CULLMODE,
                                                 D3DRS_LIGHTING,        D3DRS_AMBIENT,  D3DRS_FOGENABLE,
                                                 D3DRS_FOGCOLOR,        D3DRS_FOGSTART, D3DRS_FOGEND};
        if (shadow) {
            // Fixed-function generated texture coordinates start in camera space.
            D3DMATRIX inverse = identity();
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    inverse.m[i][j] = scene.view.m[j][i];
            for (int j = 0; j < 3; ++j)
                for (int k = 0; k < 3; ++k)
                    inverse.m[3][j] -= scene.view.m[3][k] * inverse.m[k][j];
            auto uv = identity();
            uv._11 = .5f;
            uv._22 = -.5f;
            uv._41 = uv._42 = .5f + .5f / 2048;
            auto mapping =
                avatars::product(avatars::product(inverse, lightView), avatars::product(lightProjection, uv));
            check(d->SetTexture(2, shadow), "terrain shadow map");
            check(d->SetTextureStageState(2, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACEPOSITION),
                  "shadow coordinates");
            check(d->SetTextureStageState(2, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2),
                  "shadow projection");
            check(d->SetTransform(D3DTS_TEXTURE2, &mapping), "shadow texture matrix");
            check(d->SetTextureStageState(2, D3DTSS_COLOROP, D3DTOP_MODULATE), "terrain shadow");
            check(d->SetTextureStageState(2, D3DTSS_COLORARG1, D3DTA_CURRENT), "terrain color");
            check(d->SetTextureStageState(2, D3DTSS_COLORARG2, D3DTA_TEXTURE), "shadow sample");
            check(d->SetTextureStageState(2, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1), "terrain mask alpha");
            check(d->SetTextureStageState(2, D3DTSS_ALPHAARG1, D3DTA_CURRENT), "preserve terrain mask");
            check(d->SetSamplerState(2, D3DSAMP_ADDRESSU, D3DTADDRESS_BORDER), "shadow border U");
            check(d->SetSamplerState(2, D3DSAMP_ADDRESSV, D3DTADDRESS_BORDER), "shadow border V");
            check(d->SetSamplerState(2, D3DSAMP_BORDERCOLOR, 0xffffffff), "unshadowed border");
            check(d->SetSamplerState(2, D3DSAMP_MINFILTER, D3DTEXF_LINEAR), "shadow filter");
            check(d->SetSamplerState(2, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR), "shadow filter");
        }
        terrain(d, scene);
        if (shadow) {
            check(d->SetTextureStageState(2, D3DTSS_COLOROP, D3DTOP_DISABLE), "end terrain shadow");
            check(d->SetTextureStageState(2, D3DTSS_ALPHAOP, D3DTOP_DISABLE), "end shadow alpha");
            check(d->SetTextureStageState(2, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE),
                  "end shadow matrix");
            check(d->SetTextureStageState(2, D3DTSS_TEXCOORDINDEX, 2), "end shadow coordinates");
            check(d->SetTexture(2, nullptr), "unbind shadow map");
        }
        check(d->SetFVF(0x112), "city layout");
        check(d->SetRenderState(D3DRS_FOGVERTEXMODE, D3DFOG_LINEAR), "city fog mode");
        check(d->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL), "city alpha function");
        check(d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE), "city opaque blend");
        check(d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE), "city depth writes");
        check(d->LightEnable(0, TRUE), "city light enable");
        check(d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE), "city texture combine");
        check(d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE), "city texture sample");
        check(d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE), "city material color");
        check(d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1), "city alpha");
        for (const auto &draw : draws) {
            const auto &b = *blocks[draw.block];
            for (size_t j = 0; j < std::size(states); ++j)
                check(d->SetRenderState(states[j], draw.state[j]), "city state");
            D3DLIGHT9 sun{};
            sun.Type = D3DLIGHT_DIRECTIONAL;
            sun.Direction = draw.direction;
            sun.Diffuse = {1, 1, 1, 1};
            check(d->SetLight(0, &sun), "city sunlight");
            D3DMATERIAL9 material{};
            material.Diffuse = material.Ambient = draw.diffuse;
            check(d->SetMaterial(&material), "city material");
            check(d->SetTransform(D3DTS_WORLD, &draw.world), "city transform");
            check(d->SetTexture(0, textures[b.texture]->p), "city texture");
            check(d->SetStreamSource(0, b.vb, 0, 32), "city mesh");
            check(d->SetIndices(b.ib), "city index binding");
            check(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, b.vertices, 0, b.triangles), "city draw");
        }
        check(d->SetRenderState(D3DRS_LIGHTING, FALSE), "end city lighting");
        check(d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE), "end city alpha");
        check(d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE), "end city culling");
    }
};
} // namespace city
