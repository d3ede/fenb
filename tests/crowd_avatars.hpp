// Included by crowd_benchmark.cpp after its DX9 buffer and capture helpers.
namespace avatars {
using Matrix = D3DMATRIX;
Matrix product(const Matrix &a, const Matrix &b) {
    Matrix c{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k)
                c.m[i][j] += a.m[i][k] * b.m[k][j];
    return c;
}
Matrix transpose(const Matrix &m) {
    Matrix out{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            out.m[i][j] = m.m[j][i];
    return out;
}
struct Key {
    float q[4], t[3];
};
Matrix interpolate(const Key &a, const Key &b, float t) {
    float dot = 0;
    for (int i = 0; i < 4; ++i)
        dot += a.q[i] * b.q[i];
    const float sign = dot < 0 ? -1.f : 1.f;
    dot = std::min(std::abs(dot), 1.f);
    float left = 1 - t, right = t;
    if (dot < .9995f) {
        const float angle = std::acos(dot), inverseSin = 1 / std::sin(angle);
        left = std::sin((1 - t) * angle) * inverseSin;
        right = std::sin(t * angle) * inverseSin;
    }
    float q[4], norm = 0;
    for (int i = 0; i < 4; ++i) {
        q[i] = left * a.q[i] + sign * right * b.q[i];
        norm += q[i] * q[i];
    }
    const float scale = 2 / norm;
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    Matrix m = identity();
    m._11 = 1 - scale * (y * y + z * z);
    m._12 = scale * (x * y + w * z);
    m._13 = scale * (x * z - w * y);
    m._21 = scale * (x * y - w * z);
    m._22 = 1 - scale * (x * x + z * z);
    m._23 = scale * (y * z + w * x);
    m._31 = scale * (x * z + w * y);
    m._32 = scale * (y * z - w * x);
    m._33 = 1 - scale * (x * x + y * y);
    for (int i = 0; i < 3; ++i)
        m.m[3][i] = a.t[i] + t * (b.t[i] - a.t[i]);
    return m;
}
struct Bone {
    UINT parent; // One-based, zero means root.
    Matrix inverse{}, local{};
    std::vector<Key> keys;
};
struct Part {
    bool skin{};
    UINT parent{}, texture{}, vertices{}, triangles{};
    Matrix local{};
    std::vector<UINT> palette;
    Com<IDirect3DVertexBuffer9> vb;
    Com<IDirect3DIndexBuffer9> ib;
};
struct Outfit {
    UINT frames{};
    float speed{.5f}, radius{};
    std::vector<native_animation::Attribute> attributes;
    std::vector<Bone> bones;
    std::vector<std::unique_ptr<Part>> parts;
};
UINT count(std::ifstream &in, UINT limit) {
    UINT value{};
    read(in, value);
    if (!in || value > limit)
        throw std::runtime_error("Invalid avatar fixture count");
    return value;
}
template <class T> std::vector<T> array(std::ifstream &in, UINT n) {
    std::vector<T> values(n);
    if (n)
        in.read(reinterpret_cast<char *>(values.data()), sizeof(T) * n);
    if (!in)
        throw std::runtime_error("Truncated avatar fixture");
    return values;
}
enum class Mode { full, bulk, pose, none, solo, reuse, jobs, jobsBulk };
void loadTexture(IDirect3DDevice9 *device, const std::vector<BYTE> &image, D3DPOOL pool,
                 IDirect3DTexture9 **out) {
    using Load =
        HRESULT(WINAPI *)(IDirect3DDevice9 *, const void *, UINT, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
                          DWORD, DWORD, D3DCOLOR, void *, PALETTEENTRY *, IDirect3DTexture9 **);
    const HMODULE library = GetModuleHandleW(L"d3dx9_43.dll");
    const auto load =
        library ? reinterpret_cast<Load>(GetProcAddress(library, "D3DXCreateTextureFromFileInMemoryEx"))
                : nullptr;
    if (!load)
        throw std::runtime_error("Load the urban fixture with its original particle atlases");
    check(load(device, image.data(), UINT(image.size()), UINT(-1), UINT(-1), UINT(-1), 0, D3DFMT_UNKNOWN,
               pool, UINT(-1), UINT(-1), 0, nullptr, nullptr, out),
          "original model texture");
}
Mode parseMode(std::wstring_view name) {
    if (name == L"full")
        return Mode::full;
    if (name == L"bulk")
        return Mode::bulk;
    if (name == L"reuse")
        return Mode::reuse;
    if (name == L"jobs")
        return Mode::jobs;
    if (name == L"jobs-bulk")
        return Mode::jobsBulk;
    if (name == L"pose")
        return Mode::pose;
    if (name == L"none")
        return Mode::none;
    if (name == L"solo")
        return Mode::solo;
    throw std::runtime_error("Expected full, bulk, pose, none, solo, reuse, jobs or jobs-bulk");
}
class Crowd {
    struct Player {
        alignas(16) BYTE model[0x120]{}, motion[16]{}, action[0xc0]{}, mover[0x330]{};
        visual_transform::Vec pos{};
    };
    std::vector<Player> players;
    std::vector<UINT> actorIndices;
    struct Visible {
        UINT index;
        float distance;
        float phase{};
    };
    std::vector<Visible> worldList;
    bool useWorldList = false;
    using MatrixOp = Matrix *(WINAPI *)(Matrix *, const Matrix *, const Matrix *);
    using TransposeOp = Matrix *(WINAPI *)(Matrix *, const Matrix *);
    MatrixOp multiply{};
    TransposeOp flip{};
    using Slerp = float *(WINAPI *)(float *, const float *, const float *, float);
    using Rotation = Matrix *(WINAPI *)(Matrix *, const float *);
    using Translation = Matrix *(WINAPI *)(Matrix *, float, float, float);
    Slerp slerp{};
    Rotation rotation{};
    Translation translation{};
    bool updated = false;
    int lastTick = -1;
    std::vector<Outfit> outfits;
    std::vector<std::unique_ptr<Com<IDirect3DTexture9>>> textures;
    Com<IDirect3DVertexShader9> shader;
    Com<IDirect3DVertexDeclaration9> declaration;
    IDirect3DDevice9 *d;
    Mode mode;
    UINT soloIndex{};

    // Both passes consume the same animation phase. Camera, light and object
    // transforms stay pass-specific, as do visibility, ordering and uploads.
    struct Pose {
        std::array<Matrix, 96> joints, skin;
    };
    std::vector<Pose> poses;
    PTP_WORK work = nullptr;
    std::atomic<size_t> cursor{};
    std::fenv_t environment{};
    unsigned mxcsr{};
    bool pending = false;
    const bool verify = std::getenv("FENB_BENCH_VERIFY_POSES") != nullptr;

    // Non-blended Homesickness sampler. Preserve the client's D3DX operation
    // order, including the separate rotation and translation matrix products.
    Matrix localMatrix(const Bone &b, UINT first, UINT next, float fraction) const {
        if (b.keys.empty())
            return b.local;
        const auto &a = b.keys[first], &z = b.keys[next];
        if (!slerp)
            return interpolate(a, z, fraction);
        float q[4], t[3];
        slerp(q, a.q, z.q, fraction);
        for (int i = 0; i < 3; ++i)
            t[i] = a.t[i] + (z.t[i] - a.t[i]) * fraction;
        Matrix r, m;
        translation(&m, t[0], t[1], t[2]);
        rotation(&r, q);
        multiply(&r, &r, &m);
        return r;
    }

    void sample(const Outfit &o, float phase, Pose &pose) const {
        const UINT first = UINT(phase), next = (first + 1) % o.frames;
        for (size_t j = 0; j < o.bones.size(); ++j) {
            const auto &b = o.bones[j];
            auto local = localMatrix(b, first, next, phase - first);
            if (b.parent) {
                const auto &parent = pose.joints[b.parent - 1];
                if (slerp)
                    multiply(&local, &local, &parent);
                else
                    local = product(local, parent);
            }
            pose.joints[j] = local;
        }
    }

    void calculate() {
        for (;;) {
            const size_t start = cursor.fetch_add(4, std::memory_order_relaxed);
            if (start >= worldList.size())
                return;
            for (size_t i = start; i < std::min(start + 4, worldList.size()); ++i) {
                const UINT index = worldList[i].index;
                const auto &o = outfits[index % outfits.size()];
                auto &pose = poses[i];
                sample(o, worldList[i].phase, pose);
                for (size_t j = 0; j < o.bones.size(); ++j) {
                    Matrix temp;
                    multiply(&temp, &o.bones[j].inverse, &pose.joints[j]);
                    flip(&pose.skin[j], &temp);
                }
            }
        }
    }

    static void CALLBACK worker(PTP_CALLBACK_INSTANCE, void *context, PTP_WORK) {
        auto &crowd = *static_cast<Crowd *>(context);
        // D3D9 can change x87 precision on the device thread. Match both
        // floating point units, then restore the thread pool's environment.
        std::fenv_t saved;
        std::fegetenv(&saved);
        const auto previous = _mm_getcsr();
        std::fesetenv(&crowd.environment);
        _mm_setcsr(crowd.mxcsr);
        crowd.calculate();
        std::fesetenv(&saved);
        _mm_setcsr(previous);
    }

    void finish() {
        if (pending) {
            calculate();
            WaitForThreadpoolWorkCallbacks(work, FALSE);
            pending = false;
        }
    }

    // Independent serial evaluation at the point where each pass would sample.
    // Check both the rigid attachment transforms and every skinning register.
    void verifyPose(const Outfit &o, float phase, const Pose &actual) const {
        Pose reference;
        sample(o, phase, reference);
        if (std::memcmp(reference.joints.data(), actual.joints.data(), o.bones.size() * sizeof(Matrix)))
            throw std::runtime_error("Joint transforms differ from serial evaluation");
        for (size_t j = 0; j < o.bones.size(); ++j) {
            Matrix temp, packed;
            multiply(&temp, &o.bones[j].inverse, &reference.joints[j]);
            flip(&packed, &temp);
            if (std::memcmp(&packed, &actual.skin[j], sizeof(Matrix)))
                throw std::runtime_error("Skin matrix differs from serial evaluation");
        }
    }

    float phaseAt(UINT index, UINT tick) {
        const auto &o = outfits[index % outfits.size()];
        const float phase = updated ? native_animation::field<float>(players[index].model, 0xa0)
                                    : std::fmod((tick + index * 17) * o.speed, float(o.frames));
        if (!(phase >= 0 && phase < o.frames))
            throw std::runtime_error("Invalid animation phase");
        return phase;
    }

  public:
    ~Crowd() {
        finish();
        if (work)
            CloseThreadpoolWork(work);
    }
    bool parallel() const { return mode == Mode::jobs || mode == Mode::jobsBulk; }
    bool prepared() const { return mode == Mode::reuse || parallel(); }
    void switchForCapture(Mode next) {
        finish();
        mode = next;
    }

    void prepare(UINT tick) {
        if (!prepared())
            return;
        // Freeze per-actor scalars before submitting static shadow casters.
        // Workers only read immutable clip data and write disjoint pose slots.
        if (poses.size() < worldList.size())
            poses.resize(worldList.size());
        for (auto &item : worldList)
            item.phase = phaseAt(item.index, tick);
        cursor = 0;
        if (parallel() && worldList.size() >= 8) {
            if (!work)
                work = CreateThreadpoolWork(worker, this, nullptr);
            if (!work)
                throw std::runtime_error("Cannot create pose work");
            std::fegetenv(&environment);
            mxcsr = _mm_getcsr();
            pending = true;
            for (int i = 0; i < 3; ++i)
                SubmitThreadpoolWork(work);
        } else
            calculate();
    }
    UINT updatedPlayers() const { return updated ? UINT(players.size()) : 0; }
    UINT drawn{}, calls{}, triangles{}, uploads{};
    double poseMs{};
    Crowd(IDirect3DDevice9 *device, const std::filesystem::path &file, Mode selected, bool ex,
          const Scene &scene)
        : d(device), mode(selected) {
        if (mode == Mode::solo) {
            const auto vp = product(scene.view, scene.projection);
            float nearest = 2;
            UINT index = 0;
            for (const auto &a : scene.actors) {
                if (!a.player)
                    continue;
                float clip[4];
                for (int j = 0; j < 4; ++j)
                    clip[j] = a.x * vp.m[0][j] + a.y * vp.m[1][j] + a.z * vp.m[2][j] + vp.m[3][j];
                const auto [x, y, z, w] = clip;
                if (w > 0 && z > 0 && z < w && std::abs(x) < w && std::abs(y) < w) {
                    const float score = (x * x + y * y) / (w * w);
                    if (score < nearest) {
                        nearest = score;
                        soloIndex = index;
                    }
                }
                ++index;
            }
            if (nearest == 2)
                throw std::runtime_error("No visible player for the solo comparison");
        }
        std::ifstream in(file, std::ios::binary);
        const auto version = count(in, 0x41565432);
        if (version != 0x41565431 && version != 0x41565432)
            throw std::runtime_error("Invalid avatar header");
        const UINT shaderBytes = count(in, 65536);
        if (!shaderBytes || shaderBytes % 4)
            throw std::runtime_error("Invalid skin shader");
        auto code = array<DWORD>(in, shaderBytes / 4);
        check(d->CreateVertexShader(code.data(), shader.out()), "city skin shader");
        const D3DVERTEXELEMENT9 layout[] = {{0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
                                            {0, 12, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_BLENDWEIGHT, 0},
                                            {0, 20, D3DDECLTYPE_SHORT2, 0, D3DDECLUSAGE_BLENDINDICES, 0},
                                            {0, 24, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_NORMAL, 0},
                                            {0, 36, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0},
                                            D3DDECL_END()};
        check(d->CreateVertexDeclaration(layout, declaration.out()), "city skin declaration");
        const auto pool = ex ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED;
        outfits.resize(count(in, 32));
        if (outfits.empty())
            throw std::runtime_error("Missing outfits");
        for (auto &o : outfits) {
            o.bones.resize(count(in, 96));
            o.frames = count(in, 2048);
            if (o.bones.empty() || !o.frames)
                throw std::runtime_error("Missing skeleton or motion");
            if (version == 0x41565432) {
                read(in, o.speed);
                if (!std::isfinite(o.speed) || o.speed <= 0)
                    throw std::runtime_error("Invalid motion step");
                o.attributes = array<native_animation::Attribute>(in, o.frames);
            }
            for (UINT i = 0; i < o.bones.size(); ++i) {
                auto &bone = o.bones[i];
                bone.parent = count(in, i);
                read(in, bone.inverse);
                if (count(in, 1))
                    bone.keys = array<Key>(in, o.frames);
                else
                    read(in, bone.local);
            }
            if (version == 0x41565432) {
                read(in, o.radius);
                if (!std::isfinite(o.radius) || o.radius <= 0 || o.radius > 100)
                    throw std::runtime_error("Invalid model bounds");
            }
            const UINT parts = count(in, 128);
            for (UINT i = 0; i < parts; ++i) {
                auto part = std::make_unique<Part>();
                part->skin = count(in, 1) != 0;
                part->parent = count(in, UINT(o.bones.size()));
                read(in, part->local);
                if (count(in, 1)) {
                    Matrix attachment{};
                    read(in, attachment);
                    part->local = product(part->local, attachment);
                }
                part->texture = count(in, 511);
                part->palette = array<UINT>(in, count(in, 28));
                for (UINT j : part->palette)
                    if (j >= o.bones.size())
                        throw std::runtime_error("Invalid joint");
                const UINT stride = part->skin ? 44 : 32, size = count(in, 4 * 1024 * 1024);
                if (!size || size % stride)
                    throw std::runtime_error("Invalid vertex stream");
                auto vertex = array<BYTE>(in, size);
                part->vertices = size / stride;
                check(d->CreateVertexBuffer(size, D3DUSAGE_WRITEONLY, part->skin ? 0 : 0x112, pool,
                                            part->vb.out(), nullptr),
                      "outfit VB");
                upload(part->vb.p, vertex.data(), size);
                auto indices = array<WORD>(in, count(in, 1024 * 1024));
                if (indices.empty() || indices.size() % 3 ||
                    *std::max_element(indices.begin(), indices.end()) >= part->vertices)
                    throw std::runtime_error("Invalid outfit indices");
                part->triangles = UINT(indices.size() / 3);
                check(d->CreateIndexBuffer(UINT(indices.size() * 2), D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, pool,
                                           part->ib.out(), nullptr),
                      "outfit IB");
                upload(part->ib.p, indices.data(), UINT(indices.size() * 2));
                o.parts.push_back(std::move(part));
            }
        }
        const UINT materialCount = count(in, 512);
        for (UINT i = 0; i < materialCount; ++i) {
            auto image = array<BYTE>(in, count(in, 32 * 1024 * 1024));
            auto tex = std::make_unique<Com<IDirect3DTexture9>>();
            loadTexture(d, image, pool, tex->out());
            textures.push_back(std::move(tex));
        }
        for (const auto &o : outfits)
            for (const auto &p : o.parts)
                if (p->texture >= materialCount)
                    throw std::runtime_error("Invalid outfit material");
        if (in.peek() != std::char_traits<char>::eof())
            throw std::runtime_error("Unexpected avatar data");
        players.resize(
            std::count_if(scene.actors.begin(), scene.actors.end(), [](auto &a) { return a.player; }));
        size_t n = 0;
        for (const auto &actor : scene.actors)
            if (actor.player) {
                actorIndices.push_back(UINT(&actor - scene.actors.data()));
                auto &p = players[n];
                auto &o = outfits[n++ % outfits.size()];
                p.pos = {actor.x, actor.y, actor.z};
                native_animation::field<void *>(p.model, 0x108) = p.motion;
                native_animation::field<native_animation::Attribute *>(p.motion, 4) = o.attributes.data();
                native_animation::field<int>(p.model, 0xa8) = int(o.frames);
                native_animation::field<float>(p.model, 0xac) = o.speed;
                native_animation::field<int>(p.model, 0xb4) = 4;
                native_mover::field<void *>(p.action, 0xc) = p.mover;
                native_mover::field<int>(p.action, 0x44) = 1;
                native_mover::field<visual_transform::Vec>(p.action, 0x74) = p.pos;
            }
        worldList.reserve(players.size());
        const auto library = GetModuleHandleW(L"d3dx9_43.dll");
        multiply = reinterpret_cast<MatrixOp>(GetProcAddress(library, "D3DXMatrixMultiply"));
        flip = reinterpret_cast<TransposeOp>(GetProcAddress(library, "D3DXMatrixTranspose"));
        if (std::getenv("FENB_BENCH_D3DX")) {
            slerp = reinterpret_cast<Slerp>(GetProcAddress(library, "D3DXQuaternionSlerp"));
            rotation = reinterpret_cast<Rotation>(GetProcAddress(library, "D3DXMatrixRotationQuaternion"));
            translation = reinterpret_cast<Translation>(GetProcAddress(library, "D3DXMatrixTranslation"));
            if (!slerp || !rotation || !translation || !multiply || !flip)
                throw std::runtime_error("D3DX pose math unavailable");
        }
    }
    // Test the corners against the six clip planes, retaining intersections, then sort far to near.
    // Enlarging the body's authored bounds by the weapon reach keeps attached geometry at the edge.
    void selectVisible(const Scene &scene) {
        if (!multiply || !flip || outfits.front().radius <= 0)
            throw std::runtime_error("Market requires D3DX and current avatar data");
        useWorldList = true;
        worldList.clear();
        const auto vp = product(scene.view, scene.projection);
        for (UINT index = 0; index < players.size(); ++index) {
            const auto &p = players[index].pos;
            const float radius = outfits[index % outfits.size()].radius;
            unsigned outside = 63;
            for (unsigned k = 0; k < 8 && outside; ++k) {
                const float x = p.x + (k & 1 ? radius : -radius), y = p.y + (k & 2 ? radius : -radius),
                            z = p.z + (k & 4 ? radius : -radius);
                float c[4];
                for (int j = 0; j < 4; ++j)
                    c[j] = x * vp.m[0][j] + y * vp.m[1][j] + z * vp.m[2][j] + vp.m[3][j];
                outside &= (c[0] < -c[3]) | ((c[0] > c[3]) << 1) | ((c[1] < -c[3]) << 2) |
                           ((c[1] > c[3]) << 3) | ((c[2] < 0) << 4) | ((c[2] > c[3]) << 5);
            }
            if (outside)
                continue;
            float distance = 0;
            for (int j = 0; j < 3; ++j) {
                const float q = p.x * scene.view.m[0][j] + p.y * scene.view.m[1][j] +
                                p.z * scene.view.m[2][j] + scene.view.m[3][j];
                distance += q * q;
            }
            worldList.push_back({index, std::sqrt(distance)});
        }
        std::sort(worldList.begin(), worldList.end(), [](auto a, auto b) {
            return a.distance != b.distance ? a.distance > b.distance : a.index < b.index;
        });
    }
    // These are the production 32-bit update routines used by FENB in the client.
    // The snapshot supplies stationary actors and has no network or AI action queues.
    void update(UINT tick) {
        native_animation::enabled = true;
        hybrid_time::frame = {1, 1, tick + 1, GetCurrentThreadId(), true, hybrid_time::Stage::World};
        for (UINT i = 0; i < players.size(); ++i) {
            auto &p = players[i];
            const auto &o = outfits[i % outfits.size()];
            if (!updated || int(tick) != lastTick + 1) {
                float phase = std::fmod((tick + i * 17) * o.speed, float(o.frames)) - o.speed;
                native_animation::field<float>(p.model, 0xa0) = phase < 0 ? phase + o.frames : phase;
                native_animation::field<float>(p.model, 0xa4) = native_animation::field<float>(p.model, 0xa0);
            }
            native_mover::field<visual_transform::Vec>(p.action, 0x68) = {};
            native_mover::integrateAction(p.action, p.pos, 1, 1);
            p.pos = p.pos + native_mover::field<visual_transform::Vec>(p.action, 0x68);
            native_animation::moveHook(p.model, nullptr, &p.pos, 1, 0);
        }
        updated = true;
        lastTick = int(tick);
    }
    void render(const Scene &scene, UINT tick, const Matrix *shadowVP = nullptr) {
        finish();
        drawn = calls = triangles = uploads = 0;
        poseMs = 0;
        if (mode == Mode::none)
            return;
        const Matrix vp = shadowVP ? *shadowVP : product(scene.view, scene.projection);
        const float light[5][4] = {{0, 5, 0, 1},
                                   {.2f, .85f, -.45f, 0},
                                   {.75f, .75f, .75f, 1},
                                   {.58f, .58f, .58f, 1},
                                   {1, 1, 1, 100}};
        check(d->SetVertexShaderConstantF(91, light[0], 5), "lighting constants");
        check(d->SetTextureStageState(0, D3DTSS_COLOROP, shadowVP ? D3DTOP_SELECTARG1 : D3DTOP_MODULATE),
              "avatar color");
        check(d->SetTextureStageState(0, D3DTSS_COLORARG1, shadowVP ? D3DTA_TFACTOR : D3DTA_TEXTURE),
              "avatar texture");
        check(d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE), "avatar lighting");
        check(d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1), "avatar alpha");
        check(d->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE), "avatar alpha test");
        check(d->SetRenderState(D3DRS_ALPHAREF, 48), "avatar alpha threshold");
        check(d->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATER), "avatar alpha function");
        check(d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR), "atlas minification");
        check(d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR), "atlas magnification");
        check(d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR), "atlas mipmapping");
        const size_t total = useWorldList ? worldList.size() : actorIndices.size();
        for (size_t jActor = 0; jActor < total; ++jActor) {
            const UINT index = useWorldList ? worldList[jActor].index : UINT(jActor);
            const auto &actor = scene.actors[actorIndices[index]];
            if (mode == Mode::solo && index != soloIndex)
                continue;
            if (shadowVP) {
                // Include a margin for equipment protruding from the actor origin.
                const auto clip = [&](int j) {
                    return actor.x * vp.m[0][j] + actor.y * vp.m[1][j] + actor.z * vp.m[2][j] + vp.m[3][j];
                };
                if (std::abs(clip(0)) > 1.1f || std::abs(clip(1)) > 1.1f || clip(2) < -.05f ||
                    clip(2) > 1.05f)
                    continue;
            }
            ++drawn;
            const auto &o = outfits[index % outfits.size()];
            Matrix world = identity();
            const float angle = float((index * 137) % 360) * .017453293f;
            world._11 = world._33 = std::cos(angle);
            world._13 = std::sin(angle);
            world._31 = -world._13;
            world._41 = actor.x;
            world._42 = actor.y;
            world._43 = actor.z;
            Pose scratch;
            auto &state = prepared() ? poses[jActor] : scratch;
            auto &pose = state.joints;
            auto &skin = state.skin;
            if (prepared()) {
                if (verify)
                    verifyPose(o, phaseAt(index, tick), state);
            } else {
                const float phase = phaseAt(index, tick);
                const auto start = std::chrono::steady_clock::now();
                sample(o, phase, state);
                if (!useWorldList)
                    for (size_t j = 0; j < o.bones.size(); ++j)
                        skin[j] = transpose(product(o.bones[j].inverse, pose[j]));
                poseMs += std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - start).count();
            }
            // Make the pose-only control observable to the optimizer.
            if (!std::isfinite(pose[o.bones.size() - 1]._41))
                throw std::runtime_error("Non-finite pose");
            if (mode == Mode::pose)
                continue;
            const auto wvp = transpose(product(world, vp));
            check(d->SetVertexShaderConstantF(84, &wvp._11, 4), "avatar camera");
            for (const auto &p : o.parts) {
                if (p->skin) {
                    check(d->SetVertexDeclaration(declaration), "skin declaration");
                    check(d->SetVertexShader(shader), "skin shader");
                    std::array<float, 28 * 12> batch;
                    const bool bulk = mode == Mode::bulk || mode == Mode::jobsBulk;
                    for (UINT j = 0; j < p->palette.size(); ++j) {
                        const UINT bone = p->palette[j];
                        Matrix temp, packed;
                        const float *matrix;
                        if (useWorldList && !prepared()) {
                            // RenderSkin recomputes inverse-bind × pose and transposes for each palette
                            // entry.
                            multiply(&temp, &o.bones[bone].inverse, &pose[bone]);
                            flip(&packed, &temp);
                            matrix = &packed._11;
                        } else
                            matrix = &skin[bone]._11;
                        if (bulk)
                            std::memcpy(batch.data() + j * 12, matrix, 12 * sizeof(float));
                        else {
                            check(d->SetVertexShaderConstantF(j * 3, matrix, 3), "bone matrix");
                            ++uploads;
                        }
                    }
                    if (bulk && !p->palette.empty()) {
                        check(d->SetVertexShaderConstantF(0, batch.data(), UINT(p->palette.size() * 3)),
                              "bone palette");
                        ++uploads;
                    }
                } else {
                    const auto object = p->parent ? product(p->local, pose[p->parent - 1]) : p->local;
                    const auto placement = product(object, world);
                    check(d->SetVertexShader(nullptr), "rigid shader");
                    check(d->SetFVF(0x112), "rigid layout");
                    check(d->SetTransform(D3DTS_WORLD, &placement), "equipment attachment");
                }
                check(d->SetTexture(0, textures[p->texture]->p), "equipment material");
                check(d->SetStreamSource(0, p->vb, 0, p->skin ? 44 : 32), "equipment stream");
                check(d->SetIndices(p->ib), "equipment indices");
                check(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, p->vertices, 0, p->triangles),
                      "equipment draw");
                ++calls;
                triangles += p->triangles;
            }
            if (mode == Mode::solo)
                break;
        }
        check(d->SetVertexShader(nullptr), "end avatar shader");
        check(d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE), "end avatar alpha");
    }
};
} // namespace avatars
