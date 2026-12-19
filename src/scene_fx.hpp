#pragma once
#include "performance/effect_buffers.hpp"
#include "performance/effect_replay.hpp"
#include "performance/shadow_reuse.hpp"
#include "depth_copy.hpp"
#include "character_light.hpp"
#include "settings.hpp"
#include "draw_call.hpp"
#include <bcrypt.h>
#include <memory_resource>
#include "scene_tags.hpp"
#include "desert_wind.hpp"
#include "smaa.hpp"
#include "puddles.hpp"
#ifdef FENB_DIAGNOSTICS
class PipelineProbe;
#endif

// GPU-only depth optics. All targets and camera samples are scoped to one device/main frame.
class SceneFX {
    friend struct SceneFXFixture;
    struct Target {
        Com<IDirect3DTexture9> texture;
        Com<IDirect3DSurface9> surface;
        UINT width = 0, height = 0;
        D3DFORMAT format = D3DFMT_A8R8G8B8;
        void swap(Target &other) {
            std::swap(texture.p,other.texture.p);std::swap(surface.p,other.surface.p);
            std::swap(width,other.width);std::swap(height,other.height);std::swap(format,other.format);
        }
        bool make(IDirect3DDevice9 *, UINT, UINT, D3DFORMAT = D3DFMT_A8R8G8B8);
        void clear() {
            surface.out();
            texture.out();
            width = height = 0;
        }
        size_t bytes() const {
            const size_t pixelBytes=format==D3DFMT_A32B32G32R32F?16:format==D3DFMT_A16B16G16R16F?8:4;
            return texture.p?size_t(width)*height*pixelBytes:0;
        }
    };
    IDirect3DDevice9 *device_;
    // Recycle storage only. Commands release their COM references as before.
    // The pool outlives every queue and retained scenery entry on this device.
    std::pmr::unsynchronized_pool_resource commandPool_{{128, 2048}};
    template<class T> std::shared_ptr<T> command(bool pool) {
        if (!pool) return std::make_shared<T>();
        return std::allocate_shared<T>(std::pmr::polymorphic_allocator<T>(&commandPool_));
    }
#ifdef FENB_DIAGNOSTICS
    PipelineProbe *probe_ = nullptr;
#endif
    DepthCopy depth_;
    Com<IDirect3DSurface9> worldDepth_;
    Smaa smaa_;
    Target output_, ao_, rays_, raySource_, luma_[4], exposure_[2], balance_[2];
    struct WeatherSeed { float x, y, z, u, v; };
    static constexpr UINT WeatherCount = 12288;
    static constexpr UINT WeatherBufferBytes = WeatherCount * 6 * sizeof(WeatherSeed);
    bool weatherReady_ = false, weatherSeen_ = false;
    float weatherLevels_[4]{};
    Com<IDirect3DVertexBuffer9> weatherSeeds_;
    Com<IDirect3DVertexShader9> weatherVS_;
    Com<IDirect3DPixelShader9> weatherPS_, weatherAirPS_, weatherDustPS_;
    float weatherSeconds_ = 0;
    bool weatherPrograms();
    IDirect3DTexture9 *drawWeather(IDirect3DTexture9 *scene, IDirect3DTexture9 *spare, const Settings &);
    Target skyBackdrop_;
    Com<IDirect3DCubeTexture9> skyEnvironment_;
    Target skyMean_[3];
    Com<IDirect3DPixelShader9> skyMeanPS_;
    bool skyBackdropReady_ = false;
    float nativeFog_[4]{}; // enabled, start, end, range-based
    float nativeFogColor_[4]{};
    Target emitterColor_[4], emitterPosition_[4], localField_;
    struct ShadowCommand {
        Com<IDirect3DVertexBuffer9> vertices;
        Com<IDirect3DIndexBuffer9> indices;
        Com<IDirect3DBaseTexture9> art;
        Com<IDirect3DVertexDeclaration9> declaration;
        const float *pose = nullptr;
        D3DMATRIX world{};
        float placement[4][4]{};
        SurfaceDraw draw;
        UINT offset = 0, stride = 0;
        float cut = 0;
        bool terrain = false, cacheable = false, actorOnly = false;
    };
    // Keep an animated draw and its palette in a single allocation. Rigid
    // geometry never pays for bone storage. The captured data stays immutable.
    struct SkinCommand : ShadowCommand {
        float matrices[84 * 4];
        SkinCommand() noexcept {}
    };
    struct ShadowMap {
        Target target;
        Com<IDirect3DSurface9> depth;
        float rows[3][4]{};
        double worldRows[3][4]{};
        double phase[2]{};
        float lastEye[3]{};
        bool phaseValid = false;
        float pitch = 0;
        UINT size = 0, draws = 0, triangles = 0;
        bool ready = false;
        std::vector<std::shared_ptr<ShadowCommand>> commands;
    };
    Com<IDirect3DTexture9> nativeShadowMap_;
    DWORD nativeShadowOp_ = D3DTOP_DISABLE;
    bool nativeShadowKept_ = false, shadowApplied_ = false, shadowFallback_ = false;
    UINT terrainDraws_ = 0, terrainTriangles_ = 0;
    static constexpr UINT MaxTerrainDraws = 8192;
    float actorOrigin_[3]{};
    unsigned actorGap_ = 0;
    size_t classifiedWorld_=0;
    void finishShadowGroup();
    void recoverShadowCasters();
    ShadowMap shadows_[2]; // scenery and animated meshes
    Target shadowMask_, shadowOutput_, previousMask_;
    struct ShadowHistory {
        D3DMATRIX view{}, projection{};
        D3DVIEWPORT9 viewport{};
        unsigned frame = 0;
        float minute = -1, pitch = 0, softness = 0, length = 0;
        ULONGLONG tick = 0;
    } shadowHistory_;
    Com<IDirect3DVertexShader9> shadowRigidVS_, shadowSkinVS_;
    Com<IDirect3DPixelShader9> shadowCastPS_, shadowVisibilityPS_, shadowContactPS_, shadowResolvePS_;
    bool shadowFrame_ = false, shadowFailed_ = false;
    float shadowNight_ = 0, shadowWarmth_ = 0;
    void resetShadows(bool release);
    void setupShadows(const Settings &);
    performance::StaticShadows staticShadows_;
    bool replayShadows(ShadowMap &, bool actor, bool complete=false);
    IDirect3DTexture9 *shadeWorld(IDirect3DTexture9 *, const Settings &, IDirect3DTexture9 *mist);
    Target surfaceMask_, surfaceOutput_, surfaceTrace_;
    Com<IDirect3DSurface9> surfaceMaskDepth_;
    Com<IDirect3DVertexShader9> surfaceVS_;
    Com<IDirect3DPixelShader9> surfaceMaskPS_, surfacePS_, surfaceResolvePS_, puddleRipplePS_;
    bool surfaceCaptured_ = false;
    bool flaris_ = false;
    puddle_detail::Accumulation puddles_;
    float puddleRain_ = 0;
    bool surfaceMaskNeedsClear_ = true;
    struct SurfaceCommand {
        Com<IDirect3DVertexBuffer9> vertices;
        Com<IDirect3DIndexBuffer9> indices;
        Com<IDirect3DBaseTexture9> art, blendMap;
        SurfaceDraw draw;
        D3DMATRIX matrices[3]{};
        float material[4]{}, depth[4]{}, puddles[12]{}, eye[4]{};
        DWORD fvf=0, cull=0, samplers[2][6]{};
        UINT offset=0, stride=0;
        bool blend=false;
    };
    std::vector<std::shared_ptr<SurfaceCommand>> surfaceCommands_;
    // Rigid meshes are replayed before the next resource write, like the paving mask.
    struct MirrorDraw {
        Com<IDirect3DVertexBuffer9> vertices;
        Com<IDirect3DIndexBuffer9> indices;
        Com<IDirect3DBaseTexture9> art, terrainMask;
        SurfaceDraw draw;
        UINT offset = 0, stride = 0;
        D3DMATRIX world{}, view{};
        DWORD cull = 0;
        float lighting[3][4]{}; // ambient + alpha cut, directional + range, light direction
    };
    using MirrorMesh = std::shared_ptr<MirrorDraw>;
    std::vector<MirrorMesh> mirrorDraws_, riverDraws_;
    template<class T> struct StaticMesh {
        std::shared_ptr<T> mesh;
        unsigned frame = 0;
        bool stable = false;
        uint64_t stamps[3]{};
    };
    template<class T> using Scenery = std::unordered_map<uint64_t, StaticMesh<T>>;
    Scenery<MirrorDraw> riverScenery_, pavingScenery_;
    Scenery<ShadowCommand> shadowScenery_;
    struct ShadowPatch {
        struct Span { std::shared_ptr<ShadowCommand> mesh; uint64_t indices; };
        std::vector<Span> parts;
        unsigned frame;
        uint64_t vertices;
    };
    std::unordered_map<uint64_t,ShadowPatch> shadowTerrain_;
    void clearShadowScenery() { shadowScenery_.clear(); shadowTerrain_.clear(); }
    bool outsideShadowMap(const ShadowCommand &) const;
    bool rememberShadowTerrain(const std::shared_ptr<ShadowCommand> &);
    uint64_t sceneryWorld_ = 0;
    unsigned sceneryFrame_ = 0, sceneryStyle_ = 0;
    float sceneryOrigin_[3]{};
    bool sceneryLocated_ = false;
    template<class T> void rememberScenery(Scenery<T> &, const std::shared_ptr<T> &, size_t limit);
    template<class T> bool reusable(const StaticMesh<T> &) const;
    void recoverScenery(bool river, float distance);
    void locateScenery(const Settings &);
    // The client batches many world-space patches into one land VB. A patch
    // can have several materials with identical draw arguments.
    struct BankLayer {
        MirrorMesh mesh;
        uint64_t stamps[4];
        UINT order;
    };
    struct BankPatch {
        std::vector<BankLayer> layers;
        unsigned frame = 0;
    };
    static constexpr UINT MaxBankDraws = 4096, MaxBankTriangles = 400000;
    std::unordered_map<uint64_t, BankPatch> riverBanks_;
    UINT retainedLayers_ = 0, dryFrames_ = 0;
    void clearRiverScenery();
    void rememberBank(const MirrorMesh &);
    void recoverBanks();
    Target riverLevel_, riverSamples_, riverBlocks_, riverColor_;
    Com<IDirect3DSurface9> riverDepth_, sampleDepth_;
    Com<IDirect3DPixelShader9> levelPS_, riverBlockPS_, riverPlanePS_, riverPS_;
    Com<IDirect3DVertexShader9> levelVS_, riverVS_, riverLayerVS_;
    bool fastFrame_ = false;
    UINT fieldScale(const Settings &s) const {
        return s.sceneQuality ? (fastFrame_ ? 3u : 2u) : 4u;
    }
    bool riverCapture_ = false, riverSeen_ = false, levelWritten_ = false;
    bool riverReady_ = false, riverFailed_ = false, riverLevelInitialized_ = false;
    UINT riverCount_ = 0, riverTriangles_ = 0, bankCount_ = 0, bankTriangles_ = 0;
    void releaseRiver(bool discardScenery = true);
    bool writeRiverLevel(const ParticleDraw &, const D3DMATRIX (&)[3], IDirect3DTexture9 *depth);
    Target mirrorPlane_, mirrorColor_;
    Com<IDirect3DSurface9> mirrorDepth_;
    Com<IDirect3DPixelShader9> mirrorPlanePS_, mirrorPS_;
    Com<IDirect3DVertexShader9> mirrorVS_;
    UINT mirrorCount_ = 0, mirrorTriangles_ = 0;
    bool mirrorReady_ = false, mirrorFailed_ = false;
    bool streetSeen_ = false, raisedPavingSeen_ = false, pairedMirror_ = false;
    void releaseMirror();
    void captureMirror(SurfaceDraw, IDirect3DBaseTexture9 *, float distance, bool river = false);
    bool replayMirror(bool river = false);
    bool beginSurfaceMask();
    void applySurface(const SurfaceCommand &,performance::EffectReplay &);
    Com<IDirect3DPixelShader9> aoPS_, rayPS_, raySourcePS_, compositePS_, lumaPS_, reducePS_, adaptPS_, skyPS_;
    Com<IDirect3DPixelShader9> dofPS_;
    Com<IDirect3DVertexShader9> skyVS_;
    Com<IDirect3DPixelShader9> flarePS_;
    Com<IDirect3DVertexShader9> emitterVS_;
    Com<IDirect3DPixelShader9> emitterPS_, sumPS_, localPS_, fxaaPS_;
    BCRYPT_ALG_HANDLE hash_ = nullptr;
    bool emitters_ = false;
    unsigned emitterDraws_ = 0;
    struct SourceSlot {
        uint64_t key = 0;
        ULONGLONG seen = 0;
        unsigned frame = 0;
        float anchor[3]{};
        bool persistent = false;
        bool mask = false;
        DWORD factor = 0;
        bool active(ULONGLONG now) const { return key && (persistent || now - seen < 500); }
    };
    SourceSlot sources_[32]{};
    bool emitterDirty_ = false;
    // Keep world-space bulbs across camera turns, independently of the UV atlas.
    struct Bulb { float position[3], radius; };
    static constexpr unsigned MaxCachedBulbs=96;
    Bulb bulbs_[MaxCachedBulbs]{};
    unsigned cachedBulbs_ = 0, bulbCount_ = 0;
    void rememberBulb(const D3DMATRIX &, float x, float y, float z, float radius);
    void selectBulbs(float range);
    float lampWeight_ = 1;
    float activeSources_[32][4]{}, postBulbs_[24][4]{};
    unsigned activeCount_ = 0;
    unsigned sourceFrame_ = 0;
    float sourceOrigin_[4]{};
    bool sourceOriginValid_ = false;
    std::unique_ptr<StateGuard> skyState_;
    Com<IDirect3DPixelShader9> terrainCloudPS_;
    Com<IDirect3DPixelShader9> terrainCloudCoveragePS_;
    Com<IDirect3DTexture9> terrainCloudArt_, terrainCloudOriginal_;
    int terrainCloudArtKey_ = -1;
    size_t terrainCloudArtBytes_ = 0;
    Target terrainCloudCoverage_;
    struct TerrainCloudDraw {
        Com<IDirect3DVertexBuffer9> vertices;
        Com<IDirect3DBaseTexture9> texture;
        SurfaceDraw geometry;
        D3DMATRIX world, uv;
        float layout[4], material[8][4];
        DWORD cull, sampler[5];
        UINT offset, stride;
    };
    std::vector<std::unique_ptr<TerrainCloudDraw>> terrainCloudDraws_;
    bool terrainCloudSeen_ = false, terrainCloudActive_ = false;
    DWORD terrainCloudNativeFog_ = FALSE;
    float terrainCloudVSConstants_[17][4]{}, terrainCloudPSConstants_[8][4]{};
    void bindTerrainCloudArt(const Settings &, IDirect3DTexture9 *);
    bool drawTerrainCloudCoverage();
    bool foliageActive_ = false;
    bool grassDepthActive_ = false;
    DWORD grassAlphaTest_ = FALSE, grassAlphaFunc_ = D3DCMP_ALWAYS, grassAlphaRef_ = 0;
    DWORD originalAmbient_ = 0;
    D3DMATERIAL9 originalMaterial_{};
    D3DMATRIX view_{}, projection_{};
    D3DVIEWPORT9 viewport_{};
    D3DLIGHT9 sun_{};
    float eye_[4]{}, illumination_[4]{1, 1, 1, 0};
    float positions_[8][4]{}, colors_[8][4]{}, attenuation_[8][4]{};
    // Keep room for equipment even when all eight native D3D lights are active.
    float glowPositions_[8][4]{}, glowColors_[8][4]{};
    CharacterLightFilter characterFilter_;
    unsigned glows_ = 0;
    unsigned lights_ = 0, exposureIndex_ = 0, balanceIndex_ = 0;
    ULONGLONG exposureTime_ = 0, balanceTime_ = 0;
    bool camera_ = false, sunValid_ = false, depthReady_ = false;
    float trailDaylight_ = 0;
    bool skyApplied_ = false, sunOnScreen_ = false;
    float skyMinutes_ = -1, skyCycleBlend_ = 0, cloudPhase_ = 0;
    Com<IDirect3DTexture9> cirrus_;
    Com<IDirect3DPixelShader9> skyCyclePS_;
    bool cirrusFailed_ = false, dynamicSky_ = false, skyCovered_ = false;
    bool prepareCirrus();
    bool programs();
    bool emissive(IDirect3DTexture9 *);
    void reduceEmitters(const Settings &);
    bool pass(Target &, IDirect3DPixelShader9 *, IDirect3DTexture9 *, IDirect3DTexture9 * = nullptr,
              IDirect3DTexture9 * = nullptr);

  public:
#ifdef FENB_DIAGNOSTICS
    void setProbe(PipelineProbe *probe) { probe_=probe; }
#endif
    explicit SceneFX(IDirect3DDevice9 *d) : device_(d), depth_(d), smaa_(d) {}
    ~SceneFX() {
        invalidate();
        if (hash_)
            BCryptCloseAlgorithmProvider(hash_, 0);
    }
    bool weatherReady() const { return weatherReady_; }
    float cameraWind() const { return camera_ ? desert_wind::strength(desert_wind::bahara, eye_[0], eye_[2]) : 0.f; }
    bool weatherSeen() const { return weatherSeen_; }
    bool replaceWeather(const Settings &, Settings::Weather, float intensity);
    void beginFrame(bool flaris = false, float skyMinutes = -1, ULONGLONG windMs = 0,
                    bool backbufferClear = false, uint64_t worldKey = 0, bool water = true, bool paving = true,
                    bool fastFrame = false);
    void updatePuddles(const Settings &s, float rain, ULONGLONG now, bool active = true) {
        puddles_.update(s,rain,now,active);
        puddleRain_ = active && s.enabled ? rain : 0.f;
    }
    void observe(const Settings &);
    void addCharacterLight(const CharacterLight &);
    bool worldOverlay();
    void invalidate();
    void releasePost();
    bool prepare(UINT, UINT, const Settings &);
    IDirect3DTexture9 *process(IDirect3DTexture9 *, const Settings &, bool grassMask=false,
                              IDirect3DTexture9 *mist=nullptr);
    IDirect3DTexture9 *postTexture() const {
        return output_.texture;
    }
    IDirect3DSurface9 *postSurface() const {
        return output_.surface;
    }
    bool antialias(IDirect3DTexture9 *, IDirect3DSurface9 *, const Settings &);
    IDirect3DTexture9 *exposure(IDirect3DTexture9 *, const Settings &);
    IDirect3DTexture9 *balanceHistory() const {
        return balance_[balanceIndex_].texture;
    }
    bool beginSky(const Settings &, DWORD materialTag, bool separateStars = false, bool cube = false);
    bool timedSky() const { return dynamicSky_; }
    void applySkySun(float *direction) const;
    bool beginTerrainCloud(const Settings &, const SurfaceDraw &, IDirect3DTexture9 *);
    void endTerrainCloud();
    void skyEnvironment(IDirect3DCubeTexture9 *texture) {
        if (skyEnvironment_.p == texture) return;
        skyEnvironment_.out();
        skyEnvironment_.p = texture;
        if (texture) texture->AddRef();
    }
    void beginFlare(const Settings &);
    bool skyCovered() const { return skyCovered_; }
    void endSky() {
        skyCovered_ = false;
        skyState_.reset();
    }
    void beginFoliage(const Settings &, IDirect3DTexture9 *nativeTexture=nullptr);
    void beginGrassDepth(const Settings &);
    void endGrassDepth() {
        if (grassDepthActive_) {
            device_->SetRenderState(D3DRS_ALPHATESTENABLE, grassAlphaTest_);
            device_->SetRenderState(D3DRS_ALPHAFUNC, grassAlphaFunc_);
            device_->SetRenderState(D3DRS_ALPHAREF, grassAlphaRef_);
            grassDepthActive_ = false;
        }
    }
    void endFoliage() {
        if (foliageActive_) {
            device_->SetMaterial(&originalMaterial_);
            device_->SetRenderState(D3DRS_AMBIENT, originalAmbient_);
            foliageActive_ = false;
        }
    }
    bool localLights(const Settings &s) const { return s.localLighting && s.localStrength > 0 && lampWeight_ > 0; }
    void captureEmitter(const Settings &, DrawCall, UINT primitives = 0);
    bool observedCamera() const { return camera_; }
    float trailDaylight() const { return camera_ ? trailDaylight_ : 0.f; }
    bool needsSurfaceLayer() const { return surfaceCaptured_; }
    bool outsideSurface(const Settings &, SurfaceDraw, const D3DMATRIX &, const D3DMATRIX &) const;
    void captureSurface(const Settings &, DrawCall, SurfaceDraw = {});
    void captureScenery(const Settings &, SurfaceDraw, DWORD fvf);
    void observeShadowTarget(IDirect3DSurface9 *);
    void muteNativeShadow(const Settings &);
    void restoreNativeShadow();
    void captureShadow(const Settings &, SurfaceDraw, bool skinned, DWORD fvf);
    void finishRiver(const ParticleDraw &, const D3DMATRIX (&)[3], IDirect3DTexture9 *depth);
    IDirect3DTexture9 *riverReflection() const { return riverReady_ ? riverColor_.texture.p : nullptr; }
    IDirect3DTexture9 *riverPlane() const { return riverReady_ ? riverLevel_.texture.p : nullptr; }
    void flushSurfaces(bool deferMirror = false, bool finalPass = false);
    bool deferBufferWrite(performance::EffectBufferWrite write) {
        if (write.touches(shadows_[0].commands) || write.touches(shadows_[1].commands) ||
            write.touches(surfaceCommands_) || write.touches(mirrorDraws_) ||
            write.touches(riverDraws_)) return false;
        // A real write used to close the chain of adjacent armor pieces.
        // Preserve that boundary even when the GPU replay can wait.
        if (!shadows_[0].commands.empty()) finishShadowGroup();
        return true;
    }
    bool pendingSurfaces() const { return !shadows_[0].commands.empty() || !shadows_[1].commands.empty() || !surfaceCommands_.empty() || !mirrorDraws_.empty() || !riverDraws_.empty(); }
    size_t bytes() const;
    bool depthReady() const {
        return depthReady_;
    }
    unsigned lightCount() const {
        return lights_ + glows_;
    }
    bool skyApplied() const {
        return skyApplied_;
    }
    bool sunOnScreen() const {
        return sunOnScreen_;
    }
    bool hasLightSource() const {
        return lightCount() != 0 || emitters_;
    }
};
