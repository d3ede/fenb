#pragma once
#include "settings.hpp"
#include "state_guard.hpp"
#include "depth_copy.hpp"
#include "draw_call.hpp"
#include <bcrypt.h>
#include "scene_tags.hpp"
class SceneFX;
// Texture-private metadata dies with the resource; no dangling pointer cache or retained game textures.
inline constexpr GUID WaterTag = {
    0x1a491582, 0x408f, 0x49bd, {0xa5, 0x63, 0x33, 0x6a, 0x9e, 0x51, 0x76, 0xe2}};
inline void InvalidateWaterTag(IDirect3DResource9 *resource) {
    if (resource) {
        resource->FreePrivateData(WaterTag);
        resource->FreePrivateData(EmitterTag);
        resource->FreePrivateData(SfxTag);
        resource->FreePrivateData(MaterialTag);
        resource->FreePrivateData(GrassTag);
        resource->FreePrivateData(SeasonTag);
        resource->FreePrivateData(SceneryTag);
        resource->FreePrivateData(TreeTag);
    }
}
inline void InvalidateWaterSurface(IDirect3DSurface9 *surface) {
    Com<IDirect3DTexture9> texture;
    if (surface && SUCCEEDED(surface->GetContainer(__uuidof(IDirect3DTexture9),
                                                   reinterpret_cast<void **>(texture.out()))))
        InvalidateWaterTag(texture);
}
class WaterFX {
#ifdef FENB_DIAGNOSTICS
    friend class PipelineProbe;
#endif
    friend struct WaterFXFixture;
    IDirect3DDevice9 *device_;
    uint32_t worldId_ = 0;
    Com<IDirect3DVertexShader9> vs_;
    Com<IDirect3DPixelShader9> ps_;
    Com<IDirect3DPixelShader9> waterV2PS_;
    Com<IDirect3DPixelShader9> oceanPS_;
    bool splitWaterLevel_ = false;
    Com<IDirect3DPixelShader9> icePS_;
    Com<IDirect3DTexture9> iceTexture_;
    size_t iceBytes_=0;
    bool iceAttempted_=false,iceFailed_=false;
    Com<IDirect3DPixelShader9> reflectionPS_;
    Com<IDirect3DPixelShader9> reflectionColorPS_;
    Com<IDirect3DTexture9> reflectionHits_;
    Com<IDirect3DSurface9> reflectionHitSurface_;
    Com<IDirect3DTexture9> reflection_;
    Com<IDirect3DSurface9> reflectionSurface_;
    UINT reflectionWidth_ = 0, reflectionHeight_ = 0;
    bool reflectionSoft_ = true;
    bool traceReady_ = false, reflectionCleared_ = false;
    Com<IDirect3DTexture9> normals_;
    size_t normalBytes_ = 0;
    bool normalFailed_ = false;
    Com<IDirect3DTexture9> scene_;
    Com<IDirect3DSurface9> sceneSurface_;
    DepthCopy depth_;
    Com<IDirect3DTexture9> caustics_;
    Com<IDirect3DSurface9> causticSurface_;
    Com<IDirect3DPixelShader9> causticShader_;
    UINT causticWidth_ = 0, causticHeight_ = 0;
    bool causticAttempted_ = false, causticReady_ = false, causticFailed_ = false;
    Com<IDirect3DTexture9> riverSky_;
    static constexpr UINT skyWidth = 768, skyHeight = 432;
    bool riverSkyReady_ = false, riverStars_ = false;
    bool captureRiverSky(D3DPRIMITIVETYPE, UINT, UINT, D3DMATRIX, bool, SceneFX *, const Settings *, DWORD);
    Com<IDirect3DCubeTexture9> environment_;
    bool skySeen_ = false, environmentReady_ = false, environmentUpdating_ = false;
    bool environmentFailed_ = false;
    DWORD environmentTime_ = 0;
    UINT sceneWidth_ = 0, sceneHeight_ = 0;
    D3DFORMAT sceneFormat_ = D3DFMT_UNKNOWN;
    bool sceneAttempted_ = false, sceneReady_ = false;
    std::unique_ptr<StateGuard> state_;
    BCRYPT_ALG_HANDLE hash_ = nullptr;
    bool failed_ = false;
    DWORD classify(IDirect3DTexture9 *texture);
    bool captureScene();
    void traceReflections(DrawCall);
    bool normalTexture();
    bool iceTexture();
    bool beginIce(const D3DMATRIX (&matrices)[3]);
    bool prepareCaustics(const Settings &, const D3DMATRIX &, const float *, const float *, const float *,
                         const float *, const float *);

  public:
    explicit WaterFX(IDirect3DDevice9 *device) : device_(device), depth_(device) {}
    ~WaterFX();
    bool begin(const Settings &settings, UINT upStride = 0, SceneFX *scene = nullptr, ParticleDraw call = {});
    void reflect(DrawCall);
    DWORD materialTag(IDirect3DTexture9 *texture) {
        return classify(texture);
    }
    IDirect3DCubeTexture9 *skyEnvironment() const {
        return skySeen_ && environmentReady_ ? environment_.p : nullptr;
    }
    void captureEnvironment(D3DPRIMITIVETYPE type, UINT start, UINT count, SceneFX *sky = nullptr,
                            const Settings *settings = nullptr);
    void beginFrame(bool refraction = true, bool sky = true, bool depth = true, bool caustics = true,
                    bool ice = false, uint32_t worldId = 0) {
        worldId_ = worldId;
        reflectionCleared_ = false;
        sceneAttempted_ = sceneReady_ = false;
        causticAttempted_ = causticReady_ = false;
        if(!ice){iceTexture_.out();iceBytes_=0;iceAttempted_=iceFailed_=false;}
        if (!caustics) {
            causticSurface_.out();
            caustics_.out();
            causticWidth_ = causticHeight_ = 0;
            causticFailed_ = false;
        }
        depth_.beginFrame(depth);
        if (!riverSkyReady_ || !sky) riverSky_.out();
        riverSkyReady_ = riverStars_ = false;
        skySeen_ = environmentUpdating_ = false;
        if (!sky) {
            environment_.out();
            environmentReady_ = false;
        }
        if (!refraction) {
            reflectionSurface_.out();
            reflection_.out();
            reflectionHitSurface_.out(); reflectionHits_.out();
            sceneSurface_.out();
            scene_.out();
        }
    }
    size_t bytes() const {
        return (scene_.p ? size_t(sceneWidth_) * sceneHeight_ * 4 : 0) +
               (reflection_.p ? size_t(reflectionWidth_) * reflectionHeight_ * 4 : 0) +
               (reflectionHits_.p ? size_t(reflectionWidth_) * reflectionHeight_ * 8 : 0) +
               (riverSky_.p ? skyWidth * skyHeight * 4 : 0) + (environment_.p ? 128 * 128 * 4 * 6 : 0) + depth_.bytes() + normalBytes_ + iceBytes_ +
               (caustics_.p ? size_t(causticWidth_) * causticHeight_ * 4 : 0);
    }
    void end(bool up = false, bool indexed = false) {
        splitWaterLevel_ = false;
        const bool replaced = state_ != nullptr;
        state_.reset();
        // UP calls intentionally clear input bindings. Restoring a state block must not undo that.
        if (replaced && up)
            device_->SetStreamSource(0, nullptr, 0, 0);
        if (replaced && indexed)
            device_->SetIndices(nullptr);
    }
    void invalidate();
};
